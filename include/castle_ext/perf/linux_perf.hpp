// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file linux_perf.hpp
 * @brief Allocation-free Linux/POSIX self-process CPU, heap, and per-thread stack sampler.
 *
 * Uses `/proc/stat`, `/proc/self/task` (`SYS_getdents64` without `opendir` heap allocation),
 * `/proc/self/status`, `/proc/self/maps`, `mallinfo2`/`mallinfo`, `thread_stack_registry`, and
 * `mincore()` to measure per-core and per-thread CPU load, heap watermark, and per-thread
 * resident stack usage deterministically.
 */
#ifndef CASTLE_EXT_PERF_LINUX_PERF_HPP
#define CASTLE_EXT_PERF_LINUX_PERF_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array.hpp"
#include "castle/dsa/array_view.hpp"
#include "castle/dsa/string.hpp"
#include "castle/dsa/string_view.hpp"
#include "castle/dsa/vector.hpp"
#include "castle/math/clamp.hpp"
#include "castle/utility/bit_cast.hpp"
#include "castle/utility/bytes.hpp"
#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/types.hpp"

#include <stdint.h>

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include "castle_ext/io/fd/descriptor.hpp"
    #include "castle_ext/io/file/file.hpp"
    #if defined(__linux__)
        #include "castle/events/detail/thread_stack_registry.hpp"

        #include <sys/mman.h>
        #include <sys/resource.h>
        #include <sys/syscall.h>
    #endif
    #if defined(__GLIBC__)
        #include <malloc.h>
    #endif

    #include <fcntl.h>
    #include <unistd.h>
#endif

namespace castle
{
namespace perf
{

/** @brief True when this build targets Linux/POSIX process telemetry APIs. */
static CASTLE_CONSTEXPR bool linux_perf_available = (CASTLE_USING_POSIX_APIS != 0) && !CASTLE_USING_ZEPHYR;

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR

namespace detail
{

struct linux_core_counters
{
    uint64_t idle = 0U;
    uint64_t total = 0U;
};

template <castle::size_type NameCapacity>
struct linux_thread_identity
{
    uint32_t thread_id = 0U;
    castle::dsa::string<NameCapacity> name{};
};

CASTLE_INLINE bool perf_is_digit(char ch) CASTLE_NOEXCEPT
{
    return (ch >= '0') && (ch <= '9');
}

CASTLE_INLINE bool perf_parse_u32_name(castle::dsa::string_view text, uint32_t& out) CASTLE_NOEXCEPT
{
    if (text.empty() || !perf_is_digit(text[0U]))
    {
        return false;
    }
    uint64_t value = 0U;
    for (castle::size_type i = 0U; i < text.size(); ++i)
    {
        if (!perf_is_digit(text[i]))
        {
            return false;
        }
        value = (value * 10U) + static_cast<uint64_t>(text[i] - '0');
        if (value > 0xFFFFFFFFULL)
        {
            return false;
        }
    }
    out = static_cast<uint32_t>(value);
    return true;
}

CASTLE_INLINE castle::size_type perf_skip_spaces(castle::dsa::string_view text,
                                                 castle::size_type pos) CASTLE_NOEXCEPT
{
    while ((pos < text.size()) && ((text[pos] == ' ') || (text[pos] == '\t')))
    {
        ++pos;
    }
    return pos;
}

CASTLE_INLINE bool perf_next_u64(castle::dsa::string_view text,
                                 castle::size_type& pos,
                                 uint64_t& value) CASTLE_NOEXCEPT
{
    pos = perf_skip_spaces(text, pos);
    if ((pos >= text.size()) || !perf_is_digit(text[pos]))
    {
        return false;
    }
    uint64_t acc = 0U;
    while ((pos < text.size()) && perf_is_digit(text[pos]))
    {
        acc = (acc * 10U) + static_cast<uint64_t>(text[pos] - '0');
        ++pos;
    }
    value = acc;
    return true;
}

CASTLE_INLINE bool perf_next_i64(castle::dsa::string_view text,
                                 castle::size_type& pos,
                                 int64_t& value) CASTLE_NOEXCEPT
{
    pos = perf_skip_spaces(text, pos);
    if (pos >= text.size())
    {
        return false;
    }
    bool neg = false;
    if (text[pos] == '-')
    {
        neg = true;
        ++pos;
    }
    uint64_t mag = 0U;
    if (!perf_next_u64(text, pos, mag))
    {
        return false;
    }
    value = neg ? -static_cast<int64_t>(mag) : static_cast<int64_t>(mag);
    return true;
}

CASTLE_INLINE bool perf_skip_token(castle::dsa::string_view text,
                                   castle::size_type& pos) CASTLE_NOEXCEPT
{
    pos = perf_skip_spaces(text, pos);
    if (pos >= text.size())
    {
        return false;
    }
    while ((pos < text.size()) && (text[pos] != ' ') && (text[pos] != '\t') && (text[pos] != '\n'))
    {
        ++pos;
    }
    return true;
}

CASTLE_INLINE bool perf_next_hex_u64(castle::dsa::string_view text,
                                     castle::size_type& pos,
                                     uint64_t& value) CASTLE_NOEXCEPT
{
    uint64_t acc = 0U;
    castle::size_type digits = 0U;
    while (pos < text.size())
    {
        CASTLE_CONST char ch = text[pos];
        uint64_t nibble = 0U;
        if ((ch >= '0') && (ch <= '9'))
        {
            nibble = static_cast<uint64_t>(ch - '0');
        }
        else if ((ch >= 'a') && (ch <= 'f'))
        {
            nibble = 10ULL + static_cast<uint64_t>(ch - 'a');
        }
        else if ((ch >= 'A') && (ch <= 'F'))
        {
            nibble = 10ULL + static_cast<uint64_t>(ch - 'A');
        }
        else
        {
            break;
        }
        acc = (acc << 4U) | nibble;
        ++pos;
        ++digits;
    }
    if (digits == 0U)
    {
        return false;
    }
    value = acc;
    return true;
}

template <castle::size_type N>
CASTLE_INLINE castle::size_type read_small_proc_file(CASTLE_CONST char* path,
                                                     castle::dsa::array<char, N>& buffer) CASTLE_NOEXCEPT
{
    static_assert(N > 1U, "proc buffer must hold at least 2 bytes");
    castle::io::file::basic_file file;
    if (file.open(castle::io::file::file_config(path, true)) != castle::status::ok)
    {
        buffer[0U] = '\0';
        return 0U;
    }
    castle::size_type total = 0U;
    while ((total + 1U) < N)
    {
        castle::size_type got = 0U;
        castle::dsa::array_view<char> window(buffer.data(), N);
        castle::dsa::array_view<char> tail = window.subview(total, N - 1U - total);
        CASTLE_CONST castle::status status = file.read_some(tail.data(), tail.size(), got);
        if ((status != castle::status::ok) || (got == 0U)) // LCOV_EXCL_BR_LINE
        {
            break;
        }
        total += got;
    }
    static_cast<void>(file.close());
    buffer[total] = '\0';
    return total;
}

/** @brief Parses one `cpu` or `cpu<N>` line from `/proc/stat`. */
CASTLE_INLINE bool parse_proc_stat_cpu_line(castle::dsa::string_view line,
                                            int32_t& core_id,
                                            uint64_t& idle_out,
                                            uint64_t& total_out) CASTLE_NOEXCEPT
{
    if ((line.size() < 4U) || (line.substr(0U, 3U) != castle::dsa::string_view("cpu")))
    {
        return false;
    }
    castle::size_type pos = 3U;
    if (line[pos] == ' ')
    {
        core_id = -1;
    }
    else if (perf_is_digit(line[pos]))
    {
        uint64_t id = 0U;
        if (!perf_next_u64(line, pos, id)) // LCOV_EXCL_BR_LINE
        {
            return false;
        }
        core_id = static_cast<int32_t>(id);
    }
    else
    {
        return false;
    }

    castle::dsa::array<uint64_t, 8U> fields{};
    castle::size_type count = 0U;
    for (; count < fields.size(); ++count)
    {
        if (!perf_next_u64(line, pos, fields[count]))
        {
            break;
        }
    }
    if (count < 4U)
    {
        return false;
    }
    idle_out = fields[3U] + ((count > 4U) ? fields[4U] : 0U);
    total_out = 0U;
    for (castle::size_type i = 0U; i < count; ++i)
    {
        total_out += fields[i];
    }
    return true;
}

/**
 * @brief Parses `/proc/self/task/<tid>/stat`: comm, utime+stime (14,15), priority (18), cpu (39).
 */
template <castle::size_type NameCapacity>
CASTLE_INLINE bool parse_task_stat(uint32_t tid,
                                   basic_thread_cpu_stat<NameCapacity>& out) CASTLE_NOEXCEPT
{
    castle::string_builder<64U> path;
    path.build("/proc/self/task/", tid, "/stat");
    castle::dsa::array<char, 512U> buf{};
    CASTLE_CONST castle::size_type len = read_small_proc_file(path.c_str(), buf);
    if (len == 0U)
    {
        return false;
    }

    CASTLE_CONST castle::dsa::string_view content(buf.data(), len);
    castle::size_type open_paren = len;
    castle::size_type close_paren = len;
    for (castle::size_type i = 0U; i < len; ++i)
    {
        if ((content[i] == '(') && (open_paren == len))
        {
            open_paren = i;
        }
        if (content[i] == ')')
        {
            close_paren = i;
        }
    }
    if ((open_paren == len) || (close_paren == len) || (close_paren <= open_paren)) // LCOV_EXCL_BR_LINE
    {
        return false;
    }

    out.thread_id = tid;
    CASTLE_CONST castle::size_type name_len = close_paren - open_paren - 1U;
    static_cast<void>(out.name.assign(content.substr(open_paren + 1U, name_len)));

    // Field 3 (`state`) starts right after ')'.
    castle::size_type pos = close_paren + 1U;
    uint64_t utime = 0U;
    uint64_t stime = 0U;
    int64_t priority = 0;
    int64_t processor = -1;
    for (uint32_t field = 3U; field <= 39U; ++field)
    {
        if (field == 14U)
        {
            if (!perf_next_u64(content, pos, utime)) // LCOV_EXCL_BR_LINE
            {
                return false;
            }
        }
        else if (field == 15U)
        {
            if (!perf_next_u64(content, pos, stime)) // LCOV_EXCL_BR_LINE
            {
                return false;
            }
        }
        else if (field == 18U)
        {
            if (!perf_next_i64(content, pos, priority)) // LCOV_EXCL_BR_LINE
            {
                return false;
            }
        }
        else if (field == 39U)
        {
            if (!perf_next_i64(content, pos, processor)) // LCOV_EXCL_BR_LINE
            {
                processor = -1;
            }
        }
        else
        {
            if (!perf_skip_token(content, pos)) // LCOV_EXCL_BR_LINE
            {
                if (field < 18U) // LCOV_EXCL_BR_LINE
                {
                    return false;
                }
                break;
            }
        }
    }

    out.execution_units = utime + stime;
    out.priority = static_cast<int16_t>(priority);
    out.cpu_core = static_cast<int16_t>(processor);
    return true;
}

template <castle::size_type NameCapacity>
CASTLE_INLINE bool parse_task_comm(uint32_t tid,
                                   linux_thread_identity<NameCapacity>& out) CASTLE_NOEXCEPT
{
    basic_thread_cpu_stat<NameCapacity> parsed{};
    if (!parse_task_stat(tid, parsed))
    {
        return false;
    }
    out.thread_id = parsed.thread_id;
    out.name = parsed.name;
    return true;
}

CASTLE_INLINE void parse_proc_status_memory(uint64_t& vm_rss_bytes,
                                            uint64_t& vm_hwm_bytes,
                                            uint64_t& vm_data_bytes,
                                            uint64_t& vm_stk_bytes) CASTLE_NOEXCEPT
{
    vm_rss_bytes = 0U;
    vm_hwm_bytes = 0U;
    vm_data_bytes = 0U;
    vm_stk_bytes = 0U;

    castle::dsa::array<char, 2048U> buf{};
    CASTLE_CONST castle::size_type len = read_small_proc_file("/proc/self/status", buf);
    CASTLE_CONST castle::dsa::string_view text(buf.data(), len);
    castle::size_type line_start = 0U;
    while (line_start < len)
    {
        castle::size_type line_end = line_start;
        while ((line_end < len) && (text[line_end] != '\n')) // LCOV_EXCL_BR_LINE
        {
            ++line_end;
        }
        CASTLE_CONST castle::dsa::string_view row = text.substr(line_start, line_end - line_start);
        uint64_t* target = nullptr;
        castle::size_type key_len = 0U;
        if ((row.size() > 6U) && (row.substr(0U, 6U) == castle::dsa::string_view("VmRSS:"))) // LCOV_EXCL_BR_LINE
        {
            target = &vm_rss_bytes;
            key_len = 6U;
        }
        else if ((row.size() > 6U) && (row.substr(0U, 6U) == castle::dsa::string_view("VmHWM:"))) // LCOV_EXCL_BR_LINE
        {
            target = &vm_hwm_bytes;
            key_len = 6U;
        }
        else if ((row.size() > 7U) && (row.substr(0U, 7U) == castle::dsa::string_view("VmData:")))
        {
            target = &vm_data_bytes;
            key_len = 7U;
        }
        else if ((row.size() > 6U) && (row.substr(0U, 6U) == castle::dsa::string_view("VmStk:"))) // LCOV_EXCL_BR_LINE
        {
            target = &vm_stk_bytes;
            key_len = 6U;
        }
        else
        {
            // Ignore unrelated status lines.
        }
        if (target != nullptr)
        {
            castle::size_type pos = key_len;
            uint64_t kb = 0U;
            if (perf_next_u64(row, pos, kb)) // LCOV_EXCL_BR_LINE
            {
                *target = kb * 1024ULL;
            }
        }
        line_start = (line_end < len) ? (line_end + 1U) : len; // LCOV_EXCL_BR_LINE
    }
}

#if defined(__linux__)

/** @brief Enumerates `/proc/self/task` TIDs via `SYS_getdents64` (zero heap allocation). */
template <typename Callback>
CASTLE_INLINE void for_each_linux_task_tid(castle::size_type limit, Callback callback) CASTLE_NOEXCEPT
{
    #if defined(SYS_getdents64)
    castle::io::fd::basic_fd task_dir;
    uint32_t dir_flags = static_cast<uint32_t>(O_RDONLY);
        #if defined(O_DIRECTORY)
    dir_flags |= static_cast<uint32_t>(O_DIRECTORY);
        #endif
        #if defined(O_CLOEXEC)
    dir_flags |= static_cast<uint32_t>(O_CLOEXEC);
        #endif
    if (task_dir.open("/proc/self/task", static_cast<int>(dir_flags), 0) != castle::status::ok) // LCOV_EXCL_BR_LINE
    {
        return;
    }

    // linux_dirent64 layout: u64 d_ino (0), s64 d_off (8), u16 d_reclen (16), u8 d_type (18), char d_name[] (19).
    alignas(8) castle::dsa::array<uint8_t, 2048U> dents{};
    castle::size_type visited = 0U;
    while (visited < limit)
    {
        CASTLE_CONST auto raw_bytes =
            ::syscall(SYS_getdents64, task_dir.native_handle(), dents.data(), dents.size()); // NOLINT(cppcoreguidelines-pro-type-vararg)
        CASTLE_CONST auto bytes = static_cast<int64_t>(raw_bytes);
        if (bytes <= 0)
        {
            break;
        }
        CASTLE_CONST castle::size_type valid_bytes = static_cast<castle::size_type>(bytes);
        castle::size_type offset = 0U;
        while (((offset + 20U) <= valid_bytes) && (visited < limit))
        {
            CASTLE_CONST uint16_t reclen = castle::read_le16(&dents[offset + 16U]);
            if ((reclen < 20U) || ((offset + reclen) > valid_bytes)) // LCOV_EXCL_BR_LINE
            {
                break;
            }
            CASTLE_CONST castle::size_type name_start = offset + 19U;
            CASTLE_CONST castle::size_type name_limit = offset + reclen;
            castle::dsa::string<24U> entry_name{};
            for (castle::size_type pos = name_start; (pos < name_limit) && (dents[pos] != 0U); ++pos) // LCOV_EXCL_BR_LINE
            {
                static_cast<void>(entry_name.push_back(static_cast<char>(dents[pos])));
            }
            uint32_t tid = 0U;
            if (perf_parse_u32_name(entry_name.view(), tid))
            {
                if (callback(tid))
                {
                    ++visited;
                }
            }
            offset += reclen;
        }
    }
    static_cast<void>(task_dir.close());
    #else
    static_cast<void>(limit);
    static_cast<void>(callback);
    #endif
} // LCOV_EXCL_BR_LINE

CASTLE_INLINE bool find_main_stack_vma(uintptr_t& start_out, uintptr_t& end_out) CASTLE_NOEXCEPT
{
    start_out = 0U;
    end_out = 0U;
    castle::io::file::basic_file file;
    if (file.open(castle::io::file::file_config("/proc/self/maps", true)) != castle::status::ok) // LCOV_EXCL_BR_LINE
    {
        return false;
    }

    castle::dsa::array<char, 1024U> chunk{};
    castle::dsa::string<320U> line{};
    bool found = false;
    while (!found)
    {
        castle::size_type got = 0U;
        CASTLE_CONST castle::status status = file.read_some(chunk.data(), chunk.size(), got);
        if ((status != castle::status::ok) || (got == 0U)) // LCOV_EXCL_BR_LINE
        {
            break;
        }
        for (castle::size_type i = 0U; i < got; ++i)
        {
            CASTLE_CONST char ch = chunk[i];
            if (ch == '\n')
            {
                CASTLE_CONST castle::dsa::string_view row = line.view();
                if ((row.size() >= 7U) && (row.substr(row.size() - 7U, 7U) == castle::dsa::string_view("[stack]"))) // LCOV_EXCL_BR_LINE
                {
                    castle::size_type pos = 0U;
                    uint64_t lo = 0U;
                    uint64_t hi = 0U;
                    if (perf_next_hex_u64(row, pos, lo) && (pos < row.size()) && (row[pos] == '-')) // LCOV_EXCL_BR_LINE
                    {
                        ++pos;
                        if (perf_next_hex_u64(row, pos, hi) && (hi > lo)) // LCOV_EXCL_BR_LINE
                        {
                            start_out = static_cast<uintptr_t>(lo);
                            end_out = static_cast<uintptr_t>(hi);
                            found = true;
                            break;
                        }
                    }
                }
                line.clear();
            }
            else
            {
                static_cast<void>(line.push_back(ch));
            }
        }
    }
    static_cast<void>(file.close());
    return found;
}

CASTLE_INLINE uint64_t query_resident_bytes(uintptr_t base, castle::size_type length) CASTLE_NOEXCEPT
{
    CASTLE_CONST auto raw_ps = static_cast<int64_t>(::sysconf(_SC_PAGESIZE));
    if ((raw_ps <= 0) || (base == 0U) || (length == 0U)) // LCOV_EXCL_BR_LINE
    {
        return 0U;
    }
    CASTLE_CONST uintptr_t page_size = static_cast<uintptr_t>(raw_ps);
    CASTLE_CONST uintptr_t end = base + static_cast<uintptr_t>(length);
    uintptr_t addr = base & ~(page_size - 1U);
    if (end <= addr) // LCOV_EXCL_BR_LINE
    {
        return 0U;
    }

    castle::dsa::array<unsigned char, 64U> vec{};
    uint64_t resident = 0U;
    while (addr < end)
    {
        castle::size_type pages = static_cast<castle::size_type>(((end - addr) + page_size - 1U) / page_size);
        if (pages > vec.size())
        {
            pages = vec.size();
        }
        CASTLE_CONST size_t span = static_cast<size_t>(pages) * static_cast<size_t>(page_size);
        void* ptr = castle::bit_cast<void*>(addr);
        if (::mincore(ptr, span, vec.data()) == 0)
        {
            for (castle::size_type i = 0U; i < pages; ++i)
            {
                if ((vec[i] & 1U) != 0U)
                {
                    resident += static_cast<uint64_t>(page_size);
                }
            }
        }
        else
        {
            // Guard or unmapped sub-page inside range: probe individual pages without aborting.
            for (castle::size_type i = 0U; i < pages; ++i)
            {
                unsigned char page_vec = 0U;
                void* page_ptr = castle::bit_cast<void*>(addr + (static_cast<uintptr_t>(i) * page_size));
                if ((::mincore(page_ptr, static_cast<size_t>(page_size), &page_vec) == 0)
                    && ((page_vec & 1U) != 0U))
                {
                    resident += static_cast<uint64_t>(page_size);
                }
            }
        }
        addr += static_cast<uintptr_t>(span);
    }
    return resident;
}

CASTLE_INLINE void sample_linux_heap(uint64_t& peak_allocated, heap_stat& out) CASTLE_NOEXCEPT
{
    uint64_t vm_rss = 0U;
    uint64_t vm_hwm = 0U;
    uint64_t vm_data = 0U;
    uint64_t vm_stk = 0U;
    parse_proc_status_memory(vm_rss, vm_hwm, vm_data, vm_stk);
    static_cast<void>(vm_stk);

    out.rss_bytes = vm_rss;
    out.rss_peak_bytes = vm_hwm;

    #if defined(__GLIBC__) && ((__GLIBC__ > 2) || ((__GLIBC__ == 2) && (__GLIBC_MINOR__ >= 33)))
    CASTLE_CONST struct mallinfo2 info = ::mallinfo2();
    out.available = true;
    out.allocated_bytes = static_cast<uint64_t>(info.uordblks) + static_cast<uint64_t>(info.hblkhd);
    out.free_bytes = static_cast<uint64_t>(info.fordblks);
    CASTLE_CONST uint64_t footprint = static_cast<uint64_t>(info.arena) + static_cast<uint64_t>(info.hblkhd);
    if (out.allocated_bytes > peak_allocated)
    {
        peak_allocated = out.allocated_bytes;
    }
    out.max_allocated_bytes = (peak_allocated > 0U) ? peak_allocated : footprint; // LCOV_EXCL_BR_LINE
    #elif defined(__GLIBC__)
        #if defined(__GNUC__)
            #pragma GCC diagnostic push
            #pragma GCC diagnostic ignored "-Wdeprecated-declarations"
        #endif
    CASTLE_CONST struct mallinfo info = ::mallinfo(); // NOLINT(concurrency-mt-unsafe)
        #if defined(__GNUC__)
            #pragma GCC diagnostic pop
        #endif
    out.available = true;
    CASTLE_CONST uint64_t uord = (info.uordblks > 0) ? static_cast<uint64_t>(info.uordblks) : 0U;
    CASTLE_CONST uint64_t hblk = (info.hblkhd > 0) ? static_cast<uint64_t>(info.hblkhd) : 0U;
    CASTLE_CONST uint64_t ford = (info.fordblks > 0) ? static_cast<uint64_t>(info.fordblks) : 0U;
    out.allocated_bytes = uord + hblk;
    out.free_bytes = ford;
    if (out.allocated_bytes > peak_allocated)
    {
        peak_allocated = out.allocated_bytes;
    }
    out.max_allocated_bytes = peak_allocated;
    #else
    // Non-glibc Linux libc (e.g. musl): report private data segment + RSS watermark.
    out.available = (vm_data > 0U) || (vm_rss > 0U);
    out.allocated_bytes = vm_data;
    out.free_bytes = 0U;
    if (out.allocated_bytes > peak_allocated)
    {
        peak_allocated = out.allocated_bytes;
    }
    out.max_allocated_bytes = peak_allocated;
    #endif
}

template <typename ThreadList, castle::size_type MaxThreads, castle::size_type NameCapacity>
CASTLE_INLINE void collect_linux_thread_stacks(
    CASTLE_CONST ThreadList& threads,
    basic_memory_summary<MaxThreads, NameCapacity>& mem) CASTLE_NOEXCEPT
{
    CASTLE_CONST uint32_t process_pid = static_cast<uint32_t>(::getpid());
    uintptr_t main_vma_lo = 0U;
    uintptr_t main_vma_hi = 0U;
    CASTLE_CONST bool has_main_vma = find_main_stack_vma(main_vma_lo, main_vma_hi);
    uint64_t main_rlimit_bytes = 0U;
    struct rlimit stk_lim{};
    if ((::getrlimit(RLIMIT_STACK, &stk_lim) == 0)
        && (stk_lim.rlim_cur != RLIM_INFINITY)
        && (stk_lim.rlim_cur > 0U)) // LCOV_EXCL_BR_LINE
    {
        main_rlimit_bytes = static_cast<uint64_t>(stk_lim.rlim_cur);
    }

    for (castle::size_type i = 0U; i < threads.size(); ++i)
    {
        CASTLE_CONST auto& thr = threads[i];
        uintptr_t stk_base = 0U;
        castle::size_type stk_size = 0U;
        uint64_t used_bytes = 0U;
        uint64_t total_bytes = 0U;
        bool have_stack = false;
    #if CASTLE_USING_PTHREAD
        if (castle::events::detail::thread_stack_registry::lookup(thr.thread_id, stk_base, stk_size))
        {
            total_bytes = static_cast<uint64_t>(stk_size);
            used_bytes = query_resident_bytes(stk_base, stk_size);
            have_stack = true;
        }
    #endif
        if (!have_stack && (thr.thread_id == process_pid) && has_main_vma) // LCOV_EXCL_BR_LINE
        {
            CASTLE_CONST castle::size_type vma_len = static_cast<castle::size_type>(main_vma_hi - main_vma_lo);
            used_bytes = query_resident_bytes(main_vma_lo, vma_len);
            total_bytes = (main_rlimit_bytes >= used_bytes) ? main_rlimit_bytes : static_cast<uint64_t>(vma_len);
            have_stack = true;
        }
        if (!have_stack)
        {
            continue;
        }

        if (used_bytes > total_bytes) // LCOV_EXCL_BR_LINE
        {
            used_bytes = total_bytes;
        }

        basic_thread_stack_stat<NameCapacity> stk{};
        stk.thread_id = thr.thread_id;
        stk.name = thr.name;
        stk.used_bytes = used_bytes;
        stk.total_bytes = total_bytes;
        stk.free_bytes = total_bytes - used_bytes;
        if (total_bytes > 0U) // LCOV_EXCL_BR_LINE
        {
            stk.usage_percent = castle::math::clamp(
                static_cast<float>((static_cast<double>(used_bytes) * 100.0) / static_cast<double>(total_bytes)),
                0.0F,
                100.0F);
        }
        mem.stack_used_bytes += stk.used_bytes;
        mem.stack_total_bytes += stk.total_bytes;
        static_cast<void>(mem.stacks.push_back(stk));
    }
}

#endif // __linux__

} // namespace detail

#endif // CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR

/**
 * @brief Stateful, zero-thread Linux/POSIX CPU and memory sampler.
 *
 * Holds previous core and per-thread jiffy baselines in-object so repeated calls to `sample()`
 * or `sample_cpu()` compute window utilisation percentages without heap or large caller stacks.
 */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
class linux_sampler
{
    static_assert(MaxThreads > 0U, "linux_sampler requires MaxThreads > 0");
    static_assert(MaxCores > 0U, "linux_sampler requires MaxCores > 0");

public:
    using cpu_summary_type = basic_cpu_summary<MaxThreads, MaxCores, NameCapacity>;
    using memory_summary_type = basic_memory_summary<MaxThreads, NameCapacity>;
    using sample_type = basic_perf_sample<MaxThreads, MaxCores, NameCapacity>;
    using thread_cpu_stat_type = basic_thread_cpu_stat<NameCapacity>;

    linux_sampler() CASTLE_NOEXCEPT CASTLE_DEFAULT;
    ~linux_sampler() CASTLE_NOEXCEPT CASTLE_DEFAULT;

    linux_sampler(CASTLE_CONST linux_sampler&) CASTLE_DELETE;
    linux_sampler& operator=(CASTLE_CONST linux_sampler&) CASTLE_DELETE;
    linux_sampler(linux_sampler&&) CASTLE_DELETE;
    linux_sampler& operator=(linux_sampler&&) CASTLE_DELETE;
    /** @brief Clears CPU window baselines and peak heap watermark. */
    void reset() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        cpu_baseline_valid_ = false;
        prev_threads_.clear();
        peak_heap_allocated_ = 0U;
        prev_total_core_ = detail::linux_core_counters{};
        for (castle::size_type i = 0U; i < MaxCores; ++i)
        {
            prev_cores_[i] = detail::linux_core_counters{};
        }
#endif
    }

    /** @brief True after at least one CPU baseline sample has been recorded since construction or `reset()`. */
    CASTLE_NODISCARD bool baseline_ready() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        return cpu_baseline_valid_;
#else
        return false;
#endif
    }

    /** @brief Samples self-process CPU and memory together in a single `/proc/self/task` pass. */
    castle::status sample(cpu_summary_type& cpu_out, memory_summary_type& memory_out) CASTLE_NOEXCEPT
    {
        CASTLE_CONST castle::chrono::milliseconds now = detail::monotonic_now_ms();
        detail::clear_cpu_summary(cpu_out, now);
        detail::clear_memory_summary(memory_out, now);

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        sample_cpu_impl(cpu_out);
    #if defined(__linux__)
        detail::sample_linux_heap(peak_heap_allocated_, memory_out.heap);
        detail::collect_linux_thread_stacks(cpu_out.threads, memory_out);
    #endif
        detail::sort_threads_by_usage(cpu_out.threads);
        detail::sort_stacks_by_usage(memory_out.stacks);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

    /** @brief Samples self-process CPU and memory into a combined `basic_perf_sample`. */
    castle::status sample(sample_type& out) CASTLE_NOEXCEPT
    {
        return sample(out.cpu, out.memory);
    }

    /** @brief Samples system/per-core and self-process per-thread CPU utilisation only. */
    castle::status sample_cpu(cpu_summary_type& cpu_out) CASTLE_NOEXCEPT
    {
        detail::clear_cpu_summary(cpu_out, detail::monotonic_now_ms());
#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        sample_cpu_impl(cpu_out);
        detail::sort_threads_by_usage(cpu_out.threads);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

    /** @brief Samples process heap/RSS and per-thread resident stack usage without advancing CPU baselines. */
    castle::status sample_memory(memory_summary_type& memory_out) CASTLE_NOEXCEPT
    {
        detail::clear_memory_summary(memory_out, detail::monotonic_now_ms());
#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #if defined(__linux__)
        detail::sample_linux_heap(peak_heap_allocated_, memory_out.heap);
        castle::dsa::vector<detail::linux_thread_identity<NameCapacity>, MaxThreads> threads{};
        detail::for_each_linux_task_tid(MaxThreads, [&threads](uint32_t tid) CASTLE_NOEXCEPT -> bool
        {
            detail::linux_thread_identity<NameCapacity> entry{};
            if (detail::parse_task_comm(tid, entry)) // LCOV_EXCL_BR_LINE
            {
                return threads.push_back(entry) == castle::status::ok;
            }
            return false;
        });
        detail::collect_linux_thread_stacks(threads, memory_out);
    #endif
        detail::sort_stacks_by_usage(memory_out.stacks);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

private:
#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    uint64_t sample_core_jiffies(cpu_summary_type& summary) CASTLE_NOEXCEPT
    {
        CASTLE_CONST int64_t online = static_cast<int64_t>(::sysconf(_SC_NPROCESSORS_ONLN));
        summary.online_cores = (online > 0) ? static_cast<uint32_t>(online) : 1U; // LCOV_EXCL_BR_LINE

        castle::dsa::array<char, 4096U> stat_buf{};
        CASTLE_CONST castle::size_type stat_len = detail::read_small_proc_file("/proc/stat", stat_buf);
        CASTLE_CONST castle::dsa::string_view stat_text(stat_buf.data(), stat_len);
        detail::linux_core_counters cur_total{};
        castle::dsa::array<detail::linux_core_counters, MaxCores> cur_cores{};
        uint32_t parsed_cores = 0U;

        castle::size_type line_start = 0U;
        while (line_start < stat_len)
        {
            castle::size_type line_end = line_start;
            while ((line_end < stat_len) && (stat_text[line_end] != '\n')) // LCOV_EXCL_BR_LINE
            {
                ++line_end;
            }
            int32_t core_id = -1;
            uint64_t idle = 0U;
            uint64_t total = 0U;
            if (detail::parse_proc_stat_cpu_line(stat_text.substr(line_start, line_end - line_start),
                                                 core_id,
                                                 idle,
                                                 total))
            {
                if (core_id < 0)
                {
                    cur_total.idle = idle;
                    cur_total.total = total;
                }
                else if (static_cast<castle::size_type>(core_id) < MaxCores)
                {
                    CASTLE_CONST castle::size_type idx = static_cast<castle::size_type>(core_id);
                    cur_cores[idx].idle = idle;
                    cur_cores[idx].total = total;
                    if ((idx + 1U) > parsed_cores) // LCOV_EXCL_BR_LINE
                    {
                        parsed_cores = static_cast<uint32_t>(idx + 1U);
                    }
                }
                else
                {
                    // Ignore core indices beyond `MaxCores`.
                }
            }
            line_start = (line_end < stat_len) ? (line_end + 1U) : stat_len; // LCOV_EXCL_BR_LINE
        }

        uint64_t total_jiffies_diff = 0U;
        if (cpu_baseline_valid_ && (cur_total.total > prev_total_core_.total))
        {
            total_jiffies_diff = cur_total.total - prev_total_core_.total;
            CASTLE_CONST uint64_t idle_diff =
                (cur_total.idle >= prev_total_core_.idle) ? (cur_total.idle - prev_total_core_.idle) : 0U; // LCOV_EXCL_BR_LINE
            CASTLE_CONST double busy_ratio =
                1.0 - (static_cast<double>(idle_diff) / static_cast<double>(total_jiffies_diff));
            summary.system_usage_percent = castle::math::clamp(static_cast<float>(busy_ratio * 100.0), 0.0F, 100.0F);
        }
        for (castle::size_type i = 0U; (i < parsed_cores) && (i < MaxCores); ++i) // LCOV_EXCL_BR_LINE
        {
            if (cpu_baseline_valid_ && (cur_cores[i].total > prev_cores_[i].total))
            {
                CASTLE_CONST uint64_t c_total = cur_cores[i].total - prev_cores_[i].total;
                CASTLE_CONST uint64_t c_idle =
                    (cur_cores[i].idle >= prev_cores_[i].idle) ? (cur_cores[i].idle - prev_cores_[i].idle) : 0U; // LCOV_EXCL_BR_LINE
                CASTLE_CONST double busy = 1.0 - (static_cast<double>(c_idle) / static_cast<double>(c_total));
                summary.core_usage_percent[i] = castle::math::clamp(static_cast<float>(busy * 100.0), 0.0F, 100.0F);
            }
            prev_cores_[i] = cur_cores[i];
        }
        prev_total_core_ = cur_total;
        summary.total_execution_units = cur_total.total;
        return total_jiffies_diff;
    }

    void sample_cpu_impl(cpu_summary_type& summary) CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint64_t total_jiffies_diff = sample_core_jiffies(summary);

    #if defined(__linux__)
        detail::for_each_linux_task_tid(MaxThreads, [&summary](uint32_t tid) CASTLE_NOEXCEPT -> bool
        {
            thread_cpu_stat_type stat{};
            if (detail::parse_task_stat(tid, stat)) // LCOV_EXCL_BR_LINE
            {
                return summary.threads.push_back(stat) == castle::status::ok;
            }
            return false;
        });
    #endif

        CASTLE_CONST uint64_t per_core_jiffies =
            (summary.online_cores > 0U) ? (total_jiffies_diff / summary.online_cores) : total_jiffies_diff; // LCOV_EXCL_BR_LINE
        next_prev_scratch_.clear();
        for (castle::size_type i = 0U; i < summary.threads.size(); ++i)
        {
            thread_cpu_stat_type& thr = summary.threads[i];
            bool found = false;
            CASTLE_CONST uint64_t prev_units = detail::lookup_prev_thread(prev_threads_, thr.thread_id, found);
            thr.window_units = (cpu_baseline_valid_ && found && (thr.execution_units >= prev_units)) // LCOV_EXCL_BR_LINE
                             ? (thr.execution_units - prev_units)
                             : 0U;
            if (per_core_jiffies > 0U)
            {
                thr.usage_percent = castle::math::clamp(
                    static_cast<float>((static_cast<double>(thr.window_units) * 100.0)
                                       / static_cast<double>(per_core_jiffies)),
                    0.0F,
                    100.0F);
            }
            detail::prev_thread_entry saved{};
            saved.thread_id = thr.thread_id;
            saved.execution_units = thr.execution_units;
            static_cast<void>(next_prev_scratch_.push_back(saved));
        }
        prev_threads_ = next_prev_scratch_;
        cpu_baseline_valid_ = true;
    }

    castle::dsa::array<detail::linux_core_counters, MaxCores> prev_cores_{};
    detail::linux_core_counters prev_total_core_{};
    castle::dsa::vector<detail::prev_thread_entry, MaxThreads> prev_threads_{};
    castle::dsa::vector<detail::prev_thread_entry, MaxThreads> next_prev_scratch_{};
    uint64_t peak_heap_allocated_ = 0U;
    bool cpu_baseline_valid_ = false;
#endif
};

} // namespace perf
} // namespace castle

#endif // CASTLE_EXT_PERF_LINUX_PERF_HPP

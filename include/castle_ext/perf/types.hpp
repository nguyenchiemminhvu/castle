// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file types.hpp
 * @brief Platform-neutral fixed-capacity types and helpers for self-process CPU and memory telemetry.
 *
 * All structures use embedded fixed-capacity Castle containers (`castle::dsa::array`, `vector`,
 * `string`) and `castle::chrono::milliseconds`. No heap allocation, STL headers, exceptions,
 * RTTI, or OS-specific headers are required.
 */
#ifndef CASTLE_EXT_PERF_TYPES_HPP
#define CASTLE_EXT_PERF_TYPES_HPP

#include "castle/chrono/clocks.hpp"
#include "castle/chrono/duration.hpp"
#include "castle/core/compiler.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array.hpp"
#include "castle/dsa/string.hpp"
#include "castle/dsa/vector.hpp"

#include <stdint.h>

namespace castle
{
namespace perf
{

/** @brief Default maximum number of threads tracked per process/RTOS snapshot. */
static CASTLE_CONSTEXPR castle::size_type default_max_threads = 24U;

/** @brief Default maximum number of CPU cores tracked per system snapshot. */
static CASTLE_CONSTEXPR castle::size_type default_max_cores = 16U;

/** @brief Default maximum thread-name length (excluding null terminator). */
static CASTLE_CONSTEXPR castle::size_type default_thread_name_capacity = 20U;

/** @brief Per-thread CPU execution and window utilisation record. */
template <castle::size_type NameCapacity = default_thread_name_capacity>
struct basic_thread_cpu_stat
{
    uint32_t thread_id = 0U;
    int16_t priority = 0;
    int16_t cpu_core = -1;
    castle::dsa::string<NameCapacity> name{};
    uint64_t execution_units = 0U;   /**< Cumulative jiffies (Linux) or execution cycles (Zephyr). */
    uint64_t window_units = 0U;      /**< Delta over the latest CPU sampling window. */
    float usage_percent = 0.0F;      /**< Thread CPU utilisation [0..100 %]. */
};

using thread_cpu_stat = basic_thread_cpu_stat<>;

/** @brief System, per-core, and per-thread CPU utilisation snapshot. */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
struct basic_cpu_summary
{
    static_assert(MaxThreads > 0U, "basic_cpu_summary requires MaxThreads > 0");
    static_assert(MaxCores > 0U, "basic_cpu_summary requires MaxCores > 0");

    using thread_stat_type = basic_thread_cpu_stat<NameCapacity>;

    castle::chrono::milliseconds sampled_at{0};
    uint32_t online_cores = 0U;
    float system_usage_percent = 0.0F;
    uint64_t total_execution_units = 0U;
    castle::dsa::array<float, MaxCores> core_usage_percent{};
    castle::dsa::vector<thread_stat_type, MaxThreads> threads{};
};

using cpu_summary = basic_cpu_summary<>;

/** @brief Per-thread stack high-water / resident memory record. */
template <castle::size_type NameCapacity = default_thread_name_capacity>
struct basic_thread_stack_stat
{
    uint32_t thread_id = 0U;
    castle::dsa::string<NameCapacity> name{};
    uint64_t used_bytes = 0U;        /**< High-water / resident stack bytes used. */
    uint64_t total_bytes = 0U;       /**< Configured / mapped stack capacity in bytes. */
    uint64_t free_bytes = 0U;        /**< Unused stack headroom in bytes. */
    float usage_percent = 0.0F;      /**< Stack utilisation [0..100 %]. */
};

using thread_stack_stat = basic_thread_stack_stat<>;

/** @brief Process or RTOS system heap and RSS memory summary. */
struct heap_stat
{
    bool available = false;            /**< True when a system / libc heap is present. */
    uint64_t allocated_bytes = 0U;     /**< Currently allocated heap bytes. */
    uint64_t free_bytes = 0U;          /**< Free bytes remaining in the heap / arena. */
    uint64_t max_allocated_bytes = 0U; /**< Peak allocated heap bytes observed. */
    uint64_t rss_bytes = 0U;           /**< Process VmRSS on Linux (0 on RTOS). */
    uint64_t rss_peak_bytes = 0U;      /**< Process VmHWM on Linux (0 on RTOS). */
};

/** @brief Combined heap and per-thread stack memory snapshot. */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type NameCapacity = default_thread_name_capacity>
struct basic_memory_summary
{
    static_assert(MaxThreads > 0U, "basic_memory_summary requires MaxThreads > 0");

    using stack_stat_type = basic_thread_stack_stat<NameCapacity>;

    castle::chrono::milliseconds sampled_at{0};
    heap_stat heap{};
    uint64_t stack_used_bytes = 0U;
    uint64_t stack_total_bytes = 0U;
    castle::dsa::vector<stack_stat_type, MaxThreads> stacks{};
};

using memory_summary = basic_memory_summary<>;

/** @brief Combined CPU and memory telemetry snapshot. */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
struct basic_perf_sample
{
    using cpu_summary_type = basic_cpu_summary<MaxThreads, MaxCores, NameCapacity>;
    using memory_summary_type = basic_memory_summary<MaxThreads, NameCapacity>;

    cpu_summary_type cpu{};
    memory_summary_type memory{};
};

using perf_sample = basic_perf_sample<>;

/**
 * @brief Appends a human-readable binary byte size (`B`, `KiB`, `MiB`) to a Castle string builder.
 */
template <typename Builder>
CASTLE_INLINE void append_byte_size(Builder& builder, uint64_t bytes) CASTLE_NOEXCEPT
{
    CASTLE_CONSTEXPR uint64_t kib = 1024ULL;
    CASTLE_CONSTEXPR uint64_t mib = 1024ULL * 1024ULL;

    if ((bytes >= mib) && ((bytes % mib) == 0ULL))
    {
        builder.append(bytes / mib).append("MiB");
    }
    else if (bytes >= mib)
    {
        builder.append(static_cast<double>(bytes) / static_cast<double>(mib), 1U).append("MiB");
    }
    else if ((bytes >= kib) && ((bytes % kib) == 0ULL))
    {
        builder.append(bytes / kib).append("KiB");
    }
    else if (bytes >= kib)
    {
        builder.append(static_cast<double>(bytes) / static_cast<double>(kib), 1U).append("KiB");
    }
    else
    {
        builder.append(bytes).append('B');
    }
}

namespace detail
{

struct prev_thread_entry
{
    uint32_t thread_id = 0U;
    uint64_t execution_units = 0U;
};

template <castle::size_type MaxThreads>
CASTLE_INLINE uint64_t lookup_prev_thread(
    CASTLE_CONST castle::dsa::vector<prev_thread_entry, MaxThreads>& table,
    uint32_t thread_id,
    bool& found) CASTLE_NOEXCEPT
{
    for (castle::size_type i = 0U; i < table.size(); ++i)
    {
        if (table[i].thread_id == thread_id)
        {
            found = true;
            return table[i].execution_units;
        }
    }
    found = false;
    return 0U;
}

CASTLE_INLINE castle::chrono::milliseconds monotonic_now_ms() CASTLE_NOEXCEPT
{
    return castle::chrono::duration_cast<castle::chrono::milliseconds>(
        castle::chrono::steady_clock::now().time_since_epoch());
}

template <castle::size_type NameCapacity>
CASTLE_INLINE bool thread_usage_more(CASTLE_CONST basic_thread_cpu_stat<NameCapacity>& lhs,
                                     CASTLE_CONST basic_thread_cpu_stat<NameCapacity>& rhs) CASTLE_NOEXCEPT
{
    if (lhs.window_units != rhs.window_units)
    {
        return lhs.window_units > rhs.window_units;
    }
    return lhs.execution_units > rhs.execution_units;
}

template <castle::size_type NameCapacity>
CASTLE_INLINE bool thread_stack_more(CASTLE_CONST basic_thread_stack_stat<NameCapacity>& lhs,
                                     CASTLE_CONST basic_thread_stack_stat<NameCapacity>& rhs) CASTLE_NOEXCEPT
{
    if (lhs.used_bytes != rhs.used_bytes)
    {
        return lhs.used_bytes > rhs.used_bytes;
    }
    return lhs.usage_percent > rhs.usage_percent;
}

/** @brief Deterministic insertion sort by descending CPU window usage (no pointer arithmetic). */
template <castle::size_type NameCapacity, castle::size_type MaxThreads>
CASTLE_INLINE void sort_threads_by_usage(
    castle::dsa::vector<basic_thread_cpu_stat<NameCapacity>, MaxThreads>& threads) CASTLE_NOEXCEPT
{
    for (castle::size_type i = 1U; i < threads.size(); ++i)
    {
        CASTLE_CONST basic_thread_cpu_stat<NameCapacity> key = threads[i];
        castle::size_type j = i;
        while ((j > 0U) && thread_usage_more(key, threads[j - 1U]))
        {
            threads[j] = threads[j - 1U];
            --j;
        }
        threads[j] = key;
    }
}

/** @brief Deterministic insertion sort by descending stack bytes used (no pointer arithmetic). */
template <castle::size_type NameCapacity, castle::size_type MaxThreads>
CASTLE_INLINE void sort_stacks_by_usage(
    castle::dsa::vector<basic_thread_stack_stat<NameCapacity>, MaxThreads>& stacks) CASTLE_NOEXCEPT
{
    for (castle::size_type i = 1U; i < stacks.size(); ++i)
    {
        CASTLE_CONST basic_thread_stack_stat<NameCapacity> key = stacks[i];
        castle::size_type j = i;
        while ((j > 0U) && thread_stack_more(key, stacks[j - 1U]))
        {
            stacks[j] = stacks[j - 1U];
            --j;
        }
        stacks[j] = key;
    }
}

template <castle::size_type MaxThreads, castle::size_type MaxCores, castle::size_type NameCapacity>
CASTLE_INLINE void clear_cpu_summary(
    basic_cpu_summary<MaxThreads, MaxCores, NameCapacity>& summary,
    castle::chrono::milliseconds stamp) CASTLE_NOEXCEPT
{
    summary.sampled_at = stamp;
    summary.online_cores = 0U;
    summary.system_usage_percent = 0.0F;
    summary.total_execution_units = 0U;
    for (castle::size_type i = 0U; i < MaxCores; ++i)
    {
        summary.core_usage_percent[i] = 0.0F;
    }
    summary.threads.clear();
}

template <castle::size_type MaxThreads, castle::size_type NameCapacity>
CASTLE_INLINE void clear_memory_summary(
    basic_memory_summary<MaxThreads, NameCapacity>& summary,
    castle::chrono::milliseconds stamp) CASTLE_NOEXCEPT
{
    summary.sampled_at = stamp;
    summary.heap = heap_stat{};
    summary.stack_used_bytes = 0U;
    summary.stack_total_bytes = 0U;
    summary.stacks.clear();
}

} // namespace detail

} // namespace perf
} // namespace castle


#endif // CASTLE_EXT_PERF_TYPES_HPP

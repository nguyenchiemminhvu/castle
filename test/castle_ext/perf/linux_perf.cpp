#if defined(__linux__) && !defined(__ZEPHYR__)
    #if !defined(_GNU_SOURCE)
        #define _GNU_SOURCE 1
    #endif
    #if defined(CASTLE_USING_PTHREAD)
        #undef CASTLE_USING_PTHREAD
    #endif
    #define CASTLE_USING_PTHREAD 1
#endif

#include <gtest/gtest.h>

#include "castle/events/event_handler.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/perf/linux_perf.hpp"

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <pthread.h>
    #include <stdlib.h>
    #include <unistd.h>
    #if defined(__linux__)
        #include <sys/mman.h>
        #include <sys/prctl.h>
        #include <sys/resource.h>
        #include <sys/syscall.h>
    #endif
#endif

namespace
{

using namespace castle::perf;

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR

struct raw_thread_gate
{
    castle::atomic<bool> ready{false};
    castle::atomic<bool> stop{false};
};

void* raw_sleeper_main(void* arg)
{
    raw_thread_gate* gate = static_cast<raw_thread_gate*>(arg);
    gate->ready.store(true, castle::memory_order_release);
    while (!gate->stop.load(castle::memory_order_acquire))
    {
        (void)::usleep(1000U);
    }
    return nullptr;
}

TEST(LinuxPerfDetail, NumericAndTokenParsersCoverValidAndInvalidInputs)
{
    EXPECT_FALSE(detail::perf_is_digit('/'));
    EXPECT_TRUE(detail::perf_is_digit('0'));
    EXPECT_TRUE(detail::perf_is_digit('5'));
    EXPECT_TRUE(detail::perf_is_digit('9'));
    EXPECT_FALSE(detail::perf_is_digit(':'));

    uint32_t u32 = 77U;
    EXPECT_FALSE(detail::perf_parse_u32_name(castle::dsa::string_view(""), u32));
    EXPECT_FALSE(detail::perf_parse_u32_name(castle::dsa::string_view("."), u32));
    EXPECT_FALSE(detail::perf_parse_u32_name(castle::dsa::string_view("12a"), u32));
    EXPECT_FALSE(detail::perf_parse_u32_name(castle::dsa::string_view("4294967296"), u32));
    EXPECT_TRUE(detail::perf_parse_u32_name(castle::dsa::string_view("0"), u32));
    EXPECT_EQ(u32, 0U);
    EXPECT_TRUE(detail::perf_parse_u32_name(castle::dsa::string_view("4294967295"), u32));
    EXPECT_EQ(u32, 4294967295U);

    EXPECT_EQ(detail::perf_skip_spaces(castle::dsa::string_view("  \t abc"), 0U), 4U);
    EXPECT_EQ(detail::perf_skip_spaces(castle::dsa::string_view("   "), 0U), 3U);

    castle::size_type pos = 0U;
    uint64_t u64 = 0U;
    EXPECT_FALSE(detail::perf_next_u64(castle::dsa::string_view("   "), pos, u64));
    pos = 0U;
    EXPECT_FALSE(detail::perf_next_u64(castle::dsa::string_view("  xyz"), pos, u64));
    pos = 0U;
    EXPECT_TRUE(detail::perf_next_u64(castle::dsa::string_view("  42\t99"), pos, u64));
    EXPECT_EQ(u64, 42U);
    EXPECT_TRUE(detail::perf_next_u64(castle::dsa::string_view("  42\t99"), pos, u64));
    EXPECT_EQ(u64, 99U);

    int64_t i64 = 0;
    pos = 0U;
    EXPECT_FALSE(detail::perf_next_i64(castle::dsa::string_view("   "), pos, i64));
    pos = 0U;
    EXPECT_FALSE(detail::perf_next_i64(castle::dsa::string_view(" - "), pos, i64));
    pos = 0U;
    EXPECT_FALSE(detail::perf_next_i64(castle::dsa::string_view(" abc"), pos, i64));
    pos = 0U;
    EXPECT_TRUE(detail::perf_next_i64(castle::dsa::string_view(" -20 19"), pos, i64));
    EXPECT_EQ(i64, -20);
    EXPECT_TRUE(detail::perf_next_i64(castle::dsa::string_view(" -20 19"), pos, i64));
    EXPECT_EQ(i64, 19);

    pos = 0U;
    EXPECT_FALSE(detail::perf_skip_token(castle::dsa::string_view("   "), pos));
    pos = 0U;
    EXPECT_TRUE(detail::perf_skip_token(castle::dsa::string_view(" alpha\tbeta\ngamma"), pos));
    EXPECT_TRUE(detail::perf_skip_token(castle::dsa::string_view(" alpha\tbeta\ngamma"), pos));
    EXPECT_EQ(pos, 11U);
    pos = 0U;
    EXPECT_TRUE(detail::perf_skip_token(castle::dsa::string_view("tail"), pos));
    EXPECT_EQ(pos, 4U);

    pos = 0U;
    EXPECT_FALSE(detail::perf_next_hex_u64(castle::dsa::string_view("-10"), pos, u64));
    pos = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("7f0aBC19-7f0abd00"), pos, u64));
    EXPECT_EQ(u64, 0x7f0abc19ULL);
    EXPECT_EQ(pos, 8U);
    pos = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("DEADBEEF"), pos, u64));
    EXPECT_EQ(u64, 0xDEADBEEFULL);
}

TEST(LinuxPerfDetail, ParseProcStatCpuLineCoversAggregatePerCoreAndInvalidRows)
{
    int32_t core_id = -99;
    uint64_t idle = 0U;
    uint64_t total = 0U;

    EXPECT_FALSE(detail::parse_proc_stat_cpu_line(castle::dsa::string_view(""), core_id, idle, total));
    EXPECT_FALSE(detail::parse_proc_stat_cpu_line(castle::dsa::string_view("cp"), core_id, idle, total));
    EXPECT_FALSE(detail::parse_proc_stat_cpu_line(castle::dsa::string_view("intr 1 2 3 4"), core_id, idle, total));
    EXPECT_FALSE(detail::parse_proc_stat_cpu_line(castle::dsa::string_view("cpu_bad 1 2 3 4"), core_id, idle, total));
    EXPECT_FALSE(detail::parse_proc_stat_cpu_line(castle::dsa::string_view("cpu0 1 2 3"), core_id, idle, total));

    // Aggregate row with > 8 columns: parses first 8 columns, idle = fields[3] + fields[4].
    EXPECT_TRUE(detail::parse_proc_stat_cpu_line(
        castle::dsa::string_view("cpu  100 20 30 400 50 6 7 8 99 88"),
        core_id,
        idle,
        total));
    EXPECT_EQ(core_id, -1);
    EXPECT_EQ(idle, 450U);
    EXPECT_EQ(total, 621U);

    // Minimal 4-column core row (no iowait column).
    EXPECT_TRUE(detail::parse_proc_stat_cpu_line(
        castle::dsa::string_view("cpu0 10 20 30 40"),
        core_id,
        idle,
        total));
    EXPECT_EQ(core_id, 0);
    EXPECT_EQ(idle, 40U);
    EXPECT_EQ(total, 100U);

    // Non-numeric trailing token after >= 4 valid fields stops cleanly.
    EXPECT_TRUE(detail::parse_proc_stat_cpu_line(
        castle::dsa::string_view("cpu12 10 20 30 40 5 trailing"),
        core_id,
        idle,
        total));
    EXPECT_EQ(core_id, 12);
    EXPECT_EQ(idle, 45U);
    EXPECT_EQ(total, 105U);
}

TEST(LinuxPerfDetail, ProcFilesTaskStatAndResidentPagesHandleEdgeCases)
{
    castle::dsa::array<char, 8U> tiny{};
    tiny[0U] = 'x';
    EXPECT_EQ(detail::read_small_proc_file("/proc/self/castle_nonexistent_entry", tiny), 0U);
    EXPECT_EQ(tiny[0U], '\0');

    // Truncated buffer fills to N - 1 and null-terminates.
    const castle::size_type clipped = detail::read_small_proc_file("/proc/stat", tiny);
    EXPECT_EQ(clipped, 7U);
    EXPECT_EQ(tiny[7U], '\0');

    basic_thread_cpu_stat<16U> invalid_stat{};
    EXPECT_FALSE(detail::parse_task_stat(0U, invalid_stat));

    detail::linux_thread_identity<16U> invalid_comm{};
    EXPECT_FALSE(detail::parse_task_comm(0U, invalid_comm));

#if defined(__linux__)
    const uint32_t self_tid = static_cast<uint32_t>(::syscall(SYS_gettid));
    basic_thread_cpu_stat<16U> self_stat{};
    ASSERT_TRUE(detail::parse_task_stat(self_tid, self_stat));
    EXPECT_EQ(self_stat.thread_id, self_tid);
    EXPECT_FALSE(self_stat.name.empty());
    EXPECT_GE(self_stat.cpu_core, 0);

    detail::linux_thread_identity<16U> self_comm{};
    ASSERT_TRUE(detail::parse_task_comm(self_tid, self_comm));
    EXPECT_EQ(self_comm.thread_id, self_tid);
    EXPECT_EQ(self_comm.name.view(), self_stat.name.view());

    uint64_t vm_rss = 0U;
    uint64_t vm_hwm = 0U;
    uint64_t vm_data = 0U;
    uint64_t vm_stk = 0U;
    detail::parse_proc_status_memory(vm_rss, vm_hwm, vm_data, vm_stk);
    EXPECT_GT(vm_rss, 0U);
    EXPECT_GE(vm_hwm, vm_rss);

    castle::size_type zero_visits = 0U;
    detail::for_each_linux_task_tid(0U, [&zero_visits](uint32_t) noexcept -> bool
    {
        ++zero_visits;
        return true;
    });
    EXPECT_EQ(zero_visits, 0U);

    castle::size_type scan_all = 0U;
    detail::for_each_linux_task_tid(4U, [&scan_all](uint32_t) noexcept -> bool
    {
        ++scan_all;
        return false;
    });
    EXPECT_GE(scan_all, 1U);

    uintptr_t stack_lo = 0U;
    uintptr_t stack_hi = 0U;
    EXPECT_TRUE(detail::find_main_stack_vma(stack_lo, stack_hi));
    EXPECT_GT(stack_hi, stack_lo);

    // query_resident_bytes: zero guards, >64-page chunking, and unmapped-hole fallback.
    EXPECT_EQ(detail::query_resident_bytes(0U, 4096U), 0U);
    EXPECT_EQ(detail::query_resident_bytes(stack_lo, 0U), 0U);

    const long raw_ps = ::sysconf(_SC_PAGESIZE);
    ASSERT_GT(raw_ps, 0);
    const size_t ps = static_cast<size_t>(raw_ps);

    // 70 pages exercises the 64-page batch cap inside query_resident_bytes.
    const size_t many_len = 70U * ps;
    void* many_map = ::mmap(nullptr, many_len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(many_map, MAP_FAILED);
    unsigned char* many_bytes = static_cast<unsigned char*>(many_map);
    many_bytes[0U] = 0xAAU;
    many_bytes[65U * ps] = 0x55U;
    const uint64_t many_res =
        detail::query_resident_bytes(reinterpret_cast<uintptr_t>(many_map), static_cast<castle::size_type>(many_len));
    EXPECT_GE(many_res, static_cast<uint64_t>(2U * ps));
    EXPECT_LE(many_res, static_cast<uint64_t>(many_len));
    EXPECT_EQ(::munmap(many_map, many_len), 0);

    // 3-page mapping with unmapped middle hole triggers mincore ENOMEM per-page fallback.
    void* hole_map = ::mmap(nullptr, 3U * ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(hole_map, MAP_FAILED);
    unsigned char* hole_bytes = static_cast<unsigned char*>(hole_map);
    hole_bytes[0U] = 0x11U;
    hole_bytes[2U * ps] = 0x22U;
    ASSERT_EQ(::munmap(hole_bytes + ps, ps), 0);

    const uint64_t hole_res = detail::query_resident_bytes(
        reinterpret_cast<uintptr_t>(hole_map),
        static_cast<castle::size_type>(3U * ps));
    EXPECT_EQ(hole_res, static_cast<uint64_t>(2U * ps));

    EXPECT_EQ(::munmap(hole_bytes, ps), 0);
    EXPECT_EQ(::munmap(hole_bytes + (2U * ps), ps), 0);
#endif
}

TEST(LinuxPerfDetail, HexParserStopsAtNonHexCharactersAndRejectsLeadingNonHex)
{
    castle::size_type pos = 0U;
    uint64_t value = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("1g"), pos, value));
    EXPECT_EQ(value, 1U);
    EXPECT_EQ(pos, 1U);

    pos = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("2G"), pos, value));
    EXPECT_EQ(value, 2U);
    EXPECT_EQ(pos, 1U);

    pos = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("3@"), pos, value));
    EXPECT_EQ(value, 3U);
    pos = 0U;
    EXPECT_TRUE(detail::perf_next_hex_u64(castle::dsa::string_view("4`"), pos, value));
    EXPECT_EQ(value, 4U);

    pos = 0U;
    EXPECT_FALSE(detail::perf_next_hex_u64(castle::dsa::string_view("g1"), pos, value));
}

TEST(LinuxPerfDetail, ReadSmallProcFileReturnsEmptyWhenReadFails)
{
    castle::dsa::array<char, 16U> buf{};
    buf[0U] = 'x';
    // A directory opens read-only but read() fails, so nothing is copied.
    EXPECT_EQ(detail::read_small_proc_file("/proc", buf), 0U);
    EXPECT_EQ(buf[0U], '\0');
}

#if defined(__linux__)

TEST(LinuxPerfDetail, TaskStatKeepsParenthesisInsideThreadName)
{
    char original_name[16] = {};
    ASSERT_EQ(::prctl(PR_GET_NAME, original_name, 0, 0, 0), 0);
    ASSERT_EQ(::prctl(PR_SET_NAME, "perf(io", 0, 0, 0), 0);

    const uint32_t self_tid = static_cast<uint32_t>(::syscall(SYS_gettid));
    basic_thread_cpu_stat<16U> stat{};
    const bool parsed = detail::parse_task_stat(self_tid, stat);
    static_cast<void>(::prctl(PR_SET_NAME, original_name, 0, 0, 0));

    ASSERT_TRUE(parsed);
    EXPECT_EQ(stat.name.view(), castle::dsa::string_view("perf(io"));
}

TEST(LinuxPerfDetail, TaskIteratorStopsOnceVisitLimitIsReached)
{
    castle::size_type visits = 0U;
    detail::for_each_linux_task_tid(1U, [&visits](uint32_t) noexcept -> bool
    {
        ++visits;
        return true;
    });
    EXPECT_EQ(visits, 1U);
}

TEST(LinuxPerfDetail, ResidentBytesFallbackCountsOnlyTouchedPagesAroundHole)
{
    const long raw_ps = ::sysconf(_SC_PAGESIZE);
    ASSERT_GT(raw_ps, 0);
    const size_t ps = static_cast<size_t>(raw_ps);

    // Layout: page0 touched, page1 mapped but untouched, page2 unmapped hole, page3 touched.
    void* map = ::mmap(nullptr, 4U * ps, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(map, MAP_FAILED);
    unsigned char* bytes = static_cast<unsigned char*>(map);
    bytes[0U] = 0x01U;
    bytes[3U * ps] = 0x02U;
    ASSERT_EQ(::munmap(bytes + (2U * ps), ps), 0);

    const uint64_t resident = detail::query_resident_bytes(
        reinterpret_cast<uintptr_t>(map),
        static_cast<castle::size_type>(4U * ps));
    EXPECT_EQ(resident, static_cast<uint64_t>(2U * ps));

    EXPECT_EQ(::munmap(bytes, ps), 0);
    EXPECT_EQ(::munmap(bytes + ps, ps), 0);
    EXPECT_EQ(::munmap(bytes + (3U * ps), ps), 0);
}

TEST(LinuxPerfSampler, MainStackTotalFallsBackToVmaForZeroAndUnlimitedRlimits)
{
    struct rlimit original{};
    ASSERT_EQ(::getrlimit(RLIMIT_STACK, &original), 0);

    uintptr_t vma_lo = 0U;
    uintptr_t vma_hi = 0U;
    ASSERT_TRUE(detail::find_main_stack_vma(vma_lo, vma_hi));
    const uint64_t vma_len = static_cast<uint64_t>(vma_hi - vma_lo);
    const uint32_t process_pid = static_cast<uint32_t>(::getpid());

    linux_sampler<64U, 8U, 16U> sampler;
    const auto main_stack_total = [&sampler, process_pid]() -> uint64_t
    {
        basic_memory_summary<64U, 16U> mem{};
        if (sampler.sample_memory(mem) != castle::status::ok)
        {
            return 0U;
        }
        for (castle::size_type i = 0U; i < mem.stacks.size(); ++i)
        {
            if (mem.stacks[i].thread_id == process_pid)
            {
                return mem.stacks[i].total_bytes;
            }
        }
        return 0U;
    };

    struct rlimit zero_limit = original;
    zero_limit.rlim_cur = 0U;
    ASSERT_EQ(::setrlimit(RLIMIT_STACK, &zero_limit), 0);
    const uint64_t zero_total = main_stack_total();
    ASSERT_EQ(::setrlimit(RLIMIT_STACK, &original), 0);
    EXPECT_EQ(zero_total, vma_len);

    struct rlimit unlimited_limit = original;
    unlimited_limit.rlim_cur = RLIM_INFINITY;
    if (::setrlimit(RLIMIT_STACK, &unlimited_limit) != 0)
    {
        GTEST_SKIP() << "hard RLIMIT_STACK is finite; unlimited soft limit cannot be set";
    }
    const uint64_t unlimited_total = main_stack_total();
    ASSERT_EQ(::setrlimit(RLIMIT_STACK, &original), 0);
    EXPECT_EQ(unlimited_total, vma_len);
}

#endif

TEST(LinuxPerfSampler, ThreadsWithoutPriorBaselineReportZeroWindowUnits)
{
    linux_sampler<12U, 8U, 16U> sampler;
    basic_cpu_summary<12U, 8U, 16U> baseline{};
    ASSERT_EQ(sampler.sample_cpu(baseline), castle::status::ok);

    raw_thread_gate gate{};
    pthread_t raw_thr{};
    ASSERT_EQ(::pthread_create(&raw_thr, nullptr, &raw_sleeper_main, &gate), 0);
    while (!gate.ready.load(castle::memory_order_acquire))
    {
        (void)::usleep(500U);
    }

    basic_cpu_summary<12U, 8U, 16U> after{};
    const castle::status sampled = sampler.sample_cpu(after);
    gate.stop.store(true, castle::memory_order_release);
    (void)::pthread_join(raw_thr, nullptr);
    ASSERT_EQ(sampled, castle::status::ok);

    castle::size_type new_threads = 0U;
    for (castle::size_type i = 0U; i < after.threads.size(); ++i)
    {
        bool known = false;
        for (castle::size_type j = 0U; j < baseline.threads.size(); ++j)
        {
            known = known || (baseline.threads[j].thread_id == after.threads[i].thread_id);
        }
        if (!known)
        {
            ++new_threads;
            EXPECT_EQ(after.threads[i].window_units, 0U);
        }
    }
    EXPECT_GE(new_threads, 1U);
}

TEST(LinuxPerfSampler, SamplesCpuMemoryThreadsStacksAndResetsBaselines)
{
    EXPECT_TRUE(linux_perf_available);

    linux_sampler<12U, 8U, 16U> sampler;
    EXPECT_FALSE(sampler.baseline_ready());

    // Memory-only sample does not advance CPU baseline.
    basic_memory_summary<12U, 16U> mem_only{};
    ASSERT_EQ(sampler.sample_memory(mem_only), castle::status::ok);
    EXPECT_FALSE(sampler.baseline_ready());
    EXPECT_GT(mem_only.sampled_at.count(), 0);
#if defined(__linux__)
    EXPECT_TRUE(mem_only.heap.available);
    EXPECT_GT(mem_only.heap.rss_bytes, 0U);
    EXPECT_GE(mem_only.heap.rss_peak_bytes, mem_only.heap.rss_bytes);
    EXPECT_FALSE(mem_only.stacks.empty());
#endif

    // Spawn one Castle event_handler thread (registered in thread_stack_registry) and one raw
    // pthread (unregistered, exercising the !have_stack skip path).
    castle::events::event_handler<2U> worker;
    ASSERT_TRUE(worker.initialized());
    worker.set_thread_name("perf_worker");

    raw_thread_gate gate{};
    pthread_t raw_thr{};
    const bool raw_started = (::pthread_create(&raw_thr, nullptr, &raw_sleeper_main, &gate) == 0);
    if (raw_started)
    {
        while (!gate.ready.load(castle::memory_order_acquire))
        {
            (void)::usleep(500U);
        }
    }

    // Touch a heap allocation so peak_heap_allocated_ updates across samples.
    void* transient_block = ::malloc(65536U);
    if (transient_block != nullptr)
    {
        static_cast<unsigned char*>(transient_block)[0U] = 1U;
    }

    basic_perf_sample<12U, 8U, 16U> first{};
    ASSERT_EQ(sampler.sample(first), castle::status::ok);
    EXPECT_TRUE(sampler.baseline_ready());
    EXPECT_GE(first.cpu.online_cores, 1U);
    EXPECT_GT(first.cpu.total_execution_units, 0U);

    if (transient_block != nullptr)
    {
        ::free(transient_block);
    }

#if defined(__linux__)
    EXPECT_GE(first.cpu.threads.size(), 2U);
    for (castle::size_type i = 0U; i < first.cpu.threads.size(); ++i)
    {
        EXPECT_EQ(first.cpu.threads[i].window_units, 0U);
        EXPECT_FLOAT_EQ(first.cpu.threads[i].usage_percent, 0.0F);
    }
    // Both main thread VMA and registered event_handler worker stack are reported.
    EXPECT_GE(first.memory.stacks.size(), 2U);
    EXPECT_GT(first.memory.stack_total_bytes, 0U);
    EXPECT_GE(first.memory.stack_total_bytes, first.memory.stack_used_bytes);
    for (castle::size_type i = 1U; i < first.memory.stacks.size(); ++i)
    {
        EXPECT_GE(first.memory.stacks[i - 1U].used_bytes, first.memory.stacks[i].used_bytes);
    }
#endif

    // Burn CPU briefly (~30 ms) so kernel jiffies advance before the second window sample.
    const auto spin_start = castle::chrono::steady_clock::now();
    volatile uint64_t sink = 1U;
    while (castle::chrono::duration_cast<castle::chrono::milliseconds>(
               castle::chrono::steady_clock::now() - spin_start)
               .count()
           < 30)
    {
        for (uint32_t k = 0U; k < 4096U; ++k)
        {
            sink = (sink * 131U) + k;
        }
    }
    (void)sink;

    basic_cpu_summary<12U, 8U, 16U> second_cpu{};
    ASSERT_EQ(sampler.sample_cpu(second_cpu), castle::status::ok);
    EXPECT_GE(second_cpu.total_execution_units, first.cpu.total_execution_units);
    EXPECT_GE(second_cpu.system_usage_percent, 0.0F);
    EXPECT_LE(second_cpu.system_usage_percent, 100.0F);
    for (castle::size_type i = 1U; i < second_cpu.threads.size(); ++i)
    {
        EXPECT_GE(second_cpu.threads[i - 1U].window_units, second_cpu.threads[i].window_units);
    }

    // Exercise tightly-capped MaxThreads=1, MaxCores=1 specialisation while extra threads exist.
    linux_sampler<1U, 1U, 6U> tiny_sampler;
    basic_perf_sample<1U, 1U, 6U> tiny_snap{};
    ASSERT_EQ(tiny_sampler.sample(tiny_snap), castle::status::ok);
    ASSERT_EQ(tiny_sampler.sample_memory(tiny_snap.memory), castle::status::ok);
#if defined(__linux__)
    EXPECT_EQ(tiny_snap.cpu.threads.size(), 1U);
    EXPECT_LE(tiny_snap.cpu.threads[0U].name.size(), 6U);
#endif

    if (raw_started)
    {
        gate.stop.store(true, castle::memory_order_release);
        (void)::pthread_join(raw_thr, nullptr);
    }
    EXPECT_EQ(worker.shutdown(), castle::status::ok);

    sampler.reset();
    EXPECT_FALSE(sampler.baseline_ready());
}

#else

TEST(LinuxPerfSampler, NonPosixBuildReportsUnsupported)
{
    EXPECT_FALSE(linux_perf_available);
    linux_sampler<4U, 2U, 8U> sampler;
    EXPECT_FALSE(sampler.baseline_ready());
    basic_perf_sample<4U, 2U, 8U> snap{};
    EXPECT_EQ(sampler.sample(snap), castle::status::unsupported);
    EXPECT_EQ(sampler.sample_cpu(snap.cpu), castle::status::unsupported);
    EXPECT_EQ(sampler.sample_memory(snap.memory), castle::status::unsupported);
}

#endif

} // namespace

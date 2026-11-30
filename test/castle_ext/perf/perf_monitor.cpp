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

#include "castle_ext/perf/perf_monitor.hpp"

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <unistd.h>
#endif

namespace
{

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR

using namespace castle::perf;

template <typename Monitor>
bool wait_for_generation(const Monitor& monitor, uint32_t min_generation)
{
    for (uint32_t attempt = 0U; attempt < 1000U; ++attempt)
    {
        if ((monitor.cpu_snapshot().generation() >= min_generation)
            && (monitor.memory_snapshot().generation() >= min_generation))
        {
            return true;
        }
    #if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        (void)::usleep(1000U);
    #endif
    }
    return false;
}

TEST(PerfMonitor, PublishesWaitFreeSnapshotsCoalescesBurstsAndRollsBackAfterShutdown)
{
    basic_perf_monitor<12U, 8U, 16U, 2U, 4U> monitor;
    ASSERT_TRUE(monitor.initialized());
    monitor.set_thread_name("ut_perf_mon");

    // Initial snapshots before any publication have generation 0.
    {
        const auto init_cpu = monitor.cpu_snapshot();
        const auto init_mem = monitor.memory_snapshot();
        ASSERT_TRUE(static_cast<bool>(init_cpu));
        ASSERT_TRUE(static_cast<bool>(init_mem));
        EXPECT_EQ(init_cpu.generation(), 0U);
        EXPECT_EQ(init_mem.generation(), 0U);
        EXPECT_EQ(init_cpu->online_cores, 0U);
    }

    ASSERT_EQ(monitor.request_sample(), castle::status::ok);
    ASSERT_TRUE(wait_for_generation(monitor, 1U));

    // Pin generation-1 snapshot while newer samples are published.
    const auto pinned_cpu = monitor.cpu_snapshot();
    const auto pinned_mem = monitor.memory_snapshot();
    const uint32_t first_gen = pinned_cpu.generation();
    EXPECT_GE(first_gen, 1U);
    EXPECT_GE(pinned_cpu->online_cores, 1U);

#if defined(__linux__) && !CASTLE_USING_ZEPHYR
    bool found_monitor_thread = false;
    for (castle::size_type i = 0U; i < pinned_cpu->threads.size(); ++i)
    {
        if (pinned_cpu->threads[i].name.view() == castle::dsa::string_view("ut_perf_mon"))
        {
            found_monitor_thread = true;
            break;
        }
    }
    EXPECT_TRUE(found_monitor_thread);
    EXPECT_GE(pinned_mem->stacks.size(), 2U);
#endif

    // Burst of sample requests coalesces without overflowing the event_handler queue.
    ASSERT_EQ(monitor.request_reset_and_sample(), castle::status::ok);
    for (uint32_t i = 0U; i < 32U; ++i)
    {
        EXPECT_EQ(monitor.request_sample(), castle::status::ok);
    }
    ASSERT_TRUE(wait_for_generation(monitor, first_gen + 1U));

    // Explicit reset followed by sample advances generation while pinned snapshot stays intact.
    const uint32_t after_burst_gen = monitor.cpu_snapshot().generation();
    ASSERT_EQ(monitor.request_reset(), castle::status::ok);
    ASSERT_EQ(monitor.request_sample(), castle::status::ok);
    ASSERT_TRUE(wait_for_generation(monitor, after_burst_gen + 1U));
    EXPECT_EQ(pinned_cpu.generation(), first_gen);
    EXPECT_EQ(pinned_mem.generation(), first_gen);

    // Shutdown stops worker; subsequent request_sample rolls back sample_posted_ on post failure.
    EXPECT_EQ(monitor.shutdown(), castle::status::ok);
    EXPECT_FALSE(monitor.initialized());

    const castle::status post_after_shutdown_1 = monitor.request_sample();
    const castle::status post_after_shutdown_2 = monitor.request_sample();
    EXPECT_NE(post_after_shutdown_1, castle::status::ok);
    EXPECT_EQ(post_after_shutdown_2, post_after_shutdown_1);
    EXPECT_NE(monitor.request_reset(), castle::status::ok);
    EXPECT_NE(monitor.request_reset_and_sample(), castle::status::ok);
}

TEST(PerfMonitor, DestructorAutomaticallyShutsDownActiveWorker)
{
    uint32_t observed_gen = 0U;
    {
        perf_monitor scoped_monitor;
        ASSERT_TRUE(scoped_monitor.initialized());
        for (uint32_t i = 0U; i < 32U; ++i)
        {
            EXPECT_EQ(scoped_monitor.request_sample(), castle::status::ok);
        }
        ASSERT_TRUE(wait_for_generation(scoped_monitor, 1U));
        observed_gen = scoped_monitor.cpu_snapshot().generation();
    }
    EXPECT_GE(observed_gen, 1U);
}

#endif

} // namespace

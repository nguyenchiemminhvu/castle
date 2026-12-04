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

#if CASTLE_USING_PTHREAD && CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <stdio.h>
    #include <string.h>
    #include <unistd.h>
    #if defined(__linux__)
        #include <sys/syscall.h>
    #endif
#endif

namespace
{

#if CASTLE_USING_PTHREAD && CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR

using castle::events::event_handler;
using castle::status;

struct accumulator
{
    void add(uint32_t value)
    {
        total.fetch_add(value, castle::memory_order_acq_rel);
    }

    castle::atomic<uint32_t> total{0U};
};

void add_to(accumulator* target, uint32_t value)
{
    target->add(value);
}

struct base_sink
{
    virtual ~base_sink() = default;
    virtual void add(uint32_t value)
    {
        total.fetch_add(value, castle::memory_order_acq_rel);
    }

    castle::atomic<uint32_t> total{0U};
};

struct doubling_sink : base_sink
{
    void add(uint32_t value) override
    {
        total.fetch_add(value * 2U, castle::memory_order_acq_rel);
    }
};

// Polls `predicate` every millisecond for up to about five seconds.
template <typename Predicate>
bool wait_until(Predicate predicate)
{
    for (uint32_t attempt = 0U; attempt < 5000U; ++attempt)
    {
        if (predicate())
        {
            return true;
        }
        (void)::usleep(1000U);
    }
    return predicate();
}

TEST(EventHandler, ImmediateEventsRunCallablesFreeFunctionsAndBoundMembers)
{
    event_handler<8U> handler;
    ASSERT_TRUE(handler.initialized());

    accumulator acc;
    castle::atomic<uint32_t> lambda_runs{0U};

    EXPECT_EQ(handler.post_event([&lambda_runs]() { lambda_runs.fetch_add(1U, castle::memory_order_acq_rel); }),
              status::ok);
    EXPECT_EQ(handler.post_event(&add_to, &acc, 2U), status::ok);
    EXPECT_EQ(handler.post_event(&accumulator::add, &acc, 3U), status::ok);
    EXPECT_EQ(handler.post_event(&acc, &accumulator::add, 4U), status::ok);

    EXPECT_TRUE(wait_until([&]() {
        return (lambda_runs.load(castle::memory_order_acquire) == 1U)
            && (acc.total.load(castle::memory_order_acquire) == 9U);
    }));
}

TEST(EventHandler, MemberPointerToVirtualFunctionDispatchesToOverride)
{
    event_handler<2U> handler;
    doubling_sink sink;
    base_sink* base = &sink;

    ASSERT_EQ(handler.post_event(base, &base_sink::add, 3U), status::ok);
    EXPECT_TRUE(wait_until([&sink]() { return sink.total.load(castle::memory_order_acquire) == 6U; }));
    EXPECT_EQ(handler.shutdown(), status::ok);
}

TEST(EventHandler, DelayedEventsWaitForTheirDueTimeBeforeRunning)
{
    event_handler<4U> handler;
    accumulator acc;
    castle::atomic<uint32_t> lambda_runs{0U};

    ASSERT_EQ(handler.post_delayed_event(300U, [&lambda_runs]() { lambda_runs.fetch_add(1U, castle::memory_order_acq_rel); }),
              status::ok);
    ASSERT_EQ(handler.post_delayed_event(10U, &acc, &accumulator::add, 1U), status::ok);
    ASSERT_EQ(handler.post_delayed_event(5U, &accumulator::add, &acc, 2U), status::ok);
    ASSERT_EQ(handler.post_delayed_event(5U, &add_to, &acc, 4U), status::ok);

    // The 300 ms event cannot have run yet, even if the test thread is descheduled briefly.
    EXPECT_EQ(lambda_runs.load(castle::memory_order_acquire), 0U);
    EXPECT_TRUE(handler.running());

    EXPECT_TRUE(wait_until([&]() {
        return (lambda_runs.load(castle::memory_order_acquire) == 1U)
            && (acc.total.load(castle::memory_order_acquire) == 7U);
    }));
    EXPECT_EQ(handler.shutdown(), status::ok);
}

TEST(EventHandler, SignalWakesWorkerWaitingOnFutureEvent)
{
    event_handler<4U> handler;
    accumulator acc;

    ASSERT_EQ(handler.post_delayed_event(60000U, &acc, &accumulator::add, 100U), status::ok);
    // Give the worker time to block in its timed wait before posting an immediate event.
    (void)::usleep(20000U);
    ASSERT_EQ(handler.post_event(&acc, &accumulator::add, 1U), status::ok);

    EXPECT_TRUE(wait_until([&acc]() { return acc.total.load(castle::memory_order_acquire) == 1U; }));
    EXPECT_EQ(handler.pending(), 1U);
    EXPECT_EQ(handler.shutdown(), status::ok);
    EXPECT_EQ(acc.total.load(castle::memory_order_acquire), 1U);
}

TEST(EventHandler, RepeatedEventsRunExactlyTheRequestedNumberOfTimes)
{
    event_handler<4U> handler;
    accumulator acc;
    castle::atomic<uint32_t> ticks{0U};

    ASSERT_EQ(handler.post_repeated_event(3U, 2U, [&ticks]() { ticks.fetch_add(1U, castle::memory_order_acq_rel); }),
              status::ok);
    ASSERT_TRUE(wait_until([&ticks]() { return ticks.load(castle::memory_order_acquire) == 3U; }));
    // The final execution releases the slot, so no further executions can follow.
    EXPECT_TRUE(wait_until([&handler]() { return handler.available() == 4U; }));
    (void)::usleep(10000U);
    EXPECT_EQ(ticks.load(castle::memory_order_acquire), 3U);

    ASSERT_EQ(handler.post_repeated_event(2U, 1U, &add_to, &acc, 5U), status::ok);
    ASSERT_EQ(handler.post_repeated_event(2U, 1U, &acc, &accumulator::add, 1U), status::ok);
    ASSERT_EQ(handler.post_repeated_event(2U, 1U, &accumulator::add, &acc, 1U), status::ok);
    EXPECT_TRUE(wait_until([&acc]() { return acc.total.load(castle::memory_order_acquire) == 14U; }));

    // Zero repetitions are accepted as a no-op for every overload.
    EXPECT_EQ(handler.post_repeated_event(0U, 1U, [&ticks]() { ticks.fetch_add(1U); }), status::ok);
    EXPECT_EQ(handler.post_repeated_event(0U, 1U, &add_to, &acc, 1U), status::ok);
    EXPECT_EQ(handler.post_repeated_event(0U, 1U, &acc, &accumulator::add, 1U), status::ok);
    EXPECT_EQ(handler.post_repeated_event(0U, 1U, &accumulator::add, &acc, 1U), status::ok);
    EXPECT_EQ(handler.pending(), 0U);
    EXPECT_EQ(ticks.load(castle::memory_order_acquire), 3U);
    EXPECT_EQ(acc.total.load(castle::memory_order_acquire), 14U);
}

TEST(EventHandler, NullCallbacksAndNullObjectsAreRejected)
{
    event_handler<4U> handler;
    accumulator* null_acc = nullptr;

    EXPECT_EQ(handler.post_event(nullptr), status::invalid_callback);
    EXPECT_EQ(handler.post_delayed_event(1U, nullptr), status::invalid_callback);
    EXPECT_EQ(handler.post_repeated_event(2U, 1U, nullptr), status::invalid_callback);

    EXPECT_EQ(handler.post_event(null_acc, &accumulator::add, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_event(&accumulator::add, null_acc, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_delayed_event(1U, null_acc, &accumulator::add, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_delayed_event(1U, &accumulator::add, null_acc, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_repeated_event(2U, 1U, null_acc, &accumulator::add, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_repeated_event(2U, 1U, &accumulator::add, null_acc, 1U), status::invalid_argument);

    using member_fn = void (accumulator::*)(uint32_t);
    member_fn null_member = nullptr;
    accumulator acc;
    EXPECT_EQ(handler.post_event(&acc, null_member, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_event(null_member, &acc, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_delayed_event(1U, &acc, null_member, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_delayed_event(1U, null_member, &acc, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_repeated_event(2U, 1U, &acc, null_member, 1U), status::invalid_argument);
    EXPECT_EQ(handler.post_repeated_event(2U, 1U, null_member, &acc, 1U), status::invalid_argument);

    EXPECT_EQ(handler.pending(), 0U);
    EXPECT_EQ(handler.available(), 4U);
}

TEST(EventHandler, FullSlotPoolReportsFullUntilShutdown)
{
    event_handler<2U> handler;

    ASSERT_EQ(handler.post_delayed_event(60000U, []() {}), status::ok);
    ASSERT_EQ(handler.post_delayed_event(60000U, []() {}), status::ok);
    EXPECT_EQ(handler.available(), 0U);
    EXPECT_EQ(handler.pending(), 2U);
    EXPECT_EQ(handler.post_event([]() {}), status::full);
    EXPECT_EQ(handler.post_repeated_event(1U, 1U, []() {}), status::full);

    // Shutdown discards the pending delayed events without waiting for their due time.
    EXPECT_EQ(handler.shutdown(), status::ok);
    EXPECT_FALSE(handler.initialized());
}

TEST(EventHandler, ShutdownFromWorkerIsRejectedAndLaterPostsReportFull)
{
    event_handler<4U> handler;
    castle::status shutdown_status = status::ok;
    castle::status post_status = status::ok;
    castle::atomic<bool> finished{false};

    ASSERT_EQ(handler.post_event([&]() {
        shutdown_status = handler.shutdown();
        post_status = handler.post_event([]() {});
        finished.store(true, castle::memory_order_release);
    }), status::ok);

    ASSERT_TRUE(wait_until([&finished]() { return finished.load(castle::memory_order_acquire); }));
    EXPECT_EQ(shutdown_status, status::system_call_error);
    EXPECT_EQ(post_status, status::full);
    EXPECT_EQ(handler.shutdown(), status::ok);
    EXPECT_FALSE(handler.running());
}

TEST(EventHandler, ShutdownIsIdempotentAndPostsAfterShutdownAreRejected)
{
    event_handler<2U> handler;
    EXPECT_EQ(handler.shutdown(), status::ok);
    EXPECT_EQ(handler.shutdown(), status::ok);
    EXPECT_FALSE(handler.initialized());
    EXPECT_FALSE(handler.running());
    EXPECT_EQ(handler.pending(), 0U);
    EXPECT_EQ(handler.available(), 0U);
    EXPECT_EQ(handler.post_event([]() {}), status::not_configured);
}

#if defined(__linux__)

// Reads `/proc/self/task/<tid>/comm` into `out` without trailing newline.
bool read_thread_comm(uint32_t tid, char* out, size_t capacity)
{
    char path[64] = {};
    (void)::snprintf(path, sizeof(path), "/proc/self/task/%u/comm", static_cast<unsigned>(tid));
    FILE* file = ::fopen(path, "r");
    if (file == nullptr)
    {
        return false;
    }
    const bool ok = (::fgets(out, static_cast<int>(capacity), file) != nullptr);
    static_cast<void>(::fclose(file));
    if (ok)
    {
        const size_t len = ::strlen(out);
        if ((len > 0U) && (out[len - 1U] == '\n'))
        {
            out[len - 1U] = '\0';
        }
    }
    return ok;
}

TEST(EventHandler, ThreadNameIsTruncatedAndIgnoredWhenNullOrStopped)
{
    event_handler<2U> handler;
    castle::atomic<uint32_t> worker_tid{0U};

    handler.set_thread_name(nullptr);
    handler.set_thread_name("castle_long_worker_name");

    ASSERT_EQ(handler.post_event([&worker_tid]() {
        worker_tid.store(static_cast<uint32_t>(::syscall(SYS_gettid)), castle::memory_order_release);
    }), status::ok);
    ASSERT_TRUE(wait_until([&worker_tid]() { return worker_tid.load(castle::memory_order_acquire) != 0U; }));

    char comm[32] = {};
    ASSERT_TRUE(read_thread_comm(worker_tid.load(castle::memory_order_acquire), comm, sizeof(comm)));
    EXPECT_STREQ(comm, "castle_long_wor");

    EXPECT_EQ(handler.shutdown(), status::ok);
    // Once the worker has been joined there is no thread left to rename.
    handler.set_thread_name("after_shutdown");
}

#endif

#endif

} // namespace

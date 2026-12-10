// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file sync.hpp
 * @brief Scheduler-yielding synchronization primitives and bounded polling helpers for preemptive targets.
 *
 * Adapts `castle::basic_mutex` and `castle::basic_scoped_mutex` to a CPU-yielding wait policy
 * suited for preemptive POSIX (Linux) and Zephyr RTOS scheduling, and provides allocation-free
 * millisecond sleep and bounded predicate-wait utilities built on `castle::chrono::steady_clock`.
 *
 * @code
 * #include "castle/sync/sync.hpp"
 *
 * castle::sync::mutex lock;
 * {
 *     castle::sync::scoped_lock guard(lock);
 * }
 * castle::sync::sleep_for(castle::chrono::milliseconds(10));
 * @endcode
 */
#ifndef CASTLE_SYNC_SYNC_HPP
#define CASTLE_SYNC_SYNC_HPP

#include "castle/chrono/chrono.hpp"
#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/sync/mutex.hpp"
#include "castle/sync/scoped_mutex.hpp"
#include "castle/sync/wait_policy.hpp"

#include <stdint.h>
#if CASTLE_USING_ZEPHYR
    #include <zephyr/kernel.h>
#elif CASTLE_USING_POSIX_APIS
    #include <sched.h>
    #include <time.h>
#endif

namespace castle
{
namespace sync
{

/**
 * @brief Contention wait policy for `castle::basic_mutex` that yields the calling thread's CPU slice.
 *
 * `castle::mutex` busy-spins by default; on a preemptive OS (POSIX `SCHED_OTHER`/RT or Zephyr
 * threads), spinning while the lock holder is descheduled wastes CPU time or delays lower-priority
 * lock holders. Yielding hands control back to the OS scheduler on each failed contention retry,
 * falling back to `CASTLE_CPU_RELAX()` on bare-metal targets.
 */
struct yield_wait
{
    /**
     * @brief Yields execution for one scheduler turn (`sched_yield` on POSIX, 1 tick on Zephyr,
     *        or `CASTLE_CPU_RELAX()` on bare metal).
     */
    static void wait() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR
        static_cast<void>(k_sleep(K_TICKS(1)));
#elif CASTLE_USING_POSIX_APIS
        static_cast<void>(::sched_yield());
#else
        CASTLE_CPU_RELAX();
#endif
    }
};

/** @brief Mutual-exclusion lock configured with `yield_wait` for short cross-thread critical sections. */
using mutex = castle::basic_mutex<yield_wait>;

/** @brief RAII lock guard paired with `castle::sync::mutex`. */
using scoped_lock = castle::basic_scoped_mutex<yield_wait>;

/**
 * @brief Suspends the calling thread for at least `duration` (or until interrupted by a signal on POSIX).
 *
 * Non-positive durations return immediately without invoking a system call. Does not automatically
 * restart on `EINTR` on POSIX so receive/poll loops remain responsive to asynchronous wake-ups.
 *
 * @param duration Time interval to sleep in milliseconds.
 */
inline void sleep_for(castle::chrono::milliseconds duration) CASTLE_NOEXCEPT
{
    CASTLE_CONST int64_t total = duration.count();
    if (total <= 0)
    {
        return;
    }
#if CASTLE_USING_ZEPHYR
    static_cast<void>(k_sleep(K_MSEC(total)));
#elif CASTLE_USING_POSIX_APIS
    // Split total milliseconds into whole seconds and residual nanoseconds required by nanosleep().
    struct timespec request{};
    request.tv_sec = static_cast<time_t>(total / 1000);
    request.tv_nsec = static_cast<long>((total % 1000) * 1000000);
    static_cast<void>(::nanosleep(&request, nullptr));
#endif
}

/**
 * @brief Repeatedly evaluates `predicate` at 1 ms intervals until it returns `true` or `timeout` elapses.
 *
 * Used on cold control paths (startup readiness, lifecycle-hook barriers, graceful session stop)
 * where cross-thread completion is signaled via atomic flags without heap-allocated futures.
 *
 * @tparam Predicate Zero-argument callable returning `bool` (must not throw).
 * @param predicate Condition to poll; evaluated immediately before the first sleep.
 * @param timeout Maximum monotonic duration to wait before giving up.
 * @return `true` if `predicate()` evaluated to `true` before the deadline; `false` on timeout.
 */
template <typename Predicate>
bool wait_until(Predicate predicate, castle::chrono::milliseconds timeout) CASTLE_NOEXCEPT
{
    CASTLE_CONST castle::chrono::milliseconds deadline =
        castle::chrono::duration_cast<castle::chrono::milliseconds>(
            castle::chrono::steady_clock::now().time_since_epoch())
        + timeout;
    while (!predicate())
    {
        CASTLE_CONST castle::chrono::milliseconds now =
            castle::chrono::duration_cast<castle::chrono::milliseconds>(
                castle::chrono::steady_clock::now().time_since_epoch());
        if (now >= deadline)
        {
            return false;
        }
        sleep_for(castle::chrono::milliseconds(1));
    }
    return true;
}

} // namespace sync
} // namespace castle

#endif // CASTLE_SYNC_SYNC_HPP

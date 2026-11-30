/**
 * @file sync.hpp
 * @brief Synchronization helpers built on Castle primitives for a preemptive Linux target.
 */
#ifndef GNSS_COMMON_SYNC_HPP
#define GNSS_COMMON_SYNC_HPP

#include "gnss/common/types.hpp"

#include "castle/core/config.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/sync/mutex.hpp"
#include "castle/sync/scoped_mutex.hpp"

#if CASTLE_USING_POSIX_APIS
    #include <sched.h>
    #include <time.h>
#elif CASTLE_USING_ZEPHYR
    #include <zephyr/kernel.h>
#endif

namespace gnss
{
namespace sync
{

/**
 * @brief Castle wait policy that yields the CPU on contention.
 *
 * Castle mutexes spin by default; on a preemptive OS a spinning waiter can burn a full time
 * slice while the owner is descheduled, so every lock in the service yields instead.
 */
struct yield_wait
{
    static void wait() noexcept
    {
#if CASTLE_USING_POSIX_APIS
        static_cast<void>(::sched_yield());
#elif CASTLE_USING_ZEPHYR
        static_cast<void>(k_sleep(K_TICKS(1)));
#endif
    }
};

using mutex = castle::basic_mutex<yield_wait>;
using scoped_lock = castle::basic_scoped_mutex<yield_wait>;

/** @brief Sleeps the calling thread for `duration` (bounded, restart-free). */
inline void sleep_for(milliseconds duration) noexcept
{
    const int64_t total = duration.count();
    if (total <= 0)
    {
        return;
    }
#if CASTLE_USING_POSIX_APIS
    struct timespec request{};
    request.tv_sec = static_cast<time_t>(total / 1000);
    request.tv_nsec = static_cast<long>((total % 1000) * 1000000);
    static_cast<void>(::nanosleep(&request, nullptr));
#elif CASTLE_USING_ZEPHYR
    static_cast<void>(k_sleep(K_MSEC(total)));
#endif
}

/**
 * @brief Polls `predicate` every millisecond until it holds or `timeout` expires.
 * @return true when the predicate became true within the timeout.
 */
template <typename Predicate>
bool wait_until(Predicate predicate, milliseconds timeout) noexcept
{
    const milliseconds deadline = monotonic_now() + timeout;
    while (!predicate())
    {
        if (monotonic_now() >= deadline)
        {
            return false;
        }
        sleep_for(milliseconds(1));
    }
    return true;
}

} // namespace sync
} // namespace gnss

#endif // GNSS_COMMON_SYNC_HPP

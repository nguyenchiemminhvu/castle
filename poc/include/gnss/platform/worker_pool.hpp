/**
 * @file worker_pool.hpp
 * @brief Shared castle::events::thread_pool for slow or blocking jobs (recovery dispatch, file I/O).
 *
 * Features hand jobs here instead of blocking their own event thread. Capacity is fixed: when
 * every slot is busy submit() fails and the caller decides (drop, retry later).
 */
#ifndef GNSS_PLATFORM_WORKER_POOL_HPP
#define GNSS_PLATFORM_WORKER_POOL_HPP

#include "gnss/core/component.hpp"

#include "castle/core/status.hpp"
#include "castle/events/thread_pool.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/utility/forward.hpp"

namespace gnss
{
namespace platform
{

class worker_pool final : public core::component<worker_pool>
{
public:
    static constexpr castle::size_type thread_count = 2U;
    static constexpr castle::size_type task_capacity = 16U;

    worker_pool() noexcept = default;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Queues a job; `invalid_state` while suspended/stopped, `full` when no slot is free. */
    template <typename Callable>
    castle::status submit(Callable&& job) noexcept
    {
        if (!accepting_.load(castle::memory_order_acquire))
        {
            return castle::status::invalid_state;
        }
        return pool_.submit(CASTLE_FORWARD<Callable>(job)) ? castle::status::ok : castle::status::full;
    }

private:
    castle::events::thread_pool<thread_count, task_capacity> pool_{};
    castle::atomic<bool> accepting_{false};
};

} // namespace platform
} // namespace gnss

#endif // GNSS_PLATFORM_WORKER_POOL_HPP

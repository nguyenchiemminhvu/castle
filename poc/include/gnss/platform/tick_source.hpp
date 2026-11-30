/**
 * @file tick_source.hpp
 * @brief 10 ms system tick: POSIX timer -> signal_ipc_event -> tick thread -> tick_timer -> updates.
 *
 * - A POSIX timer (timer_create, CLOCK_MONOTONIC) is directed at the tick thread only
 *   (SIGEV_THREAD_ID + SIGALRM), so no other thread of the process is interrupted.
 * - The SIGALRM handler is a castle::events::signal_ipc_event callback that only adds the
 *   expirations (1 + timer overruns) to an atomic counter: async-signal-safe.
 * - The tick thread sleeps in sigsuspend(), drains the counter and feeds it to a
 *   castle::events::tick_timer, whose callback hands one core::tick_context per expiry to the
 *   owner (the location_service walks every component's update hook with it).
 * Updates therefore run in a normal thread context, serialized, never in signal context.
 */
#ifndef GNSS_PLATFORM_TICK_SOURCE_HPP
#define GNSS_PLATFORM_TICK_SOURCE_HPP

#include "gnss/core/component.hpp"
#include "gnss/core/visitors.hpp"

#include "castle/callbacks/function.hpp"
#include "castle/callbacks/subscription.hpp"
#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/events/tick_timer.hpp"
#include "castle/sync/atomic.hpp"

#include <stdint.h>
#if CASTLE_USING_ZEPHYR
    #include <zephyr/kernel.h>
#elif CASTLE_USING_POSIX_APIS
    #include <pthread.h>
    #include <signal.h>
    #include <time.h>
#endif
namespace gnss
{
namespace platform
{

class tick_source final : public core::component<tick_source>, private castle::events::event_handler<2U>
{
    using handler_type = castle::events::event_handler<2U>;

public:
    using tick_callback = castle::callbacks::function<void(const core::tick_context&)>;

    static constexpr gnss::milliseconds period{10};

    tick_source() noexcept = default;

    /** @brief Installs the per-expiry callback; call before init(). */
    void set_callback(tick_callback callback) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    uint32_t ticks() const noexcept;

private:
    void run() noexcept;
    void dispatch() noexcept;
#if CASTLE_USING_ZEPHYR
    static void on_zephyr_timer(struct k_timer* timer) noexcept;
#else
    void on_signal() noexcept;
#endif
    bool arm(bool enable) noexcept;

    tick_callback callback_{};
    castle::events::tick_timer<1U> timer_{};
#if !CASTLE_USING_ZEPHYR
    castle::callbacks::subscription subscription_{};
#endif

    // Tick-thread state.
#if CASTLE_USING_ZEPHYR
    struct k_timer zephyr_timer_{};
    struct k_sem wake_sem_{};
#else
    timer_t timer_id_{};
    pthread_t thread_{};
#endif
    gnss::milliseconds last_ms_{0};
    core::tick_count count_{};

    // Cross-thread state.
    castle::atomic<bool> timer_created_{false};
    castle::atomic<bool> loop_ready_{false};
    castle::atomic<bool> loop_running_{false};
    castle::atomic<bool> stop_{false};
    castle::atomic<bool> armed_{false};
    castle::atomic<bool> rebase_{true};
    castle::atomic<bool> dispatching_{false};
    castle::atomic<uint8_t> setup_status_{static_cast<uint8_t>(castle::status::ok)};
    castle::atomic<uint32_t> pending_{0U};
    castle::atomic<uint32_t> total_ticks_{0U};
};

} // namespace platform
} // namespace gnss

#endif // GNSS_PLATFORM_TICK_SOURCE_HPP

#include "gnss/platform/tick_source.hpp"

#include "gnss/common/log.hpp"
#include "gnss/common/sync.hpp"

#include "castle/core/config.hpp"
#include "castle/utility/move.hpp"

#if !CASTLE_USING_ZEPHYR
    #include "castle/events/signal_ipc_event.hpp"

    #include <errno.h>
    #include <sys/syscall.h>
    #include <unistd.h>

    // glibc < 2.35 exposes the target thread of SIGEV_THREAD_ID only through the union member.
    #if !defined(sigev_notify_thread_id)
        #define sigev_notify_thread_id _sigev_un._tid
    #endif
#endif

namespace gnss
{
namespace platform
{

namespace
{

constexpr const char* tag = "tick";

#if !CASTLE_USING_ZEPHYR
using timer_signal = castle::events::signal_ipc_event<
    castle::events::signal_ipc_config<castle::events::signal::sigalrm, 1U>>;
#endif

constexpr gnss::milliseconds setup_timeout{1000};

} // namespace

void tick_source::set_callback(tick_callback callback) noexcept
{
    callback_ = CASTLE_MOVE(callback);
}

castle::status tick_source::init() noexcept
{
    if (!callback_)
    {
        log::error(tag, "no tick callback installed");
        return castle::status::invalid_callback;
    }
    if (!handler_type::initialized())
    {
        log::error(tag, "tick thread failed to start");
        return castle::status::system_call_error;
    }
    handler_type::set_thread_name("gnss_tick");
    castle::status result = timer_.set_period(1U);
    if (result == castle::status::ok)
    {
        castle::status registered = castle::status::ok;
        static_cast<void>(timer_.register_callback([this]() noexcept { dispatch(); }, &registered));
        result = registered;
    }
    if (result == castle::status::ok)
    {
        result = timer_.start(castle::events::tick_timer_mode::periodic);
    }
#if CASTLE_USING_ZEPHYR
    if (result == castle::status::ok)
    {
        static_cast<void>(k_sem_init(&wake_sem_, 0U, 1U));
        k_timer_init(&zephyr_timer_, &tick_source::on_zephyr_timer, nullptr);
        k_timer_user_data_set(&zephyr_timer_, this);
        timer_created_.store(true, castle::memory_order_release);
    }
#else
    if (result == castle::status::ok)
    {
        // The handler is process-wide, but the timer only targets the tick thread.
        castle::status registered = castle::status::ok;
        subscription_ = timer_signal::register_callback<castle::events::signal::sigalrm>(
            [this]() noexcept { on_signal(); }, &registered);
        result = (registered == castle::status::ok) ? timer_signal::install() : registered;
    }
#endif
    if (result != castle::status::ok)
    {
        log::error(tag, "tick setup failed: ", log::to_string(result));
        return result;
    }

    static_cast<void>(lifecycle_.activate());
    armed_.store(true, castle::memory_order_release);
    loop_running_.store(true, castle::memory_order_release);
    result = handler_type::post_event([this]() noexcept { run(); });
    if (result != castle::status::ok)
    {
        loop_running_.store(false, castle::memory_order_release);
        return result;
    }
    if (!sync::wait_until([this]() noexcept { return loop_ready_.load(castle::memory_order_acquire); }, setup_timeout))
    {
        log::error(tag, "tick thread did not start");
        return castle::status::time_out;
    }
    result = static_cast<castle::status>(setup_status_.load(castle::memory_order_acquire));
    if (result == castle::status::ok)
    {
#if CASTLE_USING_ZEPHYR
        log::info(tag, "Zephyr k_timer running, period ", period.count(), " ms");
#else
        log::info(tag, "POSIX timer running, period ", period.count(), " ms");
#endif
    }
    return result;
}

castle::status tick_source::suspend() noexcept
{
    if (!lifecycle_.suspend())
    {
        return castle::status::ok;
    }
    armed_.store(false, castle::memory_order_release);
    static_cast<void>(arm(false));
    // Return only once no update pass is executing, so later components suspend quiescently.
    const bool idle = sync::wait_until([this]() noexcept { return !dispatching_.load(castle::memory_order_acquire); },
                                       setup_timeout);
    return idle ? castle::status::ok : castle::status::time_out;
}

castle::status tick_source::resume() noexcept
{
    if (!lifecycle_.resume())
    {
        return castle::status::ok;
    }
    rebase_.store(true, castle::memory_order_release);
    armed_.store(true, castle::memory_order_release);
    return arm(true) ? castle::status::ok : castle::status::system_call_error;
}

castle::status tick_source::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    armed_.store(false, castle::memory_order_release);
    stop_.store(true, castle::memory_order_release);
#if CASTLE_USING_ZEPHYR
    static_cast<void>(arm(false));
    k_sem_give(&wake_sem_);
    const castle::status joined = handler_type::shutdown();
    return joined;
#else
    if (loop_running_.load(castle::memory_order_acquire) && loop_ready_.load(castle::memory_order_acquire))
    {
        // Wake sigsuspend(); the handler only bumps the counter.
        static_cast<void>(::pthread_kill(thread_, SIGALRM));
    }
    const castle::status joined = handler_type::shutdown();
    timer_signal::uninstall();
    static_cast<void>(subscription_.unsubscribe());
    return joined;
#endif
}

uint32_t tick_source::ticks() const noexcept
{
    return total_ticks_.load(castle::memory_order_relaxed);
}

void tick_source::run() noexcept
{
#if CASTLE_USING_ZEPHYR
    if (!arm(true))
    {
        setup_status_.store(static_cast<uint8_t>(castle::status::system_call_error), castle::memory_order_release);
    }
    loop_ready_.store(true, castle::memory_order_release);

    while (!stop_.load(castle::memory_order_acquire))
    {
        if (pending_.load(castle::memory_order_acquire) == 0U)
        {
            static_cast<void>(k_sem_take(&wake_sem_, K_FOREVER));
        }
        const uint32_t expirations = pending_.exchange(0U, castle::memory_order_acq_rel);
        if ((expirations == 0U) || !armed_.load(castle::memory_order_acquire) || stop_.load(castle::memory_order_acquire))
        {
            continue;
        }
        dispatching_.store(true, castle::memory_order_release);
        if (armed_.load(castle::memory_order_acquire))
        {
            timer_.on_tick(expirations);
        }
        dispatching_.store(false, castle::memory_order_release);
    }

    timer_created_.store(false, castle::memory_order_release);
    k_timer_stop(&zephyr_timer_);
    loop_running_.store(false, castle::memory_order_release);
#else
    thread_ = ::pthread_self();

    sigset_t alarm_set;
    sigset_t previous_mask;
    static_cast<void>(::sigemptyset(&alarm_set));
    static_cast<void>(::sigaddset(&alarm_set, SIGALRM));
    static_cast<void>(::pthread_sigmask(SIG_BLOCK, &alarm_set, &previous_mask));
    sigset_t wait_mask = previous_mask;
    static_cast<void>(::sigdelset(&wait_mask, SIGALRM));

    struct sigevent event{};
    event.sigev_notify = SIGEV_THREAD_ID;
    event.sigev_signo = SIGALRM;
    event.sigev_notify_thread_id = static_cast<pid_t>(::syscall(SYS_gettid));
    if (::timer_create(CLOCK_MONOTONIC, &event, &timer_id_) != 0)
    {
        log::error(tag, "timer_create failed (errno ", errno, ")");
        setup_status_.store(static_cast<uint8_t>(castle::status::system_call_error), castle::memory_order_release);
        loop_ready_.store(true, castle::memory_order_release);
        loop_running_.store(false, castle::memory_order_release);
        return;
    }
    timer_created_.store(true, castle::memory_order_release);
    if (!arm(true))
    {
        setup_status_.store(static_cast<uint8_t>(castle::status::system_call_error), castle::memory_order_release);
    }
    loop_ready_.store(true, castle::memory_order_release);

    while (!stop_.load(castle::memory_order_acquire))
    {
        if (pending_.load(castle::memory_order_acquire) == 0U)
        {
            // Atomically unblocks SIGALRM and sleeps: a signal raised since the check is not lost.
            static_cast<void>(::sigsuspend(&wait_mask));
        }
        const uint32_t expirations = pending_.exchange(0U, castle::memory_order_acq_rel);
        if ((expirations == 0U) || !armed_.load(castle::memory_order_acquire) || stop_.load(castle::memory_order_acquire))
        {
            continue;
        }
        dispatching_.store(true, castle::memory_order_release);
        if (armed_.load(castle::memory_order_acquire))
        {
            timer_.on_tick(expirations);
        }
        dispatching_.store(false, castle::memory_order_release);
    }

    timer_created_.store(false, castle::memory_order_release);
    static_cast<void>(::timer_delete(timer_id_));
    static_cast<void>(::pthread_sigmask(SIG_SETMASK, &previous_mask, nullptr));
    loop_running_.store(false, castle::memory_order_release);
#endif
}

void tick_source::dispatch() noexcept
{
    // Absolute millisecond stamps make the deltas telescope: no drift from truncation.
    const gnss::time_point now = clock::now();
    const gnss::milliseconds now_ms = to_milliseconds(now);
    if (rebase_.exchange(false, castle::memory_order_acq_rel))
    {
        last_ms_ = now_ms - period;
    }
    core::tick_context context{};
    context.now = now;
    context.delta = now_ms - last_ms_;
    last_ms_ = now_ms;
    ++count_.value;
    context.ticks = count_;
    total_ticks_.store(count_.value, castle::memory_order_relaxed);
    callback_(context);
}

#if CASTLE_USING_ZEPHYR
void tick_source::on_zephyr_timer(struct k_timer* timer) noexcept
{
    tick_source* self = static_cast<tick_source*>(k_timer_user_data_get(timer));
    if (self == nullptr)
    {
        return;
    }
    self->pending_.fetch_add(1U, castle::memory_order_acq_rel);
    k_sem_give(&self->wake_sem_);
}
#else
void tick_source::on_signal() noexcept
{
    // Signal context: atomics and timer_getoverrun() only (both async-signal-safe).
    uint32_t expirations = 1U;
    if (timer_created_.load(castle::memory_order_acquire))
    {
        const int overrun = ::timer_getoverrun(timer_id_);
        if (overrun > 0)
        {
            expirations += static_cast<uint32_t>(overrun);
        }
    }
    pending_.fetch_add(expirations, castle::memory_order_acq_rel);
}
#endif

bool tick_source::arm(bool enable) noexcept
{
    if (!timer_created_.load(castle::memory_order_acquire))
    {
        return false;
    }
#if CASTLE_USING_ZEPHYR
    if (enable)
    {
        k_timer_start(&zephyr_timer_, K_MSEC(period.count()), K_MSEC(period.count()));
    }
    else
    {
        k_timer_stop(&zephyr_timer_);
    }
    return true;
#else
    const int64_t period_ns = period.count() * 1000000;
    struct itimerspec spec{};
    if (enable)
    {
        spec.it_value.tv_sec = static_cast<time_t>(period_ns / 1000000000);
        spec.it_value.tv_nsec = static_cast<long>(period_ns % 1000000000);
        spec.it_interval = spec.it_value;
    }
    if (::timer_settime(timer_id_, 0, &spec, nullptr) != 0)
    {
        log::error(tag, "timer_settime failed (errno ", errno, ")");
        return false;
    }
    return true;
#endif
}

} // namespace platform
} // namespace gnss

#include "gnss/service/diagnostic.hpp"

namespace gnss
{
namespace service
{

namespace
{

constexpr const char* tag = "diagnostic";
constexpr gnss::milliseconds status_period{1000};

gnss::milliseconds later(gnss::milliseconds lhs, gnss::milliseconds rhs) noexcept
{
    return (lhs > rhs) ? lhs : rhs;
}

} // namespace

diagnostic::diagnostic(const config::diagnostic_config& config,
                       data::store& store,
                       platform::worker_pool& workers,
                       hal::gnss_hal& hal) noexcept
    : feature(store, tag)
    , config_(config)
    , workers_(workers)
    , hal_(hal)
{
}

castle::status diagnostic::init() noexcept
{
    castle::status result = manager_.set_recovery<recovery_l1_tag>(level1_);
    result = (result == castle::status::ok) ? manager_.set_recovery<recovery_l2_tag>(level2_) : result;
    result = (result == castle::status::ok) ? manager_.set_recovery<recovery_l3_tag>(level3_) : result;
    if (result != castle::status::ok)
    {
        return result;
    }
    baseline_ = monotonic_now();
    subscribe_all_ports<data::location>();
    subscribe_global<data::hal_status>();
    log::info(tag, "escalation after ", config_.level1_after.count(), "/", config_.level2_after.count(), "/",
              config_.level3_after.count(), " ms without bytes or PVT update");
    return attach();
}

void diagnostic::update(gnss::time_point now) noexcept
{
    if (!active())
    {
        return;
    }
    const gnss::milliseconds now_ms = to_milliseconds(now);
    if (now_ms < next_evaluation_)
    {
        return;
    }
    next_evaluation_ = now_ms + config_.evaluate_period;
    // A full queue only delays the evaluation to the next period.
    static_cast<void>(post([this, now]() noexcept { evaluate(now); }));
}

void diagnostic::on_updates(const update_set& changes) noexcept
{
    for (port_index port_idx = 0U; port_idx < max_ports; ++port_idx)
    {
        if (changes.contains<data::location>(port_idx))
        {
            const data::snapshot<data::location> pvt = store_.get_snapshot<data::location>(port_idx);
            if (pvt.generation() != 0U)
            {
                last_pvt_ = later(last_pvt_, pvt->received_at);
            }
        }
    }
    if (changes.contains<data::hal_status>())
    {
        const data::snapshot<data::hal_status> status = store_.get_snapshot<data::hal_status>();
        if (status->mode_generation != last_mode_generation_)
        {
            last_mode_generation_ = status->mode_generation;
            baseline_ = monotonic_now();
            reset_hold_logged_ = false;
        }
        replaying_ = status->replaying;
        replay_finished_ = status->replay_finished;
        for (const data::port_status& port : status->ports)
        {
            if (port.enabled)
            {
                last_rx_ = later(last_rx_, port.last_rx);
                // UBX only: its 16-bit checksum does not pass on line noise; NMEA counts include
                // checksum-less sentences, which noise produces.
                receiver_seen_ = receiver_seen_ || (port.ubx_frames != 0U);
            }
        }
    }
}

void diagnostic::on_suspend() noexcept
{
    manager_.pause();
}

void diagnostic::on_resume() noexcept
{
    // The receiver may have been off: measure stalls from the resume instant.
    baseline_ = monotonic_now();
    manager_.resume();
}

void diagnostic::evaluate(gnss::time_point now) noexcept
{
    if (!active())
    {
        return;
    }
    const gnss::milliseconds now_ms = to_milliseconds(now);
    if (replaying_ && replay_finished_)
    {
        baseline_ = now_ms;
    }
    const gnss::milliseconds silent_for = now_ms - later(baseline_, last_rx_);
    const gnss::milliseconds no_pvt_for = now_ms - later(baseline_, last_pvt_);
    stalled_for_ = later(silent_for, no_pvt_for);

    const bool monitor_link = !replaying_ || !replay_finished_;
    static_cast<void>(manager_.report<no_data_tag>(monitor_link && (silent_for >= config_.level1_after)));
    static_cast<void>(manager_.report<no_pvt_tag>(monitor_link && (no_pvt_for >= config_.level1_after)));
    static_cast<void>(manager_.report<recovery_l2_tag>(!replaying_ && (stalled_for_ >= config_.level2_after)));
    const bool reset_due = !replaying_ && (stalled_for_ >= config_.level3_after);
    static_cast<void>(manager_.report<recovery_l3_tag>(receiver_seen_ && reset_due));
    if (reset_due && !receiver_seen_ && !reset_hold_logged_)
    {
        reset_hold_logged_ = true;
        log::warning(tag, "boot: RESET_N held, no valid UBX frame received since start");
    }
    const bool no_data_before = manager_.is_active<no_data_tag>();
    const bool no_pvt_before = manager_.is_active<no_pvt_tag>();
    const castle::diag::update_result result = manager_.update(now);
    const bool no_data_now = manager_.is_active<no_data_tag>();
    const bool no_pvt_now = manager_.is_active<no_pvt_tag>();

    if (no_data_now != no_data_before)
    {
        if (no_data_now)
        {
            log::warning(tag, "DTC GNSS_NO_DATA active: no UART byte for ", silent_for.count(), " ms");
        }
        else
        {
            log::info(tag, "DTC GNSS_NO_DATA cleared");
        }
    }
    if (no_pvt_now != no_pvt_before)
    {
        if (no_pvt_now)
        {
            log::warning(tag, "DTC GNSS_NO_PVT active: no PVT update for ", no_pvt_for.count(), " ms");
        }
        else
        {
            log::info(tag, "DTC GNSS_NO_PVT cleared");
        }
    }

    status_.no_data_active = no_data_now;
    status_.no_pvt_active = no_pvt_now;
    status_.stalled_for = stalled_for_;
    status_.no_data_count = static_cast<uint32_t>(manager_.get_state<no_data_tag>().activation_count);
    status_.no_pvt_count = static_cast<uint32_t>(manager_.get_state<no_pvt_tag>().activation_count);
    if (!no_pvt_now && !no_data_now)
    {
        status_.escalation = recovery_level::none;
    }
    if ((result.activated != 0U) || (result.cleared != 0U) || ((now_ms - last_publish_) >= status_period))
    {
        publish_status(now_ms);
    }
}

void diagnostic::dispatch_recovery(recovery_level level) noexcept
{
    // Runs inside manager_.update() on the feature thread; the HAL request goes through the pool.
    log::warning(tag, "no bytes or PVT update for ", stalled_for_.count(), " ms: requesting ", to_string(level));
    status_.escalation = level;
    if (level == recovery_level::hardware_reset)
    {
        baseline_ = monotonic_now();   // restart the escalation window after the hard reset
    }
    const castle::status submitted = workers_.submit([this, level]() noexcept
    {
        const castle::status requested = hal_.request_recovery(level);
        if (requested != castle::status::ok)
        {
            log::warning(tag, to_string(level), " rejected by the HAL: ", log::to_string(requested));
        }
    });
    if (submitted != castle::status::ok)
    {
        log::error(tag, "cannot dispatch ", to_string(level), ": ", log::to_string(submitted));
    }
}

void diagnostic::publish_status(gnss::milliseconds now) noexcept
{
    last_publish_ = now;
    status_.stamp = now;
    static_cast<void>(store_.publish(status_));
}

} // namespace service
} // namespace gnss

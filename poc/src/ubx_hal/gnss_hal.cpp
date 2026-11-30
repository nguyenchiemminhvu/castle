#include "gnss/ubx_hal/gnss_hal.hpp"

#include "gnss/common/log.hpp"

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "hal";

} // namespace

gnss_hal::gnss_hal(const config::recovery_config& config,
                   data::store& store,
                   gnss_transport& transport,
                   recorder& record,
                   ubx_controller& controller,
                   port_receiver<0U>& main_port,
                   port_receiver<1U>& aux_port,
                   reset_line& reset) noexcept
    : config_(config)
    , store_(store)
    , transport_(transport)
    , recorder_(record)
    , controller_(controller)
    , main_port_(main_port)
    , aux_port_(aux_port)
    , reset_(reset)
{
    for (castle::atomic<uint32_t>& count : recovery_count_)
    {
        count.store(0U, castle::memory_order_relaxed);
    }
}

castle::status gnss_hal::init() noexcept
{
    static_cast<void>(lifecycle_.activate());
    publish_status();
    // Boot-time synchronization; the controller waits its settle delay for the port to open.
    const castle::status started = controller_.start_config_sync();
    if (started != castle::status::ok)
    {
        log::error(tag, "cannot start the configuration synchronization: ", log::to_string(started));
        return started;
    }
    log::info(tag, "started");
    return castle::status::ok;
}

void gnss_hal::update(milliseconds delta) noexcept
{
    if (cancel_requested_.exchange(false, castle::memory_order_acq_rel) && recovery_.is_running())
    {
        static_cast<void>(recovery_.reset());
        log::info(tag, "recovery ", to_string(running_level_), " cancelled");
        complete_recovery();
    }

    if (lifecycle_.is_active())
    {
        if (recovery_.is_running())
        {
            if (recovery_.update(delta) == castle::patterns::action_sequence_state::completed)
            {
                complete_recovery();
            }
        }
        else
        {
            const uint8_t pending = pending_level_.exchange(0U, castle::memory_order_acq_rel);
            if (pending != 0U)
            {
                start_recovery(static_cast<recovery_level>(pending));
            }
        }
    }

    status_elapsed_ += delta;
    if (status_elapsed_ >= config_.status_period)
    {
        status_elapsed_ = milliseconds(0);
        publish_status();
    }
}

castle::status gnss_hal::suspend() noexcept
{
    if (!lifecycle_.suspend())
    {
        return castle::status::ok;
    }
    pending_level_.store(0U, castle::memory_order_release);
    cancel_requested_.store(true, castle::memory_order_release);
    return castle::status::ok;
}

castle::status gnss_hal::resume() noexcept
{
    if (!lifecycle_.resume())
    {
        return castle::status::ok;
    }
    // The receiver may have been powered down: restore its RAM configuration.
    return controller_.start_config_sync();
}

castle::status gnss_hal::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    pending_level_.store(0U, castle::memory_order_release);
    return castle::status::ok;
}

castle::status gnss_hal::request_recovery(recovery_level level) noexcept
{
    store_.record_request(data::resource_id::hal_request_recovery);
    if (!lifecycle_.is_active())
    {
        return castle::status::invalid_state;
    }
    if (transport_.replaying())
    {
        return castle::status::unsupported;   // nothing to reopen, reset or restart in a recording
    }
    const uint8_t requested = static_cast<uint8_t>(level);
    uint8_t current = pending_level_.load(castle::memory_order_acquire);
    while ((requested > current)
           && !pending_level_.compare_exchange_strong(current, requested, castle::memory_order_acq_rel,
                                                      castle::memory_order_acquire))
    {
    }
    return castle::status::ok;
}

castle::status gnss_hal::restart_receiver(restart_kind kind) noexcept
{
    store_.record_request(data::resource_id::hal_restart_receiver);
    return controller_.restart_receiver(kind);
}

castle::status gnss_hal::query_datum() noexcept
{
    store_.record_request(data::resource_id::hal_query_datum);
    return controller_.query_datum();
}

castle::status gnss_hal::submit_dead_reckoning_input(const data::dead_reckoning_input& input) noexcept
{
    store_.record_request(data::resource_id::hal_submit_dr_input);
    data::dead_reckoning_input copy = input;
    copy.source_port = control_port;
    copy.received_at = monotonic_now();
    copy.valid = true;
    static_cast<void>(store_.publish<control_port>(copy));
    return controller_.send_dead_reckoning_input(copy);
}

castle::status gnss_hal::enable_recording() noexcept
{
    return enable_recording(transport_.configuration().record_prefix);
}

castle::status gnss_hal::enable_recording(const config::path_string& prefix) noexcept
{
    store_.record_request(data::resource_id::hal_enable_recording);
    sync::scoped_lock guard(mode_lock_);
    if (!lifecycle_.is_active() && (lifecycle_.state() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (transport_.replaying())
    {
        return castle::status::invalid_state;
    }
    return recorder_.start(prefix);
}

castle::status gnss_hal::disable_recording() noexcept
{
    store_.record_request(data::resource_id::hal_disable_recording);
    sync::scoped_lock guard(mode_lock_);
    if (!lifecycle_.is_active() && (lifecycle_.state() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    return recorder_.stop();
}

bool gnss_hal::recording() const noexcept
{
    return recorder_.recording();
}

castle::status gnss_hal::start_recording() noexcept
{
    return enable_recording();
}

castle::status gnss_hal::start_recording(const config::path_string& prefix) noexcept
{
    return enable_recording(prefix);
}

castle::status gnss_hal::stop_recording() noexcept
{
    return disable_recording();
}

castle::status gnss_hal::enable_replay() noexcept
{
    const config::transport_config& cfg = transport_.configuration();
    return enable_replay(cfg.replay_prefix, cfg.replay_bytes_per_second, cfg.replay_loop);
}

castle::status gnss_hal::enable_replay(const config::path_string& prefix,
                                       uint32_t bytes_per_second,
                                       bool loop) noexcept
{
    store_.record_request(data::resource_id::hal_enable_replay);
    sync::scoped_lock guard(mode_lock_);
    if (!lifecycle_.is_active() && (lifecycle_.state() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (prefix.empty())
    {
        return castle::status::invalid_argument;
    }
    record_format::path_type control_path{};
    if (record_format::resolve_replay_path(prefix, control_port, control_path) != castle::status::ok)
    {
        log::error(tag, "no readable replay file for port 0 (", prefix, ".port0.rec)");
        return castle::status::not_found;
    }

    log::info(tag, "switching HAL transport to replay mode (", prefix, ")");
    pending_level_.store(0U, castle::memory_order_release);
    cancel_requested_.store(true, castle::memory_order_release);
    static_cast<void>(controller_.cancel_config_sync());
    if (recorder_.recording())
    {
        static_cast<void>(recorder_.stop_and_wait());
    }
    const castle::status aux_stopped = aux_port_.stop_session();
    const castle::status main_stopped = main_port_.stop_session();
    if ((aux_stopped != castle::status::ok) || (main_stopped != castle::status::ok))
    {
        return (main_stopped != castle::status::ok) ? main_stopped : aux_stopped;
    }

    const castle::status entered = transport_.enter_replay(prefix, bytes_per_second, loop);
    if (entered != castle::status::ok)
    {
        static_cast<void>(main_port_.start_session());
        static_cast<void>(aux_port_.start_session());
        if (lifecycle_.is_active())
        {
            static_cast<void>(controller_.start_config_sync());
        }
        return entered;
    }

    mode_generation_.fetch_add(1U, castle::memory_order_acq_rel);
    const castle::status main_started = main_port_.start_session();
    const castle::status aux_started = aux_port_.start_session();
    publish_status();
    return (main_started != castle::status::ok) ? main_started : aux_started;
}

castle::status gnss_hal::disable_replay() noexcept
{
    store_.record_request(data::resource_id::hal_disable_replay);
    sync::scoped_lock guard(mode_lock_);
    if (!lifecycle_.is_active() && (lifecycle_.state() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (!transport_.replaying())
    {
        return castle::status::ok;
    }

    log::info(tag, "stopping replay mode and restoring hardware UART transport");
    const castle::status aux_stopped = aux_port_.stop_session();
    const castle::status main_stopped = main_port_.stop_session();
    if ((aux_stopped != castle::status::ok) || (main_stopped != castle::status::ok))
    {
        return (main_stopped != castle::status::ok) ? main_stopped : aux_stopped;
    }

    const castle::status exited = transport_.exit_replay();
    if (exited != castle::status::ok)
    {
        return exited;
    }

    mode_generation_.fetch_add(1U, castle::memory_order_acq_rel);
    const castle::status main_started = main_port_.start_session();
    const castle::status aux_started = aux_port_.start_session();
    if ((main_started == castle::status::ok) && lifecycle_.is_active())
    {
        static_cast<void>(controller_.start_config_sync());
    }
    publish_status();
    return (main_started != castle::status::ok) ? main_started : aux_started;
}

bool gnss_hal::replaying() const noexcept
{
    return transport_.replaying();
}
void gnss_hal::start_recovery(recovery_level level) noexcept
{
    static_cast<void>(recovery_.clear());
    castle::status built = castle::status::ok;
    recovery_level effective = level;
    if ((level == recovery_level::hardware_reset) && !reset_.available())
    {
        log::warning(tag, "RESET_N unavailable, falling back to ", to_string(recovery_level::cold_start));
        effective = recovery_level::cold_start;
    }
    switch (effective)
    {
        case recovery_level::reopen_transport:
        {
            built = recovery_.add_call([this]() noexcept { reopen_ports(); });
            break;
        }
        case recovery_level::cold_start:
        {
            built = recovery_.add_call([this]() noexcept
            {
                static_cast<void>(controller_.restart_receiver(restart_kind::cold));
            });
            built = (built == castle::status::ok) ? recovery_.add_delay(config_.boot_settle) : built;
            built = (built == castle::status::ok)
                  ? recovery_.add_call([this]() noexcept { static_cast<void>(controller_.start_config_sync()); })
                  : built;
            break;
        }
        case recovery_level::hardware_reset:
        {
            built = recovery_.add_call([this]() noexcept { static_cast<void>(reset_.assert_reset()); });
            built = (built == castle::status::ok) ? recovery_.add_delay(config_.reset_pulse) : built;
            built = (built == castle::status::ok)
                  ? recovery_.add_call([this]() noexcept { static_cast<void>(reset_.release_reset()); })
                  : built;
            built = (built == castle::status::ok) ? recovery_.add_delay(config_.boot_settle) : built;
            built = (built == castle::status::ok) ? recovery_.add_call([this]() noexcept { reopen_ports(); }) : built;
            built = (built == castle::status::ok)
                  ? recovery_.add_call([this]() noexcept { static_cast<void>(controller_.start_config_sync()); })
                  : built;
            break;
        }
        case recovery_level::none:
        {
            return;
        }
    }
    if ((built != castle::status::ok) || (recovery_.start() != castle::status::ok))
    {
        log::error(tag, "cannot build recovery ", to_string(effective));
        return;
    }
    running_level_ = effective;
    recovery_active_.store(true, castle::memory_order_release);
    last_level_.store(static_cast<uint8_t>(effective), castle::memory_order_release);
    recovery_count_[static_cast<castle::size_type>(effective)].fetch_add(1U, castle::memory_order_relaxed);
    log::warning(tag, "recovery ", to_string(effective), " started");
    // Zero-delay steps run immediately; delays advance with the following ticks.
    if (recovery_.update(milliseconds(0)) == castle::patterns::action_sequence_state::completed)
    {
        complete_recovery();
    }
}

void gnss_hal::complete_recovery() noexcept
{
    if (running_level_ != recovery_level::none)
    {
        log::info(tag, "recovery ", to_string(running_level_), " completed");
    }
    running_level_ = recovery_level::none;
    recovery_active_.store(false, castle::memory_order_release);
}

void gnss_hal::reopen_ports() noexcept
{
    main_port_.request_reopen();
    aux_port_.request_reopen();
}

void gnss_hal::publish_status() noexcept
{
    data::hal_status status{};
    status.stamp = monotonic_now();
    status.ports[0U] = main_port_.status();
    status.ports[1U] = aux_port_.status();
    status.config_sync = controller_.sync_state();
    status.config_sync_attempts = controller_.sync_attempts();
    status.config_items = controller_.config_items();
    status.config_items_changed = controller_.config_items_changed();
    status.last_recovery = static_cast<recovery_level>(last_level_.load(castle::memory_order_acquire));
    status.recovery_active = recovery_active_.load(castle::memory_order_acquire);
    status.recording = recorder_.recording();
    status.replaying = transport_.replaying();
    status.replay_finished = status.replaying
                          && (!status.ports[0U].enabled || main_port_.replay_finished())
                          && (!status.ports[1U].enabled || aux_port_.replay_finished());
    status.mode_generation = mode_generation_.load(castle::memory_order_acquire);
    for (castle::size_type i = 0U; i < recovery_count_.size(); ++i)
    {
        status.recovery_count[i] = recovery_count_[i].load(castle::memory_order_relaxed);
    }
    static_cast<void>(store_.publish(status));
}

} // namespace hal
} // namespace gnss

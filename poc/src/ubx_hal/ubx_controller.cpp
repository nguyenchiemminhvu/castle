#include "gnss/ubx_hal/ubx_controller.hpp"

#include "gnss/common/log.hpp"

#include "castle/dsa/array_view.hpp"
#include "castle_ext/codecs/hex.hpp"
#include "castle_ext/protocols/ubx/config_keys.hpp"
#include "castle_ext/protocols/ubx/messages/cfg_rst.hpp"
#include "castle_ext/protocols/ubx/messages/esf_meas.hpp"
#include "castle_ext/protocols/ubx/payload_writer.hpp"

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "ubx-ctrl";

namespace ubx = castle::protocols::ubx;

constexpr castle::size_type chunk_size = ubx::messages::CFG_MAX_KEYS;

/** @brief CFG-UART1-BAUDRATE: the control port is wired to receiver UART1. */
constexpr uint32_t control_uart_baud_key = 0x40520001U;

constexpr uint32_t cfg_navspg_usrdat_key = 0x10110061U;
constexpr uint32_t cfg_navspg_usrdat_maja_key = 0x50110062U;
constexpr uint32_t cfg_navspg_usrdat_flat_key = 0x50110063U;

constexpr uint8_t esf_sensor_z_gyro = 5U;
constexpr uint8_t esf_sensor_fl_wheel_ticks = 6U;
constexpr uint8_t esf_sensor_fr_wheel_ticks = 7U;
constexpr uint8_t esf_sensor_rl_wheel_ticks = 8U;
constexpr uint8_t esf_sensor_rr_wheel_ticks = 9U;
constexpr uint8_t esf_sensor_speed = 10U;
constexpr uint8_t esf_sensor_gyro_temp = 11U;
constexpr uint8_t esf_sensor_x_gyro = 12U;
constexpr uint8_t esf_sensor_y_gyro = 13U;
constexpr uint8_t esf_sensor_x_accel = 14U;
constexpr uint8_t esf_sensor_y_accel = 16U;
constexpr uint8_t esf_sensor_z_accel = 17U;

int32_t encode_esf_sensor_value(const data::dr_sensor_measurement& sensor, bool backward) noexcept
{
    if (sensor.raw_value != 0)
    {
        return sensor.raw_value;
    }
    switch (sensor.type)
    {
        case esf_sensor_fl_wheel_ticks:
        case esf_sensor_fr_wheel_ticks:
        case esf_sensor_rl_wheel_ticks:
        case esf_sensor_rr_wheel_ticks:
        {
            const uint32_t ticks = static_cast<uint32_t>(sensor.value) & 0x007FFFFFU;
            const uint32_t dir = backward ? 0x00800000U : 0U;
            return ubx::messages::detail::esf_data_field(ticks | dir);
        }
        case esf_sensor_gyro_temp:
        {
            return static_cast<int32_t>(sensor.value * 1e2);
        }
        case esf_sensor_z_gyro:
        case esf_sensor_x_gyro:
        case esf_sensor_y_gyro:
        {
            return static_cast<int32_t>(sensor.value * 4096.0);
        }
        case esf_sensor_x_accel:
        case esf_sensor_y_accel:
        case esf_sensor_z_accel:
        {
            return static_cast<int32_t>(sensor.value * 1024.0);
        }
        case esf_sensor_speed:
        {
            const int32_t scaled = static_cast<int32_t>(sensor.value * 1000.0);
            return (backward && (scaled > 0)) ? -scaled : scaled;
        }
        default:
        {
            break;
        }
    }
    return static_cast<int32_t>(sensor.value);
}

const ubx::messages::cfg_valget_entry* find_entry(const ubx_controller::valget_response& response,
                                                  uint32_t key_id) noexcept
{
    for (const ubx::messages::cfg_valget_entry& item : response.entries)
    {
        if (item.key_id == key_id)
        {
            return &item;
        }
    }
    return nullptr;
}

/** @brief Key name for logs (`uart1_baudrate`), or "unnamed" for an ID outside castle's key table. */
const char* key_name(uint32_t key_id) noexcept
{
    const char* name = ubx::config::find_key_name(key_id);
    return (name != nullptr) ? name : "unnamed";
}

} // namespace

ubx_controller::ubx_controller(const config::controller_config& config, gnss_transport& transport) noexcept
    : config_(config)
    , transport_(transport)
{
}

castle::status ubx_controller::init() noexcept
{
    if (!handler_type::initialized())
    {
        log::error(tag, "event handler thread failed to start");
        return castle::status::system_call_error;
    }
    handler_type::set_thread_name("gnss_ctrl");
    // Built here (not in the constructor) so host overrides of the timings are honoured.
    castle::status result = sequence_.add_delay(config_.settle_delay);
    if (!config_.force_write)
    {
        result = (result == castle::status::ok) ? sequence_.add_call([this]() noexcept { step_request_values(); })
                                                : result;
        result = (result == castle::status::ok) ? sequence_.add_delay(config_.response_timeout) : result;
    }
    result = (result == castle::status::ok) ? sequence_.add_call([this]() noexcept { step_apply_differences(); }) : result;
    result = (result == castle::status::ok) ? sequence_.add_delay(config_.ack_timeout) : result;
    result = (result == castle::status::ok) ? sequence_.add_call([this]() noexcept { step_verify(); }) : result;
    if (result != castle::status::ok)
    {
        log::error(tag, "cannot build the synchronization sequence: ", log::to_string(result));
        return result;
    }
    if (!config_.sync_enabled || config_.config_file.empty())
    {
        log::info(tag, "receiver configuration synchronization disabled");
    }
    else
    {
        log::info(tag, "desired configuration file ", config_.config_file, ", VALSET layers ",
                  log::hex(config_.valset_layers), ", retry ", config_.retry_delay.count(), " ms",
                  config_.force_write ? ", forced write (no CFG-VALGET)" : "");
    }
    static_cast<void>(lifecycle_.activate());
    return castle::status::ok;
}

void ubx_controller::update(gnss::milliseconds delta) noexcept
{
    if (!running_.load(castle::memory_order_acquire))
    {
        return;
    }
    pending_elapsed_ms_.fetch_add(delta.count(), castle::memory_order_acq_rel);
    if (advance_posted_.exchange(true, castle::memory_order_acq_rel))
    {
        return;   // an advance is already queued; it will consume the accumulated time
    }
    if (handler_type::post_event([this]() noexcept { advance(); }) != castle::status::ok)
    {
        advance_posted_.store(false, castle::memory_order_release);
    }
}

castle::status ubx_controller::suspend() noexcept
{
    if (!lifecycle_.suspend())
    {
        return castle::status::ok;
    }
    static_cast<void>(handler_type::post_event([this]() noexcept { abort_sync(); }));
    return castle::status::ok;
}

castle::status ubx_controller::resume() noexcept
{
    // The HAL restarts the synchronization once the ports are back.
    static_cast<void>(lifecycle_.resume());
    return castle::status::ok;
}

castle::status ubx_controller::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    running_.store(false, castle::memory_order_release);
    // Joins the controller thread; pending (including delayed retry) events are discarded.
    return handler_type::shutdown();
}

castle::status ubx_controller::start_config_sync() noexcept
{
    return handler_type::post_event([this]() noexcept
    {
        ++sync_epoch_;
        begin_sync();
    });
}

castle::status ubx_controller::cancel_config_sync(gnss::milliseconds timeout) noexcept
{
    const uint32_t ticket = cancel_req_.fetch_add(1U, castle::memory_order_acq_rel) + 1U;
    const castle::status posted = handler_type::post_event([this, ticket]() noexcept
    {
        abort_sync();
        cancel_done_.store(ticket, castle::memory_order_release);
    });
    if (posted != castle::status::ok)
    {
        return posted;
    }
    const bool done = sync::wait_until([this, ticket]() noexcept
    {
        return cancel_done_.load(castle::memory_order_acquire) >= ticket;
    }, timeout);
    return done ? castle::status::ok : castle::status::time_out;
}

castle::status ubx_controller::restart_receiver(restart_kind kind) noexcept
{
    return handler_type::post_event([this, kind]() noexcept { send_restart(kind); });
}

castle::status ubx_controller::query_datum() noexcept
{
    return handler_type::post_event([this]() noexcept { send_datum_poll(); });
}

castle::status ubx_controller::send_dead_reckoning_input(const data::dead_reckoning_input& input) noexcept
{
    if (!lifecycle_.is_active())
    {
        return castle::status::invalid_state;
    }
    send_esf_meas(input);
    return castle::status::ok;
}

void ubx_controller::on_acknowledge(uint8_t acked_class, uint8_t acked_id, bool accepted) noexcept
{
    static_cast<void>(handler_type::post_event([this, acked_class, acked_id, accepted]() noexcept
    {
        handle_acknowledge(acked_class, acked_id, accepted);
    }));
}

void ubx_controller::on_valget(const valget_response& response) noexcept
{
    // Single writer: the control-port receiver thread.
    static_cast<void>(valget_mailbox_.publish(response));
}

data::sync_state ubx_controller::sync_state() const noexcept
{
    return static_cast<data::sync_state>(state_.load(castle::memory_order_acquire));
}

uint32_t ubx_controller::sync_attempts() const noexcept
{
    return attempts_.load(castle::memory_order_relaxed);
}

uint16_t ubx_controller::config_items() const noexcept
{
    return items_.load(castle::memory_order_relaxed);
}

uint16_t ubx_controller::config_items_changed() const noexcept
{
    return items_changed_.load(castle::memory_order_relaxed);
}

void ubx_controller::begin_sync() noexcept
{
    if (!lifecycle_.is_active())
    {
        return;
    }
    if (!config_.sync_enabled || config_.config_file.empty())
    {
        set_state(data::sync_state::idle);
        return;
    }
    if (transport_.replaying())
    {
        // A recording cannot be configured; the replayed stream already reflects a configuration.
        log::info(tag, "replay input: receiver configuration synchronization skipped");
        set_state(data::sync_state::idle);
        return;
    }
    if (sequence_.is_running())
    {
        log::debug(tag, "synchronization already in progress");
        return;
    }
    const uint32_t attempt = attempts_.fetch_add(1U, castle::memory_order_relaxed) + 1U;
    set_state(data::sync_state::loading);
    if (ubx_config_file::load(config_.config_file.c_str(), desired_) != castle::status::ok)
    {
        log::error(tag, "attempt ", attempt, ": cannot load ", config_.config_file);
        set_state(data::sync_state::failed);
        schedule_retry();
        return;
    }
    items_.store(static_cast<uint16_t>(desired_.size()), castle::memory_order_relaxed);
    if (desired_.empty())
    {
        log::info(tag, "nothing to synchronize");
        set_state(data::sync_state::synced);
        return;
    }
    chunk_count_ = (desired_.size() + chunk_size - 1U) / chunk_size;
    chunk_index_ = 0U;
    total_changed_ = 0U;
    log::info(tag, "attempt ", attempt, ": synchronizing ", desired_.size(), " keys in ", chunk_count_,
              " transaction(s)");
    if (config_.poll_version)
    {
        send_version_poll();
    }
    start_chunk();
}

void ubx_controller::start_chunk() noexcept
{
    failed_ = false;
    valset_sent_ = false;
    chunk_changed_ = 0U;
    pending_ = pending_request{};
    pending_elapsed_ms_.store(0, castle::memory_order_release);
    if (sequence_.start() != castle::status::ok)
    {
        fail("sequence start");
        set_state(data::sync_state::failed);
        schedule_retry();
        return;
    }
    set_state(data::sync_state::reading);
    running_.store(true, castle::memory_order_release);
}

void ubx_controller::advance() noexcept
{
    advance_posted_.store(false, castle::memory_order_release);
    const int64_t elapsed = pending_elapsed_ms_.exchange(0, castle::memory_order_acq_rel);
    if (!sequence_.is_running())
    {
        return;
    }
    if (sequence_.update(gnss::milliseconds(elapsed)) == castle::patterns::action_sequence_state::completed)
    {
        finish_chunk();
    }
}

void ubx_controller::finish_chunk() noexcept
{
    running_.store(false, castle::memory_order_release);
    if (failed_)
    {
        set_state(data::sync_state::failed);
        schedule_retry();
        return;
    }
    total_changed_ = static_cast<uint16_t>(total_changed_ + chunk_changed_);
    ++chunk_index_;
    if (chunk_index_ < chunk_count_)
    {
        start_chunk();
        return;
    }
    items_changed_.store(total_changed_, castle::memory_order_relaxed);
    set_state(data::sync_state::synced);
    log::info(tag, "configuration synchronized: ", total_changed_, " of ", desired_.size(), " keys updated");
}

void ubx_controller::abort_sync() noexcept
{
    ++sync_epoch_;
    running_.store(false, castle::memory_order_release);
    if (sequence_.is_running())
    {
        static_cast<void>(sequence_.reset());
        log::info(tag, "synchronization aborted");
    }
    set_state(data::sync_state::idle);
}

void ubx_controller::schedule_retry() noexcept
{
    if (!lifecycle_.is_active() || transport_.replaying())
    {
        return;
    }
    const uint32_t epoch = sync_epoch_;
    log::warning(tag, "retrying synchronization in ", config_.retry_delay.count(), " ms");
    const castle::status posted = handler_type::post_delayed_event(
        static_cast<uint64_t>(config_.retry_delay.count()), [this, epoch]() noexcept
        {
            if (epoch == sync_epoch_)
            {
                begin_sync();
            }
        });
    if (posted != castle::status::ok)
    {
        log::error(tag, "cannot schedule retry: ", log::to_string(posted));
    }
}

void ubx_controller::step_request_values() noexcept
{
    if (failed_)
    {
        return;
    }
    if (!transport_.is_open(control_port))
    {
        fail("control port is not open");
        return;
    }
    ubx::messages::cfg_valget_poll<> poll{};
    poll.layer = ubx::config::UBX_CFG_VALGET_LAYER_RAM;
    for (castle::size_type i = chunk_begin(); i < chunk_end(); ++i)
    {
        static_cast<void>(poll.keys.push_back(desired_[i].key_id));
    }
    valget_generation_ = valget_mailbox_.get_snapshot().generation();
    pending_ = pending_request{ubx::UBX_CLASS_CFG, ubx::UBX_ID_CFG_VALGET, ack_result::none};
    const castle::status sent = send(poll);
    if (sent != castle::status::ok)
    {
        log::error(tag, "CFG-VALGET write failed: ", log::to_string(sent));
        fail("CFG-VALGET write");
        return;
    }
    log::info(tag, "CFG-VALGET ", poll.keys.size(), " keys (transaction ", chunk_index_ + 1U, "/", chunk_count_, ")");
}

void ubx_controller::step_apply_differences() noexcept
{
    if (failed_)
    {
        return;
    }
    ubx::messages::cfg_valset<> update{};
    update.layers = config_.valset_layers;
    if (config_.force_write)
    {
        if (!transport_.is_open(control_port))
        {
            fail("control port is not open");
            return;
        }
        set_state(data::sync_state::writing);
        for (castle::size_type i = chunk_begin(); i < chunk_end(); ++i)
        {
            static_cast<void>(update.entries.push_back(desired_[i]));
        }
    }
    else if (!collect_differences(update))
    {
        return;
    }
    chunk_changed_ = static_cast<uint16_t>(update.entries.size());
    if (update.entries.empty())
    {
        return;
    }
    pending_ = pending_request{ubx::UBX_CLASS_CFG, ubx::UBX_ID_CFG_VALSET, ack_result::none};
    const castle::status sent = send(update);
    if (sent != castle::status::ok)
    {
        log::error(tag, "CFG-VALSET write failed: ", log::to_string(sent));
        fail("CFG-VALSET write");
        return;
    }
    valset_sent_ = true;
    log::info(tag, "CFG-VALSET ", update.entries.size(), " of ", chunk_end() - chunk_begin(), " keys");
}

bool ubx_controller::collect_differences(ubx::messages::cfg_valset<>& update) noexcept
{
    if (pending_.result == ack_result::rejected)
    {
        fail("CFG-VALGET rejected by the receiver (unknown key in request?)");
        return false;
    }
    const castle_ext::data::snapshot<valget_response> response = valget_mailbox_.get_snapshot();
    if (response.generation() == valget_generation_)
    {
        fail("no CFG-VALGET response (receiver silent on UBX: baud rate, TX line or UART input protocol)");
        return false;
    }

    set_state(data::sync_state::writing);
    const uint32_t host_baud = transport_.active_baud(control_port);
    bool baud_kept = false;
    for (castle::size_type i = chunk_begin(); i < chunk_end(); ++i)
    {
        const ubx_config_file::entry& desired = desired_[i];
        const ubx::messages::cfg_valget_entry* current = find_entry(*response, desired.key_id);
        if (current == nullptr)
        {
            log::warning(tag, "key ", log::hex(desired.key_id, 4U), " ", key_name(desired.key_id),
                         " missing from the response, writing it");
            static_cast<void>(update.entries.push_back(desired));
            continue;
        }
        const uint64_t current_raw = ubx_config_file::mask_to_width(desired.key_id, current->value);
        if (current_raw == desired.value.raw)
        {
            continue;
        }
        if ((desired.key_id == control_uart_baud_key) && (current_raw != host_baud) && (desired.value.raw == host_baud))
        {
            log::warning(tag, "keeping ", key_name(desired.key_id), " at ", current_raw, " (desired ",
                         desired.value.raw, "): the receiver answers at this rate while the host port is set to ",
                         host_baud, " baud, so the host UART clock is off-nominal and a change would break the link");
            baud_kept = true;
            continue;
        }
        log::info(tag, "key ", log::hex(desired.key_id, 4U), " ", key_name(desired.key_id), " current ",
                  current_raw, " desired ", desired.value.raw);
        static_cast<void>(update.entries.push_back(desired));
    }
    if (update.entries.empty())
    {
        log::info(tag, "all ", chunk_end() - chunk_begin(), " keys already match",
                  baud_kept ? " (UART baud rate kept)" : "");
    }
    return true;
}

void ubx_controller::step_verify() noexcept
{
    if (failed_ || !valset_sent_)
    {
        return;
    }
    if (pending_.result == ack_result::accepted)
    {
        log::info(tag, "CFG-VALSET acknowledged");
        return;
    }
    fail((pending_.result == ack_result::rejected) ? "CFG-VALSET rejected by the receiver"
                                                   : "CFG-VALSET not acknowledged");
}

void ubx_controller::fail(const char* reason) noexcept
{
    failed_ = true;
    log::error(tag, "synchronization step failed: ", reason);
}

void ubx_controller::handle_acknowledge(uint8_t acked_class, uint8_t acked_id, bool accepted) noexcept
{
    if ((pending_.msg_class == acked_class) && (pending_.msg_id == acked_id) && (pending_.result == ack_result::none))
    {
        pending_.result = accepted ? ack_result::accepted : ack_result::rejected;
    }
    log::debug(tag, accepted ? "ACK " : "NAK ", log::hex(acked_class), "/", log::hex(acked_id));
}

void ubx_controller::send_restart(restart_kind kind) noexcept
{
    ubx::messages::cfg_rst message{};
    const char* name = "cold";
    switch (kind)
    {
        case restart_kind::hot:
        {
            message = ubx::messages::cfg_rst::hot_start();
            name = "hot";
            break;
        }
        case restart_kind::warm:
        {
            message = ubx::messages::cfg_rst::warm_start();
            name = "warm";
            break;
        }
        case restart_kind::cold:
        {
            message = ubx::messages::cfg_rst::cold_start();
            break;
        }
    }
    // A reset drops the RAM configuration; any running synchronization is obsolete.
    abort_sync();
    const castle::status sent = send(message);
    if (sent == castle::status::ok)
    {
        log::info(tag, "CFG-RST ", name, " start sent");
    }
    else
    {
        log::error(tag, "CFG-RST ", name, " start write failed: ", log::to_string(sent));
    }
}

void ubx_controller::send_version_poll() noexcept
{
    castle::size_type written = 0U;
    const castle::status encoded = ubx::encode_frame(ubx::UBX_CLASS_MON, ubx::UBX_ID_MON_VER,
                                                     castle::dsa::array_view<const uint8_t>(),
                                                     frame_.data(), frame_.size(), written);
    if (encoded == castle::status::ok)
    {
        static_cast<void>(send_frame(written));
    }
}

void ubx_controller::send_datum_poll() noexcept
{
    if (!lifecycle_.is_active() || transport_.replaying() || !transport_.is_open(control_port))
    {
        return;
    }
    ubx::messages::cfg_valget_poll<> poll{};
    poll.layer = ubx::config::UBX_CFG_VALGET_LAYER_RAM;
    static_cast<void>(poll.keys.push_back(cfg_navspg_usrdat_key));
    static_cast<void>(poll.keys.push_back(cfg_navspg_usrdat_maja_key));
    static_cast<void>(poll.keys.push_back(cfg_navspg_usrdat_flat_key));
    static_cast<void>(send(poll));
}

void ubx_controller::send_esf_meas(const data::dead_reckoning_input& input) noexcept
{
    if (transport_.replaying() || !transport_.is_open(control_port))
    {
        return;
    }
    ubx::messages::esf_meas<> message{};
    message.time_tag = input.time_tag.count();
    message.flags = input.flags;
    if (input.calibrated_time_tag_valid)
    {
        message.flags = static_cast<uint16_t>(message.flags | ubx::messages::esf_meas<>::FLAGS_CALIB_TTAG_VALID);
        message.calib_ttag = input.calibrated_time_tag.count();
    }
    message.id = input.provider_id;
    for (const data::dr_sensor_measurement& sensor : input.sensors)
    {
        ubx::messages::esf_meas_datum datum{};
        datum.data_type = sensor.type;
        datum.data_value = encode_esf_sensor_value(sensor, input.wheeltick_dir_backward);
        if (message.data.push_back(datum) != castle::status::ok)
        {
            break;
        }
    }
    castle::size_type written = 0U;
    castle::dsa::array<uint8_t, 256U> esf_frame{};
    if (ubx::encode_message(message, esf_frame.data(), esf_frame.size(), written) == castle::status::ok)
    {
        static_cast<void>(transport_.write(control_port, esf_frame.data(), written));
    }
}

castle::size_type ubx_controller::chunk_begin() const noexcept
{
    return chunk_index_ * chunk_size;
}

castle::size_type ubx_controller::chunk_end() const noexcept
{
    const castle::size_type end = chunk_begin() + chunk_size;
    return (end < desired_.size()) ? end : desired_.size();
}

void ubx_controller::set_state(data::sync_state state) noexcept
{
    state_.store(static_cast<uint8_t>(state), castle::memory_order_release);
}

template <typename Message>
castle::status ubx_controller::send(const Message& message) noexcept
{
    castle::size_type written = 0U;
    const castle::status encoded = ubx::encode_message(message, frame_.data(), frame_.size(), written);
    if (encoded != castle::status::ok)
    {
        return encoded;
    }
    return send_frame(written);
}

castle::status ubx_controller::send_frame(castle::size_type size) noexcept
{
    if (log::enabled(log::level::debug))
    {
        constexpr castle::size_type preview = 24U;
        const castle::size_type count = (size < preview) ? size : preview;
        char text[2U * preview] = {};
        castle::size_type written = 0U;
        static_cast<void>(castle::codecs::hex_encode(frame_.data(), count, text, sizeof(text), written));
        log::debug(tag, "TX port ", control_port, ": ", size, " bytes ", castle::dsa::string_view(text, written),
                   (size > preview) ? "..." : "");
    }
    return transport_.write(control_port, frame_.data(), size);
}

} // namespace hal
} // namespace gnss

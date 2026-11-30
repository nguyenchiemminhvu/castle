/**
 * @file ubx_controller.hpp
 * @brief Control plane of the receiver: configuration synchronization and restart commands.
 *
 * Owns a Castle event_handler thread; every state change happens on that thread, so the
 * controller needs no locks. Inputs arrive from three contexts:
 * - commands (start_config_sync, restart) from any thread are posted to the controller thread;
 * - ACK/NAK and CFG-VALGET responses from the control-port receiver thread (ACKs are posted,
 *   VALGET responses are handed over through a lock-free castle_ext::data::data_slot mailbox);
 * - time from the tick thread (update(delta)), coalesced into one pending advance event.
 *
 * Configuration synchronization is a castle::patterns::action_sequence per chunk of at most 64
 * keys: settle delay, CFG-VALGET, response window, diff + CFG-VALSET of the differing keys only,
 * acknowledgement window, verify. A failed attempt is retried by posting a delayed event.
 */
#ifndef GNSS_HAL_UBX_CONTROLLER_HPP
#define GNSS_HAL_UBX_CONTROLLER_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"
#include "gnss/data/types.hpp"
#include "gnss/ubx_hal/gnss_transport.hpp"
#include "gnss/ubx_hal/ubx_config_file.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/patterns/action_sequence.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/data/data_slot.hpp"
#include "castle_ext/protocols/ubx/messages/cfg_valget.hpp"
#include "castle_ext/protocols/ubx/messages/cfg_valset.hpp"
#include "castle_ext/protocols/ubx/ubx.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

enum class restart_kind : uint8_t
{
    hot,
    warm,
    cold
};

class ubx_controller final : public core::component<ubx_controller>,
                             private castle::events::event_handler<16U>
{
    using handler_type = castle::events::event_handler<16U>;

public:
    using valget_response = castle::protocols::ubx::messages::cfg_valget<>;

    ubx_controller(const config::controller_config& config, gnss_transport& transport) noexcept;

    castle::status init() noexcept;
    void update(gnss::milliseconds delta) noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Starts (or restarts after a failure) the configuration synchronization. */
    castle::status start_config_sync() noexcept;

    /** @brief Synchronously aborts any active or delayed configuration synchronization. */
    castle::status cancel_config_sync(gnss::milliseconds timeout = gnss::milliseconds(1000)) noexcept;
    /** @brief Sends UBX-CFG-RST with the BBR mask of a hot, warm or cold start. */
    castle::status restart_receiver(restart_kind kind) noexcept;

    /** @brief Polls CFG-NAVSPG-USRDAT keys via UBX-CFG-VALGET so ubx_stream publishes datum_info. */
    castle::status query_datum() noexcept;

    /** @brief Encodes and sends external sensor measurements as UBX-ESF-MEAS on the control port. */
    castle::status send_dead_reckoning_input(const data::dead_reckoning_input& input) noexcept;

    /** @brief Control-port stream input: UBX-ACK-ACK / UBX-ACK-NAK. */
    void on_acknowledge(uint8_t acked_class, uint8_t acked_id, bool accepted) noexcept;

    /** @brief Control-port stream input: UBX-CFG-VALGET response. */
    void on_valget(const valget_response& response) noexcept;

    data::sync_state sync_state() const noexcept;
    uint32_t sync_attempts() const noexcept;
    uint16_t config_items() const noexcept;
    uint16_t config_items_changed() const noexcept;

private:
    enum class ack_result : uint8_t
    {
        none,
        accepted,
        rejected
    };

    struct pending_request
    {
        uint8_t msg_class = 0U;
        uint8_t msg_id = 0U;
        ack_result result = ack_result::none;
    };

    void begin_sync() noexcept;
    void start_chunk() noexcept;
    void advance() noexcept;
    void finish_chunk() noexcept;
    void abort_sync() noexcept;
    void schedule_retry() noexcept;
    void step_request_values() noexcept;
    void step_apply_differences() noexcept;
    /** @brief Diff of the CFG-VALGET response against the file; false (after fail()) on error. */
    bool collect_differences(castle::protocols::ubx::messages::cfg_valset<>& update) noexcept;
    void step_verify() noexcept;
    void fail(const char* reason) noexcept;
    void handle_acknowledge(uint8_t acked_class, uint8_t acked_id, bool accepted) noexcept;
    void send_restart(restart_kind kind) noexcept;
    void send_version_poll() noexcept;
    void send_datum_poll() noexcept;
    void send_esf_meas(const data::dead_reckoning_input& input) noexcept;
    castle::size_type chunk_begin() const noexcept;
    castle::size_type chunk_end() const noexcept;
    void set_state(data::sync_state state) noexcept;

    template <typename Message>
    castle::status send(const Message& message) noexcept;
    castle::status send_frame(castle::size_type size) noexcept;

    const config::controller_config& config_;
    gnss_transport& transport_;

    // Controller-thread state.
    castle::patterns::action_sequence<6U> sequence_{};
    ubx_config_file::entries desired_{};
    castle::size_type chunk_index_ = 0U;
    castle::size_type chunk_count_ = 0U;
    uint32_t valget_generation_ = 0U;
    pending_request pending_{};
    bool valset_sent_ = false;
    bool failed_ = false;
    uint16_t chunk_changed_ = 0U;
    uint16_t total_changed_ = 0U;
    uint32_t sync_epoch_ = 0U;
    castle::dsa::array<uint8_t, 1024U> frame_{};

    // Cross-thread state.
    castle_ext::data::data_slot<valget_response, 1U> valget_mailbox_{};
    castle::atomic<bool> running_{false};
    castle::atomic<bool> advance_posted_{false};
    castle::atomic<int64_t> pending_elapsed_ms_{0};
    castle::atomic<uint8_t> state_{static_cast<uint8_t>(data::sync_state::idle)};
    castle::atomic<uint32_t> attempts_{0U};
    castle::atomic<uint16_t> items_{0U};
    castle::atomic<uint16_t> items_changed_{0U};
    castle::atomic<uint32_t> cancel_req_{0U};
    castle::atomic<uint32_t> cancel_done_{0U};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_UBX_CONTROLLER_HPP

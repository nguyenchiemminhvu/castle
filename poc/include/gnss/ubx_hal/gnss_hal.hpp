/**
 * @file gnss_hal.hpp
 * @brief Hardware adaptation layer orchestrator for u-blox receivers.
 *
 * Owns (object-graph `owns<>`) the controller, both port receivers and the reset line, and:
 * - kicks the boot-time configuration synchronization;
 * - executes recovery requests as castle::patterns::action_sequence chains driven by the tick:
 *   L1 reopen transport; L2 CFG-RST cold start, boot settle, re-sync;
 *   L3 RESET_N assert, pulse delay, release, boot settle, reopen, re-sync;
 * - publishes `data::hal_status` (single writer: the tick thread).
 *
 * request_recovery() is thread-safe and lock-free; everything else in the recovery path runs on
 * the tick thread, so no step can block a receiver or a feature thread.
 */
#ifndef GNSS_HAL_GNSS_HAL_HPP
#define GNSS_HAL_GNSS_HAL_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"
#include "gnss/data/store.hpp"
#include "gnss/ubx_hal/gnss_transport.hpp"
#include "gnss/ubx_hal/port_receiver.hpp"
#include "gnss/ubx_hal/recorder.hpp"
#include "gnss/ubx_hal/reset_line.hpp"
#include "gnss/ubx_hal/ubx_controller.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/patterns/action_sequence.hpp"
#include "castle/sync/atomic.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

class gnss_hal final : public core::component<gnss_hal>
{
public:
    gnss_hal(const config::recovery_config& config,
             data::store& store,
             gnss_transport& transport,
             recorder& record,
             ubx_controller& controller,
             port_receiver<0U>& main_port,
             port_receiver<1U>& aux_port,
             reset_line& reset) noexcept;

    castle::status init() noexcept;
    void update(milliseconds delta) noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /**
     * @brief Requests a recovery action (any thread). A request while another action runs is
     *        kept (highest level wins) and starts when the current one completes.
     */
    castle::status request_recovery(recovery_level level) noexcept;

    /** @brief Restart commands for external clients (IPC); executed by the controller thread. */
    castle::status restart_receiver(restart_kind kind) noexcept;

    /** @brief Polls receiver reference ellipsoid datum (CFG-NAVSPG-USRDAT -> data::datum_info). */
    castle::status query_datum() noexcept;

    /** @brief Publishes and transmits external sensor measurements (UBX-ESF-MEAS). */
    castle::status submit_dead_reckoning_input(const data::dead_reckoning_input& input) noexcept;

    /**
     * @brief Record mode at run time: writes raw UART bytes to `<prefix>.port<N>.rec` without
     *        interrupting active UART reception. The overload with no prefix uses the build-time
     *        `GNSS_CFG_RECORD_PREFIX` (`transport_config::record_prefix`).
     */
    castle::status enable_recording() noexcept;
    castle::status enable_recording(const config::path_string& prefix) noexcept;
    castle::status disable_recording() noexcept;
    bool recording() const noexcept;

    /** @brief Compatibility aliases for runtime recording control. */
    castle::status start_recording() noexcept;
    castle::status start_recording(const config::path_string& prefix) noexcept;
    castle::status stop_recording() noexcept;

    /**
     * @brief Replay mode at run time: gracefully stops recording, config sync, recovery, and UART
     *        receive loops, closes hardware UART ports, and restarts receivers in replay mode.
     *        `disable_replay()` gracefully stops replay and resumes live hardware UART reception.
     */
    castle::status enable_replay() noexcept;
    castle::status enable_replay(const config::path_string& prefix,
                                 uint32_t bytes_per_second = 0U,
                                 bool loop = false) noexcept;
    castle::status disable_replay() noexcept;
    bool replaying() const noexcept;
private:
    void start_recovery(recovery_level level) noexcept;
    void complete_recovery() noexcept;
    void reopen_ports() noexcept;
    void publish_status() noexcept;

    const config::recovery_config& config_;
    data::store& store_;
    gnss_transport& transport_;
    recorder& recorder_;
    ubx_controller& controller_;
    port_receiver<0U>& main_port_;
    port_receiver<1U>& aux_port_;
    reset_line& reset_;

    // Tick-thread state.
    castle::patterns::action_sequence<8U> recovery_{};
    recovery_level running_level_ = recovery_level::none;
    milliseconds status_elapsed_{0};

    // Cross-thread state.
    sync::mutex mode_lock_{};
    castle::atomic<uint8_t> pending_level_{0U};
    castle::atomic<bool> cancel_requested_{false};
    castle::atomic<bool> recovery_active_{false};
    castle::atomic<uint8_t> last_level_{0U};
    castle::atomic<uint32_t> mode_generation_{0U};
    castle::dsa::array<castle::atomic<uint32_t>, 4U> recovery_count_{};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_GNSS_HAL_HPP

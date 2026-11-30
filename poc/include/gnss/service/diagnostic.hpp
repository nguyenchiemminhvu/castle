/**
 * @file diagnostic.hpp
 * @brief Health monitoring and recovery escalation (castle_ext::diag::diagnostic_manager).
 *
 * Inputs (feature thread): `location` (time of the last PVT update, including no-fix PVT) and
 * `hal_status` (time of the last received byte on any port). Every `evaluate_period` the tick
 * posts an evaluation:
 *
 *   silent   = now - max(baseline, last byte)
 *   no_pvt   = now - max(baseline, last PVT update)
 *   stalled  = max(silent, no_pvt)
 *
 *   rule                           condition                 recovery (via worker_pool -> HAL)
 *   no_data      (DTC event)       silent  >= level1_after   -
 *   no_pvt       (DTC event)       no_pvt  >= level1_after   -
 *   recovery_l1  (group)           any_of(no_data, no_pvt)   L1 reopen transport
 *   recovery_l2  (event)           stalled >= level2_after   L2 cold start
 *   recovery_l3  (event)           stalled >= level3_after   L3 RESET_N pulse, only once a valid
 *                                  and receiver_seen         UBX frame arrived since start
 * Each recovery fires once per episode and re-arms when the condition clears. After L3 the
 * baseline moves to "now", so a persisting stall restarts the L1/L2/L3 escalation from zero.
 * Boot rule: until the receiver has delivered one valid UBX frame, RESET_N is never pulsed (a
 * link that never came up is a configuration problem a reset does not fix).
 */
#ifndef GNSS_SERVICE_DIAGNOSTIC_HPP
#define GNSS_SERVICE_DIAGNOSTIC_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/ubx_hal/gnss_hal.hpp"
#include "gnss/platform/worker_pool.hpp"
#include "gnss/service/feature.hpp"

#include "castle_ext/diag/diagnostic_manager.hpp"

namespace gnss
{
namespace service
{

class diagnostic final : public feature<diagnostic, 16U>
{
    friend class feature<diagnostic, 16U>;

public:
    diagnostic(const config::diagnostic_config& config,
               data::store& store,
               platform::worker_pool& workers,
               hal::gnss_hal& hal) noexcept;

    castle::status init() noexcept;

    /** @brief Tick thread: schedules an evaluation every `evaluate_period`. */
    void update(gnss::time_point now) noexcept;

private:
    struct no_data_tag
    {
    };
    struct no_pvt_tag
    {
    };
    struct recovery_l1_tag
    {
    };
    struct recovery_l2_tag
    {
    };
    struct recovery_l3_tag
    {
    };

    using manager_type = castle::diag::diagnostic_manager<
        castle::diag::diagnostic_event<no_data_tag, castle::diag::immediate>,
        castle::diag::diagnostic_event<no_pvt_tag, castle::diag::immediate>,
        castle::diag::diagnostic_event<recovery_l2_tag, castle::diag::immediate>,
        castle::diag::diagnostic_event<recovery_l3_tag, castle::diag::immediate>,
        castle::diag::diagnostic_group<recovery_l1_tag,
                                       castle::diag::any_of<castle::diag::active<no_data_tag>,
                                                            castle::diag::active<no_pvt_tag>>>>;

    /** @brief Recovery slot handed to the manager (non-owning callable, lives in this object). */
    struct recovery_action
    {
        diagnostic* owner;
        recovery_level level;

        void operator()() noexcept
        {
            owner->dispatch_recovery(level);
        }
    };

    void on_updates(const update_set& changes) noexcept;
    void on_suspend() noexcept;
    void on_resume() noexcept;
    void evaluate(gnss::time_point now) noexcept;
    void dispatch_recovery(recovery_level level) noexcept;
    void publish_status(gnss::milliseconds now) noexcept;

    const config::diagnostic_config& config_;
    platform::worker_pool& workers_;
    hal::gnss_hal& hal_;

    // Feature-thread state.
    manager_type manager_{};
    recovery_action level1_{this, recovery_level::reopen_transport};
    recovery_action level2_{this, recovery_level::cold_start};
    recovery_action level3_{this, recovery_level::hardware_reset};
    gnss::milliseconds baseline_{0};
    gnss::milliseconds last_rx_{0};
    gnss::milliseconds last_pvt_{0};
    gnss::milliseconds stalled_for_{0};
    gnss::milliseconds last_publish_{0};
    uint32_t last_mode_generation_ = 0U;
    bool replaying_ = false;
    bool replay_finished_ = false;
    bool receiver_seen_ = false;    // a valid UBX frame arrived since start (ends the boot phase)
    bool reset_hold_logged_ = false;
    data::diagnostic_status status_{};

    // Tick-thread state.
    gnss::milliseconds next_evaluation_{0};
};

} // namespace service
} // namespace gnss

#endif // GNSS_SERVICE_DIAGNOSTIC_HPP

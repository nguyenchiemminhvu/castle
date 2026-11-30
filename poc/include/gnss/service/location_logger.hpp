/**
 * @file location_logger.hpp
 * @brief Feature subscribing to every central data-store slot and logging all structs and fields.
 *
 * Runs on its own thread so console latency (often a slow serial console on targets) never
 * reaches the UART receive threads. Logs every published data-pool struct and its constituent
 * fields (leaving PVT position/kinematic fields empty when no fix is available, and throttling
 * the 200 ms hal_status heartbeat to transitions and 5 s intervals).
 */
#ifndef GNSS_SERVICE_LOCATION_LOGGER_HPP
#define GNSS_SERVICE_LOCATION_LOGGER_HPP

#include "gnss/service/feature.hpp"

namespace gnss
{
namespace service
{

class location_logger final : public feature<location_logger, 16U>
{
    friend class feature<location_logger, 16U>;

public:
    explicit location_logger(data::store& store) noexcept;

    castle::status init() noexcept;

private:
    void on_updates(const update_set& changes) noexcept;
    void on_location_updated(port_index port_idx) noexcept;
    void on_satellites_updated(port_index port_idx) noexcept;
    void on_dop_updated(port_index port_idx) noexcept;
    void on_timing_updated(port_index port_idx) noexcept;
    void on_attitude_updated(port_index port_idx) noexcept;
    void on_dead_reckoning_updated(port_index port_idx) noexcept;
    void on_dead_reckoning_input_updated(port_index port_idx) noexcept;
    void on_raw_measurements_updated(port_index port_idx) noexcept;
    void on_rxm_tm_updated(port_index port_idx) noexcept;
    void on_monitor_updated(port_index port_idx) noexcept;
    void on_security_updated(port_index port_idx) noexcept;
    void on_datum_info_updated() noexcept;
    void on_nmea_data_updated(port_index port_idx) noexcept;
    void on_hal_status_updated() noexcept;
    void on_receiver_info_updated() noexcept;
    void on_diagnostic_status_updated() noexcept;

    gnss::milliseconds last_summary_{0};
    data::sync_state last_sync_ = data::sync_state::idle;
    recovery_level last_recovery_ = recovery_level::none;
    bool last_recovery_active_ = false;
    bool last_recording_ = false;
    bool last_replaying_ = false;
    bool hal_logged_ = false;
};

} // namespace service
} // namespace gnss

#endif // GNSS_SERVICE_LOCATION_LOGGER_HPP

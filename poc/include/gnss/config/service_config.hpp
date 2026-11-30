/**
 * @file service_config.hpp
 * @brief Configuration nodes of the service graph (one plain struct per consumer).
 *
 * Every struct is default-constructed by the object graph with production defaults and is
 * handed to its component as `const&` (`init_with<>`). Components keep the reference, so the
 * host may override fields after constructing the service and before calling start().
 * Strings are owned fixed-capacity buffers because Castle's UART and GPIO configs borrow paths.
 */
#ifndef GNSS_CONFIG_SERVICE_CONFIG_HPP
#define GNSS_CONFIG_SERVICE_CONFIG_HPP

#include "gnss/common/types.hpp"
#include "gnss/config/build_config.hpp"

#include "castle/dsa/array.hpp"
#include "castle/dsa/string.hpp"
#include "castle/dsa/string_view.hpp"
#include "castle/units/angle.hpp"
#include "castle/units/distance.hpp"
#include "castle_ext/protocols/ubx/ubx_config.hpp"
#include <stdint.h>

namespace gnss
{
namespace config
{

using path_string = castle::dsa::string<128U>;

namespace detail
{

inline void assign_default_path(path_string& target, const char* text) noexcept
{
    if ((text == nullptr) || (text[0U] == '\0')
        || (castle::dsa::string_view(text) == castle::dsa::string_view("none")))
    {
        target.clear();
        return;
    }
    static_cast<void>(target.assign(text));
}

} // namespace detail

/** @brief One receiver UART. An empty device path disables the port. */
struct port_config
{
    path_string device{};
    uint32_t baud_rate = 115200U;
};

/** @brief gnss_trans_config: UART endpoints of the receiver. Port 0 is the control port. */
struct transport_config
{
    transport_config() noexcept
    {
        detail::assign_default_path(ports[0U].device, GNSS_CFG_UART0_DEVICE);
        ports[0U].baud_rate = static_cast<uint32_t>(GNSS_CFG_UART0_BAUD);
        detail::assign_default_path(ports[1U].device, GNSS_CFG_UART1_DEVICE);
        ports[1U].baud_rate = static_cast<uint32_t>(GNSS_CFG_UART1_BAUD);
        detail::assign_default_path(record_prefix, GNSS_CFG_RECORD_PREFIX);
        detail::assign_default_path(replay_prefix, GNSS_CFG_REPLAY_PREFIX);
    }

    castle::dsa::array<port_config, max_ports> ports{};
    milliseconds write_timeout{200};                 /**< Bound for one command write on a non-blocking UART. */
    milliseconds reopen_backoff{1000};               /**< Delay between failed open attempts of a port. */
    milliseconds poll_timeout{100};                  /**< Receive-loop wake-up period (stop/suspend latency). */
    bool auto_baud = (GNSS_CFG_AUTO_BAUD != 0);      /**< Hunt the receiver's baud rate when bytes never parse. */
    milliseconds baud_detect_window{2000};           /**< Window without a valid frame before trying next rate. */
    path_string record_prefix{};                     /**< Default prefix `<prefix>.port<N>.rec` for recording. */
    bool record_on_boot = (GNSS_CFG_RECORD_ON_BOOT != 0); /**< Start recording automatically during init(). */
    path_string replay_prefix{};                     /**< Default prefix `<prefix>.port<N>.rec` for replay. */
    bool replay_on_boot = (GNSS_CFG_REPLAY_ON_BOOT != 0); /**< Start in replay mode automatically during init(). */
    bool replay_loop = (GNSS_CFG_REPLAY_LOOP != 0);  /**< Restart the replay at end of file. */
    uint32_t replay_bytes_per_second = static_cast<uint32_t>(GNSS_CFG_REPLAY_BPS); /**< 0 = max_bandwidth. */
};

/** @brief ubx_controller: boot-time configuration synchronization and chip commands. */
struct controller_config
{
    controller_config() noexcept
    {
        detail::assign_default_path(config_file, GNSS_CFG_UBX_CONFIG_FILE);
    }

    path_string config_file{};
    uint8_t valset_layers = static_cast<uint8_t>(GNSS_CFG_VALSET_LAYERS);
    milliseconds settle_delay{300};       /**< Wait before the first request of an attempt. */
    milliseconds response_timeout{2000};   /**< Window for the CFG-VALGET response. */
    milliseconds ack_timeout{2000};        /**< Window for the CFG-VALSET acknowledgement. */
    milliseconds retry_delay{3000};       /**< Delay before retrying a failed synchronization. */
    bool poll_version = true;             /**< Poll UBX-MON-VER at every synchronization. */
    bool force_write = (GNSS_CFG_FORCE_WRITE != 0);   /**< Skip CFG-VALGET, write every key. */
    bool sync_enabled = (GNSS_CFG_SYNC_ENABLED != 0); /**< False: skip reading config_file and sending UBX config. */
};

/** @brief Recovery actions of the HAL (GPIO reset line and post-reset timings). */
struct recovery_config
{
    recovery_config() noexcept
    {
        detail::assign_default_path(reset_gpio, GNSS_CFG_RESET_GPIO);
    }

    path_string reset_gpio{};
    bool reset_assert_high = (GNSS_CFG_RESET_ASSERT_HIGH != 0); /**< RESET_N default active-low: 0 -> wait -> 1. */
    milliseconds reset_pulse{150};
    milliseconds boot_settle{1000};       /**< Receiver boot time after a reset before talking to it. */
    milliseconds status_period{200};      /**< hal_status publication period. */
};

/** @brief Health monitoring thresholds (no bytes or no PVT update for N seconds). */
struct diagnostic_config
{
    milliseconds level1_after{static_cast<int64_t>(GNSS_CFG_DIAG_L1_SEC) * 1000};
    milliseconds level2_after{static_cast<int64_t>(GNSS_CFG_DIAG_L2_SEC) * 1000};
    milliseconds level3_after{static_cast<int64_t>(GNSS_CFG_DIAG_L3_SEC) * 1000};
    milliseconds evaluate_period{100};
};

/** @brief Waypoint-list recording of pearls. */
struct waypoint_list_config
{
    waypoint_list_config() noexcept
    {
        detail::assign_default_path(persist_file, GNSS_CFG_WAYPOINT_FILE);
    }

    port_index source_port = static_cast<port_index>(GNSS_CFG_WAYPOINT_PORT);
    castle::units::meters<double> min_distance{static_cast<double>(GNSS_CFG_WAYPOINT_DISTANCE_M)};
    castle::units::degrees<double> min_heading_change{0.0};  /**< 0 disables the heading criterion. */
    castle::units::meters<double> min_turn_distance{10.0};   /**< Minimum distance for a heading-change pearl. */
    path_string persist_file{};                               /**< Empty disables persistence. */
    uint32_t persist_period_ticks = 1000U;                    /**< 10 s at a 10 ms tick. */
};

/** @brief Runtime telemetry feature (thread CPU load, PVT jitter t-digest, API/resource top-k). */
struct statistic_config
{
    bool enabled_on_boot = (GNSS_CFG_STATISTIC_ON_BOOT != 0);
    milliseconds report_period{static_cast<int64_t>(GNSS_CFG_STATISTIC_REPORT_MS)};
    milliseconds cpu_sample_period{static_cast<int64_t>(GNSS_CFG_STATISTIC_CPU_PERIOD_MS)};
    milliseconds expected_pvt_period{static_cast<int64_t>(GNSS_CFG_STATISTIC_PVT_PERIOD_MS)};
};

/** @brief WGS-84 to GCJ-02 coordinate shift inside mainland China. */
struct china_config
{
    bool enabled = (GNSS_CFG_CHINA_SHIFT != 0);
};
} // namespace config
} // namespace gnss

#endif // GNSS_CONFIG_SERVICE_CONFIG_HPP

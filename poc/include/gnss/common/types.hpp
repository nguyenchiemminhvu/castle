/**
 * @file types.hpp
 * @brief Vocabulary shared by every location_service component: clock, ports, recovery levels.
 */
#ifndef GNSS_COMMON_TYPES_HPP
#define GNSS_COMMON_TYPES_HPP

#include "castle/chrono/chrono.hpp"
#include "castle/core/types.hpp"

#include <stdint.h>

namespace gnss
{

/** @brief Monotonic clock used for every timestamp and timeout in the service. */
using clock = castle::chrono::steady_clock;
using time_point = clock::time_point;
using milliseconds = castle::chrono::milliseconds;
using seconds = castle::chrono::seconds;

/** @brief Monotonic time since the steady-clock epoch, in milliseconds. */
inline milliseconds monotonic_now() noexcept
{
    return castle::chrono::duration_cast<milliseconds>(clock::now().time_since_epoch());
}

/** @brief Converts a steady-clock time point to monotonic milliseconds. */
inline milliseconds to_milliseconds(time_point point) noexcept
{
    return castle::chrono::duration_cast<milliseconds>(point.time_since_epoch());
}

/** @brief Index of a receiver UART port. */
using port_index = castle::size_type;

/** @brief Number of UART ports a u-blox receiver may expose to the host (one per positioning engine). */
static constexpr castle::size_type max_ports = 2U;

/** @brief The port that controls the receiver: every UBX command is sent through it. */
static constexpr port_index control_port = 0U;

/** @brief Escalating recovery actions executed by the HAL on request of the diagnostic feature. */
enum class recovery_level : uint8_t
{
    none = 0U,
    reopen_transport = 1U, /**< Level 1: close and reopen every UART port. */
    cold_start = 2U,       /**< Level 2: UBX-CFG-RST cold start, then configuration re-sync. */
    hardware_reset = 3U    /**< Level 3: RESET_N pulse via GPIO, then reopen and re-sync. */
};

/** @brief Human-readable recovery level name for logs. */
inline const char* to_string(recovery_level level) noexcept
{
    switch (level)
    {
        case recovery_level::reopen_transport:
        {
            return "L1 reopen transport";
        }
        case recovery_level::cold_start:
        {
            return "L2 cold start";
        }
        case recovery_level::hardware_reset:
        {
            return "L3 hardware reset";
        }
        case recovery_level::none:
        {
            break;
        }
    }
    return "none";
}

} // namespace gnss

#endif // GNSS_COMMON_TYPES_HPP

// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file types.hpp
 * @brief Platform-neutral configuration types and field validators for CASTLE UART I/O.
 *
 * The configuration is a fixed-size POD-style structure with a borrowed path;
 * no OS headers, dynamic strings, exceptions, RTTI, or heap storage are used.
 */
#ifndef CASTLE_EXT_IO_UART_TYPES_HPP
#define CASTLE_EXT_IO_UART_TYPES_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"

#include <stdint.h>

namespace castle
{
namespace io
{
namespace uart
{

enum class data_bits : unsigned char
{
    five = 5U,
    six = 6U,
    seven = 7U,
    eight = 8U
};

enum class parity : unsigned char
{
    none = 0U,
    even,
    odd,
    mark,
    space
};

enum class stop_bits : unsigned char
{
    one = 1U,
    two = 2U
};

enum class flow_control : unsigned char
{
    none = 0U,
    software,
    hardware
};

/** @brief Fixed-size UART configuration; `device_path` is borrowed, not copied. */
struct uart_config
{
    CASTLE_CONST char* device_path;
    uint32_t baud_rate;
    data_bits data;
    parity parity_mode;
    stop_bits stop;
    flow_control flow;
    uint8_t min_read_bytes;
    uint8_t read_timeout_deciseconds;
    bool non_blocking;
    bool ignore_errors;             /**< IGNPAR: drop bytes received with a framing or parity error. */
    uint16_t settle_microseconds;   /**< Wait before the flush + apply (BSPs that need a quiet line). */

    CASTLE_CONSTEXPR explicit uart_config(
        CASTLE_CONST char* path = nullptr,
        uint32_t baud = 115200U,
        data_bits bits = data_bits::eight,
        parity parity_value = parity::none,
        stop_bits stop_value = stop_bits::one,
        flow_control flow_value = flow_control::none,
        uint8_t min_bytes = 0U,
        uint8_t timeout_deciseconds = 0U,
        bool use_non_blocking = false,
        bool discard_errors = false,
        uint16_t settle_us = 0U) CASTLE_NOEXCEPT
        : device_path(path)
        , baud_rate(baud)
        , data(bits)
        , parity_mode(parity_value)
        , stop(stop_value)
        , flow(flow_value)
        , min_read_bytes(min_bytes)
        , read_timeout_deciseconds(timeout_deciseconds)
        , non_blocking(use_non_blocking)
        , ignore_errors(discard_errors)
        , settle_microseconds(settle_us)
    {
    }
};

namespace detail
{

CASTLE_INLINE bool valid_baud_value(uint32_t baud) CASTLE_NOEXCEPT
{
    switch (baud)
    {
        case 50U: CASTLE_FALL_THROUGH;
        case 75U: CASTLE_FALL_THROUGH;
        case 110U: CASTLE_FALL_THROUGH;
        case 134U: CASTLE_FALL_THROUGH;
        case 150U: CASTLE_FALL_THROUGH;
        case 200U: CASTLE_FALL_THROUGH;
        case 300U: CASTLE_FALL_THROUGH;
        case 600U: CASTLE_FALL_THROUGH;
        case 1200U: CASTLE_FALL_THROUGH;
        case 1800U: CASTLE_FALL_THROUGH;
        case 2400U: CASTLE_FALL_THROUGH;
        case 4800U: CASTLE_FALL_THROUGH;
        case 9600U: CASTLE_FALL_THROUGH;
        case 19200U: CASTLE_FALL_THROUGH;
        case 38400U: CASTLE_FALL_THROUGH;
        case 57600U: CASTLE_FALL_THROUGH;
        case 115200U: CASTLE_FALL_THROUGH;
        case 230400U: CASTLE_FALL_THROUGH;
        case 460800U: CASTLE_FALL_THROUGH;
        case 500000U: CASTLE_FALL_THROUGH;
        case 576000U: CASTLE_FALL_THROUGH;
        case 921600U: CASTLE_FALL_THROUGH;
        case 1000000U: CASTLE_FALL_THROUGH;
        case 1152000U: CASTLE_FALL_THROUGH;
        case 1500000U: CASTLE_FALL_THROUGH;
        case 2000000U: CASTLE_FALL_THROUGH;
        case 2500000U: CASTLE_FALL_THROUGH;
        case 3000000U: CASTLE_FALL_THROUGH;
        case 3500000U: CASTLE_FALL_THROUGH;
        case 4000000U: return true;
        default: return false;
    }
}

CASTLE_INLINE bool valid_data_bits(data_bits value) CASTLE_NOEXCEPT
{
    return value == data_bits::five || value == data_bits::six
        || value == data_bits::seven || value == data_bits::eight;
}

CASTLE_INLINE bool valid_parity(parity value) CASTLE_NOEXCEPT
{
    return value == parity::none || value == parity::even || value == parity::odd
        || value == parity::mark || value == parity::space;
}

CASTLE_INLINE bool valid_stop_bits(stop_bits value) CASTLE_NOEXCEPT
{
    return value == stop_bits::one || value == stop_bits::two;
}

CASTLE_INLINE bool valid_flow_control(flow_control value) CASTLE_NOEXCEPT
{
    return value == flow_control::none || value == flow_control::software
        || value == flow_control::hardware;
}

CASTLE_INLINE castle::status validate_common_config(uart_config CASTLE_CONST& config) CASTLE_NOEXCEPT
{
    if (config.device_path == nullptr || config.device_path[0] == '\0' || !valid_baud_value(config.baud_rate)
     || !valid_data_bits(config.data) || !valid_parity(config.parity_mode)
     || !valid_stop_bits(config.stop) || !valid_flow_control(config.flow))
    {
        return castle::status::invalid_config;
    }
    return castle::status::ok;
}

} // namespace detail

} // namespace uart
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_UART_TYPES_HPP

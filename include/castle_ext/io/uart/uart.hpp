// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file uart.hpp
 * @brief Umbrella header for CASTLE's allocation-free UART I/O with compile-time platform selection.
 *
 * Includes the platform-neutral UART configuration types (`types.hpp`) and selects
 * the active platform implementation at compile time:
 * - `CASTLE_USING_ZEPHYR`: includes `zephyr_uart.hpp` (`zephyr_uart`).
 * - Otherwise: includes `linux_uart.hpp` (`basic_uart`, `linux_uart`, `uart`).
 */
#ifndef CASTLE_EXT_IO_UART_UART_HPP
#define CASTLE_EXT_IO_UART_UART_HPP

#include "castle/core/config.hpp"
#include "castle_ext/io/uart/types.hpp"

#if CASTLE_USING_ZEPHYR
    #include "castle_ext/io/uart/zephyr_uart.hpp"
#endif

#if CASTLE_USING_POSIX_APIS
    #include "castle_ext/io/uart/linux_uart.hpp"
#elif CASTLE_USING_ZEPHYR
namespace castle
{
namespace io
{
namespace uart
{

/** @brief Validates generic UART configuration fields. */
CASTLE_INLINE castle::status validate_config(uart_config CASTLE_CONST& config) CASTLE_NOEXCEPT
{
    return detail::validate_common_config(config);
}

/** @brief True when this build has a platform UART implementation available. */
static CASTLE_CONSTEXPR bool uart_available = zephyr_uart_available;

} // namespace uart
} // namespace io
} // namespace castle
#else
    #include "castle_ext/io/uart/linux_uart.hpp"
#endif

#endif // CASTLE_EXT_IO_UART_UART_HPP

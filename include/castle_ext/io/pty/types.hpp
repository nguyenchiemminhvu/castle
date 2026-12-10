// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file types.hpp
 * @brief Platform-neutral configuration types and field validators for CASTLE PTY I/O.
 *
 * The configuration is a fixed-size POD-style structure with an optional borrowed
 * symlink path; no OS headers, dynamic strings, exceptions, RTTI, or heap storage
 * are used.
 */
#ifndef CASTLE_EXT_IO_PTY_TYPES_HPP
#define CASTLE_EXT_IO_PTY_TYPES_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"

namespace castle
{
namespace io
{
namespace pty
{

/** @brief Fixed buffer capacity (including NUL) for resolved slave device paths (`/dev/pts/<N>`). */
static CASTLE_CONSTEXPR castle::size_type max_slave_path_length = 64U;

/** @brief Fixed buffer capacity (including NUL) for owned symlink paths. */
static CASTLE_CONSTEXPR castle::size_type max_link_path_length = 128U;

/** @brief Fixed-size PTY master allocation settings; `link_path` is borrowed on input. */
struct pty_config
{
    CASTLE_CONST char* link_path; /**< Optional symlink path pointing to the allocated slave TTY (`nullptr` or `""` skips). */
    bool non_blocking;            /**< Open the master descriptor with `O_NONBLOCK`. */
    bool raw_slave;               /**< Apply raw `8N1` no-echo `termios` settings to the slave TTY on creation. */
    bool hold_slave;              /**< Keep an internal slave descriptor open so peer disconnects do not latch `POLLHUP`/`EIO`. */

    CASTLE_CONSTEXPR explicit pty_config(
        CASTLE_CONST char* symlink_path = nullptr,
        bool use_non_blocking = false,
        bool use_raw_slave = true,
        bool keep_slave_open = true) CASTLE_NOEXCEPT
        : link_path(symlink_path)
        , non_blocking(use_non_blocking)
        , raw_slave(use_raw_slave)
        , hold_slave(keep_slave_open)
    {
    }
};

namespace detail
{

CASTLE_INLINE castle::status validate_common_config(pty_config CASTLE_CONST& config) CASTLE_NOEXCEPT
{
    if ((config.link_path == nullptr) || (config.link_path[0] == '\0'))
    {
        return castle::status::ok;
    }

    castle::size_type length = 0U;
    while (config.link_path[length] != '\0')
    {
        ++length;
        if (length >= max_link_path_length)
        {
            return castle::status::out_of_range;
        }
    }

    if (config.link_path[length - 1U] == '/')
    {
        return castle::status::invalid_config;
    }

    if ((config.link_path[0] == '.')
        && ((length == 1U) || ((length == 2U) && (config.link_path[1] == '.'))))
    {
        return castle::status::invalid_config;
    }

    return castle::status::ok;
}

} // namespace detail

} // namespace pty
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_PTY_TYPES_HPP

// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file pty.hpp
 * @brief Umbrella header for CASTLE's allocation-free pseudo-terminal (PTY) I/O.
 *
 * Includes the platform-neutral PTY configuration types (`types.hpp`) and the
 * POSIX `posix_openpt` / `ptsname` implementation (`linux_pty.hpp`), which compiles
 * on Linux and Zephyr `native_sim` (`CASTLE_USING_POSIX_APIS`) and remains a safe
 * stub returning `castle::status::unsupported` on non-POSIX embedded targets.
 */
#ifndef CASTLE_EXT_IO_PTY_PTY_HPP
#define CASTLE_EXT_IO_PTY_PTY_HPP

#include "castle/core/config.hpp"
#include "castle_ext/io/pty/types.hpp"
#include "castle_ext/io/pty/linux_pty.hpp"

#endif // CASTLE_EXT_IO_PTY_PTY_HPP

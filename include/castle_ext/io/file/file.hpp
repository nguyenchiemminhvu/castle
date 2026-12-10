// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file file.hpp
 * @brief Umbrella header for CASTLE's allocation-free file I/O with compile-time platform selection.
 *
 * Includes the platform-neutral configuration types (`types.hpp`) and selects
 * the active platform implementation at compile time:
 * - `CASTLE_USING_ZEPHYR`: includes `zephyr_file.hpp` and aliases `basic_file` to `zephyr_file`.
 * - Otherwise: includes `linux_file.hpp` and aliases `basic_file` to `linux_file`.
 */
#ifndef CASTLE_EXT_IO_FILE_FILE_HPP
#define CASTLE_EXT_IO_FILE_FILE_HPP

#include "castle/core/config.hpp"
#include "castle_ext/io/file/types.hpp"

#if CASTLE_USING_ZEPHYR && (!CASTLE_USING_POSIX_APIS || defined(CONFIG_FILE_SYSTEM))
    #include "castle_ext/io/file/zephyr_file.hpp"
#else
    #include "castle_ext/io/file/linux_file.hpp"
#endif

namespace castle
{
namespace io
{
namespace file
{

#if CASTLE_USING_ZEPHYR && (!CASTLE_USING_POSIX_APIS || defined(CONFIG_FILE_SYSTEM))
static CASTLE_CONSTEXPR bool file_available = zephyr_file_available;
using basic_file = zephyr_file;
#else
static CASTLE_CONSTEXPR bool file_available = linux_file_available;
using basic_file = linux_file;
#endif

} // namespace file
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_FILE_FILE_HPP

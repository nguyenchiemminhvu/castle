// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file types.hpp
 * @brief Platform-neutral configuration types and validation for CASTLE file I/O.
 *
 * Paths are borrowed null-terminated strings; no strings, streams, filesystem
 * objects, OS headers, or heap storage are required.
 */
#ifndef CASTLE_EXT_IO_FILE_TYPES_HPP
#define CASTLE_EXT_IO_FILE_TYPES_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"

namespace castle
{
namespace io
{
namespace file
{

/** @brief File seek origin corresponding to the POSIX `lseek()` / Zephyr `fs_seek()` origins. */
enum class seek_origin : unsigned char
{
    begin = 0U,
    current,
    end
};

/** @brief Fixed-size file-open configuration. */
struct file_config
{
    CASTLE_CONST char* path;
    bool readable;
    bool writable;
    bool create;
    bool truncate;
    bool append;
    bool exclusive;
    bool non_blocking;
    unsigned int permissions;

    CASTLE_CONSTEXPR explicit file_config(
        CASTLE_CONST char* file_path = nullptr,
        bool allow_read = true,
        bool allow_write = false,
        bool create_if_missing = false,
        bool truncate_existing = false,
        bool append_writes = false,
        bool fail_if_exists = false,
        bool use_non_blocking = false,
        unsigned int create_permissions = 0666U) CASTLE_NOEXCEPT
        : path(file_path)
        , readable(allow_read)
        , writable(allow_write)
        , create(create_if_missing)
        , truncate(truncate_existing)
        , append(append_writes)
        , exclusive(fail_if_exists)
        , non_blocking(use_non_blocking)
        , permissions(create_permissions)
    {
    }
};

/** @brief Validates file access flags without making a system call. */
CASTLE_INLINE castle::status validate_config(file_config CASTLE_CONST& config) CASTLE_NOEXCEPT
{
    if (config.path == nullptr || config.path[0] == '\0' || (!config.readable && !config.writable))
    {
        return castle::status::invalid_argument;
    }
    if ((config.truncate || config.append || config.exclusive) && !config.writable)
    {
        return castle::status::invalid_config;
    }
    if (config.exclusive && !config.create) // LCOV_EXCL_BR_LINE
    {
        return castle::status::invalid_config;
    }
    return castle::status::ok;
}

} // namespace file
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_FILE_TYPES_HPP

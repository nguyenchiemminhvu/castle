// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file zephyr_file.hpp
 * @brief Allocation-free Zephyr RTOS file access backed by `<zephyr/fs/fs.h>`.
 *
 * `zephyr_file` wraps a Zephyr `struct fs_file_t` when `CASTLE_USING_ZEPHYR`
 * and `CONFIG_FILE_SYSTEM` are enabled. Paths are borrowed null-terminated
 * strings; no strings, streams, filesystem objects or heap storage are used.
 * On builds without Zephyr file-system support, the header remains includable
 * and operations report `unsupported` / `not_configured`.
 */
#ifndef CASTLE_EXT_IO_FILE_ZEPHYR_FILE_HPP
#define CASTLE_EXT_IO_FILE_ZEPHYR_FILE_HPP

#include "castle/core/config.hpp"
#include "castle/core/compiler.hpp"
#include "castle/core/types.hpp"
#include "castle/core/status.hpp"
#include "castle_ext/io/file/types.hpp"

#include <stdint.h>

#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
    #include <errno.h>
    #include <zephyr/fs/fs.h>
#endif

namespace castle
{
namespace io
{
namespace file
{

/** @brief True when this build has Zephyr `CONFIG_FILE_SYSTEM` support enabled. */
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
static CASTLE_CONSTEXPR bool zephyr_file_available = true;
#else
static CASTLE_CONSTEXPR bool zephyr_file_available = false;
#endif

/**
 * @brief Move-only owner of a Zephyr `fs_file_t` handle.
 *
 * `read_some`/`write_some` perform one operation and may return a partial byte
 * count. Use `read_exact`/`write_all` when a complete transfer is required.
 * The class is not internally synchronized.
 */
class zephyr_file
{
public:
    using size_type = castle::size_type;

    /** @brief Constructs an unopened file. */
    zephyr_file() CASTLE_DEFAULT;

    zephyr_file(zephyr_file CASTLE_CONST&) CASTLE_DELETE;
    zephyr_file& operator=(zephyr_file CASTLE_CONST&) CASTLE_DELETE;
    zephyr_file(zephyr_file&&) CASTLE_DEFAULT;
    zephyr_file& operator=(zephyr_file&&) CASTLE_DEFAULT;

    /** @brief Opens this object using a validated file configuration. */
    castle::status open(file_config CASTLE_CONST& config, int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        castle::status result = validate_config(config);

        // LCOV_EXCL_START
        if (!castle::succeeded(result))
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return result;
        }
        if (is_open())
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
        // LCOV_EXCL_STOP

#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        if (config.non_blocking)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::unsupported;
        }
        if (config.exclusive)
        {
            struct fs_dirent existing{};
            if (fs_stat(config.path, &existing) == 0)
            {
                if (system_error != nullptr)
                {
                    *system_error = EEXIST;
                }
                return castle::status::system_call_error;
            }
        }
        fs_mode_t flags = 0U;
        if (config.readable)
        {
            flags |= FS_O_READ;
        }
        if (config.writable)
        {
            flags |= FS_O_WRITE;
        }
        if (config.create)
        {
            flags |= FS_O_CREATE;
        }
        if (config.truncate)
        {
            flags |= FS_O_TRUNC;
        }
        if (config.append)
        {
            flags |= FS_O_APPEND;
        }
        fs_file_t_init(&zephyr_file_);
        CASTLE_CONST int rc = fs_open(&zephyr_file_, config.path, flags);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return (rc == -ENOENT) ? castle::status::not_found : castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        zephyr_open_ = true;
        config_ = config;
        return castle::status::ok;
#else
        static_cast<void>(config);
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Closes the handle owned by this file. */
    castle::status close(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        if (!zephyr_open_)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::ok;
        }
        zephyr_open_ = false;
        CASTLE_CONST int rc = fs_close(&zephyr_file_);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::ok;
#else
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::not_configured;
#endif
    }

    /** @brief Returns whether the file handle is open. */
    CASTLE_NODISCARD bool is_open() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        return zephyr_open_;
#else
        return false;
#endif
    }

    /** @brief Returns 0 when open on Zephyr, or -1 when closed. */
    CASTLE_NODISCARD int native_handle() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        return zephyr_open_ ? 0 : -1;
#else
        return -1;
#endif
    }

    /** @brief Returns the last successfully opened configuration. */
    CASTLE_NODISCARD file_config CASTLE_CONST& configuration() CASTLE_CONST CASTLE_NOEXCEPT { return config_; }

    /** @brief Reads up to `capacity` bytes. */
    castle::status read_some(void* buffer, size_type capacity, size_type& bytes_read,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        if (!is_open()) // LCOV_EXCL_BR_LINE
        {
            bytes_read = 0U;
            if (system_error != nullptr) // LCOV_EXCL_BR_LINE
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        if (!config_.readable) // LCOV_EXCL_BR_LINE
        {
            bytes_read = 0U;
            if (system_error != nullptr) // LCOV_EXCL_BR_LINE
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        bytes_read = 0U;
        if (capacity == 0U)
        {
            return castle::status::ok;
        }
        CASTLE_CONST ssize_t rc = fs_read(&zephyr_file_, buffer, capacity);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = static_cast<int>(-rc);
            }
            return castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        bytes_read = static_cast<size_type>(rc);
        return (rc == 0) ? castle::status::empty : castle::status::ok;
#else
        static_cast<void>(buffer);
        static_cast<void>(capacity);
        bytes_read = 0U;
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Reads exactly `size` bytes unless EOF or an error occurs. */
    castle::status read_exact(void* buffer, size_type size, size_type& bytes_read,
                              int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        // LCOV_EXCL_START
        if (!is_open())
        {
            bytes_read = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        if (!config_.readable)
        {
            bytes_read = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        bytes_read = 0U;
        while (bytes_read < size)
        {
            size_type got = 0U;
            castle::status step = read_some(static_cast<uint8_t*>(buffer) + bytes_read,
                                            size - bytes_read,
                                            got,
                                            system_error);
            bytes_read += got;
            if (step != castle::status::ok)
            {
                return (step == castle::status::empty && bytes_read != 0U) ? castle::status::data_loss : step;
            }
        }
        return castle::status::ok;
#else
        static_cast<void>(buffer);
        static_cast<void>(size);
        bytes_read = 0U;
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Writes up to `size` bytes. */
    castle::status write_some(CASTLE_CONST void* buffer, size_type size, size_type& bytes_written,
                              int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        // LCOV_EXCL_START
        if (!is_open())
        {
            bytes_written = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        if (!config_.writable)
        {
            bytes_written = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        bytes_written = 0U;
        if (size == 0U)
        {
            return castle::status::ok;
        }
        CASTLE_CONST ssize_t rc = fs_write(&zephyr_file_, buffer, size);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = static_cast<int>(-rc);
            }
            return castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        bytes_written = static_cast<size_type>(rc);
        return (rc == 0) ? castle::status::full : castle::status::ok;
#else
        static_cast<void>(buffer);
        static_cast<void>(size);
        bytes_written = 0U;
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Writes all bytes unless an error or back-pressure occurs. */
    castle::status write_all(CASTLE_CONST void* buffer, size_type size, size_type& bytes_written,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        // LCOV_EXCL_START
        if (!is_open())
        {
            bytes_written = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        if (!config_.writable)
        {
            bytes_written = 0U;
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        bytes_written = 0U;
        while (bytes_written < size)
        {
            size_type put = 0U;
            castle::status step = write_some(static_cast<CASTLE_CONST uint8_t*>(buffer) + bytes_written,
                                             size - bytes_written,
                                             put,
                                             system_error);
            bytes_written += put;
            if (step != castle::status::ok)
            {
                return step;
            }
        }
        return castle::status::ok;
#else
        static_cast<void>(buffer);
        static_cast<void>(size);
        bytes_written = 0U;
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Changes the current file offset and returns the resulting position. */
    castle::status seek(int64_t offset, seek_origin origin, int64_t& out_position,
                        int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        out_position = -1;
        if (!is_open()) // LCOV_EXCL_BR_LINE
        {
            if (system_error != nullptr) // LCOV_EXCL_BR_LINE
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        int whence = FS_SEEK_SET;
        switch (origin)
        {
            case seek_origin::begin:
            {
                whence = FS_SEEK_SET;
                break;
            }
            case seek_origin::current:
            {
                whence = FS_SEEK_CUR;
                break;
            }
            case seek_origin::end:
            {
                whence = FS_SEEK_END;
                break;
            }
            default:
            {
                if (system_error != nullptr)
                {
                    *system_error = 0;
                }
                return castle::status::invalid_argument;
            }
        }
        CASTLE_CONST off_t native_offset = static_cast<off_t>(offset);
        if (static_cast<int64_t>(native_offset) != offset)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::out_of_range;
        }
        CASTLE_CONST int rc = fs_seek(&zephyr_file_, native_offset, whence);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return castle::status::system_call_error;
        }
        out_position = static_cast<int64_t>(fs_tell(&zephyr_file_));
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::ok;
#else
        static_cast<void>(offset);
        static_cast<void>(origin);
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Returns the current file offset. */
    castle::status tell(int64_t& out_position, int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        return seek(0, seek_origin::current, out_position, system_error);
    }

    /** @brief Returns the current file size without changing the file offset. */
    castle::status size(int64_t& out_size, int* system_error = nullptr) CASTLE_CONST CASTLE_NOEXCEPT
    {
        out_size = 0;

        // LCOV_EXCL_START
        if (!is_open())
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        struct fs_dirent info{};
        CASTLE_CONST int rc = fs_stat(config_.path, &info);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return castle::status::system_call_error;
        }
        out_size = static_cast<int64_t>(info.size);
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::ok;
#else
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Changes the file length; requires a writable open configuration. */
    castle::status truncate(int64_t length, int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        // LCOV_EXCL_START
        if (!is_open())
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        if (!config_.writable)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::invalid_state;
        }
        if (length < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::out_of_range;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        CASTLE_CONST off_t native_length = static_cast<off_t>(length);
        if (static_cast<int64_t>(native_length) != length)
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::out_of_range;
        }
        CASTLE_CONST int rc = fs_truncate(&zephyr_file_, native_length);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::ok;
#else
        static_cast<void>(length);
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

    /** @brief Synchronizes file data and metadata using `fs_sync()`. */
    castle::status sync(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        // LCOV_EXCL_START
        if (!is_open())
        {
            if (system_error != nullptr)
            {
                *system_error = 0;
            }
            return castle::status::not_configured;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
        CASTLE_CONST int rc = fs_sync(&zephyr_file_);
        if (rc < 0)
        {
            if (system_error != nullptr)
            {
                *system_error = -rc;
            }
            return castle::status::system_call_error;
        }
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
        return castle::status::ok;
#else
        if (system_error != nullptr) // LCOV_EXCL_BR_LINE
        {
            *system_error = 0;
        }
        return castle::status::unsupported;
#endif
    }

private:
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
    struct fs_file_t zephyr_file_{};
    bool zephyr_open_ = false;
#endif
    file_config config_;
};

} // namespace file
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_FILE_ZEPHYR_FILE_HPP

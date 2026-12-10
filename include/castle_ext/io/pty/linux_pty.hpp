// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file linux_pty.hpp
 * @brief Allocation-free POSIX pseudo-terminal (PTY) master allocation and byte-stream access.
 *
 * `basic_pty` allocates a new master/slave PTY pair via `posix_openpt()`, `grantpt()`,
 * `unlockpt()`, and `ptsname_r()`. When `pty_config::raw_slave` is enabled, it reuses
 * `castle::io::uart::basic_uart` to configure raw `8N1` no-echo line discipline on the
 * slave TTY so external tools can stream binary frames without canonical buffering,
 * newline translation, or TX echo. When `pty_config::hold_slave` is enabled, an internal
 * slave descriptor remains open for the lifetime of the master so external peers can
 * disconnect and reconnect repeatedly without latching `POLLHUP` / `EIO`.
 */
#ifndef CASTLE_EXT_IO_PTY_LINUX_PTY_HPP
#define CASTLE_EXT_IO_PTY_LINUX_PTY_HPP

#include "castle/core/config.hpp"
#include "castle/core/compiler.hpp"
#include "castle/core/types.hpp"
#include "castle/core/status.hpp"
#include "castle/utility/move.hpp"
#include "castle_ext/io/fd/descriptor.hpp"
#include "castle_ext/io/pty/types.hpp"
#include "castle_ext/io/uart/linux_uart.hpp"

#if CASTLE_USING_POSIX_APIS
    #include <errno.h>
    #include <fcntl.h>
    #include <stdlib.h>
    #include <string.h>
    #include <sys/ioctl.h>
    #include <sys/stat.h>
    #include <termios.h>
    #include <unistd.h>
#endif

namespace castle
{
namespace io
{
namespace pty
{

/** @brief Validates PTY configuration fields and platform availability. */
CASTLE_INLINE castle::status validate_config(pty_config CASTLE_CONST& config) CASTLE_NOEXCEPT
{
    CASTLE_CONST castle::status common = detail::validate_common_config(config);
    if (!castle::succeeded(common))
    {
        return common;
    }
#if CASTLE_USING_POSIX_APIS
    #ifndef O_NONBLOCK
    if (config.non_blocking)
    {
        return castle::status::unsupported;
    }
    #endif
    return castle::status::ok;
#else
    return castle::status::unsupported;
#endif
}

/** @brief True when this build can allocate POSIX pseudo-terminal pairs. */
static CASTLE_CONSTEXPR bool linux_pty_available = (CASTLE_USING_POSIX_APIS != 0);
static CASTLE_CONSTEXPR bool pty_available = linux_pty_available;

class basic_pty
{
public:
    using size_type = castle::size_type;

    basic_pty() CASTLE_NOEXCEPT = default;
    basic_pty(basic_pty CASTLE_CONST&) CASTLE_DELETE;
    basic_pty& operator=(basic_pty CASTLE_CONST&) CASTLE_DELETE;

    basic_pty(basic_pty&& other) CASTLE_NOEXCEPT
        : master_(CASTLE_MOVE(other.master_))
        , raw_slave_(CASTLE_MOVE(other.raw_slave_))
        , plain_slave_(CASTLE_MOVE(other.plain_slave_))
        , config_(other.config_)
        , link_created_(other.link_created_)
    {
        copy_buffer(slave_path_, other.slave_path_, sizeof(slave_path_));
        copy_buffer(link_path_, other.link_path_, sizeof(link_path_));
        config_.link_path = (link_path_[0] != '\0') ? link_path_ : nullptr;
        other.clear_paths();
    }

    basic_pty& operator=(basic_pty&& other) CASTLE_NOEXCEPT
    {
        if (this != &other) // LCOV_EXCL_BR_LINE
        {
            static_cast<void>(close());
            master_ = CASTLE_MOVE(other.master_);
            raw_slave_ = CASTLE_MOVE(other.raw_slave_);
            plain_slave_ = CASTLE_MOVE(other.plain_slave_);
            config_ = other.config_;
            link_created_ = other.link_created_;
            copy_buffer(slave_path_, other.slave_path_, sizeof(slave_path_));
            copy_buffer(link_path_, other.link_path_, sizeof(link_path_));
            config_.link_path = (link_path_[0] != '\0') ? link_path_ : nullptr;
            other.clear_paths();
        }
        return *this;
    }

    ~basic_pty() CASTLE_NOEXCEPT
    {
        static_cast<void>(close());
    }

    /** @brief Allocates a PTY master/slave pair, configures the slave TTY, and optionally creates a symlink. */
    castle::status open(pty_config CASTLE_CONST& config, int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        fd::detail::clear_system_error(system_error);
        castle::status result = validate_config(config);
        // LCOV_EXCL_START
        if (!castle::succeeded(result))
        {
            return result;
        }
        if (master_.is_open())
        {
            return castle::status::invalid_state;
        }
        // LCOV_EXCL_STOP
#if CASTLE_USING_POSIX_APIS
        int open_flags = O_RDWR;
    #ifdef O_NOCTTY
        open_flags |= O_NOCTTY;
    #endif
        CASTLE_CONST int raw_master = ::posix_openpt(open_flags);
        if (raw_master < 0)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }

        fd::basic_fd next_master(raw_master);
        CASTLE_CONST castle::status cloexec = next_master.set_close_on_exec(true, system_error);
        if ((cloexec != castle::status::ok) && (cloexec != castle::status::unsupported))
        {
            return cloexec;
        }
        if (config.non_blocking)
        {
            result = next_master.set_nonblocking(true, system_error);
            if (!castle::succeeded(result))
            {
                return result;
            }
        }

        if ((::grantpt(next_master.native_handle()) != 0)
            || (::unlockpt(next_master.native_handle()) != 0))
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }

        char next_slave_path[max_slave_path_length] = {};
        result = query_slave_path(next_master.native_handle(),
                                  next_slave_path,
                                  sizeof(next_slave_path),
                                  system_error);
        if (!castle::succeeded(result))
        {
            return result;
        }

        uart::basic_uart next_raw_slave;
        fd::basic_fd next_plain_slave;
        if (config.raw_slave)
        {
            CASTLE_CONST uart::uart_config slave_cfg(next_slave_path,
                                                     115200U,
                                                     uart::data_bits::eight,
                                                     uart::parity::none,
                                                     uart::stop_bits::one,
                                                     uart::flow_control::none,
                                                     0U,
                                                     0U,
                                                     true,
                                                     true,
                                                     0U);
            result = next_raw_slave.open(slave_cfg, system_error);
            if (!castle::succeeded(result))
            {
                return result;
            }
            if (!config.hold_slave)
            {
                static_cast<void>(next_raw_slave.close());
            }
        }
        else if (config.hold_slave)
        {
            int slave_flags = O_RDWR;
    #ifdef O_NOCTTY
            slave_flags |= O_NOCTTY;
    #endif
    #ifdef O_CLOEXEC
            slave_flags |= O_CLOEXEC;
    #endif
    #ifdef O_NONBLOCK
            slave_flags |= O_NONBLOCK;
    #endif
            result = next_plain_slave.open(next_slave_path, slave_flags, 0666U, system_error);
            if (!castle::succeeded(result))
            {
                return result;
            }
    #ifndef O_CLOEXEC
            CASTLE_CONST castle::status slave_cloexec = next_plain_slave.set_close_on_exec(true, system_error);
            if ((slave_cloexec != castle::status::ok) && (slave_cloexec != castle::status::unsupported))
            {
                return slave_cloexec;
            }
    #endif
        }

        char next_link_path[max_link_path_length] = {};
        bool created_link = false;
        if ((config.link_path != nullptr) && (config.link_path[0] != '\0'))
        {
            result = replace_symlink(next_slave_path, config.link_path, system_error);
            if (!castle::succeeded(result))
            {
                return result;
            }
            copy_cstring(next_link_path, config.link_path, sizeof(next_link_path));
            created_link = true;
        }

        master_ = CASTLE_MOVE(next_master);
        raw_slave_ = CASTLE_MOVE(next_raw_slave);
        plain_slave_ = CASTLE_MOVE(next_plain_slave);
        copy_buffer(slave_path_, next_slave_path, sizeof(slave_path_));
        copy_buffer(link_path_, next_link_path, sizeof(link_path_));
        config_ = config;
        config_.link_path = created_link ? link_path_ : nullptr;
        link_created_ = created_link;
        fd::detail::clear_system_error(system_error);
        return castle::status::ok;
#else
        static_cast<void>(config);
        return castle::status::unsupported;
#endif
    }

    /** @brief Removes any owned symlink and closes slave and master descriptors. */
    castle::status close(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        remove_owned_symlink();
        clear_paths();
        if (raw_slave_.is_open())
        {
            static_cast<void>(raw_slave_.close());
        }
        if (plain_slave_.is_open())
        {
            static_cast<void>(plain_slave_.close());
        }
        return master_.close(system_error);
    }

    /** @brief Returns whether the PTY master descriptor is open. */
    CASTLE_NODISCARD bool is_open() CASTLE_CONST CASTLE_NOEXCEPT { return master_.is_open(); }

    /** @brief Returns the native PTY master descriptor, or -1 when closed. */
    CASTLE_NODISCARD int native_handle() CASTLE_CONST CASTLE_NOEXCEPT { return master_.native_handle(); }

    /** @brief Returns the internal keepalive slave descriptor, or -1 when not held/closed. */
    CASTLE_NODISCARD int slave_native_handle() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return raw_slave_.is_open() ? raw_slave_.native_handle() : plain_slave_.native_handle();
    }

    /** @brief Returns the resolved slave TTY path (e.g. `"/dev/pts/3"`), or `""` when closed. */
    CASTLE_NODISCARD CASTLE_CONST char* slave_path() CASTLE_CONST CASTLE_NOEXCEPT { return slave_path_; }

    /** @brief Returns the active symlink path created by `open()`, or `""` when none is active. */
    CASTLE_NODISCARD CASTLE_CONST char* link_path() CASTLE_CONST CASTLE_NOEXCEPT { return link_path_; }

    /** @brief Returns the last successfully applied PTY configuration. */
    CASTLE_NODISCARD pty_config CASTLE_CONST& configuration() CASTLE_CONST CASTLE_NOEXCEPT { return config_; }

    /** @brief Reads up to `capacity` bytes from the PTY master. */
    castle::status read_some(void* buffer, size_type capacity, size_type& bytes_read,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        return master_.read_some(buffer, capacity, bytes_read, system_error);
    }

    /** @brief Writes up to `size` bytes to the PTY master. */
    castle::status write_some(CASTLE_CONST void* buffer, size_type size, size_type& bytes_written,
                              int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        return master_.write_some(buffer, size, bytes_written, system_error);
    }

    /** @brief Writes all bytes to the PTY master unless an error or non-blocking back-pressure occurs. */
    castle::status write_all(CASTLE_CONST void* buffer, size_type size, size_type& bytes_written,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        return master_.write_all(buffer, size, bytes_written, system_error);
    }

    /** @brief Discards pending received bytes on the PTY master queue. */
    castle::status flush_input(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS
        return flush_queue(TCIFLUSH, system_error);
#else
        fd::detail::clear_system_error(system_error);
        return castle::status::unsupported;
#endif
    }

    /** @brief Discards pending transmit bytes on the PTY master queue. */
    castle::status flush_output(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS
        return flush_queue(TCOFLUSH, system_error);
#else
        fd::detail::clear_system_error(system_error);
        return castle::status::unsupported;
#endif
    }

    /** @brief Discards both receive and transmit queues on the PTY master. */
    castle::status flush(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS
        return flush_queue(TCIOFLUSH, system_error);
#else
        fd::detail::clear_system_error(system_error);
        return castle::status::unsupported;
#endif
    }

    /** @brief Returns the number of bytes currently waiting in the PTY master receive queue. */
    castle::status bytes_available(size_type& count, int* system_error = nullptr) CASTLE_CONST CASTLE_NOEXCEPT
    {
        count = 0U;
        fd::detail::clear_system_error(system_error);
        if (!is_open())
        {
            return castle::status::not_configured;
        }
#if CASTLE_USING_POSIX_APIS && defined(FIONREAD)
        int pending = 0;
        if (::ioctl(native_handle(), FIONREAD, &pending) != 0)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }
        if (pending < 0)
        {
            return castle::status::out_of_range;
        }
        count = static_cast<size_type>(pending);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

private:
    static void copy_buffer(char* dst, CASTLE_CONST char* src, size_type count) CASTLE_NOEXCEPT
    {
        for (size_type idx = 0U; idx < count; ++idx)
        {
            dst[idx] = src[idx];
        }
    }

    static void copy_cstring(char* dst, CASTLE_CONST char* src, size_type capacity) CASTLE_NOEXCEPT
    {
        if (capacity == 0U)
        {
            return;
        }
        size_type idx = 0U;
        while ((idx + 1U < capacity) && (src[idx] != '\0'))
        {
            dst[idx] = src[idx];
            ++idx;
        }
        dst[idx] = '\0';
    }

    void clear_paths() CASTLE_NOEXCEPT
    {
        slave_path_[0] = '\0';
        link_path_[0] = '\0';
        config_.link_path = nullptr;
        link_created_ = false;
    }

    void remove_owned_symlink() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_POSIX_APIS
        if (link_created_ && (link_path_[0] != '\0'))
        {
            struct stat info{};
            if ((::lstat(link_path_, &info) == 0) && S_ISLNK(info.st_mode))
            {
                static_cast<void>(::unlink(link_path_));
            }
        }
#endif
        link_created_ = false;
    }

#if CASTLE_USING_POSIX_APIS
    static castle::status query_slave_path(int master_fd,
                                           char* output,
                                           size_type capacity,
                                           int* system_error) CASTLE_NOEXCEPT
    {
    #if defined(__linux__) && defined(_GNU_SOURCE)
        CASTLE_CONST int rc = ::ptsname_r(master_fd, output, capacity);
        if (rc != 0)
        {
            if (system_error != nullptr)
            {
                *system_error = (rc > 0) ? rc : errno;
            }
            return (rc == ERANGE) ? castle::status::out_of_range : castle::status::system_call_error;
        }
        return castle::status::ok;
    #else
        CASTLE_CONST char* resolved = ::ptsname(master_fd);
        if (resolved == nullptr)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }
        size_type len = 0U;
        while (resolved[len] != '\0')
        {
            ++len;
            if (len >= capacity)
            {
                return castle::status::out_of_range;
            }
        }
        copy_cstring(output, resolved, capacity);
        return castle::status::ok;
    #endif
    }

    static castle::status replace_symlink(CASTLE_CONST char* target_slave,
                                          CASTLE_CONST char* symlink_path,
                                          int* system_error) CASTLE_NOEXCEPT
    {
        struct stat existing{};
        if (::lstat(symlink_path, &existing) == 0)
        {
            if (!S_ISLNK(existing.st_mode))
            {
                if (system_error != nullptr)
                {
                    *system_error = EEXIST;
                }
                return castle::status::already_exists;
            }
            if (::unlink(symlink_path) != 0)
            {
                fd::detail::capture_system_error(system_error);
                return castle::status::system_call_error;
            }
        }
        else if (errno != ENOENT)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }

        if (::symlink(target_slave, symlink_path) != 0)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }
        return castle::status::ok;
    }

    castle::status flush_queue(int queue, int* system_error) CASTLE_NOEXCEPT
    {
        fd::detail::clear_system_error(system_error);
        if (!is_open())
        {
            return castle::status::not_configured;
        }
        if (::tcflush(native_handle(), queue) != 0)
        {
            fd::detail::capture_system_error(system_error);
            return castle::status::system_call_error;
        }
        return castle::status::ok;
    }
#endif

    fd::basic_fd master_{};
    uart::basic_uart raw_slave_{};
    fd::basic_fd plain_slave_{};
    char slave_path_[max_slave_path_length]{};
    char link_path_[max_link_path_length]{};
    pty_config config_{};
    bool link_created_ = false;
};

using linux_pty = basic_pty;
using pty = basic_pty;

} // namespace pty
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_PTY_LINUX_PTY_HPP

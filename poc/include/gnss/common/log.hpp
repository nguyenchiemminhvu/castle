/**
 * @file log.hpp
 * @brief Allocation-free line logger built on castle::string_builder.
 *
 * Every line is assembled in a fixed-capacity builder and emitted with one writev() call, so
 * lines from concurrent threads never interleave. A line that does not fit is sealed with "..."
 * by the builder. Logging must stay off the UART receive threads' hot path for anything that is
 * produced at message rate: consumers log from their own event-handler threads.
 */
#ifndef GNSS_COMMON_LOG_HPP
#define GNSS_COMMON_LOG_HPP

#include "gnss/common/types.hpp"
#include "gnss/config/build_config.hpp"

#include "castle/core/config.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/utility/string_builder.hpp"
#include "castle_ext/codecs/hex.hpp"

#include <stdint.h>
#if CASTLE_USING_POSIX_APIS
    #include <sys/uio.h>
    #include <unistd.h>
#elif CASTLE_USING_ZEPHYR
    #include <zephyr/sys/printk.h>
#endif
namespace gnss
{
namespace log
{

enum class level : uint8_t
{
    debug = 0U,
    info = 1U,
    warning = 2U,
    error = 3U
};

/** @brief Process-wide minimum level; lines below it are discarded before formatting. */
inline castle::atomic<uint8_t> g_threshold{
    static_cast<uint8_t>((GNSS_CFG_LOG_LEVEL <= 3U) ? GNSS_CFG_LOG_LEVEL : 1U)};

inline void set_threshold(level value) noexcept
{
    g_threshold.store(static_cast<uint8_t>(value), castle::memory_order_relaxed);
}

inline bool enabled(level value) noexcept
{
    return static_cast<uint8_t>(value) >= g_threshold.load(castle::memory_order_relaxed);
}

/** @brief Hexadecimal rendering of an integer for string_builder (exposes `view()`). */
class hex
{
public:
    explicit hex(uint32_t value, castle::size_type bytes = 1U) noexcept
    {
        uint8_t raw[4U] = {};
        const castle::size_type count = (bytes > 4U) ? 4U : bytes;
        for (castle::size_type i = 0U; i < count; ++i)
        {
            raw[i] = static_cast<uint8_t>(value >> (8U * (count - 1U - i)));
        }
        text_[0U] = '0';
        text_[1U] = 'x';
        castle::size_type written = 0U;
        static_cast<void>(castle::codecs::hex_encode(raw, count, &text_[2U], sizeof(text_) - 2U, written, true));
        size_ = written + 2U;
    }

    castle::dsa::string_view view() const noexcept
    {
        return castle::dsa::string_view(text_, size_);
    }

private:
    char text_[10U] = {};
    castle::size_type size_ = 0U;
};

static constexpr castle::size_type line_capacity = 512U;
using line_builder = castle::string_builder<line_capacity>;

namespace detail
{

inline char level_letter(level value) noexcept
{
    switch (value)
    {
        case level::debug:
        {
            return 'D';
        }
        case level::info:
        {
            return 'I';
        }
        case level::warning:
        {
            return 'W';
        }
        case level::error:
        {
            break;
        }
    }
    return 'E';
}

/** @brief Appends `value` right-aligned in `width` columns using `fill`. */
inline void append_padded(line_builder& line, uint64_t value, castle::size_type width, char fill) noexcept
{
    castle::size_type digits = 1U;
    for (uint64_t rest = value / 10U; rest != 0U; rest /= 10U)
    {
        ++digits;
    }
    for (castle::size_type i = digits; i < width; ++i)
    {
        line.append(fill);
    }
    line.append(value);
}

inline void append_prefix(line_builder& line, level value, const char* tag) noexcept
{
    const int64_t now_ms = monotonic_now().count();
    const uint64_t total = (now_ms < 0) ? 0U : static_cast<uint64_t>(now_ms);
    line.append('[');
    append_padded(line, total / 1000U, 6U, ' ');
    line.append('.');
    append_padded(line, total % 1000U, 3U, '0');
    line.append("] ");
    line.append(level_letter(value));
    line.append(' ');
    line.append(tag);
    line.append(": ");
}

inline void emit(const line_builder& line, level value) noexcept
{
#if CASTLE_USING_POSIX_APIS
    char newline = '\n';
    struct iovec parts[2U];
    parts[0U].iov_base = const_cast<char*>(line.c_str());
    parts[0U].iov_len = line.size();
    parts[1U].iov_base = &newline;
    parts[1U].iov_len = 1U;
    const int fd = (value >= level::warning) ? STDERR_FILENO : STDOUT_FILENO;
    if (::writev(fd, parts, 2) < 0)
    {
        // Nowhere left to report a failing console; the line is dropped.
        return;
    }
#elif CASTLE_USING_ZEPHYR
    static_cast<void>(value);
    printk("%s\n", line.c_str());
#else
    static_cast<void>(line);
    static_cast<void>(value);
#endif
}
} // namespace detail

/** @brief Formats `args` after a "[seconds.millis] L tag: " prefix and writes one line. */
template <typename... Args>
void write(level value, const char* tag, const Args&... args) noexcept
{
    if (!enabled(value))
    {
        return;
    }
    line_builder line;
    detail::append_prefix(line, value, tag);
    line.build(args...);
    detail::emit(line, value);
}

template <typename... Args>
void debug(const char* tag, const Args&... args) noexcept
{
    write(level::debug, tag, args...);
}

template <typename... Args>
void info(const char* tag, const Args&... args) noexcept
{
    write(level::info, tag, args...);
}

template <typename... Args>
void warning(const char* tag, const Args&... args) noexcept
{
    write(level::warning, tag, args...);
}

template <typename... Args>
void error(const char* tag, const Args&... args) noexcept
{
    write(level::error, tag, args...);
}

/** @brief Short castle::status name for logs. */
inline const char* to_string(castle::status value) noexcept
{
    switch (value)
    {
        case castle::status::ok: { return "ok"; }
        case castle::status::full: { return "full"; }
        case castle::status::empty: { return "empty"; }
        case castle::status::out_of_range: { return "out_of_range"; }
        case castle::status::not_found: { return "not_found"; }
        case castle::status::not_configured: { return "not_configured"; }
        case castle::status::invalid_config: { return "invalid_config"; }
        case castle::status::invalid_argument: { return "invalid_argument"; }
        case castle::status::system_call_error: { return "system_call_error"; }
        case castle::status::time_out: { return "time_out"; }
        case castle::status::parse_error: { return "parse_error"; }
        case castle::status::protocol_error: { return "protocol_error"; }
        case castle::status::unsupported: { return "unsupported"; }
        case castle::status::invalid_state: { return "invalid_state"; }
        case castle::status::unavailable: { return "unavailable"; }
        default: { break; }
    }
    return "error";
}

} // namespace log
} // namespace gnss

#endif // GNSS_COMMON_LOG_HPP

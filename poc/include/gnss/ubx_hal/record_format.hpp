/**
 * @file record_format.hpp
 * @brief Path helpers and chunk sizing for raw receiver recordings (one file per port).
 *
 * File `<prefix>.port<N>.rec` contains the exact byte stream received from the u-blox GNSS
 * chipset (raw UBX frames and/or NMEA sentences, with no custom file or chunk headers),
 * matching standard u-blox `.rec` / `.ubx` captures.
 */
#ifndef GNSS_HAL_RECORD_FORMAT_HPP
#define GNSS_HAL_RECORD_FORMAT_HPP

#include "gnss/common/types.hpp"
#include "gnss/config/service_config.hpp"

#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/dsa/string.hpp"
#include "castle/utility/string_builder.hpp"

#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
    #include <zephyr/fs/fs.h>
#elif CASTLE_USING_POSIX_APIS
    #include <sys/stat.h>
    #include <unistd.h>
#endif
namespace gnss
{
namespace hal
{
namespace record_format
{

static constexpr castle::size_type max_chunk = 1024U;

using path_type = castle::dsa::string<160U>;

/** @brief Builds `<prefix>.port<N>.rec`. */
inline castle::status make_path(const config::path_string& prefix, port_index port, path_type& output) noexcept
{
    castle::string_builder<160U> text;
    text.build(prefix, ".port", port, ".rec");
    if (text.truncated())
    {
        return castle::status::out_of_range;
    }
    return output.assign(text.view());
}

inline bool is_readable_file(const char* path) noexcept
{
#if CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)
    struct fs_dirent info{};
    return (path != nullptr) && (fs_stat(path, &info) == 0) && (info.type == FS_DIR_ENTRY_FILE);
#elif CASTLE_USING_POSIX_APIS
    struct stat info{};
    return (path != nullptr) && (::stat(path, &info) == 0) && !S_ISDIR(info.st_mode)
        && (::access(path, R_OK) == 0);
#else
    static_cast<void>(path);
    return false;
#endif
}

/** @brief Resolves `<prefix>.port<N>.rec`, or `prefix` directly on port 0 when given a file path. */
inline castle::status resolve_replay_path(const config::path_string& prefix, port_index port,
                                          path_type& output) noexcept
{
    const castle::status built = make_path(prefix, port, output);
    if ((built == castle::status::ok) && is_readable_file(output.c_str()))
    {
        return castle::status::ok;
    }
    path_type direct{};
    if ((port == control_port) && (direct.assign(prefix.view()) == castle::status::ok)
        && is_readable_file(direct.c_str()))
    {
        output = direct;
        return castle::status::ok;
    }
    return (built == castle::status::ok) ? castle::status::not_found : built;
}

} // namespace record_format
} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_RECORD_FORMAT_HPP

/**
 * @file ubx_config_file.hpp
 * @brief Loads the desired receiver configuration (`/etc/ubx_config.cfg`) into a fixed map.
 *
 * Format: one `KEY = VALUE` per line, no sections, `#`/`;` comments. A key is either a u-blox
 * key name as used by the gnss_wrapper_poc ini (`uart1_baudrate`, also `CFG-UART1-BAUDRATE`) or a
 * key ID in decimal or `0x` hexadecimal. Values are decimal or `0x` hexadecimal; negative values
 * are accepted for signed keys. The value width follows the key's size code. Parsing uses
 * castle::serialization::ini, names resolve through castle's UBX key table.
 */
#ifndef GNSS_HAL_UBX_CONFIG_FILE_HPP
#define GNSS_HAL_UBX_CONFIG_FILE_HPP

#include "castle/core/status.hpp"
#include "castle/dsa/vector.hpp"
#include "castle_ext/protocols/ubx/messages/detail/cfg_data.hpp"
#include "castle_ext/protocols/ubx/ubx_config.hpp"

namespace gnss
{
namespace hal
{

class ubx_config_file
{
public:
    /** @brief Two UBX-CFG-VALGET/VALSET transactions worth of keys. */
    static constexpr castle::size_type max_entries = 2U * castle::protocols::ubx::messages::CFG_MAX_KEYS;
    static constexpr castle::size_type max_file_size = 8192U;

    using entry = castle::protocols::ubx::config::config_entry;
    using entries = castle::dsa::vector<entry, max_entries>;

    /** @brief Parses `path` into `output` (cleared first). Logs the reason of any failure. */
    static castle::status load(const char* path, entries& output) noexcept;

    /** @brief Masks a raw value to the width encoded in `key_id`. */
    static uint64_t mask_to_width(uint32_t key_id, uint64_t raw) noexcept;
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_UBX_CONFIG_FILE_HPP

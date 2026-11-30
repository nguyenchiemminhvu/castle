#include "gnss/ubx_hal/ubx_config_file.hpp"

#include "gnss/common/log.hpp"

#include "castle/dsa/array.hpp"
#include "castle/dsa/string_view.hpp"
#include "castle_ext/codecs/hex.hpp"
#include "castle_ext/io/file/file.hpp"
#include "castle_ext/protocols/ubx/config_keys.hpp"
#include "castle_ext/protocols/ubx/ubx.hpp"
#include "castle_ext/serialization/ini.hpp"

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "ubx-config";

namespace ini = castle::serialization::ini;
using castle::dsa::string_view;

/** @brief INI document sized for the configuration file: no sections, key names or numeric IDs. */
using config_document =
    ini::document<ubx_config_file::max_entries, 8U, castle::protocols::ubx::config::MAX_KEY_NAME_LENGTH + 4U, 32U>;

/** @brief Parses `0x` hexadecimal (up to 16 digits) with Castle's hex codec. */
bool parse_hex(string_view digits, uint64_t& value) noexcept
{
    if (digits.empty() || (digits.size() > 16U))
    {
        return false;
    }
    char padded[16U] = {};
    const castle::size_type length = digits.size() + (digits.size() % 2U);
    const castle::size_type offset = length - digits.size();
    padded[0U] = '0';
    for (castle::size_type i = 0U; i < digits.size(); ++i)
    {
        padded[offset + i] = digits[i];
    }
    uint8_t bytes[8U] = {};
    castle::size_type decoded = 0U;
    if (castle::codecs::hex_decode(padded, length, bytes, sizeof(bytes), decoded) != castle::status::ok)
    {
        return false;
    }
    value = 0U;
    for (castle::size_type i = 0U; i < decoded; ++i)
    {
        value = (value << 8U) | bytes[i];
    }
    return true;
}

/** @brief Parses a decimal (optionally negative) or `0x` hexadecimal token into a raw 64-bit pattern. */
bool parse_number(string_view text, uint64_t& raw) noexcept
{
    if ((text.size() > 2U) && (text[0U] == '0') && ((text[1U] == 'x') || (text[1U] == 'X')))
    {
        return parse_hex(string_view(text.data() + 2U, text.size() - 2U), raw);
    }
    uint64_t unsigned_value = 0U;
    if (ini::parse_integer(text, unsigned_value) == castle::status::ok)
    {
        raw = unsigned_value;
        return true;
    }
    int64_t signed_value = 0;
    if (ini::parse_integer(text, signed_value) == castle::status::ok)
    {
        raw = static_cast<uint64_t>(signed_value);
        return true;
    }
    return false;
}

/** @brief Resolves a key token: a u-blox key name (`uart1_baudrate`, `CFG-UART1-BAUDRATE`) or a numeric ID. */
bool parse_key(string_view text, uint32_t& key_id) noexcept
{
    if (text.empty())
    {
        return false;
    }
    if ((text[0U] >= '0') && (text[0U] <= '9'))
    {
        uint64_t number = 0U;
        if (!parse_number(text, number) || (number > 0xFFFFFFFFULL))
        {
            return false;
        }
        key_id = static_cast<uint32_t>(number);
        return true;
    }
    return castle::protocols::ubx::config::find_key_id(text, key_id);
}

castle::status read_file(const char* path, castle::dsa::array<char, ubx_config_file::max_file_size>& buffer,
                         castle::size_type& size) noexcept
{
    size = 0U;
    castle::io::file::basic_file file;
    int error = 0;
    castle::status result = file.open(castle::io::file::file_config(path, true), &error);
    if (result != castle::status::ok)
    {
        log::error(tag, "cannot open ", path, " (errno ", error, ")");
        return result;
    }
    int64_t file_size = 0;
    result = file.size(file_size);
    if ((result == castle::status::ok)
        && ((file_size < 0) || (static_cast<uint64_t>(file_size) > ubx_config_file::max_file_size)))
    {
        log::error(tag, path, " is ", file_size, " bytes, limit ", ubx_config_file::max_file_size);
        result = castle::status::out_of_range;
    }
    if (result == castle::status::ok)
    {
        result = file.read_exact(buffer.data(), static_cast<castle::size_type>(file_size), size);
        if (result == castle::status::empty)
        {
            result = castle::status::ok;   // shorter than reported (procfs-like files)
        }
    }
    static_cast<void>(file.close());
    return result;
}

} // namespace

uint64_t ubx_config_file::mask_to_width(uint32_t key_id, uint64_t raw) noexcept
{
    const uint8_t width = castle::protocols::ubx::value_byte_size(key_id);
    if ((width == 0U) || (width >= 8U))
    {
        return raw;
    }
    return raw & ((1ULL << (8U * width)) - 1ULL);
}

castle::status ubx_config_file::load(const char* path, entries& output) noexcept
{
    output.clear();
    castle::dsa::array<char, max_file_size> buffer{};
    castle::size_type size = 0U;
    castle::status result = read_file(path, buffer, size);
    if (result != castle::status::ok)
    {
        return result;
    }

    config_document document{};
    const ini::result parsed = ini::parse(document, string_view(buffer.data(), size));
    if (!parsed.succeeded())
    {
        log::error(tag, path, ":", parsed.line, ":", parsed.column, " parse error (code ",
                   static_cast<uint8_t>(parsed.code), ")");
        return parsed.status;
    }

    for (castle::size_type index = 0U; index < document.size(); ++index)
    {
        if (!document.section(index).empty())
        {
            log::warning(tag, "ignoring sectioned key ", document.key(index));
            continue;
        }
        uint32_t key_id = 0U;
        uint64_t value = 0U;
        if (!parse_key(document.key(index), key_id))
        {
            log::error(tag, "unknown key '", document.key(index), "' (neither a u-blox key name nor a key id)");
            return castle::status::parse_error;
        }
        if (castle::protocols::ubx::value_byte_size(key_id) == 0U)
        {
            log::error(tag, "key ", key_id, " has an unknown size code");
            return castle::status::invalid_config;
        }
        if (!parse_number(document.value(index), value))
        {
            log::error(tag, "invalid value '", document.value(index), "' for key ", key_id);
            return castle::status::parse_error;
        }
        entry item{};
        item.key_id = key_id;
        item.value = castle::protocols::ubx::config::config_value(mask_to_width(key_id, value));

        bool replaced = false;
        for (entry& existing : output)
        {
            if (existing.key_id == key_id)
            {
                existing.value = item.value;
                replaced = true;
                break;
            }
        }
        if (!replaced && (output.push_back(item) != castle::status::ok))
        {
            log::error(tag, "more than ", max_entries, " keys in ", path);
            return castle::status::full;
        }
    }
    if (output.empty())
    {
        log::warning(tag, path, " contains no keys");
    }
    return castle::status::ok;
}

} // namespace hal
} // namespace gnss

// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file sd.hpp
 * @brief Fixed-capacity SOME/IP Service Discovery (SOME/IP-SD) message model and wire codec.
 *
 * Implements AUTOSAR PRS_SOMEIPSD service entries (`FindService`, `OfferService`,
 * `StopOfferService`), eventgroup entries (`SubscribeEventgroup`, `StopSubscribeEventgroup`,
 * `SubscribeEventgroupAck`, `SubscribeEventgroupNack`), and IPv4/IPv6 endpoint, multicast,
 * and SD-endpoint options with automatic option deduplication and zero heap allocation.
 */
#ifndef CASTLE_EXT_PROTOCOLS_SOMEIP_SD_HPP
#define CASTLE_EXT_PROTOCOLS_SOMEIP_SD_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/utility/bytes.hpp"
#include "castle_ext/net/endpoint.hpp"
#include "castle_ext/protocols/someip/codec.hpp"
#include "castle_ext/protocols/someip/types.hpp"

#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace someip
{

/** @brief SOME/IP-SD Flags bit 7: Reboot Flag (PRS_SOMEIPSD_00255). */
static CASTLE_CONSTEXPR uint8_t sd_flag_reboot = 0x80U;
/** @brief SOME/IP-SD Flags bit 6: Unicast Flag (PRS_SOMEIPSD_00258). */
static CASTLE_CONSTEXPR uint8_t sd_flag_unicast = 0x40U;
/** @brief SOME/IP-SD Flags bit 5: Explicit Initial Data Control Flag. */
static CASTLE_CONSTEXPR uint8_t sd_flag_explicit_initial_data = 0x20U;

/** @brief Minimum wire size of a SOME/IP-SD payload (Flags+Reserved[4] + EntriesLen[4] + OptionsLen[4]). */
static CASTLE_CONSTEXPR size_type sd_min_payload_size = 12U;
/** @brief Fixed wire size of one SOME/IP-SD entry in bytes. */
static CASTLE_CONSTEXPR size_type sd_entry_wire_size = 16U;
/** @brief Option `Length` field value for IPv4 Endpoint/Multicast/SD-Endpoint options (total 12B). */
static CASTLE_CONSTEXPR uint16_t sd_ipv4_option_length = 0x0009U;
/** @brief Option `Length` field value for IPv6 Endpoint/Multicast/SD-Endpoint options (total 24B). */
static CASTLE_CONSTEXPR uint16_t sd_ipv6_option_length = 0x0015U;

/** @brief SOME/IP-SD Entry Type values on the wire (PRS_SOMEIPSD_00269). */
enum class sd_entry_type : uint8_t
{
    find_service = 0x00U,
    offer_service = 0x01U,
    subscribe_eventgroup = 0x06U,
    subscribe_eventgroup_ack = 0x07U
};

/** @brief SOME/IP-SD Option Type values on the wire (PRS_SOMEIPSD_00279). */
enum class sd_option_type : uint8_t
{
    unknown = 0x00U,
    configuration = 0x01U,
    load_balancing = 0x02U,
    ipv4_endpoint = 0x04U,
    ipv6_endpoint = 0x06U,
    ipv4_multicast = 0x14U,
    ipv6_multicast = 0x16U,
    ipv4_sd_endpoint = 0x24U,
    ipv6_sd_endpoint = 0x26U
};

/** @brief Tests whether `type` is a Service Entry (`FindService` / `OfferService`). */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_service_entry(sd_entry_type type) CASTLE_NOEXCEPT
{
    return type == sd_entry_type::find_service || type == sd_entry_type::offer_service;
}

/** @brief Tests whether `type` is an Eventgroup Entry (`Subscribe` / `SubscribeAck`). */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_eventgroup_entry(sd_entry_type type) CASTLE_NOEXCEPT
{
    return type == sd_entry_type::subscribe_eventgroup ||
           type == sd_entry_type::subscribe_eventgroup_ack;
}

/**
 * @brief Fixed 16-byte SOME/IP-SD entry model covering both Service and Eventgroup entries.
 *
 * StopOfferService is represented by `type == offer_service` with `ttl == 0`.
 * StopSubscribeEventgroup is `type == subscribe_eventgroup` with `ttl == 0`.
 * SubscribeEventgroupNack is `type == subscribe_eventgroup_ack` with `ttl == 0`.
 */
struct sd_entry
{
    sd_entry_type type = sd_entry_type::find_service;
    uint8_t index_first_options = 0U;
    uint8_t index_second_options = 0U;
    uint8_t num_first_options = 0U;
    uint8_t num_second_options = 0U;
    uint16_t service_id = 0U;
    uint16_t instance_id = 0U;
    uint8_t major_version = default_interface_version;
    uint32_t ttl = infinite_ttl_seconds;
    uint32_t minor_version = 0U;
    uint16_t eventgroup_id = 0U;
    uint8_t counter = 0U;
    bool initial_data_requested = false;

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_stop_offer() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_entry_type::offer_service && ttl == 0U;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_stop_subscribe() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_entry_type::subscribe_eventgroup && ttl == 0U;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_nack() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_entry_type::subscribe_eventgroup_ack && ttl == 0U;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_find_service(
        uint16_t service,
        uint16_t instance = any_instance_id,
        uint8_t major = any_major_version,
        uint32_t minor = any_minor_version,
        uint32_t ttl_sec = infinite_ttl_seconds) CASTLE_NOEXCEPT
    {
        sd_entry entry{};
        entry.type = sd_entry_type::find_service;
        entry.service_id = service;
        entry.instance_id = instance;
        entry.major_version = major;
        entry.ttl = ttl_sec & 0xFFFFFFU;
        entry.minor_version = minor;
        return entry;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_offer_service(
        uint16_t service,
        uint16_t instance,
        uint8_t major = default_interface_version,
        uint32_t minor = 0U,
        uint32_t ttl_sec = infinite_ttl_seconds) CASTLE_NOEXCEPT
    {
        sd_entry entry{};
        entry.type = sd_entry_type::offer_service;
        entry.service_id = service;
        entry.instance_id = instance;
        entry.major_version = major;
        entry.ttl = ttl_sec & 0xFFFFFFU;
        entry.minor_version = minor;
        return entry;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_stop_offer_service(
        uint16_t service,
        uint16_t instance,
        uint8_t major = default_interface_version,
        uint32_t minor = 0U) CASTLE_NOEXCEPT
    {
        return make_offer_service(service, instance, major, minor, 0U);
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_subscribe_eventgroup(
        uint16_t service,
        uint16_t instance,
        uint16_t eventgroup,
        uint8_t major = default_interface_version,
        uint32_t ttl_sec = infinite_ttl_seconds,
        uint8_t count = 0U,
        bool request_initial = false) CASTLE_NOEXCEPT
    {
        sd_entry entry{};
        entry.type = sd_entry_type::subscribe_eventgroup;
        entry.service_id = service;
        entry.instance_id = instance;
        entry.major_version = major;
        entry.ttl = ttl_sec & 0xFFFFFFU;
        entry.eventgroup_id = eventgroup;
        entry.counter = static_cast<uint8_t>(count & 0x0FU);
        entry.initial_data_requested = request_initial;
        return entry;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_stop_subscribe_eventgroup(
        uint16_t service,
        uint16_t instance,
        uint16_t eventgroup,
        uint8_t major = default_interface_version,
        uint8_t count = 0U) CASTLE_NOEXCEPT
    {
        return make_subscribe_eventgroup(service, instance, eventgroup, major, 0U, count, false);
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_subscribe_ack(
        uint16_t service,
        uint16_t instance,
        uint16_t eventgroup,
        uint8_t major = default_interface_version,
        uint32_t ttl_sec = infinite_ttl_seconds,
        uint8_t count = 0U) CASTLE_NOEXCEPT
    {
        sd_entry entry{};
        entry.type = sd_entry_type::subscribe_eventgroup_ack;
        entry.service_id = service;
        entry.instance_id = instance;
        entry.major_version = major;
        entry.ttl = ttl_sec & 0xFFFFFFU;
        entry.eventgroup_id = eventgroup;
        entry.counter = static_cast<uint8_t>(count & 0x0FU);
        return entry;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_entry make_subscribe_nack(
        uint16_t service,
        uint16_t instance,
        uint16_t eventgroup,
        uint8_t major = default_interface_version,
        uint8_t count = 0U) CASTLE_NOEXCEPT
    {
        return make_subscribe_ack(service, instance, eventgroup, major, 0U, count);
    }
};

/**
 * @brief Fixed-size SOME/IP-SD option model for IPv4/IPv6 Endpoint, Multicast, and SD-Endpoint options.
 *
 * Uninterpreted options encountered during decode (such as Configuration or Load Balancing)
 * are preserved as `type`-tagged placeholders so wire option indices referenced by entries
 * remain 1-to-1 aligned with `sd_message::options[]`.
 */
struct sd_option
{
    sd_option_type type = sd_option_type::unknown;
    transport_protocol protocol = transport_protocol::udp;
    castle::net::endpoint endpoint{};

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_ip_option() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_option_type::ipv4_endpoint ||
               type == sd_option_type::ipv6_endpoint ||
               type == sd_option_type::ipv4_multicast ||
               type == sd_option_type::ipv6_multicast ||
               type == sd_option_type::ipv4_sd_endpoint ||
               type == sd_option_type::ipv6_sd_endpoint;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_unicast_endpoint() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_option_type::ipv4_endpoint || type == sd_option_type::ipv6_endpoint;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_multicast_endpoint() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == sd_option_type::ipv4_multicast || type == sd_option_type::ipv6_multicast;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_option make_endpoint(
        castle::net::endpoint CASTLE_CONST& ep,
        transport_protocol proto) CASTLE_NOEXCEPT
    {
        sd_option opt{};
        opt.type = (ep.family() == castle::net::address_family::ipv4)
                       ? sd_option_type::ipv4_endpoint
                       : sd_option_type::ipv6_endpoint;
        opt.protocol = proto;
        opt.endpoint = ep;
        return opt;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_option make_multicast(
        castle::net::endpoint CASTLE_CONST& ep,
        transport_protocol proto = transport_protocol::udp) CASTLE_NOEXCEPT
    {
        sd_option opt{};
        opt.type = (ep.family() == castle::net::address_family::ipv4)
                       ? sd_option_type::ipv4_multicast
                       : sd_option_type::ipv6_multicast;
        opt.protocol = proto;
        opt.endpoint = ep;
        return opt;
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR sd_option make_sd_endpoint(
        castle::net::endpoint CASTLE_CONST& ep,
        transport_protocol proto = transport_protocol::udp) CASTLE_NOEXCEPT
    {
        sd_option opt{};
        opt.type = (ep.family() == castle::net::address_family::ipv4)
                       ? sd_option_type::ipv4_sd_endpoint
                       : sd_option_type::ipv6_sd_endpoint;
        opt.protocol = proto;
        opt.endpoint = ep;
        return opt;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(sd_option CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return type == other.type && protocol == other.protocol && endpoint == other.endpoint;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(sd_option CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/** @brief Resolved transport endpoints attached to a SOME/IP-SD entry's option runs. */
struct sd_resolved_endpoints
{
    castle::net::endpoint udp_endpoint{};
    bool has_udp = false;
    castle::net::endpoint tcp_endpoint{};
    bool has_tcp = false;
    castle::net::endpoint multicast_endpoint{};
    bool has_multicast = false;
};

/**
 * @brief Fixed-capacity SOME/IP-SD message holding entries and deduplicated options.
 * @tparam MaxEntries Maximum entries per SD PDU.
 * @tparam MaxOptions Maximum options per SD PDU (capped at 255 due to 8-bit wire option indices).
 */
template <size_type MaxEntries = 16U, size_type MaxOptions = 16U>
struct sd_message
{
    static_assert(MaxEntries > 0U, "SOME/IP-SD message must hold at least one entry");
    static_assert(MaxOptions > 0U && MaxOptions <= 255U, "SOME/IP-SD option capacity must be in 1..255");

    static CASTLE_CONSTEXPR size_type max_entries = MaxEntries;
    static CASTLE_CONSTEXPR size_type max_options = MaxOptions;

    uint8_t flags = static_cast<uint8_t>(sd_flag_reboot | sd_flag_unicast);
    sd_entry entries[MaxEntries]{};
    size_type entry_count = 0U;
    sd_option options[MaxOptions]{};
    size_type option_count = 0U;

    void clear() CASTLE_NOEXCEPT
    {
        flags = static_cast<uint8_t>(sd_flag_reboot | sd_flag_unicast);
        entry_count = 0U;
        option_count = 0U;
    }

    /**
     * @brief Appends an option or reuses an identical existing option index (PRS_SOMEIPSD_00165).
     */
    castle::status add_or_find_option(sd_option CASTLE_CONST& opt, uint8_t& index_out) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < option_count; ++i)
        {
            if (options[i] == opt)
            {
                index_out = static_cast<uint8_t>(i);
                return castle::status::ok;
            }
        }
        if (option_count >= MaxOptions)
        {
            return castle::status::full;
        }
        index_out = static_cast<uint8_t>(option_count);
        options[option_count] = opt;
        ++option_count;
        return castle::status::ok;
    }

    /** @brief Appends an entry that references zero options. */
    castle::status add_entry(sd_entry CASTLE_CONST& entry) CASTLE_NOEXCEPT
    {
        if (entry_count >= MaxEntries)
        {
            return castle::status::full;
        }
        entries[entry_count] = entry;
        ++entry_count;
        return castle::status::ok;
    }

    /**
     * @brief Appends an entry along with one or two endpoint options (e.g. UDP + TCP).
     *
     * When two options are supplied, tries to place them in one contiguous option run
     * (`num_first_options = 2`) if adjacent, or uses the 1st and 2nd option runs (`1 + 1`)
     * when deduplication reuses non-adjacent option slots.
     */
    castle::status add_entry_with_endpoints(
        sd_entry entry,
        sd_option CASTLE_CONST* first_opt,
        sd_option CASTLE_CONST* second_opt = nullptr) CASTLE_NOEXCEPT
    {
        if (entry_count >= MaxEntries)
        {
            return castle::status::full;
        }
        entry.index_first_options = 0U;
        entry.index_second_options = 0U;
        entry.num_first_options = 0U;
        entry.num_second_options = 0U;

        if (first_opt != nullptr)
        {
            uint8_t idx1 = 0U;
            CASTLE_CONST castle::status s1 = add_or_find_option(*first_opt, idx1);
            if (!castle::succeeded(s1))
            {
                return s1;
            }
            entry.index_first_options = idx1;
            entry.num_first_options = 1U;

            if (second_opt != nullptr)
            {
                uint8_t idx2 = 0U;
                CASTLE_CONST castle::status s2 = add_or_find_option(*second_opt, idx2);
                if (!castle::succeeded(s2))
                {
                    return s2;
                }
                if (idx2 == static_cast<uint8_t>(idx1 + 1U))
                {
                    entry.num_first_options = 2U;
                }
                else
                {
                    entry.index_second_options = idx2;
                    entry.num_second_options = 1U;
                }
            }
        }
        else if (second_opt != nullptr)
        {
            uint8_t idx = 0U;
            CASTLE_CONST castle::status s = add_or_find_option(*second_opt, idx);
            if (!castle::succeeded(s))
            {
                return s;
            }
            entry.index_first_options = idx;
            entry.num_first_options = 1U;
        }

        entries[entry_count] = entry;
        ++entry_count;
        return castle::status::ok;
    }

    /**
     * @brief Extracts the UDP, TCP, and multicast endpoints referenced by `entry`.
     * @return `ok`, or `parse_error` if an option run points past `option_count`.
     */
    CASTLE_NODISCARD castle::status resolve_endpoints(
        sd_entry CASTLE_CONST& entry,
        sd_resolved_endpoints& out) CASTLE_CONST CASTLE_NOEXCEPT
    {
        out = sd_resolved_endpoints{};
        CASTLE_CONST castle::status s1 = apply_option_run(
            entry.index_first_options, entry.num_first_options, out);
        if (!castle::succeeded(s1))
        {
            return s1;
        }
        return apply_option_run(entry.index_second_options, entry.num_second_options, out);
    }

private:
    castle::status apply_option_run(
        uint8_t start_index,
        uint8_t count,
        sd_resolved_endpoints& out) CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (count == 0U)
        {
            return castle::status::ok;
        }
        if ((static_cast<size_type>(start_index) + static_cast<size_type>(count)) > option_count)
        {
            return castle::status::parse_error;
        }
        for (uint8_t i = 0U; i < count; ++i)
        {
            sd_option CASTLE_CONST& opt = options[static_cast<size_type>(start_index) + i];
            if (opt.is_unicast_endpoint())
            {
                if (opt.protocol == transport_protocol::udp)
                {
                    out.udp_endpoint = opt.endpoint;
                    out.has_udp = true;
                }
                else if (opt.protocol == transport_protocol::tcp)
                {
                    out.tcp_endpoint = opt.endpoint;
                    out.has_tcp = true;
                }
            }
            else if (opt.is_multicast_endpoint())
            {
                out.multicast_endpoint = opt.endpoint;
                out.has_multicast = true;
            }
        }
        return castle::status::ok;
    }
};

namespace detail
{

CASTLE_INLINE void encode_sd_entry(sd_entry CASTLE_CONST& entry, uint8_t* out) CASTLE_NOEXCEPT
{
    castle::write_be8(out + 0U, static_cast<uint8_t>(entry.type));
    castle::write_be8(out + 1U, entry.index_first_options);
    castle::write_be8(out + 2U, entry.index_second_options);
    CASTLE_CONST uint8_t packed_counts = static_cast<uint8_t>(
        ((entry.num_first_options & 0x0FU) << 4U) | (entry.num_second_options & 0x0FU));
    castle::write_be8(out + 3U, packed_counts);
    castle::write_be16(out + 4U, entry.service_id);
    castle::write_be16(out + 6U, entry.instance_id);
    castle::write_be8(out + 8U, entry.major_version);
    castle::write_be8(out + 9U, static_cast<uint8_t>((entry.ttl >> 16U) & 0xFFU));
    castle::write_be8(out + 10U, static_cast<uint8_t>((entry.ttl >> 8U) & 0xFFU));
    castle::write_be8(out + 11U, static_cast<uint8_t>(entry.ttl & 0xFFU));

    if (is_service_entry(entry.type))
    {
        castle::write_be32(out + 12U, entry.minor_version);
    }
    else
    {
        uint16_t flags_and_counter = static_cast<uint16_t>(entry.counter & 0x0FU);
        if (entry.initial_data_requested)
        {
            flags_and_counter = static_cast<uint16_t>(flags_and_counter | 0x0080U);
        }
        castle::write_be16(out + 12U, flags_and_counter);
        castle::write_be16(out + 14U, entry.eventgroup_id);
    }
}

CASTLE_INLINE castle::status decode_sd_entry(CASTLE_CONST uint8_t* in, sd_entry& out) CASTLE_NOEXCEPT
{
    out = sd_entry{};
    CASTLE_CONST uint8_t raw_type = castle::read_be8(in + 0U);
    out.type = static_cast<sd_entry_type>(raw_type);
    out.index_first_options = castle::read_be8(in + 1U);
    out.index_second_options = castle::read_be8(in + 2U);
    CASTLE_CONST uint8_t counts = castle::read_be8(in + 3U);
    out.num_first_options = static_cast<uint8_t>((counts >> 4U) & 0x0FU);
    out.num_second_options = static_cast<uint8_t>(counts & 0x0FU);
    out.service_id = castle::read_be16(in + 4U);
    out.instance_id = castle::read_be16(in + 6U);
    out.major_version = castle::read_be8(in + 8U);
    out.ttl = (static_cast<uint32_t>(castle::read_be8(in + 9U)) << 16U) |
              (static_cast<uint32_t>(castle::read_be8(in + 10U)) << 8U) |
              static_cast<uint32_t>(castle::read_be8(in + 11U));

    if (is_service_entry(out.type))
    {
        out.minor_version = castle::read_be32(in + 12U);
        return castle::status::ok;
    }
    if (is_eventgroup_entry(out.type))
    {
        CASTLE_CONST uint16_t flags_and_counter = castle::read_be16(in + 12U);
        out.initial_data_requested = (flags_and_counter & 0x0080U) != 0U;
        out.counter = static_cast<uint8_t>(flags_and_counter & 0x0FU);
        out.eventgroup_id = castle::read_be16(in + 14U);
        return castle::status::ok;
    }
    return castle::status::unsupported;
}

CASTLE_INLINE castle::status encode_sd_option(
    sd_option CASTLE_CONST& opt,
    uint8_t* output,
    size_type capacity,
    size_type& written) CASTLE_NOEXCEPT
{
    written = 0U;
    if (!opt.is_ip_option())
    {
        return castle::status::invalid_argument;
    }
    if (opt.protocol != transport_protocol::udp && opt.protocol != transport_protocol::tcp)
    {
        return castle::status::invalid_argument;
    }

    CASTLE_CONST bool is_v4 = (opt.type == sd_option_type::ipv4_endpoint ||
                               opt.type == sd_option_type::ipv4_multicast ||
                               opt.type == sd_option_type::ipv4_sd_endpoint);
    if (is_v4)
    {
        if (opt.endpoint.family() != castle::net::address_family::ipv4)
        {
            return castle::status::invalid_argument;
        }
        if (capacity < 12U)
        {
            return castle::status::full;
        }
        castle::write_be16(output + 0U, sd_ipv4_option_length);
        castle::write_be8(output + 2U, static_cast<uint8_t>(opt.type));
        castle::write_be8(output + 3U, 0U);
        CASTLE_CONST uint8_t* addr = opt.endpoint.address_bytes();
        output[4U] = addr[0U];
        output[5U] = addr[1U];
        output[6U] = addr[2U];
        output[7U] = addr[3U];
        castle::write_be8(output + 8U, 0U);
        castle::write_be8(output + 9U, static_cast<uint8_t>(opt.protocol));
        castle::write_be16(output + 10U, opt.endpoint.port());
        written = 12U;
        return castle::status::ok;
    }

    if (opt.endpoint.family() != castle::net::address_family::ipv6)
    {
        return castle::status::invalid_argument;
    }
    if (capacity < 24U)
    {
        return castle::status::full;
    }
    castle::write_be16(output + 0U, sd_ipv6_option_length);
    castle::write_be8(output + 2U, static_cast<uint8_t>(opt.type));
    castle::write_be8(output + 3U, 0U);
    CASTLE_CONST uint8_t* addr6 = opt.endpoint.address_bytes();
    for (size_type i = 0U; i < 16U; ++i)
    {
        output[4U + i] = addr6[i];
    }
    castle::write_be8(output + 20U, 0U);
    castle::write_be8(output + 21U, static_cast<uint8_t>(opt.protocol));
    castle::write_be16(output + 22U, opt.endpoint.port());
    written = 24U;
    return castle::status::ok;
}

CASTLE_INLINE castle::status decode_sd_option(
    CASTLE_CONST uint8_t* input,
    size_type size,
    sd_option& out,
    size_type& consumed) CASTLE_NOEXCEPT
{
    out = sd_option{};
    consumed = 0U;
    if (size < 4U)
    {
        return castle::status::parse_error;
    }

    CASTLE_CONST uint16_t opt_length = castle::read_be16(input + 0U);
    if (opt_length < 1U)
    {
        return castle::status::parse_error;
    }
    CASTLE_CONST size_type total_bytes = 3U + static_cast<size_type>(opt_length);
    if (total_bytes > size)
    {
        return castle::status::parse_error;
    }

    CASTLE_CONST sd_option_type opt_type = static_cast<sd_option_type>(castle::read_be8(input + 2U));
    out.type = opt_type;

    if (opt_type == sd_option_type::ipv4_endpoint ||
        opt_type == sd_option_type::ipv4_multicast ||
        opt_type == sd_option_type::ipv4_sd_endpoint)
    {
        if (opt_length != sd_ipv4_option_length)
        {
            return castle::status::parse_error;
        }
        CASTLE_CONST uint8_t proto = castle::read_be8(input + 9U);
        if (proto != static_cast<uint8_t>(transport_protocol::udp) &&
            proto != static_cast<uint8_t>(transport_protocol::tcp))
        {
            return castle::status::parse_error;
        }
        out.protocol = static_cast<transport_protocol>(proto);
        out.endpoint = castle::net::endpoint::ipv4(
            input[4U], input[5U], input[6U], input[7U], castle::read_be16(input + 10U));
        consumed = total_bytes;
        return castle::status::ok;
    }

    if (opt_type == sd_option_type::ipv6_endpoint ||
        opt_type == sd_option_type::ipv6_multicast ||
        opt_type == sd_option_type::ipv6_sd_endpoint)
    {
        if (opt_length != sd_ipv6_option_length)
        {
            return castle::status::parse_error;
        }
        CASTLE_CONST uint8_t proto = castle::read_be8(input + 21U);
        if (proto != static_cast<uint8_t>(transport_protocol::udp) &&
            proto != static_cast<uint8_t>(transport_protocol::tcp))
        {
            return castle::status::parse_error;
        }
        out.protocol = static_cast<transport_protocol>(proto);
        out.endpoint = castle::net::endpoint::ipv6(input + 4U, castle::read_be16(input + 22U));
        consumed = total_bytes;
        return castle::status::ok;
    }

    // Preserve unknown/configuration option slot alignment without failing the SD message.
    consumed = total_bytes;
    return castle::status::ok;
}

} // namespace detail

/**
 * @brief Encodes the payload body of a SOME/IP-SD message (excluding the 16-byte SOME/IP header).
 */
template <size_type MaxEntries, size_type MaxOptions>
CASTLE_NODISCARD castle::status encode_sd_payload(
    sd_message<MaxEntries, MaxOptions> CASTLE_CONST& msg,
    uint8_t* output,
    size_type capacity,
    size_type& bytes_written) CASTLE_NOEXCEPT
{
    bytes_written = 0U;
    if (output == nullptr)
    {
        return castle::status::invalid_argument;
    }
    if (msg.entry_count > MaxEntries || msg.option_count > MaxOptions)
    {
        return castle::status::invalid_argument;
    }

    CASTLE_CONST size_type entries_bytes = msg.entry_count * sd_entry_wire_size;
    if (capacity < sd_min_payload_size || (capacity - sd_min_payload_size) < entries_bytes)
    {
        return castle::status::full;
    }

    castle::write_be8(output + 0U, msg.flags);
    castle::write_be8(output + 1U, 0U);
    castle::write_be8(output + 2U, 0U);
    castle::write_be8(output + 3U, 0U);
    castle::write_be32(output + 4U, static_cast<uint32_t>(entries_bytes));

    size_type offset = 8U;
    for (size_type i = 0U; i < msg.entry_count; ++i)
    {
        detail::encode_sd_entry(msg.entries[i], output + offset);
        offset += sd_entry_wire_size;
    }

    CASTLE_CONST size_type options_len_pos = offset;
    offset += 4U;
    CASTLE_CONST size_type options_start = offset;

    for (size_type i = 0U; i < msg.option_count; ++i)
    {
        size_type opt_written = 0U;
        CASTLE_CONST castle::status opt_status = detail::encode_sd_option(
            msg.options[i], output + offset, capacity - offset, opt_written);
        if (!castle::succeeded(opt_status))
        {
            return opt_status;
        }
        offset += opt_written;
    }

    castle::write_be32(output + options_len_pos, static_cast<uint32_t>(offset - options_start));
    bytes_written = offset;
    return castle::status::ok;
}

/**
 * @brief Decodes the payload body of a SOME/IP-SD message (excluding the 16-byte SOME/IP header).
 */
template <size_type MaxEntries, size_type MaxOptions>
CASTLE_NODISCARD castle::status decode_sd_payload(
    CASTLE_CONST uint8_t* input,
    size_type size,
    sd_message<MaxEntries, MaxOptions>& out) CASTLE_NOEXCEPT
{
    out.clear();
    if (input == nullptr)
    {
        return castle::status::invalid_argument;
    }
    if (size < sd_min_payload_size)
    {
        return castle::status::parse_error;
    }

    out.flags = castle::read_be8(input + 0U);
    CASTLE_CONST uint32_t entries_bytes = castle::read_be32(input + 4U);
    if ((entries_bytes % sd_entry_wire_size) != 0U)
    {
        return castle::status::parse_error;
    }
    if (entries_bytes > (size - sd_min_payload_size))
    {
        return castle::status::parse_error;
    }

    size_type offset = 8U;
    CASTLE_CONST size_type entries_end = offset + static_cast<size_type>(entries_bytes);
    while (offset < entries_end)
    {
        sd_entry parsed{};
        CASTLE_CONST castle::status entry_status = detail::decode_sd_entry(input + offset, parsed);
        offset += sd_entry_wire_size;
        if (entry_status == castle::status::unsupported)
        {
            continue;
        }
        // LCOV_EXCL_START
        // Unreachable: decode_sd_entry only reports `ok` or `unsupported`, and `unsupported` is skipped above.
        if (!castle::succeeded(entry_status))
        {
            return entry_status;
        }
        // LCOV_EXCL_STOP
        if (out.entry_count >= MaxEntries)
        {
            return castle::status::full;
        }
        out.entries[out.entry_count] = parsed;
        ++out.entry_count;
    }

    CASTLE_CONST uint32_t options_bytes = castle::read_be32(input + offset);
    offset += 4U;
    if (options_bytes > (size - offset))
    {
        return castle::status::parse_error;
    }

    CASTLE_CONST size_type options_end = offset + static_cast<size_type>(options_bytes);
    while (offset < options_end)
    {
        sd_option opt{};
        size_type consumed = 0U;
        CASTLE_CONST castle::status opt_status = detail::decode_sd_option(
            input + offset, options_end - offset, opt, consumed);
        if (!castle::succeeded(opt_status))
        {
            return opt_status;
        }
        if (out.option_count >= MaxOptions)
        {
            return castle::status::full;
        }
        out.options[out.option_count] = opt;
        ++out.option_count;
        offset += consumed;
    }

    return castle::status::ok;
}

/**
 * @brief Encodes a complete SOME/IP-SD UDP frame (`16B SOME/IP header + SD payload`) advancing `counter`.
 */
template <size_type MaxEntries, size_type MaxOptions>
CASTLE_NODISCARD castle::status encode_sd_frame(
    sd_message<MaxEntries, MaxOptions> msg,
    session_counter& counter,
    uint8_t* output,
    size_type capacity,
    size_type& bytes_written) CASTLE_NOEXCEPT
{
    bytes_written = 0U;
    if (output == nullptr)
    {
        return castle::status::invalid_argument;
    }
    if (capacity < (header_size + sd_min_payload_size))
    {
        return castle::status::full;
    }

    if (counter.reboot_flag())
    {
        msg.flags = static_cast<uint8_t>(msg.flags | sd_flag_reboot);
    }
    else
    {
        msg.flags = static_cast<uint8_t>(msg.flags & static_cast<uint8_t>(~sd_flag_reboot));
    }

    size_type sd_bytes = 0U;
    CASTLE_CONST castle::status payload_status = encode_sd_payload(
        msg, output + header_size, capacity - header_size, sd_bytes);
    if (!castle::succeeded(payload_status))
    {
        return payload_status;
    }
    if (sd_bytes > max_udp_payload_size)
    {
        return castle::status::out_of_range;
    }

    header hdr{};
    hdr.service_id = sd_service_id;
    hdr.method_id = sd_method_id;
    hdr.length = minimum_length_field + static_cast<uint32_t>(sd_bytes);
    hdr.client_id = sd_client_id;
    hdr.session_id = counter.next();
    hdr.proto_version = protocol_version;
    hdr.interface_version = sd_interface_version;
    hdr.type = message_type::notification;
    hdr.code = return_code::ok;

    CASTLE_CONST castle::status hdr_status = encode_header(hdr, output, capacity);
    // LCOV_EXCL_START
    // Unreachable: capacity was checked against header_size + sd_min_payload_size and hdr.length >= 8.
    if (!castle::succeeded(hdr_status))
    {
        return hdr_status;
    }
    // LCOV_EXCL_STOP
    bytes_written = header_size + sd_bytes;
    return castle::status::ok;
}

/**
 * @brief Decodes a complete SOME/IP-SD UDP frame, validating SD header invariants (`0xFFFF`/`0x8100`/`0x02`).
 */
template <size_type MaxEntries, size_type MaxOptions>
CASTLE_NODISCARD castle::status decode_sd_frame(
    CASTLE_CONST uint8_t* input,
    size_type size,
    header& hdr_out,
    sd_message<MaxEntries, MaxOptions>& sd_out) CASTLE_NOEXCEPT
{
    castle::dsa::array_view<CASTLE_CONST uint8_t> payload{};
    size_type consumed = 0U;
    CASTLE_CONST castle::status frame_status = decode_frame(input, size, hdr_out, payload, consumed);
    if (!castle::succeeded(frame_status))
    {
        return frame_status;
    }
    if (!hdr_out.is_sd() ||
        hdr_out.proto_version != protocol_version ||
        hdr_out.interface_version != sd_interface_version ||
        hdr_out.type != message_type::notification ||
        hdr_out.code != return_code::ok)
    {
        return castle::status::protocol_error;
    }
    return decode_sd_payload(payload.data(), payload.size(), sd_out);
}

} // namespace someip
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_SOMEIP_SD_HPP

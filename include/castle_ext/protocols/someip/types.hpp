// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file types.hpp
 * @brief Fixed-size SOME/IP protocol constants, identifiers, headers, and message models.
 *
 * Defines the core wire constants, message types, return codes, session counters,
 * 16-byte SOME/IP header representation, non-owning message views, fixed-capacity
 * message buffers, and service-instance endpoint descriptors per AUTOSAR PRS_SOMEIP.
 * All types are value-based, allocation-free, exception-free, and STL-free.
 */
#ifndef CASTLE_EXT_PROTOCOLS_SOMEIP_TYPES_HPP
#define CASTLE_EXT_PROTOCOLS_SOMEIP_TYPES_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array_view.hpp"
#include "castle_ext/net/endpoint.hpp"

#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace someip
{

/** @brief SOME/IP wire protocol version (PRS_SOMEIP_00051). */
static CASTLE_CONSTEXPR uint8_t protocol_version = 0x01U;
/** @brief Default SOME/IP interface major version. */
static CASTLE_CONSTEXPR uint8_t default_interface_version = 0x01U;

/** @brief Wire size of the mandatory SOME/IP header in bytes. */
static CASTLE_CONSTEXPR size_type header_size = 16U;
/** @brief Bytes included in the SOME/IP Length field before payload bytes (ClientID..ReturnCode). */
static CASTLE_CONSTEXPR uint32_t minimum_length_field = 8U;
/** @brief Maximum single-PDU SOME/IP payload size over UDP in bytes (PRS_SOMEIP_00361). */
static CASTLE_CONSTEXPR size_type max_udp_payload_size = 1400U;
/** @brief Maximum single-PDU SOME/IP wire frame size over UDP (header + 1400B payload). */
static CASTLE_CONSTEXPR size_type max_udp_frame_size = header_size + max_udp_payload_size;

/** @brief Reserved Service ID for SOME/IP Service Discovery (PRS_SOMEIPSD_00150). */
static CASTLE_CONSTEXPR uint16_t sd_service_id = 0xFFFFU;
/** @brief Reserved Method/Event ID for SOME/IP Service Discovery. */
static CASTLE_CONSTEXPR uint16_t sd_method_id = 0x8100U;
/** @brief Reserved Client ID for SOME/IP Service Discovery. */
static CASTLE_CONSTEXPR uint16_t sd_client_id = 0x0000U;
/** @brief SOME/IP Service Discovery interface version. */
static CASTLE_CONSTEXPR uint8_t sd_interface_version = 0x01U;
/** @brief Standard UDP port commonly used by SOME/IP Service Discovery. */
static CASTLE_CONSTEXPR uint16_t sd_default_port = 30490U;

/** @brief TCP Magic Cookie Service ID (PRS_SOMEIP_00150). */
static CASTLE_CONSTEXPR uint16_t magic_cookie_service_id = 0xFFFFU;
/** @brief TCP Magic Cookie Method ID from client to server. */
static CASTLE_CONSTEXPR uint16_t magic_cookie_client_method_id = 0x0000U;
/** @brief TCP Magic Cookie Method ID from server to client. */
static CASTLE_CONSTEXPR uint16_t magic_cookie_server_method_id = 0x8000U;
/** @brief TCP Magic Cookie Length field value. */
static CASTLE_CONSTEXPR uint32_t magic_cookie_length = 8U;

/** @brief Wildcard Service ID matching any service in SD Find entries. */
static CASTLE_CONSTEXPR uint16_t any_service_id = 0xFFFFU;
/** @brief Wildcard Instance ID matching all instances (PRS_SOMEIPSD_00351). */
static CASTLE_CONSTEXPR uint16_t any_instance_id = 0xFFFFU;
/** @brief Wildcard Major Version matching any major interface version. */
static CASTLE_CONSTEXPR uint8_t any_major_version = 0xFFU;
/** @brief Wildcard Minor Version matching any minor interface version. */
static CASTLE_CONSTEXPR uint32_t any_minor_version = 0xFFFFFFFFU;
/** @brief Maximum 24-bit SD TTL value ("until next reboot", PRS_SOMEIPSD_00514). */
static CASTLE_CONSTEXPR uint32_t infinite_ttl_seconds = 0xFFFFFFU;

/** @brief Bit 15 distinguishes Event/Notifier IDs (1) from Method IDs (0). */
static CASTLE_CONSTEXPR uint16_t event_id_flag = 0x8000U;
/** @brief Bit 5 in Message Type indicates SOME/IP-TP segmentation. */
static CASTLE_CONSTEXPR uint8_t message_type_tp_flag = 0x20U;

/** @brief L4 transport protocol numbers carried in SOME/IP-SD Endpoint Options (IANA). */
enum class transport_protocol : uint8_t
{
    tcp = 0x06U,
    udp = 0x11U
};

/** @brief SOME/IP Message Type octet values (PRS_SOMEIP_00055). */
enum class message_type : uint8_t
{
    request = 0x00U,
    request_no_return = 0x01U,
    notification = 0x02U,
    request_ack = 0x40U,
    response = 0x80U,
    error = 0x81U,
    response_ack = 0xC0U,
    error_ack = 0xC1U,
    tp_request = 0x20U,
    tp_request_no_return = 0x21U,
    tp_notification = 0x22U,
    tp_request_ack = 0x60U,
    tp_response = 0xA0U,
    tp_error = 0xA1U,
    tp_response_ack = 0xE0U,
    tp_error_ack = 0xE1U
};

/** @brief SOME/IP Return Code octet values (PRS_SOMEIP_00191). */
enum class return_code : uint8_t
{
    ok = 0x00U,
    not_ok = 0x01U,
    unknown_service = 0x02U,
    unknown_method = 0x03U,
    not_ready = 0x04U,
    not_reachable = 0x05U,
    timeout = 0x06U,
    wrong_protocol_version = 0x07U,
    wrong_interface_version = 0x08U,
    malformed_message = 0x09U,
    wrong_message_type = 0x0AU,
    e2e_repeated = 0x0BU,
    e2e_wrong_sequence = 0x0CU,
    e2e = 0x0DU,
    e2e_not_available = 0x0EU,
    e2e_no_new_data = 0x0FU
};

/** @brief Client-side lifecycle state for an EventGroup subscription. */
enum class subscription_state : uint8_t
{
    unsubscribed = 0U,
    requested = 1U,
    subscribed = 2U,
    rejected = 3U
};

/** @brief Tests whether a 16-bit identifier lies in the Event/Notification range (bit 15 set). */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_event_id(uint16_t id) CASTLE_NOEXCEPT
{
    return (id & event_id_flag) != 0U;
}

/** @brief Tests whether a 16-bit identifier lies in the RPC Method range (bit 15 clear). */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_method_id(uint16_t id) CASTLE_NOEXCEPT
{
    return (id & event_id_flag) == 0U;
}

/** @brief Tests whether the SOME/IP-TP flag (0x20) is set on `type`. */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool has_tp_flag(message_type type) CASTLE_NOEXCEPT
{
    return (static_cast<uint8_t>(type) & message_type_tp_flag) != 0U;
}

/** @brief Returns `type` with the SOME/IP-TP flag cleared. */
CASTLE_NODISCARD CASTLE_CONSTEXPR message_type without_tp_flag(message_type type) CASTLE_NOEXCEPT
{
    return static_cast<message_type>(
        static_cast<uint8_t>(type) & static_cast<uint8_t>(~message_type_tp_flag));
}

/** @brief Tests whether `type` is a valid defined SOME/IP Message Type. */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_valid_message_type(uint8_t raw) CASTLE_NOEXCEPT
{
    CASTLE_CONST uint8_t base = static_cast<uint8_t>(raw & static_cast<uint8_t>(~message_type_tp_flag));
    return base == static_cast<uint8_t>(message_type::request) ||
           base == static_cast<uint8_t>(message_type::request_no_return) ||
           base == static_cast<uint8_t>(message_type::notification) ||
           base == static_cast<uint8_t>(message_type::request_ack) ||
           base == static_cast<uint8_t>(message_type::response) ||
           base == static_cast<uint8_t>(message_type::error) ||
           base == static_cast<uint8_t>(message_type::response_ack) ||
           base == static_cast<uint8_t>(message_type::error_ack);
}

/** @brief Tests whether `endpoint` holds an IPv4 (224.0.0.0/4) or IPv6 (ff00::/8) multicast address. */
CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_multicast_endpoint(
    castle::net::endpoint CASTLE_CONST& ep) CASTLE_NOEXCEPT
{
    if (ep.family() == castle::net::address_family::ipv4)
    {
        return (ep.address_bytes()[0] & 0xF0U) == 0xE0U;
    }
    return ep.address_bytes()[0] == 0xFFU;
}

/** @brief Maps a SOME/IP `return_code` into a deterministic `castle::status`. */
CASTLE_NODISCARD CASTLE_CONSTEXPR castle::status to_status(return_code code) CASTLE_NOEXCEPT
{
    switch (code)
    {
    case return_code::ok:
        return castle::status::ok;
    case return_code::unknown_service:
    case return_code::unknown_method:
        return castle::status::not_found;
    case return_code::not_ready:
    case return_code::not_reachable:
    case return_code::e2e_not_available:
        return castle::status::unavailable;
    case return_code::timeout:
        return castle::status::time_out;
    case return_code::wrong_protocol_version:
    case return_code::wrong_interface_version:
        return castle::status::unsupported;
    case return_code::malformed_message:
        return castle::status::parse_error;
    case return_code::e2e_no_new_data:
        return castle::status::empty;
    case return_code::not_ok:
    case return_code::wrong_message_type:
    case return_code::e2e_repeated:
    case return_code::e2e_wrong_sequence:
    case return_code::e2e:
    default:
        return castle::status::protocol_error;
    }
}

/** @brief Composite 32-bit SOME/IP Message ID (`Service ID << 16 | Method/Event ID`). */
struct message_id
{
    uint16_t service_id = 0U;
    uint16_t method_id = 0U;

    CASTLE_CONSTEXPR message_id() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR message_id(uint16_t service, uint16_t method) CASTLE_NOEXCEPT
        : service_id(service)
        , method_id(method)
    {
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR uint32_t to_u32() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return (static_cast<uint32_t>(service_id) << 16U) | static_cast<uint32_t>(method_id);
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR message_id from_u32(uint32_t raw) CASTLE_NOEXCEPT
    {
        return message_id(static_cast<uint16_t>(raw >> 16U),
                          static_cast<uint16_t>(raw & 0xFFFFU));
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(message_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return service_id == other.service_id && method_id == other.method_id;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(message_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/** @brief Composite 32-bit SOME/IP Request ID (`Client ID << 16 | Session ID`). */
struct request_id
{
    uint16_t client_id = 0U;
    uint16_t session_id = 0U;

    CASTLE_CONSTEXPR request_id() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR request_id(uint16_t client, uint16_t session) CASTLE_NOEXCEPT
        : client_id(client)
        , session_id(session)
    {
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR uint32_t to_u32() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return (static_cast<uint32_t>(client_id) << 16U) | static_cast<uint32_t>(session_id);
    }

    CASTLE_NODISCARD static CASTLE_CONSTEXPR request_id from_u32(uint32_t raw) CASTLE_NOEXCEPT
    {
        return request_id(static_cast<uint16_t>(raw >> 16U),
                          static_cast<uint16_t>(raw & 0xFFFFU));
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(request_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return client_id == other.client_id && session_id == other.session_id;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(request_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/**
 * @brief Non-zero SOME/IP Session ID generator (`0x0001 .. 0xFFFF`, wrapping to `0x0001`).
 *
 * Also tracks whether the counter has wrapped at least once so SOME/IP-SD senders can
 * populate the Reboot Flag (`true` from startup until the first wrap past `0xFFFF`).
 */
class session_counter
{
public:
    CASTLE_CONSTEXPR explicit session_counter(uint16_t initial = 1U) CASTLE_NOEXCEPT
        : next_id_(initial == 0U ? 1U : initial)
        , reboot_(true)
    {
    }

    /** @brief Returns the Reboot Flag state for the session ID that `next()` will emit next. */
    CASTLE_NODISCARD CASTLE_CONSTEXPR bool reboot_flag() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return reboot_;
    }

    /** @brief Peeks at the next session ID without advancing. */
    CASTLE_NODISCARD CASTLE_CONSTEXPR uint16_t current() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return next_id_;
    }

    /** @brief Emits the current session ID and advances in `1 .. 65535`. */
    uint16_t next() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint16_t emitted = next_id_;
        if (next_id_ == 0xFFFFU)
        {
            next_id_ = 1U;
            reboot_ = false;
        }
        else
        {
            ++next_id_;
        }
        return emitted;
    }

    /** @brief Resets the counter to startup state (`next == 1`, `reboot_flag == true`). */
    void reset(uint16_t initial = 1U) CASTLE_NOEXCEPT
    {
        next_id_ = (initial == 0U) ? 1U : initial;
        reboot_ = true;
    }

private:
    uint16_t next_id_;
    bool reboot_;
};

/** @brief Unique logical identifier of a SOME/IP service instance (`Service ID + Instance ID`). */
struct service_instance_id
{
    uint16_t service_id = 0U;
    uint16_t instance_id = 0U;

    CASTLE_CONSTEXPR service_instance_id() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR service_instance_id(uint16_t service, uint16_t instance) CASTLE_NOEXCEPT
        : service_id(service)
        , instance_id(instance)
    {
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(
        service_instance_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return service_id == other.service_id && instance_id == other.instance_id;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(
        service_instance_id CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/** @brief Network endpoint paired with its L4 transport protocol (UDP or TCP). */
struct transport_endpoint
{
    castle::net::endpoint endpoint{};
    transport_protocol protocol = transport_protocol::udp;

    CASTLE_CONSTEXPR transport_endpoint() CASTLE_DEFAULT;

    CASTLE_CONSTEXPR transport_endpoint(castle::net::endpoint CASTLE_CONST& ep,
                                        transport_protocol proto) CASTLE_NOEXCEPT
        : endpoint(ep)
        , protocol(proto)
    {
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator==(
        transport_endpoint CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return protocol == other.protocol && endpoint == other.endpoint;
    }

    CASTLE_NODISCARD CASTLE_CONSTEXPR bool operator!=(
        transport_endpoint CASTLE_CONST& other) CASTLE_CONST CASTLE_NOEXCEPT
    {
        return !(*this == other);
    }
};

/**
 * @brief Advertised or discovered SOME/IP service instance metadata (PRS_SOMEIP_00162).
 *
 * A service instance may expose a UDP endpoint, a TCP endpoint, or both. Different services
 * may share the same UDP/TCP port, whereas multiple instances of the same Service ID use
 * distinct endpoints so `(Service ID, IP, Protocol, Port)` uniquely identifies each instance.
 */
struct service_instance_info
{
    uint16_t service_id = 0U;
    uint16_t instance_id = 0U;
    uint8_t major_version = default_interface_version;
    uint32_t minor_version = 0U;
    uint32_t ttl_seconds = infinite_ttl_seconds;
    castle::net::endpoint udp_endpoint{};
    bool has_udp = false;
    castle::net::endpoint tcp_endpoint{};
    bool has_tcp = false;
};

/** @brief Decoded 16-byte SOME/IP message header. */
struct header
{
    uint16_t service_id = 0U;
    uint16_t method_id = 0U;
    uint32_t length = minimum_length_field;
    uint16_t client_id = 0U;
    uint16_t session_id = 1U;
    uint8_t proto_version = protocol_version;
    uint8_t interface_version = default_interface_version;
    message_type type = message_type::request;
    return_code code = return_code::ok;

    /** @brief Returns the payload byte count implied by `length` (`0` if malformed `< 8`). */
    CASTLE_NODISCARD CASTLE_CONSTEXPR uint32_t payload_size() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return length >= minimum_length_field ? (length - minimum_length_field) : 0U;
    }

    /** @brief Tests whether this header represents a TCP Magic Cookie resynchronization frame. */
    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_magic_cookie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return service_id == magic_cookie_service_id &&
               (method_id == magic_cookie_client_method_id ||
                method_id == magic_cookie_server_method_id) &&
               length == magic_cookie_length;
    }

    /** @brief Tests whether this header represents a SOME/IP-SD PDU (`0xFFFF` / `0x8100`). */
    CASTLE_NODISCARD CASTLE_CONSTEXPR bool is_sd() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return service_id == sd_service_id && method_id == sd_method_id;
    }

    /** @brief Builds a matching `RESPONSE` or `ERROR` header preserving `Message ID` and `Request ID`. */
    CASTLE_NODISCARD CASTLE_CONSTEXPR header make_reply(
        return_code reply_code = return_code::ok,
        message_type reply_type = message_type::response,
        uint32_t payload_bytes = 0U) CASTLE_CONST CASTLE_NOEXCEPT
    {
        header reply = *this;
        reply.length = minimum_length_field + payload_bytes;
        reply.proto_version = protocol_version;
        reply.type = reply_type;
        reply.code = reply_code;
        return reply;
    }
};

/** @brief Non-owning view over a decoded SOME/IP message and its transport origin. */
struct message_view
{
    header hdr{};
    castle::dsa::array_view<CASTLE_CONST uint8_t> payload{};
    castle::net::endpoint sender{};
    transport_protocol protocol = transport_protocol::udp;
    uint16_t instance_id = 0U;
};

/**
 * @brief Fixed-capacity owning SOME/IP message buffer.
 * @tparam PayloadCapacity Maximum payload bytes stored inline (defaults to UDP limit 1400).
 */
template <size_type PayloadCapacity = max_udp_payload_size>
struct message
{
    static_assert(PayloadCapacity > 0U, "SOME/IP message payload capacity must be positive");
    static CASTLE_CONSTEXPR size_type payload_capacity = PayloadCapacity;

    header hdr{};
    uint8_t payload[PayloadCapacity]{};
    size_type size = 0U;

    void clear() CASTLE_NOEXCEPT
    {
        hdr = header{};
        size = 0U;
    }

    castle::status set_payload(CASTLE_CONST uint8_t* bytes, size_type count) CASTLE_NOEXCEPT
    {
        if (bytes == nullptr && count != 0U)
        {
            return castle::status::invalid_argument;
        }
        if (count > PayloadCapacity)
        {
            return castle::status::full;
        }
        for (size_type i = 0U; i < count; ++i)
        {
            payload[i] = bytes[i];
        }
        size = count;
        hdr.length = minimum_length_field + static_cast<uint32_t>(count);
        return castle::status::ok;
    }

    CASTLE_NODISCARD castle::dsa::array_view<CASTLE_CONST uint8_t> payload_view() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::dsa::array_view<CASTLE_CONST uint8_t>(payload, size);
    }
};

} // namespace someip
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_SOMEIP_TYPES_HPP

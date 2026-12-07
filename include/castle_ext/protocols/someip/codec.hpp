// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file codec.hpp
 * @brief Deterministic SOME/IP header/frame codec, UDP multi-PDU walker, and TCP stream framer.
 *
 * Encodes and decodes 16-byte big-endian SOME/IP headers using `castle/utility/bytes.hpp`,
 * enforces the 1400-byte UDP payload limit when requested, walks coalesced SOME/IP PDUs
 * inside one UDP datagram, and reassembles arbitrarily segmented TCP streams into complete
 * SOME/IP frames using fixed in-object storage.
 */
#ifndef CASTLE_EXT_PROTOCOLS_SOMEIP_CODEC_HPP
#define CASTLE_EXT_PROTOCOLS_SOMEIP_CODEC_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array_view.hpp"
#include "castle/utility/bytes.hpp"
#include "castle_ext/protocols/someip/types.hpp"

#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace someip
{

/**
 * @brief Encodes a 16-byte SOME/IP header in big-endian byte order.
 * @return `ok`, `invalid_argument` for null `output` or `hdr.length < 8`, or `full` if `capacity < 16`.
 */
CASTLE_NODISCARD CASTLE_INLINE castle::status encode_header(
    header CASTLE_CONST& hdr,
    uint8_t* output,
    size_type capacity) CASTLE_NOEXCEPT
{
    if (output == nullptr || hdr.length < minimum_length_field)
    {
        return castle::status::invalid_argument;
    }
    if (capacity < header_size)
    {
        return castle::status::full;
    }

    castle::write_be16(output + 0U, hdr.service_id);
    castle::write_be16(output + 2U, hdr.method_id);
    castle::write_be32(output + 4U, hdr.length);
    castle::write_be16(output + 8U, hdr.client_id);
    castle::write_be16(output + 10U, hdr.session_id);
    castle::write_be8(output + 12U, hdr.proto_version);
    castle::write_be8(output + 13U, hdr.interface_version);
    castle::write_be8(output + 14U, static_cast<uint8_t>(hdr.type));
    castle::write_be8(output + 15U, static_cast<uint8_t>(hdr.code));
    return castle::status::ok;
}

/**
 * @brief Decodes a 16-byte SOME/IP header without rejecting protocol-version mismatches yet.
 *
 * Keeping `proto_version` and `type` intact allows an RPC server to inspect `Message ID` and
 * `Request ID` and answer a `REQUEST` with `return_code::wrong_protocol_version` or
 * `return_code::wrong_message_type` as required by PRS_SOMEIP_00191.
 *
 * @return `ok`, `invalid_argument` if `input == nullptr`, or `parse_error` if `size < 16` or `length < 8`.
 */
CASTLE_NODISCARD CASTLE_INLINE castle::status decode_header(
    CASTLE_CONST uint8_t* input,
    size_type size,
    header& out) CASTLE_NOEXCEPT
{
    if (input == nullptr)
    {
        return castle::status::invalid_argument;
    }
    if (size < header_size)
    {
        return castle::status::parse_error;
    }

    CASTLE_CONST uint32_t len_field = castle::read_be32(input + 4U);
    if (len_field < minimum_length_field)
    {
        return castle::status::parse_error;
    }

    out.service_id = castle::read_be16(input + 0U);
    out.method_id = castle::read_be16(input + 2U);
    out.length = len_field;
    out.client_id = castle::read_be16(input + 8U);
    out.session_id = castle::read_be16(input + 10U);
    out.proto_version = castle::read_be8(input + 12U);
    out.interface_version = castle::read_be8(input + 13U);
    out.type = static_cast<message_type>(castle::read_be8(input + 14U));
    out.code = static_cast<return_code>(castle::read_be8(input + 15U));
    return castle::status::ok;
}

/** @brief Validates protocol version and message type fields of a decoded SOME/IP header. */
CASTLE_NODISCARD CASTLE_INLINE return_code validate_header(header CASTLE_CONST& hdr) CASTLE_NOEXCEPT
{
    if (hdr.proto_version != protocol_version)
    {
        return return_code::wrong_protocol_version;
    }
    if (!is_valid_message_type(static_cast<uint8_t>(hdr.type)))
    {
        return return_code::wrong_message_type;
    }
    return return_code::ok;
}

/**
 * @brief Encodes a complete SOME/IP frame (`header + payload`) into caller-owned `output`.
 * @param hdr Header template; its `length` field is automatically set to `8 + payload_size`.
 * @param payload Pointer to payload bytes (`nullptr` allowed only when `payload_size == 0`).
 * @param payload_size Number of payload bytes.
 * @param output Destination byte buffer.
 * @param capacity Capacity of `output` in bytes.
 * @param bytes_written Receives `16 + payload_size` on success, `0` on failure.
 * @param enforce_udp_limit When true, rejects `payload_size > 1400` with `out_of_range`.
 */
CASTLE_NODISCARD CASTLE_INLINE castle::status encode_frame(
    header hdr,
    CASTLE_CONST uint8_t* payload,
    size_type payload_size,
    uint8_t* output,
    size_type capacity,
    size_type& bytes_written,
    bool enforce_udp_limit = false) CASTLE_NOEXCEPT
{
    bytes_written = 0U;
    if (output == nullptr || (payload == nullptr && payload_size != 0U))
    {
        return castle::status::invalid_argument;
    }
    if (enforce_udp_limit && payload_size > max_udp_payload_size)
    {
        return castle::status::out_of_range;
    }
    if (payload_size > static_cast<size_type>(0xFFFFFFFFU - minimum_length_field))
    {
        return castle::status::out_of_range;
    }
    if (capacity < header_size || (capacity - header_size) < payload_size)
    {
        return castle::status::full;
    }

    hdr.length = minimum_length_field + static_cast<uint32_t>(payload_size);
    CASTLE_CONST castle::status header_status = encode_header(hdr, output, capacity);
    // LCOV_EXCL_START
    // Unreachable: the checks above already rule out every failure encode_header can report.
    if (!castle::succeeded(header_status))
    {
        return header_status;
    }
    // LCOV_EXCL_STOP

    for (size_type i = 0U; i < payload_size; ++i)
    {
        output[header_size + i] = payload[i];
    }
    bytes_written = header_size + payload_size;
    return castle::status::ok;
}

/** @brief Encodes an owning `message<PayloadCapacity>` into `output`. */
template <size_type PayloadCapacity>
CASTLE_NODISCARD CASTLE_INLINE castle::status encode_message(
    message<PayloadCapacity> CASTLE_CONST& msg,
    uint8_t* output,
    size_type capacity,
    size_type& bytes_written,
    bool enforce_udp_limit = false) CASTLE_NOEXCEPT
{
    return encode_frame(msg.hdr, msg.payload, msg.size, output, capacity, bytes_written, enforce_udp_limit);
}

/** @brief Encodes a 16-byte TCP Magic Cookie resynchronization frame (`0xFFFF0000` or `0xFFFF8000`). */
CASTLE_NODISCARD CASTLE_INLINE castle::status encode_magic_cookie(
    bool server_to_client,
    uint8_t* output,
    size_type capacity) CASTLE_NOEXCEPT
{
    header cookie{};
    cookie.service_id = magic_cookie_service_id;
    cookie.method_id = server_to_client ? magic_cookie_server_method_id : magic_cookie_client_method_id;
    cookie.length = magic_cookie_length;
    cookie.client_id = 0xDEADU;
    cookie.session_id = 0xBEEFU;
    cookie.proto_version = protocol_version;
    cookie.interface_version = default_interface_version;
    cookie.type = server_to_client ? message_type::notification : message_type::request_no_return;
    cookie.code = return_code::ok;
    return encode_header(cookie, output, capacity);
}

/**
 * @brief Decodes one complete SOME/IP frame from the beginning of `[input, input + size)`.
 * @param bytes_consumed Receives `16 + payload.size()` on success.
 * @return `ok`, `invalid_argument`, or `parse_error` if truncated or malformed.
 */
CASTLE_NODISCARD CASTLE_INLINE castle::status decode_frame(
    CASTLE_CONST uint8_t* input,
    size_type size,
    header& hdr_out,
    castle::dsa::array_view<CASTLE_CONST uint8_t>& payload_out,
    size_type& bytes_consumed) CASTLE_NOEXCEPT
{
    payload_out = castle::dsa::array_view<CASTLE_CONST uint8_t>();
    bytes_consumed = 0U;

    CASTLE_CONST castle::status hdr_status = decode_header(input, size, hdr_out);
    if (!castle::succeeded(hdr_status))
    {
        return hdr_status;
    }

    CASTLE_CONST size_type payload_len = static_cast<size_type>(hdr_out.payload_size());
    if ((size - header_size) < payload_len)
    {
        return castle::status::parse_error;
    }

    payload_out = castle::dsa::array_view<CASTLE_CONST uint8_t>(input + header_size, payload_len);
    bytes_consumed = header_size + payload_len;
    return castle::status::ok;
}

/** @brief Decodes one complete SOME/IP frame into an owning `message<PayloadCapacity>`. */
template <size_type PayloadCapacity>
CASTLE_NODISCARD CASTLE_INLINE castle::status decode_message(
    CASTLE_CONST uint8_t* input,
    size_type size,
    message<PayloadCapacity>& out,
    size_type* bytes_consumed = nullptr) CASTLE_NOEXCEPT
{
    header hdr{};
    castle::dsa::array_view<CASTLE_CONST uint8_t> view{};
    size_type consumed = 0U;
    CASTLE_CONST castle::status status = decode_frame(input, size, hdr, view, consumed);
    if (!castle::succeeded(status))
    {
        return status;
    }
    if (view.size() > PayloadCapacity)
    {
        return castle::status::full;
    }
    out.hdr = hdr;
    CASTLE_CONST castle::status copy_status = out.set_payload(view.data(), view.size());
    // LCOV_EXCL_START
    // Unreachable: the view points into the non-null input and its size was bounded above.
    if (!castle::succeeded(copy_status))
    {
        return copy_status;
    }
    // LCOV_EXCL_STOP
    if (bytes_consumed != nullptr)
    {
        *bytes_consumed = consumed;
    }
    return castle::status::ok;
}

/**
 * @brief Sequential walker over one UDP datagram that may contain multiple SOME/IP PDUs (PRS_SOMEIP_00140).
 */
class datagram_reader CASTLE_FINAL
{
public:
    datagram_reader(CASTLE_CONST uint8_t* data, size_type size) CASTLE_NOEXCEPT
        : data_(data)
        , size_((data != nullptr) ? size : 0U)
        , offset_(0U)
    {
    }

    CASTLE_NODISCARD bool has_more() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return offset_ < size_;
    }

    CASTLE_NODISCARD size_type remaining() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return (offset_ <= size_) ? (size_ - offset_) : 0U; // LCOV_EXCL_BR_LINE
    }

    /**
     * @brief Extracts the next SOME/IP PDU from the datagram.
     * @return `ok` when a frame was read, `empty` when all bytes were consumed cleanly,
     *         or `parse_error` when trailing bytes do not form a valid SOME/IP frame.
     */
    CASTLE_NODISCARD castle::status next(
        header& hdr_out,
        castle::dsa::array_view<CASTLE_CONST uint8_t>& payload_out) CASTLE_NOEXCEPT
    {
        if (offset_ >= size_)
        {
            return castle::status::empty;
        }
        size_type consumed = 0U;
        CASTLE_CONST castle::status status = decode_frame(
            data_ + offset_, size_ - offset_, hdr_out, payload_out, consumed);
        if (!castle::succeeded(status))
        {
            offset_ = size_;
            return status;
        }
        offset_ += consumed;
        return castle::status::ok;
    }

private:
    CASTLE_CONST uint8_t* data_;
    size_type size_;
    size_type offset_;
};

/**
 * @brief Fixed-capacity TCP stream reassembler for segmented SOME/IP messages.
 *
 * TCP breaks large SOME/IP payloads (> 1400 bytes) into arbitrary byte segments and may
 * coalesce multiple frames in one socket read. `tcp_stream_reader` buffers incoming bytes
 * in fixed member storage (`16 + MaxPayloadSize`), automatically skips Magic Cookie frames,
 * and yields complete SOME/IP frames without heap allocation.
 *
 * @tparam MaxPayloadSize Maximum SOME/IP payload size accepted over a TCP stream.
 */
template <size_type MaxPayloadSize = 4096U>
class tcp_stream_reader CASTLE_FINAL
{
    static_assert(MaxPayloadSize > 0U, "TCP SOME/IP stream reader requires positive payload capacity");

public:
    static CASTLE_CONSTEXPR size_type max_payload_size = MaxPayloadSize;
    static CASTLE_CONSTEXPR size_type buffer_capacity = header_size + MaxPayloadSize;

    tcp_stream_reader() CASTLE_DEFAULT;

    /** @brief Clears any partially buffered stream data. */
    void reset() CASTLE_NOEXCEPT
    {
        buffered_ = 0U;
    }

    /** @brief Returns the number of unread stream bytes currently buffered. */
    CASTLE_NODISCARD size_type buffered_bytes() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return buffered_;
    }

    /** @brief Returns remaining free space in the internal stream buffer. */
    CASTLE_NODISCARD size_type writable_bytes() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return buffer_capacity - buffered_;
    }

    /**
     * @brief Appends up to `writable_bytes()` from `chunk` into the reassembly buffer.
     * @param bytes_accepted Receives how many bytes from `chunk` were copied (`<= size`).
     * @return `ok`, or `invalid_argument` if `chunk == nullptr && size != 0`.
     */
    CASTLE_NODISCARD castle::status push(
        CASTLE_CONST uint8_t* chunk,
        size_type size,
        size_type& bytes_accepted) CASTLE_NOEXCEPT
    {
        bytes_accepted = 0U;
        if (chunk == nullptr && size != 0U)
        {
            return castle::status::invalid_argument;
        }
        CASTLE_CONST size_type space = writable_bytes();
        CASTLE_CONST size_type count = (size < space) ? size : space;
        for (size_type i = 0U; i < count; ++i)
        {
            buffer_[buffered_ + i] = chunk[i];
        }
        buffered_ += count;
        bytes_accepted = count;
        return castle::status::ok;
    }

    /**
     * @brief Peeks the next complete non-Magic-Cookie SOME/IP frame in the stream buffer.
     *
     * Any leading Magic Cookie frames are discarded automatically. When `ok` is returned,
     * `payload_out` points into the reader's internal buffer and remains valid until the
     * caller invokes `consume_frame()` or `reset()`.
     *
     * @return `ok` when a complete frame is ready, `empty` when more TCP segments are needed,
     *         `parse_error` when `length < 8`, or `out_of_range` when `payload_size > MaxPayloadSize`.
     */
    CASTLE_NODISCARD castle::status peek_frame(
        header& hdr_out,
        castle::dsa::array_view<CASTLE_CONST uint8_t>& payload_out) CASTLE_NOEXCEPT
    {
        payload_out = castle::dsa::array_view<CASTLE_CONST uint8_t>();
        while (buffered_ >= header_size)
        {
            header candidate{};
            CASTLE_CONST castle::status hdr_status = decode_header(buffer_, buffered_, candidate);
            if (!castle::succeeded(hdr_status))
            {
                return hdr_status;
            }

            if (candidate.is_magic_cookie())
            {
                discard_prefix(header_size);
                continue;
            }

            CASTLE_CONST size_type payload_len = static_cast<size_type>(candidate.payload_size());
            if (payload_len > MaxPayloadSize)
            {
                return castle::status::out_of_range;
            }

            CASTLE_CONST size_type frame_len = header_size + payload_len;
            if (buffered_ < frame_len)
            {
                return castle::status::empty;
            }

            hdr_out = candidate;
            payload_out = castle::dsa::array_view<CASTLE_CONST uint8_t>(buffer_ + header_size, payload_len);
            return castle::status::ok;
        }
        return castle::status::empty;
    }

    /** @brief Consumes the front frame previously inspected via `peek_frame()`. */
    castle::status consume_frame() CASTLE_NOEXCEPT
    {
        if (buffered_ < header_size)
        {
            return castle::status::empty;
        }
        header front{};
        if (!castle::succeeded(decode_header(buffer_, buffered_, front)))
        {
            return castle::status::parse_error;
        }
        CASTLE_CONST size_type payload_len = static_cast<size_type>(front.payload_size());
        if (payload_len > MaxPayloadSize || buffered_ < (header_size + payload_len))
        {
            return castle::status::empty;
        }
        discard_prefix(header_size + payload_len);
        return castle::status::ok;
    }

    /**
     * @brief Attempt to resynchronize a corrupted TCP stream by scanning for a Magic Cookie.
     * @return `true` if a Magic Cookie header (`0xFFFF0000` or `0xFFFF8000`, length 8) was found.
     */
    bool resync_to_magic_cookie() CASTLE_NOEXCEPT
    {
        for (size_type pos = 1U; (pos + header_size) <= buffered_; ++pos)
        {
            header candidate{};
            if (castle::succeeded(decode_header(buffer_ + pos, buffered_ - pos, candidate)) &&
                candidate.is_magic_cookie())
            {
                discard_prefix(pos + header_size);
                return true;
            }
        }
        buffered_ = 0U;
        return false;
    }

private:
    void discard_prefix(size_type count) CASTLE_NOEXCEPT
    {
        if (count >= buffered_)
        {
            buffered_ = 0U;
            return;
        }
        CASTLE_CONST size_type tail = buffered_ - count;
        for (size_type i = 0U; i < tail; ++i)
        {
            buffer_[i] = buffer_[count + i];
        }
        buffered_ = tail;
    }

    uint8_t buffer_[buffer_capacity];
    size_type buffered_ = 0U;
};

} // namespace someip
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_SOMEIP_CODEC_HPP

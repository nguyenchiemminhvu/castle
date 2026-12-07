#include <gtest/gtest.h>

#include "castle_ext/protocols/someip/codec.hpp"

using namespace castle::protocols::someip;
using castle::size_type;

TEST(SomeipCodec, EncodesAndDecodesBigEndianHeaderAndValidatesLimits)
{
    header hdr{};
    hdr.service_id = 0x1234U;
    hdr.method_id = 0x5678U;
    hdr.length = 12U;
    hdr.client_id = 0x9ABCU;
    hdr.session_id = 0xDEF0U;
    hdr.proto_version = protocol_version;
    hdr.interface_version = 0x02U;
    hdr.type = message_type::request;
    hdr.code = return_code::ok;

    uint8_t wire[16]{};
    EXPECT_EQ(encode_header(hdr, nullptr, 16U), castle::status::invalid_argument);
    EXPECT_EQ(encode_header(hdr, wire, 15U), castle::status::full);
    ASSERT_EQ(encode_header(hdr, wire, sizeof(wire)), castle::status::ok);

    EXPECT_EQ(wire[0], 0x12U);
    EXPECT_EQ(wire[1], 0x34U);
    EXPECT_EQ(wire[2], 0x56U);
    EXPECT_EQ(wire[3], 0x78U);
    EXPECT_EQ(wire[7], 12U);
    EXPECT_EQ(wire[12], 0x01U);
    EXPECT_EQ(wire[13], 0x02U);

    header decoded{};
    EXPECT_EQ(decode_header(nullptr, 16U, decoded), castle::status::invalid_argument);
    EXPECT_EQ(decode_header(wire, 15U, decoded), castle::status::parse_error);
    ASSERT_EQ(decode_header(wire, sizeof(wire), decoded), castle::status::ok);
    EXPECT_EQ(decoded.service_id, 0x1234U);
    EXPECT_EQ(decoded.method_id, 0x5678U);
    EXPECT_EQ(decoded.payload_size(), 4U);
    EXPECT_EQ(validate_header(decoded), return_code::ok);

    decoded.proto_version = 0x02U;
    EXPECT_EQ(validate_header(decoded), return_code::wrong_protocol_version);
    decoded.proto_version = protocol_version;
    decoded.type = static_cast<message_type>(0x77U);
    EXPECT_EQ(validate_header(decoded), return_code::wrong_message_type);
}

TEST(SomeipCodec, EnforcesUdpPayloadSizeLimitAndAllowsLargeTcpFrames)
{
    uint8_t payload[1500]{};
    for (size_type i = 0U; i < sizeof(payload); ++i)
    {
        payload[i] = static_cast<uint8_t>(i & 0xFFU);
    }

    uint8_t frame[1600]{};
    size_type written = 0U;
    header hdr{};
    hdr.service_id = 0x2000U;
    hdr.method_id = 0x0001U;

    EXPECT_EQ(
        encode_frame(hdr, payload, max_udp_payload_size, frame, sizeof(frame), written, true),
        castle::status::ok);
    EXPECT_EQ(written, max_udp_frame_size);

    EXPECT_EQ(
        encode_frame(hdr, payload, max_udp_payload_size + 1U, frame, sizeof(frame), written, true),
        castle::status::out_of_range);

    EXPECT_EQ(
        encode_frame(hdr, payload, 1500U, frame, sizeof(frame), written, false),
        castle::status::ok);
    EXPECT_EQ(written, 1516U);

    message<1500U> decoded_msg{};
    size_type consumed = 0U;
    ASSERT_EQ(decode_message(frame, written, decoded_msg, &consumed), castle::status::ok);
    EXPECT_EQ(consumed, 1516U);
    EXPECT_EQ(decoded_msg.size, 1500U);
    EXPECT_EQ(decoded_msg.payload[1499U], static_cast<uint8_t>(1499U & 0xFFU));
}

TEST(SomeipCodec, WalksCoalescedUdpDatagramFrames)
{
    uint8_t datagram[128]{};
    size_type total = 0U;

    for (uint16_t idx = 0U; idx < 3U; ++idx)
    {
        header hdr{};
        hdr.service_id = 0x3000U;
        hdr.method_id = static_cast<uint16_t>(idx + 1U);
        hdr.session_id = static_cast<uint16_t>(idx + 10U);
        const uint8_t body[2] = {static_cast<uint8_t>(idx), static_cast<uint8_t>(idx + 0x20U)};
        size_type written = 0U;
        ASSERT_EQ(
            encode_frame(hdr, body, sizeof(body), datagram + total, sizeof(datagram) - total, written, true),
            castle::status::ok);
        total += written;
    }

    datagram_reader walker(datagram, total);
    for (uint16_t idx = 0U; idx < 3U; ++idx)
    {
        ASSERT_TRUE(walker.has_more());
        header out_hdr{};
        castle::dsa::array_view<const uint8_t> out_payload{};
        ASSERT_EQ(walker.next(out_hdr, out_payload), castle::status::ok);
        EXPECT_EQ(out_hdr.method_id, static_cast<uint16_t>(idx + 1U));
        ASSERT_EQ(out_payload.size(), 2U);
        EXPECT_EQ(out_payload[0], static_cast<uint8_t>(idx));
    }

    header end_hdr{};
    castle::dsa::array_view<const uint8_t> end_payload{};
    EXPECT_EQ(walker.next(end_hdr, end_payload), castle::status::empty);
}

TEST(SomeipCodec, TcpStreamReaderReassemblesSegmentedLargePayloadAndSkipsMagicCookies)
{
    uint8_t payload[2400]{};
    for (size_type i = 0U; i < sizeof(payload); ++i)
    {
        payload[i] = static_cast<uint8_t>((i * 7U) & 0xFFU);
    }

    uint8_t stream[2500]{};
    ASSERT_EQ(encode_magic_cookie(false, stream, 16U), castle::status::ok);

    header hdr{};
    hdr.service_id = 0x4100U;
    hdr.method_id = 0x0005U;
    hdr.client_id = 0x0010U;
    hdr.session_id = 0x0042U;
    size_type frame_bytes = 0U;
    ASSERT_EQ(
        encode_frame(hdr, payload, sizeof(payload), stream + 16U, sizeof(stream) - 16U, frame_bytes, false),
        castle::status::ok);
    const size_type total_stream = 16U + frame_bytes;

    tcp_stream_reader<2600U> reader;
    size_type cursor = 0U;
    bool completed = false;
    while (cursor < total_stream)
    {
        const size_type remain = total_stream - cursor;
        const size_type chunk_len = (remain < 19U) ? remain : 19U;
        size_type accepted = 0U;
        ASSERT_EQ(reader.push(stream + cursor, chunk_len, accepted), castle::status::ok);
        ASSERT_EQ(accepted, chunk_len);
        cursor += accepted;

        header out_hdr{};
        castle::dsa::array_view<const uint8_t> out_payload{};
        const castle::status peek = reader.peek_frame(out_hdr, out_payload);
        if (peek == castle::status::ok)
        {
            EXPECT_EQ(out_hdr.service_id, 0x4100U);
            EXPECT_EQ(out_hdr.session_id, 0x0042U);
            ASSERT_EQ(out_payload.size(), 2400U);
            EXPECT_EQ(out_payload[2399U], static_cast<uint8_t>((2399U * 7U) & 0xFFU));
            EXPECT_EQ(reader.consume_frame(), castle::status::ok);
            completed = true;
        }
        else
        {
            EXPECT_EQ(peek, castle::status::empty);
        }
    }
    EXPECT_TRUE(completed);
    EXPECT_EQ(reader.buffered_bytes(), 0U);

    // Garbage bytes followed by Magic Cookie + small frame resynchronizes cleanly.
    uint8_t corrupted[40]{};
    corrupted[0] = 0xAAU;
    corrupted[1] = 0xBBU;
    corrupted[2] = 0xCCU;
    ASSERT_EQ(encode_magic_cookie(true, corrupted + 3U, 16U), castle::status::ok);
    size_type small_written = 0U;
    const uint8_t one_byte = 0x99U;
    ASSERT_EQ(encode_frame(hdr, &one_byte, 1U, corrupted + 19U, 21U, small_written, true), castle::status::ok);

    size_type pushed = 0U;
    ASSERT_EQ(reader.push(corrupted, 19U + small_written, pushed), castle::status::ok);
    header resync_hdr{};
    castle::dsa::array_view<const uint8_t> resync_payload{};
    EXPECT_NE(reader.peek_frame(resync_hdr, resync_payload), castle::status::ok);
    ASSERT_TRUE(reader.resync_to_magic_cookie());
    ASSERT_EQ(reader.peek_frame(resync_hdr, resync_payload), castle::status::ok);
    ASSERT_EQ(resync_payload.size(), 1U);
    EXPECT_EQ(resync_payload[0], 0x99U);
}

TEST(SomeipCodec, RejectsInvalidEncodeArgumentsAndInsufficientCapacity)
{
    header hdr{};
    hdr.service_id = 0x2000U;
    hdr.method_id = 0x0001U;

    uint8_t wire[32]{};
    hdr.length = 7U;
    EXPECT_EQ(encode_header(hdr, wire, sizeof(wire)), castle::status::invalid_argument);
    hdr.length = 0U;
    EXPECT_EQ(encode_header(hdr, wire, sizeof(wire)), castle::status::invalid_argument);

    const uint8_t payload[4] = {1U, 2U, 3U, 4U};
    size_type written = 99U;
    EXPECT_EQ(encode_frame(hdr, nullptr, sizeof(payload), wire, sizeof(wire), written),
              castle::status::invalid_argument);
    EXPECT_EQ(encode_frame(hdr, payload, sizeof(payload), nullptr, sizeof(wire), written),
              castle::status::invalid_argument);
    EXPECT_EQ(written, 0U);
    EXPECT_EQ(encode_frame(hdr, nullptr, 0U, wire, sizeof(wire), written), castle::status::ok);
    EXPECT_EQ(written, 16U);
    EXPECT_EQ(encode_frame(hdr, payload, sizeof(payload), wire, 15U, written), castle::status::full);
    EXPECT_EQ(encode_frame(hdr, payload, sizeof(payload), wire, 19U, written), castle::status::full);
    EXPECT_EQ(written, 0U);
    EXPECT_EQ(encode_frame(hdr, payload, static_cast<size_type>(0xFFFFFFF8U), wire, sizeof(wire), written),
              castle::status::out_of_range);
    EXPECT_EQ(written, 0U);

    ASSERT_EQ(encode_frame(hdr, payload, sizeof(payload), wire, 20U, written), castle::status::ok);
    EXPECT_EQ(written, 20U);
}

TEST(SomeipCodec, RejectsNullAndTruncatedDecodeInputs)
{
    header hdr{};
    hdr.service_id = 0x2000U;
    hdr.method_id = 0x0001U;
    const uint8_t payload[4] = {0xAAU, 0xBBU, 0xCCU, 0xDDU};
    uint8_t wire[32]{};
    size_type written = 0U;
    ASSERT_EQ(encode_frame(hdr, payload, sizeof(payload), wire, sizeof(wire), written), castle::status::ok);
    ASSERT_EQ(written, 20U);

    header out{};
    castle::dsa::array_view<const uint8_t> view{};
    size_type consumed = 99U;
    EXPECT_EQ(decode_frame(nullptr, written, out, view, consumed), castle::status::invalid_argument);
    EXPECT_EQ(consumed, 0U);
    EXPECT_EQ(decode_frame(wire, 15U, out, view, consumed), castle::status::parse_error);
    EXPECT_EQ(decode_frame(wire, 19U, out, view, consumed), castle::status::parse_error);
    EXPECT_EQ(view.size(), 0U);
    EXPECT_EQ(consumed, 0U);
    ASSERT_EQ(decode_frame(wire, written, out, view, consumed), castle::status::ok);
    EXPECT_EQ(view.size(), 4U);
    EXPECT_EQ(consumed, 20U);

    message<2U> small{};
    EXPECT_EQ(decode_message(nullptr, written, small), castle::status::invalid_argument);
    EXPECT_EQ(decode_message(wire, 19U, small), castle::status::parse_error);
    EXPECT_EQ(decode_message(wire, written, small), castle::status::full);

    message<4U> fit{};
    EXPECT_EQ(decode_message(wire, written, fit), castle::status::ok);
    EXPECT_EQ(fit.size, 4U);
    EXPECT_EQ(fit.payload[3U], 0xDDU);
}

TEST(SomeipCodec, DatagramReaderHandlesNullBufferAndTrailingGarbage)
{
    header hdr{};
    castle::dsa::array_view<const uint8_t> payload{};

    datagram_reader empty_reader(nullptr, 16U);
    EXPECT_FALSE(empty_reader.has_more());
    EXPECT_EQ(empty_reader.remaining(), 0U);
    EXPECT_EQ(empty_reader.next(hdr, payload), castle::status::empty);

    header frame_hdr{};
    frame_hdr.service_id = 0x3100U;
    frame_hdr.method_id = 0x0004U;
    const uint8_t body[1] = {0x5AU};
    uint8_t datagram[24]{};
    size_type written = 0U;
    ASSERT_EQ(encode_frame(frame_hdr, body, sizeof(body), datagram, sizeof(datagram), written, true),
              castle::status::ok);

    // Five trailing bytes are too short to hold a SOME/IP header.
    datagram_reader reader(datagram, written + 5U);
    ASSERT_TRUE(reader.has_more());
    EXPECT_EQ(reader.next(hdr, payload), castle::status::ok);
    EXPECT_EQ(payload.size(), 1U);
    EXPECT_EQ(reader.next(hdr, payload), castle::status::parse_error);
    EXPECT_FALSE(reader.has_more());
    EXPECT_EQ(reader.remaining(), 0U);
    EXPECT_EQ(reader.next(hdr, payload), castle::status::empty);
}

TEST(SomeipCodec, TcpStreamReaderRejectsMalformedAndPartialFrames)
{
    tcp_stream_reader<16U> reader;
    size_type accepted = 99U;
    EXPECT_EQ(reader.push(nullptr, 4U, accepted), castle::status::invalid_argument);
    EXPECT_EQ(accepted, 0U);
    EXPECT_EQ(reader.push(nullptr, 0U, accepted), castle::status::ok);
    EXPECT_EQ(accepted, 0U);
    EXPECT_EQ(reader.consume_frame(), castle::status::empty);

    // Input larger than the 32-byte internal buffer is truncated to the free space.
    uint8_t flood[64]{};
    ASSERT_EQ(reader.push(flood, sizeof(flood), accepted), castle::status::ok);
    EXPECT_EQ(accepted, 32U);
    EXPECT_EQ(reader.writable_bytes(), 0U);
    reader.reset();
    EXPECT_EQ(reader.buffered_bytes(), 0U);

    // Zeroed bytes declare length 0, which is not a valid SOME/IP header.
    uint8_t zeros[16]{};
    ASSERT_EQ(reader.push(zeros, sizeof(zeros), accepted), castle::status::ok);
    header zero_hdr{};
    castle::dsa::array_view<const uint8_t> zero_payload{};
    EXPECT_EQ(reader.peek_frame(zero_hdr, zero_payload), castle::status::parse_error);
    EXPECT_EQ(reader.consume_frame(), castle::status::parse_error);
    reader.reset();

    // Header announces 10 payload bytes that have not arrived yet.
    header hdr{};
    hdr.service_id = 0x5000U;
    hdr.method_id = 0x0001U;
    hdr.length = 18U;
    uint8_t wire[16]{};
    ASSERT_EQ(encode_header(hdr, wire, sizeof(wire)), castle::status::ok);
    ASSERT_EQ(reader.push(wire, sizeof(wire), accepted), castle::status::ok);
    EXPECT_EQ(reader.consume_frame(), castle::status::empty);
    EXPECT_EQ(reader.buffered_bytes(), 16U);
    reader.reset();

    // A frame whose payload exceeds MaxPayloadSize is never consumed.
    tcp_stream_reader<8U> small_reader;
    hdr.length = 20U;
    ASSERT_EQ(encode_header(hdr, wire, sizeof(wire)), castle::status::ok);
    ASSERT_EQ(small_reader.push(wire, sizeof(wire), accepted), castle::status::ok);
    header peeked{};
    castle::dsa::array_view<const uint8_t> peeked_payload{};
    EXPECT_EQ(small_reader.peek_frame(peeked, peeked_payload), castle::status::out_of_range);
    EXPECT_EQ(small_reader.consume_frame(), castle::status::empty);
    EXPECT_EQ(small_reader.buffered_bytes(), 16U);
}

TEST(SomeipCodec, TcpStreamResyncFailsWithoutMagicCookie)
{
    // A valid non-cookie header followed by zeros: the resync scan finds no Magic Cookie.
    header plain{};
    plain.service_id = 0x1234U;
    plain.method_id = 0x0001U;
    plain.length = 8U;
    uint8_t noise[24]{};
    ASSERT_EQ(encode_header(plain, noise, sizeof(noise)), castle::status::ok);

    tcp_stream_reader<16U> reader;
    size_type accepted = 0U;
    ASSERT_EQ(reader.push(noise, sizeof(noise), accepted), castle::status::ok);
    EXPECT_FALSE(reader.resync_to_magic_cookie());
    EXPECT_EQ(reader.buffered_bytes(), 0U);

    // Fewer than 17 buffered bytes leave no room for a candidate after the first byte.
    ASSERT_EQ(reader.push(noise, 16U, accepted), castle::status::ok);
    EXPECT_FALSE(reader.resync_to_magic_cookie());
    EXPECT_EQ(reader.buffered_bytes(), 0U);
}

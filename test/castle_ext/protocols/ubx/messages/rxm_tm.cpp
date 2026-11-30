#include <gtest/gtest.h>

#include "castle_ext/protocols/ubx/messages/rxm_tm.hpp"
#include "castle/utility/bytes.hpp"

namespace
{
using namespace castle::protocols::ubx;
using namespace castle::protocols::ubx::messages;
using castle::dsa::array_view;

using message = rxm_tm<4U>;

constexpr castle::size_type HEADER = 8U;
constexpr castle::size_type BLOCK = 24U;
constexpr castle::size_type THREE_BLOCKS = HEADER + (3U * BLOCK);
constexpr castle::size_type SEC_HEADER = 8U;
constexpr castle::size_type SEC_TRAILER = 4U;
constexpr uint32_t SEC_CRC32 = 0xCAFEBABEU;

message_view view_of(uint8_t msg_class, uint8_t msg_id, const uint8_t* payload, castle::size_type length)
{
    return message_view{{msg_class, msg_id, static_cast<uint16_t>(length)},
                        array_view<CASTLE_CONST uint8_t>(payload, length),
                        checksum{}};
}

rxm_tm_measurement make_meas(uint8_t seed)
{
    rxm_tm_measurement meas{};
    meas.edge_info = 0x01020304U + seed;
    meas.count = static_cast<uint16_t>(0x0506U + seed);
    meas.wno = static_cast<uint16_t>(2345U + seed);
    meas.tow_ms = 345600000U + seed;
    meas.tow_sub_ms = 987654321U + seed;
    return meas;
}

message distinctive()
{
    message value{};
    value.version = 0x01U;
    value.num_meas = 200U; // ignored on encode: count comes from measurements.size()
    static_cast<void>(value.measurements.push_back(make_meas(0U)));
    static_cast<void>(value.measurements.push_back(make_meas(1U)));
    static_cast<void>(value.measurements.push_back(make_meas(2U)));
    return value;
}

// Fills `payload` (THREE_BLOCKS bytes) with the direct RXM-TM payload of distinctive().
void copy_distinctive_payload(uint8_t* payload)
{
    uint8_t frame[UBX_FRAME_OVERHEAD + THREE_BLOCKS];
    castle::size_type written = 0U;
    ASSERT_EQ(encode_message(distinctive(), frame, sizeof(frame), written), castle::status::ok);
    for (castle::size_type index = 0U; index < THREE_BLOCKS; ++index)
    {
        payload[index] = frame[UBX_FRAME_INDEX_PAYLOAD + index];
    }
}

// Wraps an RXM-TM payload in a UBX-SEC-CRC (0x27 0x0B) payload; returns its length.
castle::size_type wrap_sec_crc(const uint8_t* inner, castle::size_type inner_length, bool with_crc, uint8_t* out)
{
    out[0U] = 0x01U;
    out[1U] = 0U;
    castle::write_le16(&out[2U], 0x1234U);
    out[4U] = UBX_CLASS_RXM;
    out[5U] = UBX_ID_RXM_TM;
    castle::write_le16(&out[6U], static_cast<uint16_t>(inner_length));
    for (castle::size_type index = 0U; index < inner_length; ++index)
    {
        out[SEC_HEADER + index] = inner[index];
    }
    if (!with_crc)
    {
        return SEC_HEADER + inner_length;
    }
    castle::write_le32(&out[SEC_HEADER + inner_length], SEC_CRC32);
    return SEC_HEADER + inner_length + SEC_TRAILER;
}

void expect_meas_eq(const rxm_tm_measurement& actual, const rxm_tm_measurement& expected)
{
    EXPECT_EQ(actual.edge_info, expected.edge_info);
    EXPECT_EQ(actual.count, expected.count);
    EXPECT_EQ(actual.wno, expected.wno);
    EXPECT_EQ(actual.tow_ms, expected.tow_ms);
    EXPECT_EQ(actual.tow_sub_ms, expected.tow_sub_ms);
}

template <castle::size_type N>
void expect_default(const rxm_tm<N>& value)
{
    EXPECT_EQ(value.version, 0U);
    EXPECT_EQ(value.num_meas, 0U);
    EXPECT_FALSE(value.crc_encapsulated);
    EXPECT_EQ(value.sec_version, 0U);
    EXPECT_EQ(value.sec_counter, 0U);
    EXPECT_EQ(value.sec_crc32, 0U);
    EXPECT_TRUE(value.measurements.empty());
}

TEST(UbxMessageRxmTm, ConstantsMatchSpec)
{
    EXPECT_EQ(message::msg_class, UBX_CLASS_RXM);
    EXPECT_EQ(message::msg_id, UBX_ID_RXM_TM);
    EXPECT_EQ(message::msg_class, 0x02U);
    EXPECT_EQ(message::msg_id, 0x74U);
    EXPECT_EQ(message::header_length, HEADER);
    EXPECT_EQ(message::block_length, BLOCK);
    EXPECT_EQ(rxm_tm_measurement::wire_size, BLOCK);
    EXPECT_EQ(message::sec_crc_header_length, SEC_HEADER);
    EXPECT_EQ(message::sec_crc_trailer_length, SEC_TRAILER);
    EXPECT_EQ(UBX_ID_SEC_CRC_PERMSG, 0x0BU);
    EXPECT_EQ(message{}.measurements.capacity(), 4U);
    EXPECT_EQ(rxm_tm<>{}.measurements.capacity(), 128U);
}

TEST(UbxMessageRxmTm, RoundTripPreservesEveryField)
{
    const message original = distinctive();
    uint8_t frame[UBX_FRAME_OVERHEAD + THREE_BLOCKS];
    castle::size_type written = 0U;
    ASSERT_EQ(encode_message(original, frame, sizeof(frame), written), castle::status::ok);
    EXPECT_EQ(written, sizeof(frame));

    message_view raw{};
    ASSERT_TRUE(decode_frame(array_view<CASTLE_CONST uint8_t>(frame, written), raw));
    EXPECT_TRUE(message::matches(raw));
    EXPECT_EQ(raw.payload_length(), THREE_BLOCKS);

    message decoded{};
    ASSERT_TRUE(message::decode(raw, decoded));
    EXPECT_EQ(decoded.version, 0x01U);
    EXPECT_EQ(decoded.num_meas, 3U);
    EXPECT_FALSE(decoded.crc_encapsulated);
    ASSERT_EQ(decoded.measurements.size(), 3U);
    expect_meas_eq(decoded.measurements[0U], make_meas(0U));
    expect_meas_eq(decoded.measurements[1U], make_meas(1U));
    expect_meas_eq(decoded.measurements[2U], make_meas(2U));
}

TEST(UbxMessageRxmTm, DecodesFieldsAtSpecOffsets)
{
    uint8_t payload[HEADER + (2U * BLOCK)] = {};
    payload[0U] = 0x01U;
    payload[1U] = 2U;
    for (castle::size_type index = 2U; index < HEADER; ++index)
    {
        payload[index] = 0xEEU; // reserved, ignored
    }

    uint8_t* block = &payload[HEADER];
    castle::write_le32(&block[0U], 0x11223344U);
    castle::write_le16(&block[4U], 0x5566U);
    castle::write_le16(&block[6U], 2345U);
    castle::write_le32(&block[8U], 345600123U);
    castle::write_le32(&block[12U], 987654321U);
    for (castle::size_type index = 16U; index < BLOCK; ++index)
    {
        block[index] = 0xEEU; // reserved, ignored
    }

    block = &payload[HEADER + BLOCK];
    castle::write_le32(&block[0U], 0xAABBCCDDU);
    castle::write_le16(&block[4U], 7U);
    castle::write_le16(&block[6U], 2346U);
    castle::write_le32(&block[8U], 345600124U);
    castle::write_le32(&block[12U], 1U);

    message decoded{};
    ASSERT_TRUE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, sizeof(payload)), decoded));
    EXPECT_EQ(decoded.version, 0x01U);
    EXPECT_EQ(decoded.num_meas, 2U);
    EXPECT_FALSE(decoded.crc_encapsulated);
    ASSERT_EQ(decoded.measurements.size(), 2U);

    const rxm_tm_measurement& first = decoded.measurements[0U];
    EXPECT_EQ(first.edge_info, 0x11223344U);
    EXPECT_EQ(first.count, 0x5566U);
    EXPECT_EQ(first.wno, 2345U);
    EXPECT_EQ(first.tow_ms, 345600123U);
    EXPECT_EQ(first.tow_sub_ms, 987654321U);

    const rxm_tm_measurement& second = decoded.measurements[1U];
    EXPECT_EQ(second.edge_info, 0xAABBCCDDU);
    EXPECT_EQ(second.count, 7U);
    EXPECT_EQ(second.wno, 2346U);
    EXPECT_EQ(second.tow_ms, 345600124U);
    EXPECT_EQ(second.tow_sub_ms, 1U);
}

TEST(UbxMessageRxmTm, EncodesFieldsAtSpecOffsets)
{
    const message original = distinctive();
    uint8_t frame[UBX_FRAME_OVERHEAD + THREE_BLOCKS];
    for (uint8_t& byte : frame)
    {
        byte = 0xAAU;
    }
    castle::size_type written = 0U;
    ASSERT_EQ(encode_message(original, frame, sizeof(frame), written), castle::status::ok);

    const uint8_t* payload = &frame[UBX_FRAME_INDEX_PAYLOAD];
    EXPECT_EQ(frame[UBX_FRAME_INDEX_CLASS], UBX_CLASS_RXM);
    EXPECT_EQ(frame[UBX_FRAME_INDEX_ID], UBX_ID_RXM_TM);
    EXPECT_EQ(castle::read_le16(&frame[UBX_FRAME_INDEX_LENGTH]), THREE_BLOCKS);
    EXPECT_EQ(payload[0U], 0x01U);
    EXPECT_EQ(payload[1U], 3U); // numMeas from measurements.size(), not num_meas
    for (castle::size_type index = 2U; index < HEADER; ++index)
    {
        EXPECT_EQ(payload[index], 0U);
    }

    for (uint8_t index = 0U; index < 3U; ++index)
    {
        const rxm_tm_measurement expected = make_meas(index);
        const uint8_t* block = &payload[HEADER + (index * BLOCK)];
        EXPECT_EQ(castle::read_le32(&block[0U]), expected.edge_info);
        EXPECT_EQ(castle::read_le16(&block[4U]), expected.count);
        EXPECT_EQ(castle::read_le16(&block[6U]), expected.wno);
        EXPECT_EQ(castle::read_le32(&block[8U]), expected.tow_ms);
        EXPECT_EQ(castle::read_le32(&block[12U]), expected.tow_sub_ms);
        for (castle::size_type offset = 16U; offset < BLOCK; ++offset)
        {
            EXPECT_EQ(block[offset], 0U);
        }
    }
}

TEST(UbxMessageRxmTm, AcceptsHeaderOnlyPayload)
{
    uint8_t payload[HEADER] = {};
    payload[0U] = 0x01U;

    message decoded = distinctive();
    ASSERT_TRUE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, sizeof(payload)), decoded));
    EXPECT_EQ(decoded.version, 0x01U);
    EXPECT_EQ(decoded.num_meas, 0U);
    EXPECT_TRUE(decoded.measurements.empty());
}

TEST(UbxMessageRxmTm, RejectsWrongClassOrId)
{
    uint8_t payload[THREE_BLOCKS] = {};
    copy_distinctive_payload(payload);

    message_view raw = view_of(UBX_CLASS_NAV, UBX_ID_RXM_TM, payload, sizeof(payload));
    message decoded = distinctive();
    EXPECT_FALSE(message::matches(raw));
    EXPECT_FALSE(message::decode(raw, decoded));
    expect_default(decoded);

    raw = view_of(UBX_CLASS_RXM, UBX_ID_RXM_RAWX, payload, sizeof(payload));
    decoded = distinctive();
    EXPECT_FALSE(message::matches(raw));
    EXPECT_FALSE(message::decode(raw, decoded));
    expect_default(decoded);

    raw = view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, sizeof(payload));
    EXPECT_TRUE(message::matches(raw));
}

TEST(UbxMessageRxmTm, RejectsShortAndMismatchedDirectPayloads)
{
    uint8_t payload[THREE_BLOCKS + 1U] = {};
    copy_distinctive_payload(payload);

    message decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, HEADER - 1U), decoded));
    expect_default(decoded);

    decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, 0U), decoded));
    expect_default(decoded);

    // numMeas says 3 but only two blocks follow.
    decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, THREE_BLOCKS - BLOCK), decoded));
    expect_default(decoded);

    // One trailing byte beyond numMeas * 24.
    decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, THREE_BLOCKS + 1U), decoded));
    expect_default(decoded);

    // Length is right but numMeas disagrees with it.
    payload[1U] = 2U;
    decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, THREE_BLOCKS), decoded));
    expect_default(decoded);
}

TEST(UbxMessageRxmTm, ClampsStorageButKeepsWireCount)
{
    uint8_t payload[THREE_BLOCKS] = {};
    copy_distinctive_payload(payload);

    rxm_tm<1U> clamped{};
    ASSERT_TRUE(rxm_tm<1U>::decode(view_of(UBX_CLASS_RXM, UBX_ID_RXM_TM, payload, sizeof(payload)), clamped));
    EXPECT_EQ(clamped.num_meas, 3U);
    ASSERT_EQ(clamped.measurements.size(), 1U);
    expect_meas_eq(clamped.measurements[0U], make_meas(0U));
}

TEST(UbxMessageRxmTm, DecodesSecCrcEncapsulatedTimeMarks)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), true, wrapped);

    message_view raw = view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length);
    EXPECT_TRUE(message::matches(raw));
    EXPECT_TRUE(message::is_encapsulated_rxm_tm(raw));

    message decoded = distinctive();
    ASSERT_TRUE(message::decode(raw, decoded));
    EXPECT_TRUE(decoded.crc_encapsulated);
    EXPECT_EQ(decoded.sec_version, 0x01U);
    EXPECT_EQ(decoded.sec_counter, 0x1234U);
    EXPECT_EQ(decoded.sec_crc32, SEC_CRC32);
    EXPECT_EQ(decoded.version, 0x01U);
    EXPECT_EQ(decoded.num_meas, 3U);
    ASSERT_EQ(decoded.measurements.size(), 3U);
    expect_meas_eq(decoded.measurements[0U], make_meas(0U));
    expect_meas_eq(decoded.measurements[2U], make_meas(2U));
}

TEST(UbxMessageRxmTm, DecodesSecCrcFramesWithoutTrailer)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), false, wrapped);

    message decoded = distinctive();
    ASSERT_TRUE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length), decoded));
    EXPECT_TRUE(decoded.crc_encapsulated);
    EXPECT_EQ(decoded.sec_crc32, 0U);
    EXPECT_EQ(decoded.measurements.size(), 3U);
}

TEST(UbxMessageRxmTm, DecodesSecCrcFrameFromWireBytes)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), true, wrapped);

    uint8_t frame[UBX_FRAME_OVERHEAD + SEC_HEADER + THREE_BLOCKS + SEC_TRAILER];
    castle::size_type written = 0U;
    ASSERT_EQ(encode_frame(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG,
                           array_view<CASTLE_CONST uint8_t>(wrapped, length),
                           frame, sizeof(frame), written),
              castle::status::ok);

    message_view raw{};
    ASSERT_TRUE(decode_frame(array_view<CASTLE_CONST uint8_t>(frame, written), raw));
    EXPECT_TRUE(message::matches(raw));

    message decoded{};
    ASSERT_TRUE(message::decode(raw, decoded));
    EXPECT_TRUE(decoded.crc_encapsulated);
    EXPECT_EQ(decoded.sec_crc32, SEC_CRC32);
    EXPECT_EQ(decoded.measurements.size(), 3U);
}

TEST(UbxMessageRxmTm, RejectsSecCrcWrapperOfOtherMessages)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), true, wrapped);

    // Wrapped message is RXM-RLM (0x02 0x59), not RXM-TM.
    wrapped[5U] = UBX_ID_RXM_RLM;
    message decoded = distinctive();
    EXPECT_FALSE(message::matches(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length)));
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length), decoded));
    expect_default(decoded);

    // Wrapped class is not RXM.
    wrapped[4U] = UBX_CLASS_NAV;
    wrapped[5U] = UBX_ID_RXM_TM;
    decoded = distinctive();
    EXPECT_FALSE(message::matches(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length)));
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length), decoded));
    expect_default(decoded);

    // Plain SEC-CRC (0x27 0x01) is not the RXM-TM wrapper, even with the same bytes.
    wrapped[4U] = UBX_CLASS_RXM;
    EXPECT_FALSE(message::matches(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC, wrapped, length)));

    // A direct RXM-TM payload under the wrapper class/ID is not encapsulated.
    EXPECT_FALSE(message::matches(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, inner, sizeof(inner))));
}

TEST(UbxMessageRxmTm, RejectsSecCrcWrapperWithBadLength)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER + 2U] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), true, wrapped);

    // One byte of the inner payload missing.
    message decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length - 1U), decoded));
    expect_default(decoded);

    // Two bytes beyond the CRC trailer.
    decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length + 2U), decoded));
    expect_default(decoded);

    // Shorter than the SEC-CRC header plus the RXM-TM header.
    decoded = distinctive();
    EXPECT_FALSE(message::matches(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, 15U)));
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, 15U), decoded));
    expect_default(decoded);
}

TEST(UbxMessageRxmTm, RejectsSecCrcWrapperWithInconsistentInnerCount)
{
    uint8_t inner[THREE_BLOCKS] = {};
    copy_distinctive_payload(inner);
    inner[1U] = 2U; // numMeas says 2, the wrapped length holds 3 blocks
    uint8_t wrapped[SEC_HEADER + THREE_BLOCKS + SEC_TRAILER] = {};
    const castle::size_type length = wrap_sec_crc(inner, sizeof(inner), true, wrapped);

    message decoded = distinctive();
    EXPECT_FALSE(message::decode(view_of(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG, wrapped, length), decoded));
    expect_default(decoded);
}

} // namespace

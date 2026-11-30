#include "sample_support.hpp"

#include "castle/utility/bytes.hpp"
#include "castle_ext/protocols/ubx/messages/rxm_tm.hpp"

int main()
{
    using namespace castle::protocols::ubx;
    using namespace castle::protocols::ubx::messages;

    using marks_type = rxm_tm<4U>;
    constexpr castle::size_type inner_length = marks_type::header_length + (2U * marks_type::block_length);

    // Two time marks from one capture: a rising edge, then a later edge with no sub-ms fraction.
    marks_type marks{};
    marks.version = 0x01U;

    rxm_tm_measurement first{};
    first.count = 1U;
    first.wno = 2345U;
    first.tow_ms = 345600000U;
    first.tow_sub_ms = 250000000U; // 0.25 ms in picoseconds
    CASTLE_SAMPLE_CHECK(marks.measurements.push_back(first) == castle::status::ok);

    rxm_tm_measurement second = first;
    second.count = 2U;
    second.tow_ms = 345600500U;
    second.tow_sub_ms = 0U;
    CASTLE_SAMPLE_CHECK(marks.measurements.push_back(second) == castle::status::ok);

    // encode() writes numMeas from measurements.size().
    uint8_t frame[UBX_FRAME_OVERHEAD + inner_length];
    castle::size_type written = 0U;
    CASTLE_SAMPLE_CHECK(castle::succeeded(encode_message(marks, frame, sizeof(frame), written)));
    CASTLE_SAMPLE_CHECK(written == sizeof(frame));

    message_view raw{};
    CASTLE_SAMPLE_CHECK(decode_frame(castle::dsa::array_view<const uint8_t>(frame, written), raw));
    CASTLE_SAMPLE_CHECK(marks_type::matches(raw));

    marks_type decoded{};
    CASTLE_SAMPLE_CHECK(marks_type::decode(raw, decoded));
    CASTLE_SAMPLE_CHECK(decoded.num_meas == 2U);
    CASTLE_SAMPLE_CHECK(!decoded.crc_encapsulated);
    CASTLE_SAMPLE_CHECK(decoded.measurements.size() == 2U);
    CASTLE_SAMPLE_CHECK(decoded.measurements[0U].tow_sub_ms == 250000000U);
    CASTLE_SAMPLE_CHECK(decoded.measurements[1U].count == 2U);

    // The same payload wrapped in UBX-SEC-CRC (0x27 0x0B), as sent with per-message E2E CRC enabled.
    constexpr castle::size_type sec_length = marks_type::sec_crc_header_length + inner_length
                                           + marks_type::sec_crc_trailer_length;
    uint8_t sec_payload[sec_length];
    sec_payload[0U] = 0x01U; // version
    sec_payload[1U] = 0U;    // reserved0
    castle::write_le16(&sec_payload[2U], 42U);
    sec_payload[4U] = UBX_CLASS_RXM;
    sec_payload[5U] = UBX_ID_RXM_TM;
    castle::write_le16(&sec_payload[6U], static_cast<uint16_t>(inner_length));
    for (castle::size_type index = 0U; index < inner_length; ++index)
    {
        sec_payload[marks_type::sec_crc_header_length + index] = frame[UBX_FRAME_INDEX_PAYLOAD + index];
    }
    castle::write_le32(&sec_payload[marks_type::sec_crc_header_length + inner_length], 0xCAFEBABEU);

    uint8_t sec_frame[UBX_FRAME_OVERHEAD + sec_length];
    CASTLE_SAMPLE_CHECK(castle::succeeded(encode_frame(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG,
                                                       castle::dsa::array_view<const uint8_t>(sec_payload, sec_length),
                                                       sec_frame, sizeof(sec_frame), written)));

    message_view wrapped{};
    CASTLE_SAMPLE_CHECK(decode_frame(castle::dsa::array_view<const uint8_t>(sec_frame, written), wrapped));
    CASTLE_SAMPLE_CHECK(marks_type::matches(wrapped));

    marks_type unwrapped{};
    CASTLE_SAMPLE_CHECK(marks_type::decode(wrapped, unwrapped));
    CASTLE_SAMPLE_CHECK(unwrapped.crc_encapsulated);
    CASTLE_SAMPLE_CHECK(unwrapped.sec_counter == 42U);
    CASTLE_SAMPLE_CHECK(unwrapped.sec_crc32 == 0xCAFEBABEU);
    CASTLE_SAMPLE_CHECK(unwrapped.measurements[0U].tow_ms == 345600000U);

    // A smaller model keeps the first time mark but still reports the wire count.
    rxm_tm<1U> clipped{};
    CASTLE_SAMPLE_CHECK(rxm_tm<1U>::decode(raw, clipped));
    CASTLE_SAMPLE_CHECK(clipped.num_meas == 2U);
    CASTLE_SAMPLE_CHECK(clipped.measurements.size() == 1U);

    return 0;
}

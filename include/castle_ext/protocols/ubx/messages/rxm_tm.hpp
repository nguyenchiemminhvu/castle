// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file rxm_tm.hpp
 * @brief UBX-RXM-TM (0x02 0x74): time mark data for high-rate pulse capture.
 *
 * Periodic/polled output: an 8-byte summary header followed by `numMeas`
 * 24-byte measurement blocks (`8 + numMeas * 24`). On automotive safety
 * firmware with E2E per-message CRC enabled, the receiver encapsulates the
 * payload inside UBX-SEC-CRC (0x27 0x0B): an 8-byte wrapper header
 * (`version`, `reserved0`, `counter`, `encMsgCls = 0x02`, `encMsgId = 0x74`,
 * `encLength`), the inner `UBX-RXM-TM` payload, and a 4-byte CRC-32 trailer.
 * Both direct and encapsulated wire frames are accepted by `matches()` and
 * `decode()`.
 */
#ifndef CASTLE_EXT_PROTOCOLS_UBX_MESSAGES_RXM_TM_HPP
#define CASTLE_EXT_PROTOCOLS_UBX_MESSAGES_RXM_TM_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/vector.hpp"
#include "castle_ext/protocols/ubx/ubx.hpp"
#include "castle_ext/protocols/ubx/payload_reader.hpp"
#include "castle_ext/protocols/ubx/payload_writer.hpp"
#include "castle_ext/protocols/ubx/messages/detail/repeated_group.hpp"

#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace ubx
{
namespace messages
{

/** @brief One 24-byte time-mark sub-measurement block of UBX-RXM-TM. */
struct rxm_tm_measurement
{
    static CASTLE_CONSTEXPR castle::size_type wire_size = 24U;

    uint32_t edge_info = 0U;   ///< Edge information bitfield (`edgeInfo`).
    uint16_t count = 0U;       ///< Edge counter (`count`).
    uint16_t wno = 0U;         ///< Week number (`wno`) [weeks].
    uint32_t tow_ms = 0U;      ///< Time of week (`towMs`) [ms].
    uint32_t tow_sub_ms = 0U;  ///< Sub-millisecond fraction (`towSubMsR`) [ps].

    template <typename Self, typename Stream>
    static void layout(Self& self, Stream& stream) CASTLE_NOEXCEPT
    {
        stream.field(self.edge_info);
        stream.field(self.count);
        stream.field(self.wno);
        stream.field(self.tow_ms);
        stream.field(self.tow_sub_ms);
        stream.reserved(8U);
    }
};

/** @brief UBX-RXM-TM output payload (direct 0x02 0x74 or SEC-CRC 0x27 0x0B wrapped). */
template <castle::size_type MaxMeas = 128U>
struct rxm_tm
{
    static_assert((MaxMeas > 0U) && (MaxMeas <= 255U), "numMeas is a U1 field");

    static CASTLE_CONSTEXPR uint8_t msg_class = UBX_CLASS_RXM;
    static CASTLE_CONSTEXPR uint8_t msg_id = UBX_ID_RXM_TM;
    static CASTLE_CONSTEXPR castle::size_type header_length = 8U;
    static CASTLE_CONSTEXPR castle::size_type block_length = rxm_tm_measurement::wire_size;
    static CASTLE_CONSTEXPR castle::size_type sec_crc_header_length = 8U;
    static CASTLE_CONSTEXPR castle::size_type sec_crc_trailer_length = 4U;

    uint8_t version = 0U;          ///< RXM-TM summary version.
    uint8_t num_meas = 0U;         ///< On-wire measurement count; may exceed `measurements.size()`.
    bool crc_encapsulated = false; ///< True when unwrapped from UBX-SEC-CRC (0x27 0x0B).
    uint8_t sec_version = 0U;      ///< UBX-SEC-CRC wrapper version when encapsulated.
    uint16_t sec_counter = 0U;     ///< UBX-SEC-CRC sequence counter when encapsulated.
    uint32_t sec_crc32 = 0U;       ///< Trailing CRC-32 when present in UBX-SEC-CRC wrapper.
    castle::dsa::vector<rxm_tm_measurement, MaxMeas> measurements{};

    CASTLE_NODISCARD static bool is_encapsulated_rxm_tm(CASTLE_CONST message_view& raw) CASTLE_NOEXCEPT
    {
        return raw.is(UBX_CLASS_SEC, UBX_ID_SEC_CRC_PERMSG)
            && (raw.payload_length() >= (sec_crc_header_length + header_length))
            && (raw.payload[4U] == msg_class)
            && (raw.payload[5U] == msg_id);
    }

    CASTLE_NODISCARD static bool matches(CASTLE_CONST message_view& raw) CASTLE_NOEXCEPT
    {
        return raw.is(msg_class, msg_id) || is_encapsulated_rxm_tm(raw);
    }

    /**
     * @brief Decodes the summary header and up to `MaxMeas` measurement blocks.
     * @return `false` unless the inner payload length is `8 + numMeas * 24`.
     */
    CASTLE_NODISCARD static bool decode(CASTLE_CONST message_view& raw, rxm_tm& out) CASTLE_NOEXCEPT
    {
        out = rxm_tm{};
        if (raw.is(msg_class, msg_id))
        {
            if (decode_inner(raw.payload, out))
            {
                return true;
            }
            out = rxm_tm{};
            return false;
        }
        if (!is_encapsulated_rxm_tm(raw))
        {
            return false;
        }

        payload_reader outer(raw.payload);
        uint8_t enc_cls = 0U;
        uint8_t enc_id = 0U;
        uint16_t enc_len = 0U;
        outer.field(out.sec_version);
        outer.reserved(1U);
        outer.field(out.sec_counter);
        outer.field(enc_cls);
        outer.field(enc_id);
        outer.field(enc_len);
        if (!outer.ok() || (enc_cls != msg_class) || (enc_id != msg_id))
        {
            out = rxm_tm{};
            return false;
        }

        CASTLE_CONST castle::size_type with_crc = sec_crc_header_length + static_cast<castle::size_type>(enc_len)
                                                + sec_crc_trailer_length;
        CASTLE_CONST castle::size_type without_crc = sec_crc_header_length + static_cast<castle::size_type>(enc_len);
        if ((raw.payload_length() != with_crc) && (raw.payload_length() != without_crc))
        {
            out = rxm_tm{};
            return false;
        }

        out.crc_encapsulated = true;
        if (!decode_inner(raw.payload.subview(sec_crc_header_length, enc_len), out))
        {
            out = rxm_tm{};
            return false;
        }

        if (raw.payload_length() == with_crc)
        {
            out.sec_crc32 = castle::read_le32(&raw.payload[without_crc]);
        }
        return true;
    }

    /** @brief Writes the summary header and every stored block (`numMeas = measurements.size()`). */
    void encode(payload_writer& writer) CASTLE_CONST CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t count = static_cast<uint8_t>(measurements.size());
        layout_header(*this, count, writer);
        detail::write_group(writer, measurements);
    }

private:
    CASTLE_NODISCARD static bool decode_inner(
        castle::dsa::array_view<CASTLE_CONST uint8_t> payload,
        rxm_tm& out) CASTLE_NOEXCEPT
    {
        if (payload.size() < header_length)
        {
            return false;
        }
        payload_reader reader(payload);
        layout_header(out, out.num_meas, reader);
        if (!detail::has_group_length(payload.size(), header_length, out.num_meas, block_length))
        {
            return false;
        }
        detail::read_group(reader, out.num_meas, out.measurements);
        return reader.ok();
    }

    template <typename Self, typename Count, typename Stream>
    static void layout_header(Self& self, Count& count, Stream& stream) CASTLE_NOEXCEPT
    {
        stream.field(self.version);
        stream.field(count);
        stream.reserved(6U);
    }
};

} // namespace messages
} // namespace ubx
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_UBX_MESSAGES_RXM_TM_HPP

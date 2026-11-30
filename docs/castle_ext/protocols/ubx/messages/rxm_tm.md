# UBX RXM-TM

## Overview

`rxm_tm<MaxMeas>` models UBX-RXM-TM (0x02 0x74), the time mark data output: an 8-byte header followed by `numMeas` 24-byte measurement blocks (`8 + numMeas·24`). Each block is an `rxm_tm_measurement` carrying the edge information, edge counter, week number, time of week and sub-millisecond fraction of one time mark.

On firmware with per-message E2E CRC enabled, the receiver wraps the payload in UBX-SEC-CRC (0x27 0x0B) (see [`sec_crc.md`](sec_crc.md)). `matches()` and `decode()` accept both the direct frame and this wrapper; `decode()` sets `crc_encapsulated` for the wrapped form. Blocks are stored in a fixed-capacity [`castle::dsa::vector`](../../../../castle/dsa/vector.md).

## Header

`#include "castle_ext/protocols/ubx/messages/rxm_tm.hpp"`

## Dependencies

- [`castle/core/compiler.hpp`](../../../../castle/core/compiler.md)
- [`castle/core/types.hpp`](../../../../castle/core/types.md)
- [`castle/dsa/vector.hpp`](../../../../castle/dsa/vector.md)
- [`castle_ext/protocols/ubx/ubx.hpp`](../ubx.md)
- [`castle_ext/protocols/ubx/payload_reader.hpp`](../payload_reader.md)
- [`castle_ext/protocols/ubx/payload_writer.hpp`](../payload_writer.md)
- [`detail/repeated_group.hpp`](detail/repeated_group.md)
- `stdint.h`

## Public API

All names live in `castle::protocols::ubx::messages`.

### Types

| Type | Description |
| --- | --- |
| `rxm_tm_measurement` | One 24-byte time-mark block. |
| `rxm_tm<MaxMeas = 128U>` | The message; `static_assert(MaxMeas > 0 && MaxMeas <= 255)` because `numMeas` is a U1 field. |

### Constants

| Constant | Value | Description |
| --- | --- | --- |
| `rxm_tm::msg_class` / `msg_id` | `UBX_CLASS_RXM` (`0x02`) / `UBX_ID_RXM_TM` (`0x74`) | Class/ID of the direct frame. |
| `rxm_tm::header_length` | `8U` | Direct header bytes. |
| `rxm_tm::block_length` / `rxm_tm_measurement::wire_size` | `24U` | Bytes per measurement block. |
| `rxm_tm::sec_crc_header_length` | `8U` | UBX-SEC-CRC wrapper header bytes before the inner payload. |
| `rxm_tm::sec_crc_trailer_length` | `4U` | Optional CRC-32 trailer bytes after the inner payload. |
| `UBX_CLASS_SEC` / `UBX_ID_SEC_CRC_PERMSG` | `0x27` / `0x0B` | Class/ID of the wrapper frame, declared in `ubx.hpp`. |

### `rxm_tm` fields

| Field | Type | Unit / scale | Description |
| --- | --- | --- | --- |
| `version` | `uint8_t` | - | RXM-TM summary version. Offset 0. |
| `num_meas` | `uint8_t` | - | On-wire measurement count; may exceed `measurements.size()`. Offset 1. |
| `crc_encapsulated` | `bool` | - | `true` when unwrapped from UBX-SEC-CRC (0x27 0x0B). |
| `sec_version` | `uint8_t` | - | Wrapper version when encapsulated. |
| `sec_counter` | `uint16_t` | - | Wrapper sequence counter when encapsulated. |
| `sec_crc32` | `uint32_t` | - | Trailing CRC-32 when the wrapper carries one, otherwise `0`. Carried, not verified. |
| `measurements` | `castle::dsa::vector<rxm_tm_measurement, MaxMeas>` | - | Stored measurement blocks; `measurements.size()` is the stored count. |

Header bytes 2..7 are reserved and not modelled.

### `rxm_tm_measurement` fields

| Field | Type | Unit / scale | Description |
| --- | --- | --- | --- |
| `edge_info` | `uint32_t` | - | Edge information bitfield (`edgeInfo`). Offset 0. |
| `count` | `uint16_t` | - | Edge counter (`count`). Offset 4. |
| `wno` | `uint16_t` | weeks | Week number. Offset 6. |
| `tow_ms` | `uint32_t` | ms | Time of week. Offset 8. |
| `tow_sub_ms` | `uint32_t` | ps | Sub-millisecond fraction (`towSubMsR`). Offset 12. |

Block bytes 16..23 are reserved and not modelled.

### Functions

| Function | Description |
| --- | --- |
| `static bool rxm_tm::matches(const message_view& raw)` | `true` for a direct RXM-TM frame, or for a UBX-SEC-CRC (0x27 0x0B) wrapper around one. |
| `static bool rxm_tm::is_encapsulated_rxm_tm(const message_view& raw)` | `true` when `raw` is a SEC-CRC wrapper whose inner class/ID is RXM-TM and whose payload is at least 16 bytes. Does not check the length fields. |
| `static bool rxm_tm::decode(const message_view& raw, rxm_tm& out)` | Direct frames: validates the exact length `8 + numMeas·24`. Wrapped frames: validates `encLength` and a payload of `8 + encLength` bytes, with or without the 4-byte trailer, then decodes the inner payload. On failure `out` is value-initialised. |
| `void rxm_tm::encode(payload_writer& writer) const` | Writes the direct header (`numMeas` from `measurements.size()`) and every stored block; use with `encode_message()`. Never writes the SEC-CRC wrapper. |

## Usage Example

```cpp
#include "castle_ext/protocols/ubx/messages/rxm_tm.hpp"

using namespace castle::protocols::ubx;
using namespace castle::protocols::ubx::messages;

void handle(const message_view& raw)
{
    rxm_tm<16U> marks{};
    if (!rxm_tm<16U>::decode(raw, marks))
    {
        return;
    }
    for (const rxm_tm_measurement& mark : marks.measurements)
    {
        const uint32_t tow_ms = mark.tow_ms;          // [ms]
        const uint32_t sub_ms_ps = mark.tow_sub_ms;   // [ps]
        // ...
    }
}
```

See `samples/castle_ext/protocols/ubx/messages/rxm_tm.cpp` for encode, decode, the SEC-CRC wrapper and storage clamping.

## Constraints & Notes

- Length validation: a direct frame must carry exactly `8 + numMeas·24` payload bytes. A wrapped frame must carry `8 + encLength` bytes, optionally followed by the 4-byte CRC-32 trailer. Any other length, a wrapped class/ID that is not RXM-TM, or an inner `numMeas` that disagrees with the inner length makes `decode()` return `false` with `out` value-initialised.
- `decode()` does not verify the SEC-CRC CRC-32. `sec_crc32` carries the value; checking it is the caller's job.
- The wrapper `version` and `counter` are stored, not checked. The wrapper's reserved byte is ignored.
- Capacity: storage is capped by `MaxMeas` (default 128). Blocks beyond capacity are skipped and `decode()` still succeeds; `num_meas` keeps the on-wire count, which may exceed the stored `measurements.size()`.
- `encode()` writes `numMeas` from `measurements.size()`; the `num_meas` member is ignored when encoding. Reserved bytes are written as zero.
- No heap allocation (the vector is embedded in the value), no exceptions.
- `message_view` is non-owning; its payload must stay valid while `decode()` runs. The decoded model owns its data.
- Value types; copy freely.
- Thread-safety: none. Not thread-safe; concurrent access to one object must be synchronised externally.

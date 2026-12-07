# SOME/IP Codec

## Overview
Stateless big-endian SOME/IP header/frame encoder and decoder built on `castle/utility/bytes.hpp`, accompanied by `datagram_reader` for coalesced multi-PDU UDP datagrams (`PRS_SOMEIP_00140`) and `tcp_stream_reader<MaxPayloadSize>` for deterministic TCP stream segmentation/reassembly and Magic Cookie resynchronization (`PRS_SOMEIP_00150`).

## Header
`#include "castle_ext/protocols/someip/codec.hpp"`

## Dependencies
- [Core compiler macros](../../../../include/castle/core/compiler.hpp)
- [Status](../../../../include/castle/core/status.hpp)
- [Bytes](../../../../include/castle/utility/bytes.hpp)
- [SOME/IP Types](types.md)

## Public API

| API | Description |
|---|---|
| `encode_header(hdr, out, capacity)` | Encodes the 16-byte SOME/IP header in big-endian byte order. |
| `decode_header(in, size, out)`, `validate_header(hdr)` | Decodes and validates a 16-byte SOME/IP header. |
| `encode_frame(...)`, `encode_message(...)` | Encodes header + payload; `enforce_udp_limit = true` rejects payloads above 1400 bytes with `status::out_of_range`. |
| `decode_frame(...)`, `decode_message(...)` | Decodes one complete SOME/IP frame into a non-owning view or owning `message<Cap>`. |
| `encode_magic_cookie(server_to_client, out, capacity)` | Encodes a 16-byte TCP Magic Cookie (`0xFFFF0000` / `0xFFFF8000`). |
| `datagram_reader` | Walks one or more concatenated SOME/IP frames inside a single UDP datagram. |
| `tcp_stream_reader<MaxPayloadSize>` | Reassembles segmented TCP byte chunks into complete SOME/IP frames of up to `MaxPayloadSize` bytes, skipping Magic Cookies. |

## Usage Example

```cpp
#include "castle_ext/protocols/someip/codec.hpp"

int main()
{
    using namespace castle::protocols::someip;
    header hdr{};
    hdr.service_id = 0x1000U;
    hdr.method_id = 0x0001U;
    uint8_t frame[32]{};
    castle::size_type written = 0U;
    return castle::succeeded(encode_frame(hdr, nullptr, 0U, frame, sizeof(frame), written, true)) ? 0 : 1;
}
```

## Constraints & Notes
`tcp_stream_reader<MaxPayloadSize>` stores `16 + MaxPayloadSize` bytes inline and never allocates on the heap. Frames whose `Length` field implies a payload larger than `MaxPayloadSize` are rejected deterministically with `status::out_of_range`.

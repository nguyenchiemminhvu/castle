# SOME/IP Service Discovery (SOME/IP-SD)

## Overview
Fixed-capacity SOME/IP Service Discovery (`0xFFFF` / `0x8100`) message model and wire codec supporting `FindService`, `OfferService`, `StopOfferService`, `SubscribeEventgroup`, `StopSubscribeEventgroup`, `SubscribeEventgroupAck`, `SubscribeEventgroupNack`, and IPv4/IPv6 Endpoint, Multicast, and SD-Endpoint options with automatic option deduplication.

## Header
`#include "castle_ext/protocols/someip/sd.hpp"`

## Dependencies
- [Bytes](../../../../include/castle/utility/bytes.hpp)
- [Network Endpoint](../../../../include/castle_ext/net/endpoint.hpp)
- [SOME/IP Types](types.md)
- [SOME/IP Codec](codec.md)

## Public API

| API | Description |
|---|---|
| `sd_entry_type`, `sd_option_type` | Wire entry (`0x00`, `0x01`, `0x06`, `0x07`) and option (`0x04`, `0x06`, `0x14`, `0x16`, `0x24`, `0x26`) enumerations. |
| `sd_entry` | 16-byte Service/Eventgroup entry with `make_find_service`, `make_offer_service`, `make_stop_offer_service`, `make_subscribe_eventgroup`, `make_stop_subscribe_eventgroup`, `make_subscribe_ack`, and `make_subscribe_nack` builders. |
| `sd_option` | IPv4/IPv6 Endpoint, Multicast, and SD-Endpoint option representation. |
| `sd_message<MaxEntries, MaxOptions>` | Fixed-capacity SD PDU container with `add_entry_with_endpoints()` option deduplication and `resolve_endpoints()`. |
| `encode_sd_payload` / `decode_sd_payload` | Encodes/decodes the SD payload section. |
| `encode_sd_frame` / `decode_sd_frame` | Encodes/decodes a full SOME/IP-SD UDP frame, stamping Session ID and Reboot Flag from `session_counter`. |

## Usage Example

```cpp
#include "castle_ext/protocols/someip/sd.hpp"

int main()
{
    using namespace castle::protocols::someip;
    sd_message<4U, 4U> msg{};
    const sd_option ep = sd_option::make_endpoint(
        castle::net::endpoint::ipv4(192U, 168U, 1U, 10U, 30500U), transport_protocol::udp);
    return castle::succeeded(msg.add_entry_with_endpoints(
        sd_entry::make_offer_service(0x1001U, 1U), &ep)) ? 0 : 1;
}
```

## Constraints & Notes
Unknown options (such as Configuration or Load Balancing) encountered on the wire are skipped using their 16-bit length field while retaining their option-array slot so entry option indices stay aligned.

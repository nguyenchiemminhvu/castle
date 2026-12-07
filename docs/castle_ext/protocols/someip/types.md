# SOME/IP Types

## Overview
Fixed-size SOME/IP protocol constants, composite identifiers, message types, return codes, non-zero session counters, 16-byte header structures, non-owning views, fixed-capacity message buffers, and service-instance endpoint descriptors per AUTOSAR `PRS_SOMEIP`.

## Header
`#include "castle_ext/protocols/someip/types.hpp"`

## Dependencies
- [Core compiler macros](../../../../include/castle/core/compiler.hpp)
- [Core types](../../../../include/castle/core/types.hpp)
- [Status](../../../../include/castle/core/status.hpp)
- [Array View](../../../../include/castle/dsa/array_view.hpp)
- [Network Endpoint](../../../../include/castle_ext/net/endpoint.hpp)

## Public API

| API | Description |
|---|---|
| `protocol_version`, `header_size`, `max_udp_payload_size` | Wire version (`0x01`), 16-byte header size, and 1400-byte UDP single-PDU payload limit. |
| `sd_service_id`, `sd_method_id`, `sd_default_port` | Reserved SOME/IP-SD constants (`0xFFFF`, `0x8100`, `30490`). |
| `transport_protocol`, `message_type`, `return_code`, `subscription_state` | Core SOME/IP and SOME/IP-SD enumerations. |
| `is_method_id(id)`, `is_event_id(id)` | Distinguishes RPC methods (`0x0000..0x7FFF`) from event/field notifications (`0x8000..0xFFFE`). |
| `to_status(return_code)` | Maps a wire `return_code` into `castle::status`. |
| `message_id`, `request_id` | 32-bit `(Service ID, Method ID)` and `(Client ID, Session ID)` value types. |
| `session_counter` | Deterministic `0x0001 .. 0xFFFF` wrap-to-`1` counter with `reboot_flag()` tracking. |
| `header`, `message_view`, `message<PayloadCapacity>` | Decoded header, zero-copy view, and fixed-capacity owning message buffer. |
| `service_instance_id`, `transport_endpoint`, `service_instance_info` | Service-instance and UDP/TCP endpoint metadata (`PRS_SOMEIP_00162`). |

## Usage Example

```cpp
#include "castle_ext/protocols/someip/types.hpp"

int main()
{
    using namespace castle::protocols::someip;
    session_counter counter(1U);
    message<64U> msg{};
    msg.hdr.service_id = 0x1234U;
    msg.hdr.method_id = 0x0001U;
    msg.hdr.session_id = counter.next();
    return msg.hdr.session_id == 1U ? 0 : 1;
}
```

## Constraints & Notes
All structures live on the stack or inside their owning object with zero heap allocation, zero exceptions, zero RTTI, and zero STL dependencies. `types.hpp` does not require BSD sockets and can be used on bare-metal targets.

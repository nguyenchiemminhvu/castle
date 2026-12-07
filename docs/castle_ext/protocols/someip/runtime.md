# SOME/IP Runtime

## Overview
Poll-driven, zero-allocation SOME/IP and SOME/IP-SD runtime (`basic_runtime<Config>` / `runtime`) allowing one process or MCU task to run multiple SOME/IP service instances and multiple SOME/IP clients over shared or dedicated UDP and TCP sockets.

## Header
`#include "castle_ext/protocols/someip/runtime.hpp"`

## Dependencies
- [Callbacks Function](../../../../include/castle/callbacks/function.hpp)
- [Bitset](../../../../include/castle/utility/bitset.hpp)
- [Network Socket / Client / Server](../../../../include/castle_ext/net/net.hpp)
- [SOME/IP Types](types.md)
- [SOME/IP Codec](codec.md)
- [SOME/IP Serializer](serializer.md)
- [SOME/IP-SD](sd.md)

## Public API

| API | Description |
|---|---|
| `default_runtime_config`, `basic_runtime<Config>`, `runtime` | Compile-time capacity traits and fixed-storage SOME/IP node runtime. |
| `open_sd(sd_config)`, `add_sd_peer(endpoint)`, `close()` | Opens/closes SOME/IP-SD unicast + multicast sockets and manages static SD peers. |
| `create_service(service_config, service_handle&)` | Creates a local service instance enforcing `PRS_SOMEIP_00162` port sharing and multi-instance isolation. |
| `register_method`, `register_typed_method<Req, Res>` | Registers request/response RPC methods (`0x0000..0x7FFF`). |
| `register_fire_and_forget`, `register_typed_fire_and_forget<Req>` | Registers `REQUEST_NO_RETURN` handlers. |
| `register_event_group`, `register_event`, `add_event_to_group` | Registers EventGroups and maps each Event (`0x8000..0xFFFE`) to one or many EventGroups. |
| `offer_service`, `stop_offer_service` | Transitions a service instance online/offline and broadcasts `OfferService` / `StopOfferService`. |
| `notify_event`, `notify_typed_event<T>` | Publishes deduplicated `NOTIFICATION` frames to active UDP/TCP EventGroup subscribers. |
| `create_client(client_config, client_handle&)` | Registers a client for a target `(Service ID, Instance ID)` and initiates `FindService`. |
| `subscribe_event_group`, `unsubscribe_event_group`, `register_typed_event_handler<T>` | Subscribes to EventGroups via SD and dispatches incoming notifications. |
| `request`, `request_typed<Req, Res>`, `fire_and_forget`, `fire_and_forget_typed<Req>` | Invokes remote methods over UDP (`<= 1400` bytes) or segmented TCP (`<= max_tcp_payload_size`) with timeout tracking. |
| `poll(now_ms, wait_timeout_ms)` | Deterministic single-step execution of SD, UDP, TCP streams, cyclic offers, TTL expiries, and RPC deadlines. |

## Usage Example

```cpp
#include "castle_ext/protocols/someip/runtime.hpp"

int main()
{
    castle::protocols::someip::runtime node{};
    return node.service_count() == 0U ? 0 : 1;
}
```

## Constraints & Notes
Requires `CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL`. Single-threaded and caller-serialized: call `poll(now_ms)` periodically from the owner loop. Different Service IDs may share one UDP or TCP port; multiple instances of the same Service ID must configure distinct ports (`PRS_SOMEIP_00162`). Events belonging to multiple EventGroups deliver at most one packet per unique subscriber endpoint per `notify_event()` call.

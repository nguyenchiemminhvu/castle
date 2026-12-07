- [Part I — SOME/IP \& SOME/IP-SD Protocol Specifications](#part-i--someip--someip-sd-protocol-specifications)
  - [1. Protocol Overview](#1-protocol-overview)
  - [2. SOME/IP 16-Byte Header Format](#2-someip-16-byte-header-format)
    - [2.1 Header Fields](#21-header-fields)
  - [3. Transport Bindings, Payload Limits, and Instance Identification (`PRS_SOMEIP_00162`)](#3-transport-bindings-payload-limits-and-instance-identification-prs_someip_00162)
    - [3.1 UDP vs. TCP Payload Sizing and Framing](#31-udp-vs-tcp-payload-sizing-and-framing)
    - [3.2 Multi-Instance Services \& Port Sharing (`[PRS_SOMEIP_00162]`)](#32-multi-instance-services--port-sharing-prs_someip_00162)
  - [4. SOME/IP Wire Serialization Rules](#4-someip-wire-serialization-rules)
  - [5. SOME/IP Service Discovery (`SOME/IP-SD`)](#5-someip-service-discovery-someip-sd)
    - [5.1 SD Payload Structure](#51-sd-payload-structure)
    - [5.2 Protocol Exchange Sequence](#52-protocol-exchange-sequence)
- [Part II — CASTLE `someip` Component Design \& Usage](#part-ii--castle-someip-component-design--usage)
  - [6. Component Architecture \& PlantUML Diagrams](#6-component-architecture--plantuml-diagrams)
    - [6.1 Module Layout](#61-module-layout)
    - [6.2 Layering and Dependencies](#62-layering-and-dependencies)
    - [6.3 Class Model](#63-class-model)
    - [6.4 Key Architectural Mechanisms](#64-key-architectural-mechanisms)
      - [A. Shared Socket Pool \& `PRS_SOMEIP_00162` Enforcement](#a-shared-socket-pool--prs_someip_00162-enforcement)
      - [B. Dual-Socket Service Discovery (Collision-Free Multicast on Linux)](#b-dual-socket-service-discovery-collision-free-multicast-on-linux)
      - [C. Zero-Duplicate Multi-EventGroup Notification Delivery](#c-zero-duplicate-multi-eventgroup-notification-delivery)
  - [7. Usage Guide \& Code Examples](#7-usage-guide--code-examples)
    - [7.1 Defining Catalog Structs \& Compile-Time Sizing](#71-defining-catalog-structs--compile-time-sizing)
    - [7.2 Providing Services, Methods, and Multi-Group Events](#72-providing-services-methods-and-multi-group-events)
    - [7.3 Discovering Services, Subscribing to EventGroups, and Calling Methods](#73-discovering-services-subscribing-to-eventgroups-and-calling-methods)
    - [7.4 Online Client/Server Demo \& Multi-ECU IP Configuration](#74-online-clientserver-demo--multi-ecu-ip-configuration)
      - [A. Online Localhost Demo (`127.0.0.1`)](#a-online-localhost-demo-127001)
      - [B. Updating Endpoints from Localhost to Remote Hosts](#b-updating-endpoints-from-localhost-to-remote-hosts)
  - [8. Environment Setup, Building, Running Samples, and Unit Tests](#8-environment-setup-building-running-samples-and-unit-tests)
    - [8.1 Toolchain \& Host Network Requirements](#81-toolchain--host-network-requirements)
    - [8.2 CMake Options](#82-cmake-options)
    - [8.3 Building and Running the Samples](#83-building-and-running-the-samples)
    - [8.4 Building and Running the Unit Tests](#84-building-and-running-the-unit-tests)
  - [9. Status Mapping, Threading Rules, and Limitations](#9-status-mapping-threading-rules-and-limitations)
    - [9.1 `castle::status` Outcomes](#91-castlestatus-outcomes)
    - [9.2 Threading, Stack, and Lifetime Rules](#92-threading-stack-and-lifetime-rules)
  - [10. Document Index](#10-document-index)


# Part I — SOME/IP & SOME/IP-SD Protocol Specifications

## 1. Protocol Overview

**SOME/IP** (*Scalable service-Oriented MiddlewarE over IP*, specified by AUTOSAR `PRS_SOMEIP` / `PRS_SOMEIPSD` and the COVESA Open SOME/IP Specification) is an automotive Ethernet middleware protocol providing four communication paradigms over UDP and TCP:

| Paradigm | Direction | Wire Message Type | Description |
|---|---|---|---|
| **Request / Response Method** | Client → Server → Client | `REQUEST` (`0x00`) → `RESPONSE` (`0x80`) / `ERROR` (`0x81`) | Synchronous-semantics RPC correlated by `(Service ID, Method ID, Client ID, Session ID)`. |
| **Fire-and-Forget Method** | Client → Server | `REQUEST_NO_RETURN` (`0x01`) | One-way command with no response or error frame returned. |
| **Event Notification** | Server → Subscribed Clients | `NOTIFICATION` (`0x02`) | Unsolicited cyclic or on-change publication (`Event ID` bit 15 = `1`) delivered to clients subscribed to a containing **EventGroup**. |
| **Service Discovery (SD)** | Multicast / Unicast UDP | `NOTIFICATION` (`0x02`) on `0xFFFF` / `0x8100` | Dynamic announcement (`OfferService` / `StopOfferService`), search (`FindService`), and EventGroup subscription management (`SubscribeEventgroup` / `Ack` / `Nack`). |

---

## 2. SOME/IP 16-Byte Header Format

Every SOME/IP PDU—including SOME/IP-SD—starts with an identical **16-byte big-endian header**:

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|          Service ID           |         Method / Event ID     |  Bytes 0..3   (Message ID)
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                        Length (bytes)                         |  Bytes 4..7   (>= 8)
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|           Client ID           |          Session ID           |  Bytes 8..11  (Request ID)
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
| Proto Version | Iface Version | Message Type  |  Return Code  |  Bytes 12..15
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                     Payload (Length - 8 bytes)                |  Bytes 16..
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

### 2.1 Header Fields

- **Message ID (`32 bits`)**:
  - **Service ID (`16 bits`)**: Identifies the logical service interface (`0x0001..0xFFFE`; `0xFFFF` is reserved for SD and Magic Cookies).
  - **Method / Event ID (`16 bits`)**: Conventionally `0x0000..0x7FFF` (bit 15 = `0`) identifies **Methods** and `0x8000..0xFFFE` (bit 15 = `1`) identifies **Events / Field Notifiers** (`0x8100` is reserved for SD when `Service ID == 0xFFFF`).
- **Length (`32 bits`)**: Byte count from **Client ID** to the end of the payload (`8 + payload_size`). Minimum valid value is `8`.
- **Request ID (`32 bits`)**:
  - **Client ID (`16 bits`)**: Distinguishes callers within an ECU/network (`0x0000` for events and SD). Allows a server to echo the exact `Request ID` in `RESPONSE` / `ERROR` frames.
  - **Session ID (`16 bits`)**: Starts at `0x0001`, increments per message, and wraps from `0xFFFF` directly to `0x0001` (`0x0000` is reserved when session handling is disabled).
- **Protocol Version (`8 bits`)**: Fixed to `0x01` (`PRS_SOMEIP_00051`).
- **Interface Version (`8 bits`)**: Major version of the service interface specification.
- **Message Type (`8 bits`)**:

| Value | Name | Meaning |
|---|---|---|
| `0x00` | `REQUEST` | Method request expecting `RESPONSE` or `ERROR`. |
| `0x01` | `REQUEST_NO_RETURN` | Fire-and-forget method call; server never sends a reply. |
| `0x02` | `NOTIFICATION` | Event or field notification (also used by SOME/IP-SD). |
| `0x80` | `RESPONSE` | Normal reply matching a `REQUEST`. |
| `0x81` | `ERROR` | Explicit application or protocol error reply matching a `REQUEST`. |
| `0x20` (bit 5) | `TP_FLAG` | Marks a SOME/IP-TP segmented UDP frame (`0x20`, `0x21`, `0x22`, `0xA0`, `0xA1`). |

- **Return Code (`8 bits`, `PRS_SOMEIP_00191`)**:

| Code | Identifier | Meaning |
|---|---|---|
| `0x00` | `E_OK` | No error (`REQUEST`, `REQUEST_NO_RETURN`, `NOTIFICATION`, normal `RESPONSE`). |
| `0x01` | `E_NOT_OK` | Unspecified application error. |
| `0x02` | `E_UNKNOWN_SERVICE` | Service ID is not hosted on the receiving transport endpoint. |
| `0x03` | `E_UNKNOWN_METHOD` | Method ID is not registered on the target service. |
| `0x04` | `E_NOT_READY` | Service exists locally but is not yet offered/ready. |
| `0x05` | `E_NOT_REACHABLE` | Remote service unreachable (internal client reporting). |
| `0x06` | `E_TIMEOUT` | Response deadline expired. |
| `0x07` | `E_WRONG_PROTOCOL_VERSION` | `Protocol Version != 0x01`. |
| `0x08` | `E_WRONG_INTERFACE_VERSION` | `Interface Version` mismatches service `Major Version`. |
| `0x09` | `E_MALFORMED_MESSAGE` | Payload deserialization failed. |
| `0x0A` | `E_WRONG_MESSAGE_TYPE` | Unexpected Message Type received. |
| `0x0B..0x0F` | `E_E2E_*` | End-to-End protection errors. |

> **Error Response Rule (`PRS_SOMEIP_00191`)**: Protocol error frames (`ERROR`, `0x81`) are sent **only** in response to `REQUEST` (`0x00`), never in response to `REQUEST_NO_RETURN`, `NOTIFICATION`, `RESPONSE`, or `ERROR`.

---

## 3. Transport Bindings, Payload Limits, and Instance Identification (`PRS_SOMEIP_00162`)

### 3.1 UDP vs. TCP Payload Sizing and Framing

| Property | UDP (`0x11`) | TCP (`0x06`) |
|---|---|---|
| **Payload limit** | **`0 .. 1400` bytes** (`16 .. 1416` B total SOME/IP frame) | **> 1400 bytes** (bounded in embedded firmware by catalog `max_tcp_payload_size`) |
| **Why the limit exists** | Keeps one SOME/IP PDU inside a single standard `1500`-byte Ethernet MTU (`1416 + 8 UDP + 20 IPv4 = 1444` B, leaving room for VLAN/MACsec tags) without IP fragmentation. | TCP automatically segments large messages into MSS-sized segments (`segments`) and delivers a reliable ordered byte stream. |
| **Coalescing / Segmentation** | Multiple complete SOME/IP PDUs may be concatenated into one UDP datagram (`<= 1400` B payload total, `PRS_SOMEIP_00140`). | One `recv()` may deliver half a header, a partial payload, or multiple back-to-back frames. Framing uses the 32-bit `Length` field. |
| **Stream resynchronization** | Not needed (datagram boundaries preserved by OS). | Optional 16-byte **Magic Cookie** (`Service ID = 0xFFFF`, `Method ID = 0x0000` C→S or `0x8000` S→C, `Length = 8`, `PRS_SOMEIP_00150`) allows stream resynchronization after corruption. |

### 3.2 Multi-Instance Services & Port Sharing (`[PRS_SOMEIP_00162]`)

Notice that the 16-byte SOME/IP header contains `Service ID` (`16 bits`) **but does not contain `Instance ID`**. `Instance ID` is advertised out-of-band via **SOME/IP-SD**.

Per **`[PRS_SOMEIP_00162]`**:
1. A single service interface (`Service ID`) can be instantiated multiple times across ECUs or within the same ECU/process, distinguished by unique **Instance IDs** (`0x0001..0xFFFE`).
2. **Different services** (`Service ID = 0x1001` and `Service ID = 0x2002`) **may share the same UDP port and/or TCP port** on an ECU because incoming frames on that socket are demultiplexed by `header.service_id`.
3. **Multiple instances of the same service** (`Service ID = 0x1001, Instance 1` and `Service ID = 0x1001, Instance 2`) hosted on the same IP address **must use different transport ports** per instance.
4. Consequently, the tuple **`(Service ID, IP Address, Transport Protocol [UDP/TCP], Port)`** uniquely identifies every Service Instance on both server reception (local bound socket) and client reception (remote sender endpoint).

---

## 4. SOME/IP Wire Serialization Rules

All SOME/IP multi-byte primitives use **big-endian** (network byte order) unless overridden by interface configuration:

| SOME/IP Type | Wire Representation | Size |
|---|---|---|
| `boolean` | `uint8`: `0x00` = `false`, `0x01` = `true` (non-zero decoded as `true` for interoperability). | `1` B |
| `uint8`, `uint16`, `uint32`, `uint64` | Unsigned big-endian integer. | `1`, `2`, `4`, `8` B |
| `sint8`, `sint16`, `sint32`, `sint64` | Two's-complement signed big-endian integer. | `1`, `2`, `4`, `8` B |
| `float32`, `float64` | IEEE-754 binary32 / binary64 in big-endian byte order. | `4`, `8` B |
| `enumeration` | Serialized as its declared backing integer (`uint8` / `uint16` / `uint32` / `sint*`). | `1..8` B |
| `struct` (nested) | Members serialized sequentially in declaration order with **no implicit C++ padding** (`PRS_SOMEIP_00075`). Optional `8`/`16`/`32`-bit byte-length prefix enables forward-compatible field extension (`PRS_SOMEIP_00077`). | Sum of fields (+ optional length prefix) |
| Fixed `array[N]` | Exactly `N` elements back-to-back without a length field (row-major for multi-dimensional arrays). | `N × elem` |
| Dynamic `array` | **`[Byte Length (8/16/32b, default 32b)]` + `[Elements...]`**. Prefix counts **bytes**, not element count (`PRS_SOMEIP_00107`). | `LenBytes + data` |
| Dynamic UTF-8 `string` | **`[Byte Length (default 32b)]` + `[BOM: EF BB BF]` + `[UTF-8 chars]` + `[0x00]`**. Empty string has `Length = 4` (`EF BB BF 00`). Embedded NULs are invalid. | `4 + 4 + chars` |
| Fixed UTF-8 `string[W]` | Exact `W` bytes (`W >= 4`): `[EF BB BF]` + `[UTF-8 chars]` + `[0x00 padding]`, always NUL-terminated at `W - 1`. | `W` B |
| `union` / `variant` | **`[Byte Length (0/8/16/32b, default 32b)]` + `[Type Selector (8/16/32b, default 32b, 1-based)]` + `[Active Member]` + `[Optional 0-Padding]`**. `Type = 0` denotes an empty/NULL union; `Length` excludes itself and `Type`. | `LenBytes + TypeBytes + member` |

---

## 5. SOME/IP Service Discovery (`SOME/IP-SD`)

SOME/IP-SD messages are regular SOME/IP `NOTIFICATION` (`0x02`) UDP frames with `Service ID = 0xFFFF`, `Method ID = 0x8100`, `Client ID = 0x0000`, `Protocol Version = 0x01`, `Interface Version = 0x01`, and `Return Code = 0x00` (conventionally on multicast port `30490`).

### 5.1 SD Payload Structure

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|     Flags     |                   Reserved (0x000000)         |  Bytes 0..3
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                  Length of Entries Array (bytes)              |  Bytes 4..7
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                  Entries Array (N * 16 bytes)                 |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                  Length of Options Array (bytes)              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                  Options Array (variable length)              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

- **Flags**: Bit 7 (`0x80`) = **Reboot Flag** (`1` after boot until `Session ID` wraps past `0xFFFF` to `0x0001`, then `0`); Bit 6 (`0x40`) = **Unicast Flag** (`1` when unicast SD reception is supported).
- **16-Byte Entries**:
  - **Service Entries** (`Type 0x00` = `FindService`; `Type 0x01` with `TTL > 0` = `OfferService`; `Type 0x01` with `TTL == 0` = `StopOfferService`): carry `Service ID`, `Instance ID`, `Major Version`, `24-bit TTL (seconds)`, `32-bit Minor Version`, and two option-run descriptors (`Index 1`, `Index 2`, `4-bit #Opt1`, `4-bit #Opt2`).
  - **Eventgroup Entries** (`Type 0x06` with `TTL > 0` = `SubscribeEventgroup`; `Type 0x06` with `TTL == 0` = `StopSubscribeEventgroup`; `Type 0x07` with `TTL > 0` = `SubscribeEventgroupAck`; `Type 0x07` with `TTL == 0` = `SubscribeEventgroupNack`): carry `Service ID`, `Instance ID`, `Major Version`, `24-bit TTL`, `Initial Data Flag + 4-bit Counter`, and `16-bit Eventgroup ID`.
- **Endpoint Options**:
  - **IPv4 Endpoint / Multicast / SD-Endpoint (`0x04` / `0x14` / `0x24`)**: `Length = 0x0009` (`12` bytes total) carrying 4-byte IPv4 address, L4 protocol (`0x11` UDP or `0x06` TCP), and 16-bit port.
  - **IPv6 Endpoint / Multicast / SD-Endpoint (`0x06` / `0x16` / `0x26`)**: `Length = 0x0015` (`24` bytes total) carrying 16-byte IPv6 address, L4 protocol, and 16-bit port.
  - Identical endpoint options shared across entries in the same SD PDU are deduplicated (`PRS_SOMEIPSD_00165`).

### 5.2 Protocol Exchange Sequence

```plantuml
@startuml
skinparam shadowing false
participant "SOME/IP Client\n(Consumer)" as C
participant "SD Multicast\n(e.g. 239.255.255.251:30490)" as M
participant "SOME/IP Service\n(Provider)" as S

C -> M : FindService(ServiceID=0x1001, InstanceID=0x0001)
M -> S : FindService
S -> M : OfferService(0x1001, Inst=0x0001, v1.0, TTL)\n+ IPv4 Endpoint Option (UDP & TCP ports)
M -> C : OfferService (marks service AVAILABLE)

C -> S : [Unicast SD] SubscribeEventgroup(0x1001, Inst=1, EG=0x0001, TTL)\n+ Client Endpoint Option
S -> C : [Unicast SD] SubscribeEventgroupAck(0x1001, Inst=1, EG=0x0001, TTL)

== Runtime RPC & Event Notifications ==
C -> S : REQUEST (Service=0x1001, Method=0x0001, Client=0x0101, Session=0x0001)
S -> C : RESPONSE (Service=0x1001, Method=0x0001, Client=0x0101, Session=0x0001, E_OK)

S -> C : NOTIFICATION (Service=0x1001, Event=0x8001, Session=0x0001)

== Shutdown ==
S -> M : StopOfferService(0x1001, Inst=0x0001, TTL=0)
M -> C : StopOfferService (marks service UNAVAILABLE)
@enduml
```

---

# Part II — CASTLE `someip` Component Design & Usage

## 6. Component Architecture & PlantUML Diagrams

### 6.1 Module Layout

| Header | Responsibility | Socket Dependency |
|---|---|---|
| [`types.hpp`](../../../../include/castle_ext/protocols/someip/types.hpp) | Protocol constants, `message_id`, `request_id`, `session_counter`, `header`, `message_view`, `message<Cap>`, `service_instance_info`, `to_status(return_code)`. | None (freestanding-safe) |
| [`codec.hpp`](../../../../include/castle_ext/protocols/someip/codec.hpp) | Big-endian 16-byte header/frame codec, 1400 B UDP limit check, `datagram_reader`, `tcp_stream_reader<MaxPayloadSize>` + Magic Cookie resync. | None (freestanding-safe) |
| [`serializer.hpp`](../../../../include/castle_ext/protocols/someip/serializer.hpp) | `payload_writer`, `payload_reader`, `wire_traits<T>` / `max_wire_size_v<T>`, `someip_tie()` reflection, nested structs, arrays, UTF-8 BOM strings, `castle::variant` unions. | None (freestanding-safe) |
| [`sd.hpp`](../../../../include/castle_ext/protocols/someip/sd.hpp) | `sd_entry`, `sd_option`, `sd_message<MaxEntries, MaxOptions>` with option deduplication, `encode_sd_frame` / `decode_sd_frame`. | None (freestanding-safe) |
| [`runtime.hpp`](../../../../include/castle_ext/protocols/someip/runtime.hpp) | `basic_runtime<Config>` / `runtime`: multi-service, multi-instance (`PRS_SOMEIP_00162`), multi-client node with SD, shared UDP/TCP socket pools, and multi-EventGroup deduplication. | `CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL` |
| [`someip.hpp`](../../../../include/castle_ext/protocols/someip/someip.hpp) | Umbrella header including all five modules above. | Conditional (`runtime.hpp` guarded) |

### 6.2 Layering and Dependencies

```plantuml
@startuml
skinparam componentStyle rectangle
skinparam shadowing false

package "Application / ECU Task" {
  [Service Providers & Clients\nCatalog Structs (someip_tie)] as App
}

package "castle_ext/protocols/someip" {
  [someip.hpp\n(umbrella)] as Umb
  [runtime.hpp\nbasic_runtime<Config> / runtime] as RT
  [sd.hpp\nsd_message, sd_entry, sd_option] as SD
  [serializer.hpp\npayload_writer, payload_reader,\nmax_wire_size_v<T>] as Ser
  [codec.hpp\nencode_frame, datagram_reader,\ntcp_stream_reader<MaxPayload>] as Codec
  [types.hpp\nheader, message_view,\nsession_counter, service_instance_info] as Types
}

package "castle_ext/net" {
  [udp_socket\n(unicast + multicast)] as UdpSock
  [tcp_server<MaxPeers, Chunk>] as TcpSrv
  [tcp_client<Chunk>] as TcpCli
  [endpoint] as Ep
}

package "castle core" {
  [utility/bytes.hpp\nread_be* / write_be*] as Bytes
  [utility: bit_cast, bitset,\ntuple (tie), variant] as Util
  [dsa: array, array_view,\nvector, string, string_view] as DSA
  [callbacks::function\ncore::status] as Core
}

App --> Umb
Umb ..> RT
Umb ..> SD
Umb ..> Ser
Umb ..> Codec
Umb ..> Types

RT --> SD
RT --> Ser
RT --> Codec
RT --> Types
RT --> UdpSock
RT --> TcpSrv
RT --> TcpCli
RT --> Core
RT --> Util

SD --> Codec
SD --> Types
SD --> Bytes
SD --> Ep

Codec --> Types
Codec --> Bytes
Codec --> DSA

Ser --> Bytes
Ser --> Util
Ser --> DSA
Ser --> Core

Types --> Ep
Types --> Core
@enduml
```

### 6.3 Class Model

```plantuml
@startuml
skinparam shadowing false
skinparam classAttributeIconSize 0
hide empty members

class default_runtime_config <<traits>> {
  + max_services = 8
  + max_methods_per_service = 16
  + max_events_per_service = 16
  + max_event_groups_per_service = 8
  + max_subscribers_per_service = 8
  + max_clients = 8
  + max_pending_requests = 16
  + max_udp_bindings = 8
  + max_tcp_bindings = 4
  + max_tcp_payload_size = 4096
}

class "basic_runtime<Config>" as Runtime {
  - sd_ucast_socket_ : net::udp_socket
  - sd_mcast_socket_ : net::udp_socket
  - udp_bindings_[max_udp_bindings]
  - tcp_bindings_[max_tcp_bindings]
  - tcp_conns_[max_tcp_client_conns]
  - services_[max_services]
  - clients_[max_clients]
  - pending_requests_[max_pending_requests]
  + open_sd(sd_config) : status
  + add_sd_peer(endpoint) : status
  + create_service(service_config, service_handle&) : status
  + register_method / register_typed_method<Req, Res>() : status
  + register_fire_and_forget / register_typed_fire_and_forget<Req>() : status
  + register_event_group / register_event() : status
  + offer_service / stop_offer_service() : status
  + notify_event / notify_typed_event<T>() : status
  + create_client(client_config, client_handle&) : status
  + subscribe_event_group / unsubscribe_event_group() : status
  + register_event_handler / register_typed_event_handler<T>() : status
  + request / request_typed<Req, Res>() : status
  + fire_and_forget / fire_and_forget_typed<Req>() : status
  + poll(now_ms, wait_timeout_ms) : status
  + close() : status
}

class service_slot <<internal>> {
  + info : service_instance_info
  + offered : bool
  + udp_binding : size_type
  + tcp_binding : size_type
  + event_groups[MaxEG] : uint16_t
  + methods[MaxMethods] : method_entry
  + events[MaxEvents] : event_entry
  + subscribers[MaxSubs] : subscriber_slot
}

class event_entry <<internal>> {
  + event_id : uint16_t
  + groups : bitset<MaxEG>
  + session : session_counter
}

class subscriber_slot <<internal>> {
  + target : transport_endpoint
  + groups : bitset<MaxEG>
  + expire_ms[MaxEG] : uint32_t
}

class client_slot <<internal>> {
  + client_id : uint16_t
  + required_service_id : uint16_t
  + required_instance_id : uint16_t
  + discovered : service_instance_info
  + subscriptions[MaxSubs]
  + event_handlers[MaxEvents]
}

class "tcp_stream_reader<MaxPayload>" as TcpReader {
  - buffer_[16 + MaxPayload] : uint8_t
  - buffered_ : size_type
  + push(chunk, size, accepted&) : status
  + peek_frame(header&, array_view&) : status
  + consume_frame() : status
  + resync_to_magic_cookie() : bool
}

class payload_writer {
  + write / field(...)
  + write_dynamic_array<LengthBits>()
  + write_string<LengthBits>() / write_fixed_string<W>()
  + write_union<LengthBits, TypeBits, PadToMax>()
  + write_struct<LengthBits>() / align_to()
  + status() : status
}

class payload_reader {
  + read / field(...)
  + read_dynamic_array<LengthBits>()
  + read_string<LengthBits>() / read_fixed_string<W>()
  + read_union<LengthBits, TypeBits>()
  + read_struct<LengthBits>() / align_to()
  + status() : status
}

class "sd_message<MaxEntries, MaxOptions>" as SdMsg {
  + flags : uint8_t
  + entries[MaxEntries] : sd_entry
  + options[MaxOptions] : sd_option
  + add_entry_with_endpoints() : status
  + resolve_endpoints() : status
}

Runtime ..> default_runtime_config
Runtime *-- "max_services" service_slot
Runtime *-- "max_clients" client_slot
Runtime *-- TcpReader : per TCP peer / client conn
service_slot *-- event_entry
service_slot *-- subscriber_slot
Runtime ..> payload_writer
Runtime ..> payload_reader
Runtime ..> SdMsg
@enduml
```

### 6.4 Key Architectural Mechanisms

#### A. Shared Socket Pool & `PRS_SOMEIP_00162` Enforcement
`basic_runtime` owns fixed pools of `udp_binding` and `tcp_binding` objects rather than embedding a dedicated socket inside every service:
- Registering `(Service 0x1001, Instance 1)` and `(Service 0x2002, Instance 1)` on `192.168.1.10:30500` **shares one bound socket** and demultiplexes incoming requests by `header.service_id`.
- Registering `(Service 0x1001, Instance 2)` on the **same** `192.168.1.10:30500` is **rejected at configuration time with `status::invalid_config`**, enforcing `PRS_SOMEIP_00162`. Binding Instance 2 on `192.168.1.10:30501` allocates a second binding slot so both instances coexist cleanly in one process.

```plantuml
@startuml
skinparam shadowing false
node "Single Linux Process / basic_runtime" {
  component "udp_binding[0]\n192.168.1.10:30500" as U0
  component "udp_binding[1]\n192.168.1.10:30501" as U1

  component "Service 0x1001\nInstance 1" as S1_1
  component "Service 0x2002\nInstance 1" as S2_1
  component "Service 0x1001\nInstance 2" as S1_2

  U0 --> S1_1 : hdr.service_id == 0x1001
  U0 --> S2_1 : hdr.service_id == 0x2002
  U1 --> S1_2 : hdr.service_id == 0x1001
}
@enduml
```

#### B. Dual-Socket Service Discovery (Collision-Free Multicast on Linux)
When multiple processes on the same Linux host bind a single socket to `0.0.0.0:30490` with `SO_REUSEPORT`, the kernel load-balances incoming **unicast** SD replies (`SubscribeEventgroup`, `SubscribeEventgroupAck`) across arbitrary sockets on that port. `basic_runtime` avoids this pitfall with two small UDP descriptors:
1. **`sd_mcast_socket_`**: Bound to `0.0.0.0:30490` with `SO_REUSEADDR` + `SO_REUSEPORT`, joined to the SD multicast group with `IP_MULTICAST_LOOP=1`, used solely to receive multicast announcements.
2. **`sd_ucast_socket_`**: Bound to `sd_config::local_endpoint` (e.g., `127.0.0.1:0` ephemeral port or ECU unicast IP), used to transmit all SD datagrams and deterministically receive unicast SD subscriptions/acks. Self-loopback multicast echoes matching `sd_local_endpoint()` are filtered automatically.

#### C. Zero-Duplicate Multi-EventGroup Notification Delivery
Each `event_entry` stores `castle::bitset<max_event_groups_per_service> groups`, and each unique `(endpoint, protocol)` subscriber slot stores `castle::bitset<max_event_groups_per_service> groups`. On `notify_event()`, delivery checks `(subscriber.groups & event.groups).any()` once per subscriber slot—guaranteeing **at most one packet per subscriber** even when an event belongs to multiple EventGroups to which the same client subscribed.

---

## 7. Usage Guide & Code Examples

### 7.1 Defining Catalog Structs & Compile-Time Sizing

Expose `someip_tie()` via `castle::tie(...)` to gain automatic big-endian serialization, deserialization, and `constexpr max_wire_size_v<T>`:

```cpp
#include "castle_ext/protocols/someip/someip.hpp"

enum class object_class : uint8_t
{
    unknown = 0U,
    vehicle = 1U,
    pedestrian = 2U
};

struct detected_object
{
    uint16_t track_id = 0U;
    float distance_m = 0.0F;
    float relative_speed_mps = 0.0F;
    object_class kind = object_class::unknown;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(track_id, distance_m, relative_speed_mps, kind);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(track_id, distance_m, relative_speed_mps, kind);
    }
};

struct perception_frame
{
    uint64_t timestamp_us = 0ULL;
    castle::dsa::string<24U> sensor_id{};
    castle::dsa::vector<detected_object, 64U> objects{};
    castle::variant<uint32_t, float> health_metric{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(timestamp_us, sensor_id, objects, health_metric);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(timestamp_us, sensor_id, objects, health_metric);
    }
};

// Exact worst-case payload size computed at compile time:
struct perception_runtime_config : castle::protocols::someip::default_runtime_config
{
    static CASTLE_CONSTEXPR castle::size_type max_tcp_payload_size =
        castle::protocols::someip::max_wire_size_v<perception_frame>;
};
```

### 7.2 Providing Services, Methods, and Multi-Group Events

```cpp
using namespace castle::protocols::someip;
using castle::net::endpoint;

static basic_runtime<perception_runtime_config> server_node;

castle::status setup_provider(uint32_t now_ms)
{
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 251U, sd_default_port);
    sd.multicast_interface = endpoint::loopback_ipv4(0U);
    (void)server_node.open_sd(sd);

    // Dual-stack service instance (UDP for <=1400 B, TCP for large segmented frames):
    service_handle radar_svc{};
    castle::status st = server_node.create_service(
        service_config::dual(
            0x1001U, 0x0001U,
            endpoint::loopback_ipv4(30501U),
            endpoint::loopback_ipv4(30501U)),
        radar_svc);
    if (!castle::succeeded(st))
    {
        return st;
    }

    // Event 0x8001 belongs to BOTH EventGroup 0x0001 and EventGroup 0x0002:
    const uint16_t groups[2] = {0x0001U, 0x0002U};
    (void)server_node.register_event(radar_svc, 0x8001U, groups);

    // Typed RPC method (Method ID 0x0001):
    (void)server_node.register_typed_method<uint16_t, perception_frame>(
        radar_svc, 0x0001U,
        [](message_view CASTLE_CONST&, uint16_t CASTLE_CONST& max_tracks, perception_frame& out)
        {
            out.timestamp_us = 123456ULL;
            out.sensor_id = "front_long_range";
            if (max_tracks > 0U)
            {
                detected_object obj{1U, 42.5F, -3.2F, object_class::vehicle};
                (void)out.objects.push_back(obj);
            }
            return return_code::ok;
        });

    return server_node.offer_service(radar_svc, now_ms);
}
```

### 7.3 Discovering Services, Subscribing to EventGroups, and Calling Methods

```cpp
static basic_runtime<perception_runtime_config> client_node;

castle::status setup_consumer()
{
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 251U, sd_default_port);
    sd.multicast_interface = endpoint::loopback_ipv4(0U);
    (void)client_node.open_sd(sd);

    client_handle cli{};
    castle::status st = client_node.create_client(
        client_config::dual(0x0101U, 0x1001U, 0x0001U), cli);
    if (!castle::succeeded(st))
    {
        return st;
    }

    (void)client_node.on_availability(
        cli,
        [](service_instance_info CASTLE_CONST& info, bool available)
        {
            static_cast<void>(info);
            static_cast<void>(available);
        });

    (void)client_node.register_typed_event_handler<perception_frame>(
        cli, 0x8001U,
        [](message_view CASTLE_CONST&, perception_frame CASTLE_CONST& frame)
        {
            static_cast<void>(frame);
        });

    // Subscribe to EventGroup 0x0001 over TCP (supports payloads > 1400 bytes):
    return client_node.subscribe_event_group(cli, 0x0001U, transport_protocol::tcp);
}
```

### 7.4 Online Client/Server Demo & Multi-ECU IP Configuration

#### A. Online Localhost Demo (`127.0.0.1`)

See [`someip_server_online.cpp`](../../../../samples/castle_ext/protocols/someip/someip_server_online.cpp) and [`someip_client_online.cpp`](../../../../samples/castle_ext/protocols/someip/someip_client_online.cpp) for a standalone two-process demo over `127.0.0.1` exercising unicast SOME/IP-SD (`FindService` / `OfferService` / `SubscribeEventgroup` / `SubscribeEventgroupAck` / `StopSubscribeEventgroup`), UDP & TCP typed RPCs, fire-and-forget commands, and EventGroup notifications:

```cpp
// Terminal 1 — someip_server_online.cpp (listens on 127.0.0.1:30490 SD, UDP/TCP :30509)
sd_config sd_cfg{};
sd_cfg.local_endpoint     = endpoint::loopback_ipv4(sd_default_port); // 127.0.0.1:30490
sd_cfg.multicast_endpoint = endpoint::any_ipv4(0U);                   // unicast loopback SD (no sudo/route needed)
server_node.open_sd(sd_cfg);

service_handle svc{};
server_node.create_service(
    service_config::dual(0x1001U, 0x0001U,
                         endpoint::loopback_ipv4(30509U),
                         endpoint::loopback_ipv4(30509U)),
    svc);
server_node.offer_service(svc, now_ms);

// Terminal 2 — someip_client_online.cpp (discovers service via 127.0.0.1:30490)
sd_config cli_sd{};
cli_sd.local_endpoint     = endpoint::loopback_ipv4(0U);
cli_sd.multicast_endpoint = endpoint::any_ipv4(0U);
client_node.open_sd(cli_sd);
client_node.add_sd_peer(endpoint::loopback_ipv4(sd_default_port));

client_handle cli{};
client_node.create_client(
    client_config::dual(0x0101U, 0x1001U, 0x0001U, endpoint::loopback_ipv4(0U)),
    cli);
```

#### B. Updating Endpoints from Localhost to Remote Hosts

When moving from `127.0.0.1` to real Ethernet interfaces across distinct hosts or ECUs—for example:
- **Sensor ECU (`192.168.10.11`)** — `radar-daemon` process providing Service `0x2001` / Instance `0x0001`
- **Compute ECU (`192.168.10.12`)** — `adas-planner` process consuming Service `0x2001` / Instance `0x0001`

follow two core endpoint ownership rules:
1. **`service_config` binds the provider's own NIC IP (`192.168.10.11`)**: Wildcard `0.0.0.0` (`any_ipv4`) is rejected with `status::invalid_config` because `OfferService` advertises these exact IPv4/IPv6 Endpoint Options on the wire.
2. **`client_config` (`local_udp_endpoint`) binds the consumer's own NIC IP (`192.168.10.12`), never the remote server IP**:
   - Do **not** leave `local_udp_ep` at its default `endpoint::loopback_ipv4(0U)` (`127.0.0.1`), and do **not** pass `0.0.0.0` (`any_ipv4`, rejected with `status::invalid_config`).
   - `create_client()` binds a local UDP socket on `local_udp_endpoint` and embeds that address into `SubscribeEventgroup` so the Sensor ECU knows where to send UDP `NOTIFICATION`s and `RESPONSE`s.
   - For TCP-only clients (`client_config::tcp(...)`), no local IP argument is required because the kernel selects the outgoing interface (`192.168.10.12`) when connecting to the Sensor ECU's advertised TCP endpoint.

| Configuration Field | Localhost Demo (`127.0.0.1`) | Sensor ECU Provider (`192.168.10.11`) | Compute ECU Consumer (`192.168.10.12`) |
|---|---|---|---|
| `sd_config::local_endpoint` (Multicast SD) | `loopback_ipv4(0U)` | `ipv4(192, 168, 10, 11, 0U)` *(port `0` avoids `:30490` collision)* | `ipv4(192, 168, 10, 12, 0U)` |
| `sd_config::multicast_endpoint` | `ipv4(239, 255, 255, 251, 30490U)` or `any_ipv4(0U)` | `ipv4(239, 255, 255, 251, 30490U)` | `ipv4(239, 255, 255, 251, 30490U)` |
| `sd_config::multicast_interface` | `loopback_ipv4(0U)` | `ipv4(192, 168, 10, 11, 0U)` | `ipv4(192, 168, 10, 12, 0U)` |
| `service_config` UDP / TCP endpoints | `loopback_ipv4(30509U)` | `ipv4(192, 168, 10, 11, 30509U)` | — |
| `client_config::local_udp_endpoint` | `loopback_ipv4(0U)` | — | `ipv4(192, 168, 10, 12, 0U)` *(or fixed local port)* |

**Mode 1 — Standard Automotive Ethernet (Multicast SOME/IP-SD, Zero Hardcoded Peer IP):**

```cpp
// =============== Sensor ECU (192.168.10.11) : radar-daemon ===============
using namespace castle::protocols::someip;
using castle::net::endpoint;

const endpoint sensor_sd_unicast = endpoint::ipv4(192U, 168U, 10U, 11U, 0U); // port 0 avoids colliding with mcast :30490
const endpoint sensor_iface      = endpoint::ipv4(192U, 168U, 10U, 11U, 0U);
const endpoint sensor_svc_ep     = endpoint::ipv4(192U, 168U, 10U, 11U, 30509U);

sd_config sensor_sd{};
sensor_sd.local_endpoint      = sensor_sd_unicast;
sensor_sd.multicast_endpoint  = endpoint::ipv4(239U, 255U, 255U, 251U, sd_default_port);
sensor_sd.multicast_interface = sensor_iface;
sensor_node.open_sd(sensor_sd);

service_handle radar_svc{};
sensor_node.create_service(
    service_config::dual(0x2001U, 0x0001U, sensor_svc_ep, sensor_svc_ep), // or ::udp / ::tcp
    radar_svc);
sensor_node.offer_service(radar_svc, now_ms);
```

```cpp
// ============== Compute ECU (192.168.10.12) : adas-planner ==============
using namespace castle::protocols::someip;
using castle::net::endpoint;

const endpoint compute_sd_unicast = endpoint::ipv4(192U, 168U, 10U, 12U, 0U);
const endpoint compute_iface      = endpoint::ipv4(192U, 168U, 10U, 12U, 0U);
const endpoint compute_client_udp = endpoint::ipv4(192U, 168U, 10U, 12U, 0U); // Compute ECU's own NIC IP (or fixed port, e.g. 30510U)

sd_config compute_sd{};
compute_sd.local_endpoint      = compute_sd_unicast;
compute_sd.multicast_endpoint  = endpoint::ipv4(239U, 255U, 255U, 251U, sd_default_port);
compute_sd.multicast_interface = compute_iface;
compute_node.open_sd(compute_sd);

client_handle planner_cli{};
compute_node.create_client(
    client_config::dual(
        0x0101U,            // client_id (unique on Compute ECU)
        0x2001U,            // radar service_id
        0x0001U,            // instance_id (or any_instance_id)
        compute_client_udp  // Compute ECU's own IP 192.168.10.12 (never Sensor ECU's IP, never loopback)
    ),
    planner_cli);
```

**Mode 2 — Unicast-Only SOME/IP-SD (When Switch/VLAN Blocks Multicast):**

Disable multicast (`endpoint::any_ipv4(0U)`) and register the Sensor ECU's SD socket (`192.168.10.11:30490`) via `add_sd_peer()`. `service_config` and `client_config` remain identical to Mode 1:

```cpp
// Sensor ECU (192.168.10.11)
sd_config sensor_sd{};
sensor_sd.local_endpoint     = endpoint::ipv4(192U, 168U, 10U, 11U, sd_default_port); // 192.168.10.11:30490
sensor_sd.multicast_endpoint = endpoint::any_ipv4(0U);
sensor_node.open_sd(sensor_sd);

// Compute ECU (192.168.10.12)
sd_config compute_sd{};
compute_sd.local_endpoint     = endpoint::ipv4(192U, 168U, 10U, 12U, 0U);
compute_sd.multicast_endpoint = endpoint::any_ipv4(0U);
compute_node.open_sd(compute_sd);
compute_node.add_sd_peer(endpoint::ipv4(192U, 168U, 10U, 11U, sd_default_port));
```

**Mode 3 — Static Endpoints Without SD (RPC / Fire-and-Forget Only):**

If Service Discovery is disabled completely, skip `open_sd()` and bind the Sensor ECU's remote endpoints onto `planner_cli` after `create_client()` (EventGroup subscriptions require SD):

```cpp
service_instance_info sensor_remote{};
sensor_remote.service_id   = 0x2001U;
sensor_remote.instance_id  = 0x0001U;
sensor_remote.has_udp      = true;
sensor_remote.udp_endpoint = endpoint::ipv4(192U, 168U, 10U, 11U, 30509U);
sensor_remote.has_tcp      = true;
sensor_remote.tcp_endpoint = endpoint::ipv4(192U, 168U, 10U, 11U, 30509U);

compute_node.set_remote_service(planner_cli, sensor_remote);
```

---

## 8. Environment Setup, Building, Running Samples, and Unit Tests

### 8.1 Toolchain & Host Network Requirements

- **Compiler**: GCC 7+ or Clang 5+ supporting C++17 (`-std=c++17`), compiled cleanly under `-fno-exceptions -fno-rtti -Wall -Wextra -Werror`.
- **Build System**: CMake 3.10+ (optional; CASTLE itself is header-only—simply add `include/` to your include path).
- **Linux Loopback Multicast (Optional, for Multi-Process Multicast SD)**:
  Most Linux distributions enable multicast on physical NICs automatically. If testing multicast SD (`239.255.255.251`) strictly on an offline loopback interface (`lo`) inside a minimal container, ensure multicast is enabled on `lo`:
  ```bash
  sudo ip link set lo multicast on
  sudo ip route add 224.0.0.0/4 dev lo
  ```
  *(All bundled samples and unit tests also support unicast loopback SD so they pass out-of-the-box without `sudo` or routing changes.)*

### 8.2 CMake Options

| Option | Default | Effect |
|---|---|---|
| `CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL` | `ON` (`1` on POSIX/Linux) | Enables `runtime.hpp`. Set `OFF` (`0`) on bare-metal targets to use `types.hpp`, `codec.hpp`, `serializer.hpp`, and `sd.hpp` without BSD sockets. |
| `CASTLE_BUILD_SAMPLES` | `OFF` | Builds every standalone sample under `samples/`. |
| `CASTLE_BUILD_TESTING` | `OFF` | Builds the `castle_tests` unit-test suite under `test/`. |
| `CASTLE_FETCH_GTEST` | `OFF` | Automatically fetches GoogleTest `v1.15.2` when system GTest is absent. |

### 8.3 Building and Running the Samples

**Option A — Using the repository helper script (all CASTLE samples):**
```bash
./build_samples.sh
./build/samples/castle_ext_protocols_someip_types
./build/samples/castle_ext_protocols_someip_codec
./build/samples/castle_ext_protocols_someip_serializer
./build/samples/castle_ext_protocols_someip_sd
./build/samples/castle_ext_protocols_someip_runtime
./build/samples/castle_ext_protocols_someip_someip
```

**Option B — Building only the SOME/IP samples via CMake:**
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCASTLE_BUILD_SAMPLES=ON
cmake --build build \
    --target castle_ext_protocols_someip_types \
             castle_ext_protocols_someip_codec \
             castle_ext_protocols_someip_serializer \
             castle_ext_protocols_someip_sd \
             castle_ext_protocols_someip_runtime \
             castle_ext_protocols_someip_someip \
             castle_ext_protocols_someip_someip_server_online \
             castle_ext_protocols_someip_someip_client_online \
    -j$(nproc)
```

**Online Two-Process Localhost Demo (`127.0.0.1`):**
```bash
# Terminal 1 — start SOME/IP + SOME/IP-SD server on 127.0.0.1:30490 (Ctrl+C to stop)
./build/samples/castle_ext_protocols_someip_someip_server_online

# Terminal 2 — discover service, subscribe, invoke UDP & TCP RPCs, receive live events
./build/samples/castle_ext_protocols_someip_someip_client_online
```

**Option C — Direct single-file `g++` compilation (zero CMake required):**
```bash
g++ -std=c++17 -O2 -Wall -Wextra -Werror -fno-exceptions -fno-rtti \
    -Iinclude -Isamples/helper \
    samples/castle_ext/protocols/someip/runtime.cpp \
    -o /tmp/someip_runtime_sample
/tmp/someip_runtime_sample
```

### 8.4 Building and Running the Unit Tests

```bash
./build_test.sh
# Or run only the SOME/IP test cases via ctest:
ctest --test-dir build -R "Someip" --output-on-failure
```

---

## 9. Status Mapping, Threading Rules, and Limitations

### 9.1 `castle::status` Outcomes

| Status | Meaning in `castle_ext/protocols/someip` |
|---|---|
| `status::ok` | Operation completed; `return_code::ok` received. |
| `status::empty` | No packet ready in non-blocking socket read, or `tcp_stream_reader` needs more stream bytes. |
| `status::full` | Fixed table/buffer capacity exhausted (service/client/subscriber/pending-RPC slot or `vector`/`string` deserialization capacity). |
| `status::out_of_range` | UDP payload `> 1400` bytes, TCP payload `> max_tcp_payload_size`, or length field overflow. |
| `status::invalid_config` | Violates `PRS_SOMEIP_00162` (same `Service ID` sharing port across instances), wildcard `0.0.0.0` service endpoint, or missing transport. |
| `status::already_exists` | Duplicate `(Service ID, Instance ID)` registered in the same runtime. |
| `status::not_found` | Stale/unknown handle, `E_UNKNOWN_SERVICE`, or `E_UNKNOWN_METHOD`. |
| `status::unavailable` | Service not yet discovered/offered (`E_NOT_READY` / `E_NOT_REACHABLE`) or TCP peer disconnected. |
| `status::unsupported` | `E_WRONG_PROTOCOL_VERSION` or `E_WRONG_INTERFACE_VERSION`. |
| `status::parse_error` | Truncated/malformed header, missing UTF-8 BOM/NUL, unknown union selector, or `E_MALFORMED_MESSAGE`. |
| `status::time_out` | Pending client `request()` deadline elapsed during `poll(now_ms)`. |

### 9.2 Threading, Stack, and Lifetime Rules

- **Single-threaded / caller-serialized**: `basic_runtime` has no internal mutexes; serialize all calls (including `poll()`) on one thread or behind an external `castle::sync::mutex`.
- **Static / heap-free placement**: `basic_runtime<Config>` embeds its stream and frame buffers directly inside the object (`sizeof(runtime)` is tens of kilobytes with default capacities). Declare `runtime` in `static` storage rather than on a small RTOS task stack.
- **Callback re-entrancy**: Method, notification, availability, and subscription callbacks run synchronously inside `poll()`. Method callbacks may safely call `notify_event()` / `notify_typed_event()` (for example to broadcast a field update when a setter method runs) because RPC replies use `tx_reply_buf_` independently of `tx_frame_buf_`. Callbacks must not recursively call `poll()` or `close()`.
- **Non-owning views**: `message_view::payload` points into internal receive buffers and is valid only until the callback returns.
- **Scope of current release**: Implements core SOME/IP RPC, fire-and-forget, multi-group events, compile-time bounded serialization, TCP stream segmentation/reassembly, and SOME/IP-SD. UDP SOME/IP-TP (`0x20` segmentation for >1400 B over UDP), E2E CRC profiles, and TLS/DTLS are intentionally omitted in this lightweight release; use TCP for payloads exceeding 1400 bytes.

---

## 10. Document Index

| Document | Description |
|---|---|
| [`someip.md`](someip.md) | Umbrella header overview |
| [`types.md`](types.md) | Constants, IDs, session counters, headers, message views, and endpoint metadata |
| [`codec.md`](codec.md) | Header/frame wire codec, `datagram_reader`, and `tcp_stream_reader` |
| [`serializer.md`](serializer.md) | Big-endian SOME/IP serializer, deserializer, `someip_tie()`, and `max_wire_size_v<T>` |
| [`sd.md`](sd.md) | SOME/IP-SD entries, IPv4/IPv6 endpoint/multicast options, and SD frame codec |
| [`runtime.md`](runtime.md) | Multi-service, multi-instance, multi-client SOME/IP + SOME/IP-SD runtime |
| [`../../net/README.md`](../../net/README.md) | Underlying BSD TCP/UDP and multicast socket abstraction |

# SOME/IP Umbrella Header

## Overview
Convenience header that includes all public CASTLE SOME/IP types, wire frame codec, big-endian payload serializer/deserializer, SOME/IP-SD codec, and BSD-socket runtime APIs.

## Header
`#include "castle_ext/protocols/someip/someip.hpp"`

## Dependencies
- [SOME/IP Types](types.md)
- [SOME/IP Codec](codec.md)
- [SOME/IP Serializer](serializer.md)
- [SOME/IP-SD](sd.md)
- [SOME/IP Runtime](runtime.md)

## Public API
Exposes the public API of all five SOME/IP headers in `castle::protocols::someip`.

## Usage Example

```cpp
#include "castle_ext/protocols/someip/someip.hpp"

int main()
{
    castle::protocols::someip::message<32U> msg{};
    return msg.size == 0U ? 0 : 1;
}
```

## Constraints & Notes
When `CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL` is `0`, `types.hpp`, `codec.hpp`, `serializer.hpp`, and `sd.hpp` remain available for transport-independent encoding, decoding, and compile-time payload sizing.

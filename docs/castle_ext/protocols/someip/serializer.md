# SOME/IP Serializer

## Overview
Deterministic big-endian SOME/IP payload serializer (`payload_writer`), deserializer (`payload_reader`), and compile-time worst-case wire-size calculator (`wire_traits<T>` / `max_wire_size_v<T>`). Supports `bool`, `uint8..64`, `sint8..64`, `float32`, `float64`, `enum`, fixed arrays, dynamic byte-length-prefixed arrays (`castle::dsa::vector`), UTF-8 BOM strings (`castle::dsa::string`), tagged unions (`castle::variant`), and nested catalog structs.

## Header
`#include "castle_ext/protocols/someip/serializer.hpp"`

## Dependencies
- [Bytes](../../../../include/castle/utility/bytes.hpp)
- [Bit Cast](../../../../include/castle/utility/bit_cast.hpp)
- [Tuple](../../../../include/castle/utility/tuple.hpp)
- [Variant](../../../../include/castle/utility/variant.hpp)
- [DSA Array / Vector / String](../../../../include/castle/dsa/vector.hpp)

## Public API

| API | Description |
|---|---|
| `max_wire_size<T>::value`, `max_wire_size_v<T>` | Compile-time `constexpr` maximum serialized byte size of any supported SOME/IP type or nested catalog struct. |
| `struct_max_wire_size<Fields...>()` | Sums `max_wire_size_v` across an explicit pack of struct field types. |
| `union_max_wire_size<LengthBits, TypeBits, Ts...>()` | Computes worst-case wire bytes for custom-configured SOME/IP unions. |
| `payload_writer` | Sticky-status big-endian writer supporting `write`, `field`, `write_dynamic_array<LengthBits>`, `write_string<LengthBits>`, `write_fixed_string<Width>`, `write_union<LengthBits, TypeBits, PadToMax>`, `write_struct<LengthBits>`, and `align_to`. |
| `payload_reader` | Symmetric bounds-checked big-endian reader reporting `status::parse_error` on malformed input and `status::full` when fixed container capacities are exceeded. |
| `serialize_payload(val, buf, cap, written)` | One-shot serialization helper. |
| `deserialize_payload(buf, size, out, consumed)` | One-shot deserialization helper. |

## Usage Example

```cpp
#include "castle_ext/protocols/someip/serializer.hpp"

struct sensor_sample
{
    uint16_t id = 0U;
    float value = 0.0F;

    auto someip_tie() CASTLE_NOEXCEPT { return castle::tie(id, value); }
    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT { return castle::tie(id, value); }
};

int main()
{
    using namespace castle::protocols::someip;
    uint8_t wire[max_wire_size_v<sensor_sample>]{};
    castle::size_type written = 0U;
    sensor_sample tx{7U, 12.5F};
    return castle::succeeded(serialize_payload(tx, wire, sizeof(wire), written)) ? 0 : 1;
}
```

## Constraints & Notes
Structs are serialized without implicit C++ padding (`PRS_SOMEIP_00075`); explicit alignment padding is opt-in via `align_to()`. Dynamic strings enforce the SOME/IP UTF-8 BOM (`EF BB BF`) and trailing `0x00` terminator. Dynamic arrays prefix element bytes with their byte count rather than element count (`PRS_SOMEIP_00107`).

// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file serializer.hpp
 * @brief Deterministic big-endian SOME/IP serializer, deserializer, and compile-time wire sizing.
 *
 * Supports all fundamental SOME/IP types (`bool`, `uint8..64`, `sint8..64`, `float32`, `float64`),
 * scoped/unscoped `enum`s, fixed-length arrays (`castle::dsa::array<T, N>` and `T[N]`),
 * byte-length-prefixed dynamic arrays (`castle::dsa::vector<T, MaxN>`), UTF-8 BOM strings
 * (`castle::dsa::string<MaxN>` and fixed-width strings), tagged unions (`castle::variant<Ts...>`),
 * and arbitrarily nested catalog structs (via `someip_tie()` or custom `someip_encode`/`someip_decode`).
 *
 * Because every container capacity is bounded at compile time, `max_wire_size<T>::value` computes
 * the exact worst-case SOME/IP payload size as a `constexpr` constant with zero runtime overhead.
 */
#ifndef CASTLE_EXT_PROTOCOLS_SOMEIP_SERIALIZER_HPP
#define CASTLE_EXT_PROTOCOLS_SOMEIP_SERIALIZER_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/status.hpp"
#include "castle/core/traits.hpp"
#include "castle/core/types.hpp"
#include "castle/dsa/array.hpp"
#include "castle/dsa/array_view.hpp"
#include "castle/dsa/string.hpp"
#include "castle/dsa/string_view.hpp"
#include "castle/dsa/vector.hpp"
#include "castle/utility/bit_cast.hpp"
#include "castle/utility/bytes.hpp"
#include "castle/utility/move.hpp"
#include "castle/utility/tuple.hpp"
#include "castle/utility/variant.hpp"

#include <stddef.h>
#include <stdint.h>

namespace castle
{
namespace protocols
{
namespace someip
{

class payload_writer;
class payload_reader;

/** @brief UTF-8 Byte Order Mark bytes mandated by SOME/IP UTF-8 strings (EF BB BF). */
static CASTLE_CONSTEXPR uint8_t utf8_bom_0 = 0xEFU;
static CASTLE_CONSTEXPR uint8_t utf8_bom_1 = 0xBBU;
static CASTLE_CONSTEXPR uint8_t utf8_bom_2 = 0xBFU;
/** @brief Overhead inside a SOME/IP dynamic UTF-8 string's length field: 3B BOM + 1B NUL. */
static CASTLE_CONSTEXPR size_type utf8_string_framing_bytes = 4U;

template <typename T>
struct wire_traits;

namespace detail
{

template <typename T>
using clean_type_t = castle::meta::remove_cv_t<castle::meta::remove_reference_t<T>>;

template <size_type LengthBits>
CASTLE_CONSTEXPR size_type length_field_bytes() CASTLE_NOEXCEPT
{
    static_assert(LengthBits == 0U || LengthBits == 8U || LengthBits == 16U || LengthBits == 32U,
                  "SOME/IP length field width must be 0, 8, 16, or 32 bits");
    return LengthBits / 8U;
}

template <size_type Bits>
CASTLE_CONSTEXPR uint32_t max_field_uint() CASTLE_NOEXCEPT
{
    return (Bits == 8U) ? 0xFFU : ((Bits == 16U) ? 0xFFFFU : 0xFFFFFFFFU);
}

template <typename T, typename = void>
struct has_explicit_max_wire_size : castle::meta::false_type
{
};

template <typename T>
struct has_explicit_max_wire_size<T, castle::meta::void_t<decltype(T::max_wire_size)>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_someip_tie : castle::meta::false_type
{
};

template <typename T>
struct has_someip_tie<
    T,
    castle::meta::void_t<
        decltype(castle::meta::declval<T&>().someip_tie()),
        decltype(castle::meta::declval<CASTLE_CONST T&>().someip_tie())>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_custom_someip_codec : castle::meta::false_type
{
};

template <typename T>
struct has_custom_someip_codec<
    T,
    castle::meta::void_t<
        decltype(castle::meta::declval<CASTLE_CONST T&>().someip_encode(
            castle::meta::declval<payload_writer&>())),
        decltype(castle::meta::declval<T&>().someip_decode(
            castle::meta::declval<payload_reader&>()))>>
    : castle::meta::true_type
{
};

template <typename... Ts>
struct max_wire_size_among;

template <>
struct max_wire_size_among<>
{
    static CASTLE_CONSTEXPR size_type value = 0U;
};

template <typename Head, typename... Tail>
struct max_wire_size_among<Head, Tail...>
{
    static CASTLE_CONSTEXPR size_type head_size = wire_traits<Head>::max_size;
    static CASTLE_CONSTEXPR size_type tail_size = max_wire_size_among<Tail...>::value;
    static CASTLE_CONSTEXPR size_type value = (head_size > tail_size) ? head_size : tail_size;
};

template <typename Tuple>
struct tuple_wire_size;

template <>
struct tuple_wire_size<castle::tuple<>>
{
    static CASTLE_CONSTEXPR size_type value = 0U;
};

template <typename Head, typename... Tail>
struct tuple_wire_size<castle::tuple<Head, Tail...>>
{
    static CASTLE_CONSTEXPR size_type value =
        wire_traits<Head>::max_size + tuple_wire_size<castle::tuple<Tail...>>::value;
};

template <typename T, typename Enable = void>
struct wire_traits_impl
{
    static_assert(castle::meta::dependent_false<T>::value,
                  "Type has no SOME/IP wire_traits; provide someip_tie() or max_wire_size");
};

template <> struct wire_traits_impl<bool>     { static CASTLE_CONSTEXPR size_type max_size = 1U; };
template <> struct wire_traits_impl<char>     { static CASTLE_CONSTEXPR size_type max_size = 1U; };
template <> struct wire_traits_impl<uint8_t>  { static CASTLE_CONSTEXPR size_type max_size = 1U; };
template <> struct wire_traits_impl<int8_t>   { static CASTLE_CONSTEXPR size_type max_size = 1U; };
template <> struct wire_traits_impl<uint16_t> { static CASTLE_CONSTEXPR size_type max_size = 2U; };
template <> struct wire_traits_impl<int16_t>  { static CASTLE_CONSTEXPR size_type max_size = 2U; };
template <> struct wire_traits_impl<uint32_t> { static CASTLE_CONSTEXPR size_type max_size = 4U; };
template <> struct wire_traits_impl<int32_t>  { static CASTLE_CONSTEXPR size_type max_size = 4U; };
template <> struct wire_traits_impl<uint64_t> { static CASTLE_CONSTEXPR size_type max_size = 8U; };
template <> struct wire_traits_impl<int64_t>  { static CASTLE_CONSTEXPR size_type max_size = 8U; };
template <> struct wire_traits_impl<float>    { static CASTLE_CONSTEXPR size_type max_size = 4U; };
template <> struct wire_traits_impl<double>   { static CASTLE_CONSTEXPR size_type max_size = 8U; };

template <typename Enum>
struct wire_traits_impl<Enum, castle::meta::enable_if_t<castle::meta::is_enum<Enum>::value>>
{
    static CASTLE_CONSTEXPR size_type max_size =
        wire_traits<castle::meta::underlying_type_t<Enum>>::max_size;
};

template <typename T, size_t N>
struct wire_traits_impl<T[N]>
{
    static CASTLE_CONSTEXPR size_type max_size = N * wire_traits<T>::max_size;
};

template <typename T, size_t N>
struct wire_traits_impl<castle::dsa::array<T, N>>
{
    static CASTLE_CONSTEXPR size_type max_size = N * wire_traits<T>::max_size;
};

template <typename T, size_t MaxN>
struct wire_traits_impl<castle::dsa::vector<T, MaxN>>
{
    static CASTLE_CONSTEXPR size_type max_size = 4U + (MaxN * wire_traits<T>::max_size);
};

template <size_type MaxLen>
struct wire_traits_impl<castle::dsa::basic_string<char, MaxLen>>
{
    static CASTLE_CONSTEXPR size_type max_size = 4U + utf8_string_framing_bytes + MaxLen;
};

template <typename... Ts>
struct wire_traits_impl<castle::variant<Ts...>>
{
    static CASTLE_CONSTEXPR size_type max_size = 4U + 4U + max_wire_size_among<Ts...>::value;
};

template <typename Struct>
struct wire_traits_impl<
    Struct,
    castle::meta::enable_if_t<
        !castle::meta::is_enum<Struct>::value && has_explicit_max_wire_size<Struct>::value>>
{
    static CASTLE_CONSTEXPR size_type max_size = static_cast<size_type>(Struct::max_wire_size);
};

template <typename Struct>
struct wire_traits_impl<
    Struct,
    castle::meta::enable_if_t<
        !castle::meta::is_enum<Struct>::value &&
        !has_explicit_max_wire_size<Struct>::value &&
        has_someip_tie<Struct>::value>>
{
    using tie_tuple_t = clean_type_t<decltype(castle::meta::declval<CASTLE_CONST Struct&>().someip_tie())>;
    static CASTLE_CONSTEXPR size_type max_size = tuple_wire_size<tie_tuple_t>::value;
};

} // namespace detail

/** @brief Compile-time SOME/IP worst-case wire byte count for type `T`. */
template <typename T>
struct wire_traits
{
    static CASTLE_CONSTEXPR size_type max_size =
        detail::wire_traits_impl<detail::clean_type_t<T>>::max_size;
};

/** @brief Alias struct matching standard Castle trait conventions (`max_wire_size<T>::value`). */
template <typename T>
struct max_wire_size : castle::meta::integral_constant<size_type, wire_traits<T>::max_size>
{
};

/** @brief Variable template returning the compile-time maximum SOME/IP wire size of `T`. */
template <typename T>
CASTLE_INLINE CASTLE_CONSTEXPR size_type max_wire_size_v = wire_traits<T>::max_size;

/** @brief Helper computing the sum of `max_wire_size_v` across an explicit pack of struct field types. */
template <typename... Fields>
CASTLE_NODISCARD CASTLE_CONSTEXPR size_type struct_max_wire_size() CASTLE_NOEXCEPT
{
    return detail::tuple_wire_size<castle::tuple<Fields...>>::value;
}

/** @brief Helper computing the worst-case wire size of a union with custom length/type bit widths. */
template <size_type LengthBits, size_type TypeBits, typename... Alternatives>
CASTLE_NODISCARD CASTLE_CONSTEXPR size_type union_max_wire_size() CASTLE_NOEXCEPT
{
    static_assert(TypeBits == 8U || TypeBits == 16U || TypeBits == 32U,
                  "SOME/IP union type selector must be 8, 16, or 32 bits");
    return detail::length_field_bytes<LengthBits>() +
           (TypeBits / 8U) +
           detail::max_wire_size_among<Alternatives...>::value;
}

/**
 * @brief Bounds-checked big-endian SOME/IP payload serializer over caller-owned memory.
 *
 * Uses a sticky-status design: the first overflow or domain error latches a non-OK
 * `castle::status` and turns all later writes into no-ops, allowing multi-field struct
 * encoders to check `status()` once at the end.
 */
class payload_writer CASTLE_FINAL
{
    static_assert(sizeof(float) == 4U, "SOME/IP float32 requires 32-bit IEEE-754 float");
    static_assert(sizeof(double) == 8U, "SOME/IP float64 requires 64-bit IEEE-754 double");

public:
    explicit payload_writer(castle::dsa::array_view<uint8_t> buffer) CASTLE_NOEXCEPT
        : buffer_((buffer.data() != nullptr) ? buffer : castle::dsa::array_view<uint8_t>())
        , position_(0U)
        , status_(castle::status::ok)
    {
    }

    payload_writer(uint8_t* data, size_type capacity) CASTLE_NOEXCEPT
        : buffer_((data != nullptr) ? castle::dsa::array_view<uint8_t>(data, capacity)
                                    : castle::dsa::array_view<uint8_t>())
        , position_(0U)
        , status_((data == nullptr && capacity != 0U) ? castle::status::invalid_argument
                                                      : castle::status::ok)
    {
    }

    CASTLE_NODISCARD bool ok() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return status_ == castle::status::ok;
    }

    CASTLE_NODISCARD castle::status status() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return status_;
    }

    CASTLE_NODISCARD size_type size() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return position_;
    }

    CASTLE_NODISCARD size_type remaining() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return buffer_.size() - position_;
    }

    CASTLE_NODISCARD castle::dsa::array_view<CASTLE_CONST uint8_t> written_view() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::dsa::array_view<CASTLE_CONST uint8_t>(buffer_.data(), position_);
    }

    void reset() CASTLE_NOEXCEPT
    {
        position_ = 0U;
        status_ = castle::status::ok;
    }

    void fail(castle::status reason) CASTLE_NOEXCEPT
    {
        if (status_ == castle::status::ok && reason != castle::status::ok)
        {
            status_ = reason;
        }
    }

    /** @brief Zero-pads the output cursor up to a `1`, `2`, `4`, or `8` byte boundary. */
    void align_to(size_type alignment) CASTLE_NOEXCEPT
    {
        if (alignment <= 1U)
        {
            return;
        }
        CASTLE_CONST size_type rem = position_ % alignment;
        if (rem != 0U)
        {
            write_zeros(alignment - rem);
        }
    }

    void write_zeros(size_type count) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(count);
        if (dst != nullptr)
        {
            for (size_type i = 0U; i < count; ++i)
            {
                dst[i] = 0U;
            }
        }
    }

    void write_bytes(CASTLE_CONST uint8_t* bytes, size_type count) CASTLE_NOEXCEPT
    {
        if (bytes == nullptr && count != 0U)
        {
            fail(castle::status::invalid_argument);
            return;
        }
        uint8_t* dst = advance(count);
        if (dst != nullptr)
        {
            for (size_type i = 0U; i < count; ++i)
            {
                dst[i] = bytes[i];
            }
        }
    }

    void write_bool(bool value) CASTLE_NOEXCEPT
    {
        write_u8(value ? 0x01U : 0x00U);
    }

    void write_u8(uint8_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(1U);
        if (dst != nullptr)
        {
            castle::write_be8(dst, value);
        }
    }

    void write_i8(int8_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(1U);
        if (dst != nullptr)
        {
            castle::write_be8s(dst, value);
        }
    }

    void write_u16(uint16_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(2U);
        if (dst != nullptr)
        {
            castle::write_be16(dst, value);
        }
    }

    void write_i16(int16_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(2U);
        if (dst != nullptr)
        {
            castle::write_be16s(dst, value);
        }
    }

    void write_u32(uint32_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(4U);
        if (dst != nullptr)
        {
            castle::write_be32(dst, value);
        }
    }

    void write_i32(int32_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(4U);
        if (dst != nullptr)
        {
            castle::write_be32s(dst, value);
        }
    }

    void write_u64(uint64_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(8U);
        if (dst != nullptr)
        {
            castle::write_be64(dst, value);
        }
    }

    void write_i64(int64_t value) CASTLE_NOEXCEPT
    {
        uint8_t* dst = advance(8U);
        if (dst != nullptr)
        {
            castle::write_be64s(dst, value);
        }
    }

    void write_f32(float value) CASTLE_NOEXCEPT
    {
        write_u32(castle::bit_cast<uint32_t>(value));
    }

    void write_f64(double value) CASTLE_NOEXCEPT
    {
        write_u64(castle::bit_cast<uint64_t>(value));
    }

    void write(bool value) CASTLE_NOEXCEPT     { write_bool(value); }
    void write(char value) CASTLE_NOEXCEPT     { write_u8(static_cast<uint8_t>(value)); }
    void write(uint8_t value) CASTLE_NOEXCEPT  { write_u8(value); }
    void write(int8_t value) CASTLE_NOEXCEPT   { write_i8(value); }
    void write(uint16_t value) CASTLE_NOEXCEPT { write_u16(value); }
    void write(int16_t value) CASTLE_NOEXCEPT  { write_i16(value); }
    void write(uint32_t value) CASTLE_NOEXCEPT { write_u32(value); }
    void write(int32_t value) CASTLE_NOEXCEPT  { write_i32(value); }
    void write(uint64_t value) CASTLE_NOEXCEPT { write_u64(value); }
    void write(int64_t value) CASTLE_NOEXCEPT  { write_i64(value); }
    void write(float value) CASTLE_NOEXCEPT    { write_f32(value); }
    void write(double value) CASTLE_NOEXCEPT   { write_f64(value); }

    /** @brief Writes an enumeration using its underlying integer type in big-endian order. */
    template <typename Enum,
              castle::meta::enable_if_t<castle::meta::is_enum<Enum>::value, int> = 0>
    void write(Enum value) CASTLE_NOEXCEPT
    {
        write(static_cast<castle::meta::underlying_type_t<Enum>>(value));
    }

    /** @brief Writes a fixed-length `castle::dsa::array<T, N>` without a length prefix. */
    template <typename T, size_t N>
    void write(castle::dsa::array<T, N> CASTLE_CONST& values) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < N; ++i)
        {
            write(values[i]);
        }
    }

    /** @brief Writes a fixed-length C array `T[N]` without a length prefix. */
    template <typename T, size_t N>
    void write(T CASTLE_CONST (&values)[N]) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < N; ++i)
        {
            write(values[i]);
        }
    }

    /**
     * @brief Writes a dynamic SOME/IP array with an `8`, `16`, or `32` bit byte-length prefix.
     */
    template <size_type LengthBits = 32U, typename T, size_t MaxN>
    void write_dynamic_array(castle::dsa::vector<T, MaxN> CASTLE_CONST& values) CASTLE_NOEXCEPT
    {
        static_assert(LengthBits == 8U || LengthBits == 16U || LengthBits == 32U,
                      "Dynamic array length field must be 8, 16, or 32 bits");
        CASTLE_CONST size_type len_pos = reserve_length<LengthBits>();
        CASTLE_CONST size_type data_start = position_;
        for (size_type i = 0U; i < values.size(); ++i)
        {
            write(values[i]);
        }
        patch_length<LengthBits>(len_pos, position_ - data_start);
    }

    /** @brief Writes a dynamic array using the standard 32-bit SOME/IP byte-length prefix. */
    template <typename T, size_t MaxN>
    void write(castle::dsa::vector<T, MaxN> CASTLE_CONST& values) CASTLE_NOEXCEPT
    {
        write_dynamic_array<32U>(values);
    }

    /**
     * @brief Writes a dynamic UTF-8 string (`[Length][EF BB BF][UTF-8 bytes][0x00]`).
     *
     * Rejects strings containing embedded NUL bytes (`0x00`) with `invalid_argument` per PRS_SOMEIP.
     */
    template <size_type LengthBits = 32U>
    void write_string(castle::dsa::string_view text) CASTLE_NOEXCEPT
    {
        static_assert(LengthBits == 8U || LengthBits == 16U || LengthBits == 32U,
                      "Dynamic string length field must be 8, 16, or 32 bits");
        for (size_type i = 0U; i < text.size(); ++i)
        {
            if (text[i] == '\0')
            {
                fail(castle::status::invalid_argument);
                return;
            }
        }

        CASTLE_CONST size_type wire_payload_bytes = utf8_string_framing_bytes + text.size();
        write_uint_bits<LengthBits>(wire_payload_bytes);
        write_u8(utf8_bom_0);
        write_u8(utf8_bom_1);
        write_u8(utf8_bom_2);
        write_bytes(reinterpret_cast<CASTLE_CONST uint8_t*>(text.data()), text.size());
        write_u8(0x00U);
    }

    /** @brief Writes a bounded `castle::dsa::string<MaxLen>` as a dynamic UTF-8 SOME/IP string. */
    template <size_type MaxLen>
    void write(castle::dsa::basic_string<char, MaxLen> CASTLE_CONST& text) CASTLE_NOEXCEPT
    {
        write_string<32U>(castle::dsa::string_view(text.data(), text.size()));
    }

    /** @brief Writes a `string_view` as a dynamic UTF-8 SOME/IP string with 32-bit length prefix. */
    void write(castle::dsa::string_view text) CASTLE_NOEXCEPT
    {
        write_string<32U>(text);
    }

    /**
     * @brief Writes a fixed-length UTF-8 SOME/IP string (`[EF BB BF][chars][0x00 padding]`, `ByteWidth >= 4`).
     */
    template <size_type ByteWidth>
    void write_fixed_string(castle::dsa::string_view text) CASTLE_NOEXCEPT
    {
        static_assert(ByteWidth >= utf8_string_framing_bytes,
                      "Fixed SOME/IP UTF-8 string width must be at least 4 bytes (BOM + NUL)");
        CASTLE_CONST size_type max_chars = ByteWidth - utf8_string_framing_bytes;
        if (text.size() > max_chars)
        {
            fail(castle::status::out_of_range);
            return;
        }
        for (size_type i = 0U; i < text.size(); ++i)
        {
            if (text[i] == '\0')
            {
                fail(castle::status::invalid_argument);
                return;
            }
        }
        write_u8(utf8_bom_0);
        write_u8(utf8_bom_1);
        write_u8(utf8_bom_2);
        write_bytes(reinterpret_cast<CASTLE_CONST uint8_t*>(text.data()), text.size());
        write_zeros(ByteWidth - 3U - text.size());
    }

    /**
     * @brief Writes a SOME/IP union (`castle::variant<Ts...>`) with configurable length/type fields.
     *
     * Wire layout: `[Length (0/8/16/32b)][Type Selector (8/16/32b, 1-based)][Value][Optional 0-Padding]`.
     * When `LengthBits == 0`, shorter members are automatically zero-padded to `max(max_wire_size<Ts>...)`.
     */
    template <size_type LengthBits = 32U,
              size_type TypeBits = 32U,
              bool PadToMax = false,
              typename... Ts>
    void write_union(castle::variant<Ts...> CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        static_assert(TypeBits == 8U || TypeBits == 16U || TypeBits == 32U,
                      "SOME/IP union type selector must be 8, 16, or 32 bits");
        CASTLE_CONST size_type len_pos = reserve_length<LengthBits>();
        CASTLE_CONST size_type active_idx = value.index();
        CASTLE_CONST size_type selector = value.valueless_by_exception() ? 0U : (active_idx + 1U);
        write_uint_bits<TypeBits>(selector);

        CASTLE_CONST size_type data_start = position_;
        if (selector != 0U)
        {
            write_variant_alternative<0U>(value, active_idx);
        }

        CASTLE_CONST size_type member_bytes = position_ - data_start;
        CASTLE_CONSTEXPR bool uniform_pad = PadToMax || (LengthBits == 0U);
        if (uniform_pad)
        {
            CASTLE_CONST size_type max_member = detail::max_wire_size_among<Ts...>::value;
            if (member_bytes > max_member)
            {
                fail(castle::status::out_of_range);
                return;
            }
            if (member_bytes < max_member)
            {
                write_zeros(max_member - member_bytes);
            }
        }

        CASTLE_IF_CONSTEXPR (LengthBits > 0U)
        {
            patch_length<LengthBits>(len_pos, position_ - data_start);
        }
        else
        {
            static_cast<void>(len_pos);
        }
    }

    /** @brief Writes `castle::variant<Ts...>` with standard 32-bit length and 32-bit type fields. */
    template <typename... Ts>
    void write(castle::variant<Ts...> CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        write_union<32U, 32U, false>(value);
    }

    /**
     * @brief Writes a user struct sequentially, optionally prefixed by an `8`/`16`/`32`-bit byte length.
     */
    template <size_type LengthBits = 0U, typename Struct>
    void write_struct(Struct CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        CASTLE_CONST size_type len_pos = reserve_length<LengthBits>();
        CASTLE_CONST size_type data_start = position_;

        CASTLE_IF_CONSTEXPR (detail::has_custom_someip_codec<Struct>::value)
        {
            value.someip_encode(*this);
        }
        else
        {
            static_assert(detail::has_someip_tie<Struct>::value,
                          "Struct must provide someip_tie() or someip_encode()/someip_decode()");
            auto tied = value.someip_tie();
            write_tuple<0U>(tied);
        }

        CASTLE_IF_CONSTEXPR (LengthBits > 0U)
        {
            patch_length<LengthBits>(len_pos, position_ - data_start);
        }
        else
        {
            static_cast<void>(len_pos);
            static_cast<void>(data_start);
        }
    }

    /** @brief Writes a user struct exposing `someip_tie()` or `someip_encode()` with packed layout. */
    template <typename Struct,
              castle::meta::enable_if_t<
                  !castle::meta::is_enum<Struct>::value &&
                  (detail::has_someip_tie<Struct>::value ||
                   detail::has_custom_someip_codec<Struct>::value),
                  int> = 0>
    void write(Struct CASTLE_CONST& value) CASTLE_NOEXCEPT
    {
        write_struct<0U>(value);
    }

    /** @brief Variadic helper writing one or more fields sequentially in declaration order. */
    void field() CASTLE_NOEXCEPT {}

    template <typename Head, typename... Tail>
    void field(Head CASTLE_CONST& head, Tail CASTLE_CONST&... tail) CASTLE_NOEXCEPT
    {
        write(head);
        field(tail...);
    }

private:
    uint8_t* advance(size_type count) CASTLE_NOEXCEPT
    {
        if (status_ != castle::status::ok)
        {
            return nullptr;
        }
        if (count > remaining())
        {
            status_ = castle::status::full;
            return nullptr;
        }
        uint8_t* ptr = buffer_.data() + position_;
        position_ += count;
        return ptr;
    }

    template <size_type Bits>
    void write_uint_bits(size_type value) CASTLE_NOEXCEPT
    {
        static_assert(Bits == 8U || Bits == 16U || Bits == 32U,
                      "Integer wire width must be 8, 16, or 32 bits");
        if (value > static_cast<size_type>(detail::max_field_uint<Bits>()))
        {
            fail(castle::status::out_of_range);
            return;
        }
        CASTLE_IF_CONSTEXPR (Bits == 8U)
        {
            write_u8(static_cast<uint8_t>(value));
        }
        else CASTLE_IF_CONSTEXPR (Bits == 16U)
        {
            write_u16(static_cast<uint16_t>(value));
        }
        else
        {
            write_u32(static_cast<uint32_t>(value));
        }
    }

    template <size_type LengthBits>
    size_type reserve_length() CASTLE_NOEXCEPT
    {
        CASTLE_CONST size_type pos = position_;
        CASTLE_CONST size_type width = detail::length_field_bytes<LengthBits>();
        if (width > 0U)
        {
            write_zeros(width);
        }
        return pos;
    }

    template <size_type LengthBits>
    void patch_length(size_type len_pos, size_type byte_count) CASTLE_NOEXCEPT
    {
        if (status_ != castle::status::ok)
        {
            return;
        }
        if (byte_count > static_cast<size_type>(detail::max_field_uint<LengthBits>()))
        {
            fail(castle::status::out_of_range);
            return;
        }
        uint8_t* dst = buffer_.data() + len_pos;
        CASTLE_IF_CONSTEXPR (LengthBits == 8U)
        {
            castle::write_be8(dst, static_cast<uint8_t>(byte_count));
        }
        else CASTLE_IF_CONSTEXPR (LengthBits == 16U)
        {
            castle::write_be16(dst, static_cast<uint16_t>(byte_count));
        }
        else CASTLE_IF_CONSTEXPR (LengthBits == 32U)
        {
            castle::write_be32(dst, static_cast<uint32_t>(byte_count));
        }
    }

    template <size_type Index, typename Tuple>
    void write_tuple(Tuple CASTLE_CONST& tup) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (Index < castle::tuple_size<Tuple>::value)
        {
            write(castle::get<Index>(tup));
            write_tuple<Index + 1U>(tup);
        }
        else
        {
            static_cast<void>(tup);
        }
    }

    template <size_type Index, typename... Ts>
    void write_variant_alternative(
        castle::variant<Ts...> CASTLE_CONST& var,
        size_type active_idx) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (Index < sizeof...(Ts))
        {
            if (Index == active_idx)
            {
                write(var.template get_value<Index>());
                return;
            }
            write_variant_alternative<Index + 1U>(var, active_idx);
        }
        // LCOV_EXCL_START
        // Unreachable: the active index is always below sizeof...(Ts) when recursion gets here.
        else
        {
            static_cast<void>(var);
            static_cast<void>(active_idx);
        }
        // LCOV_EXCL_STOP
    }

    castle::dsa::array_view<uint8_t> buffer_;
    size_type position_;
    castle::status status_;
};

/**
 * @brief Bounds-checked big-endian SOME/IP payload deserializer over a read-only byte view.
 *
 * Mirrors `payload_writer` with sticky `castle::status` reporting (`parse_error` on truncated
 * or malformed wire frames, `full` when a dynamic array or string exceeds fixed capacity).
 */
class payload_reader CASTLE_FINAL
{
    static_assert(sizeof(float) == 4U, "SOME/IP float32 requires 32-bit IEEE-754 float");
    static_assert(sizeof(double) == 8U, "SOME/IP float64 requires 64-bit IEEE-754 double");

public:
    explicit payload_reader(castle::dsa::array_view<CASTLE_CONST uint8_t> view) CASTLE_NOEXCEPT
        : buffer_((view.data() != nullptr) ? view : castle::dsa::array_view<CASTLE_CONST uint8_t>())
        , position_(0U)
        , status_((view.data() == nullptr && view.size() != 0U) ? castle::status::invalid_argument
                                                                : castle::status::ok)
    {
    }

    payload_reader(CASTLE_CONST uint8_t* data, size_type size) CASTLE_NOEXCEPT
        : buffer_((data != nullptr) ? castle::dsa::array_view<CASTLE_CONST uint8_t>(data, size)
                                    : castle::dsa::array_view<CASTLE_CONST uint8_t>())
        , position_(0U)
        , status_((data == nullptr && size != 0U) ? castle::status::invalid_argument
                                                  : castle::status::ok)
    {
    }

    CASTLE_NODISCARD bool ok() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return status_ == castle::status::ok;
    }

    CASTLE_NODISCARD castle::status status() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return status_;
    }

    CASTLE_NODISCARD size_type position() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return position_;
    }

    CASTLE_NODISCARD size_type remaining() CASTLE_CONST CASTLE_NOEXCEPT
    {
        // `position_` never passes `buffer_.size()` because `advance()` bounds it.
        return (position_ <= buffer_.size()) ? (buffer_.size() - position_) : 0U; // LCOV_EXCL_BR_LINE
    }

    void reset() CASTLE_NOEXCEPT
    {
        position_ = 0U;
        status_ = castle::status::ok;
    }

    void fail(castle::status reason = castle::status::parse_error) CASTLE_NOEXCEPT
    {
        if (status_ == castle::status::ok && reason != castle::status::ok)
        {
            status_ = reason;
        }
    }

    void skip(size_type count) CASTLE_NOEXCEPT
    {
        static_cast<void>(advance(count));
    }

    void align_to(size_type alignment) CASTLE_NOEXCEPT
    {
        if (alignment <= 1U)
        {
            return;
        }
        CASTLE_CONST size_type rem = position_ % alignment;
        if (rem != 0U)
        {
            skip(alignment - rem);
        }
    }

    CASTLE_NODISCARD CASTLE_CONST uint8_t* read_bytes(size_type count) CASTLE_NOEXCEPT
    {
        return advance(count);
    }

    CASTLE_NODISCARD bool read_bool() CASTLE_NOEXCEPT
    {
        return read_u8() != 0x00U;
    }

    CASTLE_NODISCARD uint8_t read_u8() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(1U);
        return (src != nullptr) ? castle::read_be8(src) : 0U;
    }

    CASTLE_NODISCARD int8_t read_i8() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(1U);
        return (src != nullptr) ? castle::read_be8s(src) : static_cast<int8_t>(0);
    }

    CASTLE_NODISCARD uint16_t read_u16() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(2U);
        return (src != nullptr) ? castle::read_be16(src) : 0U;
    }

    CASTLE_NODISCARD int16_t read_i16() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(2U);
        return (src != nullptr) ? castle::read_be16s(src) : static_cast<int16_t>(0);
    }

    CASTLE_NODISCARD uint32_t read_u32() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(4U);
        return (src != nullptr) ? castle::read_be32(src) : 0U;
    }

    CASTLE_NODISCARD int32_t read_i32() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(4U);
        return (src != nullptr) ? castle::read_be32s(src) : 0;
    }

    CASTLE_NODISCARD uint64_t read_u64() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(8U);
        return (src != nullptr) ? castle::read_be64(src) : 0ULL;
    }

    CASTLE_NODISCARD int64_t read_i64() CASTLE_NOEXCEPT
    {
        CASTLE_CONST uint8_t* src = advance(8U);
        return (src != nullptr) ? castle::read_be64s(src) : 0LL;
    }

    CASTLE_NODISCARD float read_f32() CASTLE_NOEXCEPT
    {
        return castle::bit_cast<float>(read_u32());
    }

    CASTLE_NODISCARD double read_f64() CASTLE_NOEXCEPT
    {
        return castle::bit_cast<double>(read_u64());
    }

    void read(bool& value) CASTLE_NOEXCEPT     { value = read_bool(); }
    void read(char& value) CASTLE_NOEXCEPT     { value = static_cast<char>(read_u8()); }
    void read(uint8_t& value) CASTLE_NOEXCEPT  { value = read_u8(); }
    void read(int8_t& value) CASTLE_NOEXCEPT   { value = read_i8(); }
    void read(uint16_t& value) CASTLE_NOEXCEPT { value = read_u16(); }
    void read(int16_t& value) CASTLE_NOEXCEPT  { value = read_i16(); }
    void read(uint32_t& value) CASTLE_NOEXCEPT { value = read_u32(); }
    void read(int32_t& value) CASTLE_NOEXCEPT  { value = read_i32(); }
    void read(uint64_t& value) CASTLE_NOEXCEPT { value = read_u64(); }
    void read(int64_t& value) CASTLE_NOEXCEPT  { value = read_i64(); }
    void read(float& value) CASTLE_NOEXCEPT    { value = read_f32(); }
    void read(double& value) CASTLE_NOEXCEPT   { value = read_f64(); }

    /** @brief Reads an enumeration through its underlying integer type. */
    template <typename Enum,
              castle::meta::enable_if_t<castle::meta::is_enum<Enum>::value, int> = 0>
    void read(Enum& value) CASTLE_NOEXCEPT
    {
        castle::meta::underlying_type_t<Enum> raw{};
        read(raw);
        value = static_cast<Enum>(raw);
    }

    /** @brief Reads a fixed-length `castle::dsa::array<T, N>`. */
    template <typename T, size_t N>
    void read(castle::dsa::array<T, N>& values) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < N; ++i)
        {
            read(values[i]);
        }
    }

    /** @brief Reads a fixed-length C array `T[N]`. */
    template <typename T, size_t N>
    void read(T (&values)[N]) CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < N; ++i)
        {
            read(values[i]);
        }
    }

    /**
     * @brief Reads a byte-length-prefixed dynamic SOME/IP array into `castle::dsa::vector<T, MaxN>`.
     */
    template <size_type LengthBits = 32U, typename T, size_t MaxN>
    void read_dynamic_array(castle::dsa::vector<T, MaxN>& values) CASTLE_NOEXCEPT
    {
        static_assert(LengthBits == 8U || LengthBits == 16U || LengthBits == 32U,
                      "Dynamic array length field must be 8, 16, or 32 bits");
        values.clear();
        CASTLE_CONST uint32_t byte_len = read_uint_bits<LengthBits>();
        if (!ok())
        {
            return;
        }
        CASTLE_CONST uint8_t* slice = advance(static_cast<size_type>(byte_len));
        if (slice == nullptr)
        {
            return;
        }

        payload_reader sub(slice, static_cast<size_type>(byte_len));
        while (sub.ok() && sub.remaining() > 0U) // LCOV_EXCL_BR_LINE
        {
            if (values.size() >= MaxN)
            {
                fail(castle::status::full);
                return;
            }
            T elem{};
            sub.read(elem);
            if (!sub.ok())
            {
                fail(sub.status());
                return;
            }
            CASTLE_CONST castle::status pushed = values.push_back(CASTLE_MOVE(elem));
            // LCOV_EXCL_START
            // Unreachable: the capacity check above returns first, so push_back cannot fail here.
            if (!castle::succeeded(pushed))
            {
                fail(pushed);
                return;
            }
            // LCOV_EXCL_STOP
        }
    }

    /** @brief Reads a dynamic SOME/IP array using the standard 32-bit byte-length prefix. */
    template <typename T, size_t MaxN>
    void read(castle::dsa::vector<T, MaxN>& values) CASTLE_NOEXCEPT
    {
        read_dynamic_array<32U>(values);
    }

    /**
     * @brief Reads a dynamic UTF-8 SOME/IP string (`[Length][EF BB BF][UTF-8][0x00]`).
     */
    template <size_type LengthBits = 32U, size_type MaxLen>
    void read_string(castle::dsa::basic_string<char, MaxLen>& out) CASTLE_NOEXCEPT
    {
        static_assert(LengthBits == 8U || LengthBits == 16U || LengthBits == 32U,
                      "Dynamic string length field must be 8, 16, or 32 bits");
        out.clear();
        CASTLE_CONST uint32_t byte_len = read_uint_bits<LengthBits>();
        if (!ok())
        {
            return;
        }
        if (byte_len < utf8_string_framing_bytes)
        {
            fail(castle::status::parse_error);
            return;
        }

        CASTLE_CONST uint8_t* bytes = advance(static_cast<size_type>(byte_len));
        if (bytes == nullptr)
        {
            return;
        }

        if (bytes[0U] != utf8_bom_0 || bytes[1U] != utf8_bom_1 || bytes[2U] != utf8_bom_2)
        {
            fail(castle::status::parse_error);
            return;
        }
        if (bytes[byte_len - 1U] != 0x00U)
        {
            fail(castle::status::parse_error);
            return;
        }

        CASTLE_CONST size_type char_count = static_cast<size_type>(byte_len) - utf8_string_framing_bytes;
        for (size_type i = 0U; i < char_count; ++i)
        {
            if (bytes[3U + i] == 0x00U)
            {
                fail(castle::status::parse_error);
                return;
            }
        }
        if (char_count > MaxLen)
        {
            fail(castle::status::full);
            return;
        }

        CASTLE_CONST castle::status assigned = out.assign(
            castle::dsa::string_view(reinterpret_cast<CASTLE_CONST char*>(bytes + 3U), char_count));
        // LCOV_EXCL_START
        // Unreachable: the length check above guarantees the value fits in `out`.
        if (!castle::succeeded(assigned))
        {
            fail(assigned);
        }
        // LCOV_EXCL_STOP
    }

    /** @brief Reads a dynamic UTF-8 SOME/IP string with standard 32-bit length prefix. */
    template <size_type MaxLen>
    void read(castle::dsa::basic_string<char, MaxLen>& out) CASTLE_NOEXCEPT
    {
        read_string<32U>(out);
    }

    /** @brief Reads a fixed-width UTF-8 SOME/IP string (`[EF BB BF][chars][0x00 padding]`). */
    template <size_type ByteWidth, size_type MaxLen>
    void read_fixed_string(castle::dsa::basic_string<char, MaxLen>& out) CASTLE_NOEXCEPT
    {
        static_assert(ByteWidth >= utf8_string_framing_bytes,
                      "Fixed SOME/IP UTF-8 string width must be at least 4 bytes (BOM + NUL)");
        out.clear();
        CASTLE_CONST uint8_t* bytes = advance(ByteWidth);
        if (bytes == nullptr)
        {
            return;
        }
        if (bytes[0U] != utf8_bom_0 || bytes[1U] != utf8_bom_1 || bytes[2U] != utf8_bom_2)
        {
            fail(castle::status::parse_error);
            return;
        }
        if (bytes[ByteWidth - 1U] != 0x00U)
        {
            fail(castle::status::parse_error);
            return;
        }

        size_type char_count = 0U;
        // The trailing NUL check above stops the scan before the width bound can end it.
        while ((3U + char_count) < ByteWidth && bytes[3U + char_count] != 0x00U) // LCOV_EXCL_BR_LINE
        {
            ++char_count;
        }
        if (char_count > MaxLen)
        {
            fail(castle::status::full);
            return;
        }
        CASTLE_CONST castle::status assigned = out.assign(
            castle::dsa::string_view(reinterpret_cast<CASTLE_CONST char*>(bytes + 3U), char_count));
        // LCOV_EXCL_START
        // Unreachable: the length check above guarantees the value fits in `out`.
        if (!castle::succeeded(assigned))
        {
            fail(assigned);
        }
        // LCOV_EXCL_STOP
    }

    /**
     * @brief Reads a SOME/IP union into `castle::variant<Ts...>`.
     */
    template <size_type LengthBits = 32U, size_type TypeBits = 32U, typename... Ts>
    void read_union(castle::variant<Ts...>& out) CASTLE_NOEXCEPT
    {
        static_assert(TypeBits == 8U || TypeBits == 16U || TypeBits == 32U,
                      "SOME/IP union type selector must be 8, 16, or 32 bits");
        size_type byte_len = 0U;
        CASTLE_IF_CONSTEXPR (LengthBits == 0U)
        {
            byte_len = detail::max_wire_size_among<Ts...>::value;
        }
        else
        {
            byte_len = static_cast<size_type>(read_uint_bits<LengthBits>());
        }

        CASTLE_CONST uint32_t selector = read_uint_bits<TypeBits>();
        if (!ok())
        {
            return;
        }

        CASTLE_CONST uint8_t* slice = advance(byte_len);
        if (slice == nullptr)
        {
            return;
        }

        if (selector == 0U)
        {
            out.reset();
            return;
        }
        if (selector > sizeof...(Ts))
        {
            fail(castle::status::parse_error);
            return;
        }

        payload_reader sub(slice, byte_len);
        read_variant_alternative<0U>(out, static_cast<size_type>(selector - 1U), sub);
        if (!sub.ok())
        {
            fail(sub.status());
        }
    }

    /** @brief Reads `castle::variant<Ts...>` with standard 32-bit length and 32-bit type fields. */
    template <typename... Ts>
    void read(castle::variant<Ts...>& out) CASTLE_NOEXCEPT
    {
        read_union<32U, 32U>(out);
    }

    /**
     * @brief Reads a user struct sequentially; if `LengthBits > 0`, skips unknown trailing bytes.
     */
    template <size_type LengthBits = 0U, typename Struct>
    void read_struct(Struct& out) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (LengthBits == 0U)
        {
            decode_struct_body(out, *this);
        }
        else
        {
            CASTLE_CONST size_type byte_len = static_cast<size_type>(read_uint_bits<LengthBits>());
            if (!ok())
            {
                return;
            }
            CASTLE_CONST uint8_t* slice = advance(byte_len);
            if (slice == nullptr)
            {
                return;
            }
            payload_reader sub(slice, byte_len);
            decode_struct_body(out, sub);
            if (!sub.ok())
            {
                fail(sub.status());
            }
        }
    }

    /** @brief Reads a user struct exposing `someip_tie()` or `someip_decode()` with packed layout. */
    template <typename Struct,
              castle::meta::enable_if_t<
                  !castle::meta::is_enum<Struct>::value &&
                  (detail::has_someip_tie<Struct>::value ||
                   detail::has_custom_someip_codec<Struct>::value),
                  int> = 0>
    void read(Struct& out) CASTLE_NOEXCEPT
    {
        read_struct<0U>(out);
    }

    /** @brief Variadic helper reading one or more fields sequentially in declaration order. */
    void field() CASTLE_NOEXCEPT {}

    template <typename Head, typename... Tail>
    void field(Head& head, Tail&... tail) CASTLE_NOEXCEPT
    {
        read(head);
        field(tail...);
    }

private:
    CASTLE_CONST uint8_t* advance(size_type count) CASTLE_NOEXCEPT
    {
        if (status_ != castle::status::ok)
        {
            return nullptr;
        }
        if (count > remaining())
        {
            status_ = castle::status::parse_error;
            return nullptr;
        }
        CASTLE_CONST uint8_t* ptr = buffer_.data() + position_;
        position_ += count;
        return ptr;
    }

    template <size_type Bits>
    uint32_t read_uint_bits() CASTLE_NOEXCEPT
    {
        static_assert(Bits == 8U || Bits == 16U || Bits == 32U,
                      "Integer wire width must be 8, 16, or 32 bits");
        CASTLE_IF_CONSTEXPR (Bits == 8U)
        {
            return static_cast<uint32_t>(read_u8());
        }
        else CASTLE_IF_CONSTEXPR (Bits == 16U)
        {
            return static_cast<uint32_t>(read_u16());
        }
        else
        {
            return read_u32();
        }
    }

    template <typename Struct>
    static void decode_struct_body(Struct& out, payload_reader& reader) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (detail::has_custom_someip_codec<Struct>::value)
        {
            out.someip_decode(reader);
        }
        else
        {
            static_assert(detail::has_someip_tie<Struct>::value,
                          "Struct must provide someip_tie() or someip_encode()/someip_decode()");
            auto tied = out.someip_tie();
            reader.read_tuple<0U>(tied);
        }
    }

    template <size_type Index, typename Tuple>
    void read_tuple(Tuple& tup) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (Index < castle::tuple_size<Tuple>::value)
        {
            read(castle::get<Index>(tup));
            read_tuple<Index + 1U>(tup);
        }
        else
        {
            static_cast<void>(tup);
        }
    }

    template <size_type Index, typename... Ts>
    static void read_variant_alternative(
        castle::variant<Ts...>& var,
        size_type target_idx,
        payload_reader& sub) CASTLE_NOEXCEPT
    {
        CASTLE_IF_CONSTEXPR (Index < sizeof...(Ts))
        {
            if (Index == target_idx)
            {
                auto& alt = var.template emplace<Index>();
                sub.read(alt);
                return;
            }
            read_variant_alternative<Index + 1U>(var, target_idx, sub);
        }
        // LCOV_EXCL_START
        // Unreachable: the selector is validated against sizeof...(Ts) before recursion gets here.
        else
        {
            static_cast<void>(var);
            static_cast<void>(target_idx);
            static_cast<void>(sub);
        }
        // LCOV_EXCL_STOP
    }

    castle::dsa::array_view<CASTLE_CONST uint8_t> buffer_;
    size_type position_;
    castle::status status_;
};

/**
 * @brief One-shot serialization of `value` into `[output, output + capacity)`.
 */
template <typename T>
CASTLE_NODISCARD CASTLE_INLINE castle::status serialize_payload(
    T CASTLE_CONST& value,
    uint8_t* output,
    size_type capacity,
    size_type& bytes_written) CASTLE_NOEXCEPT
{
    bytes_written = 0U;
    if (output == nullptr && capacity != 0U)
    {
        return castle::status::invalid_argument;
    }
    payload_writer writer(output, capacity);
    writer.write(value);
    if (!writer.ok())
    {
        return writer.status();
    }
    bytes_written = writer.size();
    return castle::status::ok;
}

/**
 * @brief One-shot deserialization of `out` from `[input, input + size)`.
 */
template <typename T>
CASTLE_NODISCARD CASTLE_INLINE castle::status deserialize_payload(
    CASTLE_CONST uint8_t* input,
    size_type size,
    T& out,
    size_type* bytes_consumed = nullptr) CASTLE_NOEXCEPT
{
    if (input == nullptr && size != 0U)
    {
        return castle::status::invalid_argument;
    }
    payload_reader reader(input, size);
    reader.read(out);
    if (!reader.ok())
    {
        return reader.status();
    }
    if (bytes_consumed != nullptr)
    {
        *bytes_consumed = reader.position();
    }
    return castle::status::ok;
}

} // namespace someip
} // namespace protocols
} // namespace castle

#endif // CASTLE_EXT_PROTOCOLS_SOMEIP_SERIALIZER_HPP

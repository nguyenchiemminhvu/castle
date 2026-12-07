#include <gtest/gtest.h>

#include "castle_ext/protocols/someip/serializer.hpp"

using namespace castle::protocols::someip;
using castle::size_type;

namespace
{

enum class sensor_mode : uint8_t
{
    idle = 0U,
    tracking = 2U,
    fault = 7U
};

enum class fault_code : int16_t
{
    none = 0,
    overtemp = -12,
    undervolt = 305
};

struct target_sample
{
    uint16_t id = 0U;
    int32_t range_mm = 0;
    float velocity_mps = 0.0F;
    sensor_mode mode = sensor_mode::idle;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(id, range_mm, velocity_mps, mode);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(id, range_mm, velocity_mps, mode);
    }
};

struct radar_frame
{
    bool valid = false;
    uint64_t timestamp_ns = 0ULL;
    double temperature_c = 0.0;
    fault_code fault = fault_code::none;
    castle::dsa::array<int8_t, 3U> calibration{};
    castle::dsa::string<16U> label{};
    castle::dsa::vector<target_sample, 4U> targets{};
    castle::variant<uint32_t, target_sample, castle::dsa::string<8U>> extra{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(valid, timestamp_ns, temperature_c, fault, calibration, label, targets, extra);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(valid, timestamp_ns, temperature_c, fault, calibration, label, targets, extra);
    }
};

struct extensible_v2
{
    uint16_t a = 0U;
    uint32_t b = 0U;
    uint16_t added_in_v2 = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(a, b, added_in_v2);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(a, b, added_in_v2);
    }
};

struct extensible_v1
{
    uint16_t a = 0U;
    uint32_t b = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(a, b);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(a, b);
    }
};

static_assert(max_wire_size_v<target_sample> == (2U + 4U + 4U + 1U),
              "target_sample compile-time wire size must match packed SOME/IP fields");

static_assert(max_wire_size_v<radar_frame> ==
                  1U + 8U + 8U + 2U + 3U + (4U + 4U + 16U) + (4U + 4U * 11U) + (4U + 4U + 16U),
              "radar_frame compile-time max_wire_size must sum nested structs, vectors, strings, and unions");

} // namespace

TEST(SomeipSerializer, RoundTripsAllPrimitiveTypesInBigEndian)
{
    uint8_t buffer[64]{};
    payload_writer writer(buffer, sizeof(buffer));

    writer.write_bool(true);
    writer.write_bool(false);
    writer.write_u8(0xABU);
    writer.write_i8(-42);
    writer.write_u16(0x1234U);
    writer.write_i16(-12345);
    writer.write_u32(0x89ABCDEFUL);
    writer.write_i32(-1000000);
    writer.write_u64(0x0102030405060708ULL);
    writer.write_i64(-9876543210LL);
    writer.write_f32(3.5F);
    writer.write_f64(-125.25);

    ASSERT_TRUE(writer.ok());
    EXPECT_EQ(buffer[0], 0x01U);
    EXPECT_EQ(buffer[1], 0x00U);
    EXPECT_EQ(buffer[4], 0x12U);
    EXPECT_EQ(buffer[5], 0x34U);

    payload_reader reader(buffer, writer.size());
    EXPECT_TRUE(reader.read_bool());
    EXPECT_FALSE(reader.read_bool());
    EXPECT_EQ(reader.read_u8(), 0xABU);
    EXPECT_EQ(reader.read_i8(), -42);
    EXPECT_EQ(reader.read_u16(), 0x1234U);
    EXPECT_EQ(reader.read_i16(), -12345);
    EXPECT_EQ(reader.read_u32(), 0x89ABCDEFUL);
    EXPECT_EQ(reader.read_i32(), -1000000);
    EXPECT_EQ(reader.read_u64(), 0x0102030405060708ULL);
    EXPECT_EQ(reader.read_i64(), -9876543210LL);
    EXPECT_FLOAT_EQ(reader.read_f32(), 3.5F);
    EXPECT_DOUBLE_EQ(reader.read_f64(), -125.25);
    EXPECT_TRUE(reader.ok());
    EXPECT_EQ(reader.remaining(), 0U);
}

TEST(SomeipSerializer, RoundTripsNestedStructsArraysStringsEnumsAndUnions)
{
    radar_frame input{};
    input.valid = true;
    input.timestamp_ns = 0x1122334455667788ULL;
    input.temperature_c = 42.125;
    input.fault = fault_code::overtemp;
    input.calibration[0] = -5;
    input.calibration[1] = 0;
    input.calibration[2] = 12;
    input.label = "front_radar";

    target_sample t0{};
    t0.id = 10U;
    t0.range_mm = 45200;
    t0.velocity_mps = -12.5F;
    t0.mode = sensor_mode::tracking;
    ASSERT_EQ(input.targets.push_back(t0), castle::status::ok);

    target_sample t1{};
    t1.id = 11U;
    t1.range_mm = 18900;
    t1.velocity_mps = 4.25F;
    t1.mode = sensor_mode::fault;
    ASSERT_EQ(input.targets.push_back(t1), castle::status::ok);

    input.extra.emplace<target_sample>(t0);

    uint8_t wire[max_wire_size_v<radar_frame>]{};
    size_type written = 0U;
    ASSERT_EQ(serialize_payload(input, wire, sizeof(wire), written), castle::status::ok);
    EXPECT_LE(written, max_wire_size_v<radar_frame>);

    radar_frame output{};
    size_type consumed = 0U;
    ASSERT_EQ(deserialize_payload(wire, written, output, &consumed), castle::status::ok);
    EXPECT_EQ(consumed, written);
    EXPECT_EQ(output.valid, true);
    EXPECT_EQ(output.timestamp_ns, input.timestamp_ns);
    EXPECT_DOUBLE_EQ(output.temperature_c, input.temperature_c);
    EXPECT_EQ(output.fault, fault_code::overtemp);
    EXPECT_EQ(output.calibration[0], -5);
    EXPECT_EQ(output.calibration[2], 12);
    EXPECT_EQ(output.label, castle::dsa::string_view("front_radar"));
    ASSERT_EQ(output.targets.size(), 2U);
    EXPECT_EQ(output.targets[0].id, 10U);
    EXPECT_EQ(output.targets[0].range_mm, 45200);
    EXPECT_FLOAT_EQ(output.targets[0].velocity_mps, -12.5F);
    EXPECT_EQ(output.targets[1].mode, sensor_mode::fault);
    ASSERT_EQ(output.extra.index(), 1U);
    EXPECT_EQ(output.extra.get_value<1U>().id, 10U);
}

TEST(SomeipSerializer, SupportsFixedStringsAlignedFieldsZeroLengthUnionsAndLengthStructs)
{
    uint8_t wire[128]{};
    payload_writer writer(wire, sizeof(wire));

    writer.write_fixed_string<12U>("ecu0");
    writer.write_u8(0x55U);
    writer.align_to(4U);
    writer.write_u32(0xCAFEBABEUL);

    castle::variant<uint16_t, uint64_t> compact_union(static_cast<uint16_t>(0x1357U));
    writer.write_union<0U, 8U, true>(compact_union);

    extensible_v2 v2{};
    v2.a = 0x1111U;
    v2.b = 0x22223333UL;
    v2.added_in_v2 = 0x4444U;
    writer.write_struct<16U>(v2);

    ASSERT_TRUE(writer.ok());

    payload_reader reader(wire, writer.size());
    castle::dsa::string<16U> fixed_str{};
    reader.read_fixed_string<12U>(fixed_str);
    EXPECT_EQ(fixed_str, castle::dsa::string_view("ecu0"));
    EXPECT_EQ(reader.read_u8(), 0x55U);
    reader.align_to(4U);
    EXPECT_EQ(reader.read_u32(), 0xCAFEBABEUL);

    castle::variant<uint16_t, uint64_t> decoded_union(static_cast<uint64_t>(99ULL));
    reader.read_union<0U, 8U>(decoded_union);
    ASSERT_TRUE(reader.ok());
    ASSERT_EQ(decoded_union.index(), 0U);
    EXPECT_EQ(decoded_union.get_value<0U>(), 0x1357U);

    extensible_v1 v1{};
    reader.read_struct<16U>(v1);
    ASSERT_TRUE(reader.ok());
    EXPECT_EQ(v1.a, 0x1111U);
    EXPECT_EQ(v1.b, 0x22223333UL);
    EXPECT_EQ(reader.remaining(), 0U);
}

TEST(SomeipSerializer, DetectsCapacityOverflowAndMalformedInputs)
{
    castle::dsa::vector<uint32_t, 4U> big_vec{};
    (void)big_vec.push_back(1U);
    (void)big_vec.push_back(2U);
    (void)big_vec.push_back(3U);

    uint8_t wire[32]{};
    size_type written = 0U;
    ASSERT_EQ(serialize_payload(big_vec, wire, sizeof(wire), written), castle::status::ok);

    castle::dsa::vector<uint32_t, 2U> small_vec{};
    EXPECT_EQ(deserialize_payload(wire, written, small_vec), castle::status::full);

    // Non-multiple byte length for uint32 dynamic array -> parse_error.
    wire[3] = 5U;
    EXPECT_EQ(deserialize_payload(wire, written, big_vec), castle::status::parse_error);

    // String missing UTF-8 BOM -> parse_error.
    const uint8_t bad_str[] = {0x00U, 0x00U, 0x00U, 0x04U, 0x00U, 0x00U, 0x00U, 0x00U};
    castle::dsa::string<8U> str_out{};
    EXPECT_EQ(deserialize_payload(bad_str, sizeof(bad_str), str_out), castle::status::parse_error);

    // Union with out-of-range type selector -> parse_error.
    const uint8_t bad_union[] = {
        0x00U, 0x00U, 0x00U, 0x02U,
        0x00U, 0x00U, 0x00U, 0x09U,
        0x12U, 0x34U
    };
    castle::variant<uint16_t, uint32_t> var_out{};
    EXPECT_EQ(deserialize_payload(bad_union, sizeof(bad_union), var_out), castle::status::parse_error);
}

namespace
{

// Declares a smaller wire bound than its fields occupy; a uniformly padded union must reject it.
struct undersized_wire_struct
{
    static CASTLE_CONSTEXPR size_type max_wire_size = 2U;
    uint32_t value = 0x01020304U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(value);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(value);
    }
};

} // namespace

TEST(SomeipSerializer, RejectsInvalidWriterAndReaderBuffers)
{
    payload_writer no_buffer(nullptr, 4U);
    EXPECT_FALSE(no_buffer.ok());
    EXPECT_EQ(no_buffer.status(), castle::status::invalid_argument);
    no_buffer.write_u8(0x01U);
    EXPECT_EQ(no_buffer.size(), 0U);

    payload_writer empty_null(nullptr, 0U);
    EXPECT_TRUE(empty_null.ok());
    empty_null.write_bytes(nullptr, 0U);
    EXPECT_TRUE(empty_null.ok());
    empty_null.write_bytes(nullptr, 2U);
    EXPECT_EQ(empty_null.status(), castle::status::invalid_argument);

    // A zero-capacity writer fails on the first write; every later write leaves the cursor untouched.
    uint8_t sink[8]{};
    payload_writer zero_capacity(sink, 0U);
    zero_capacity.write_bool(true);
    zero_capacity.write_u8(1U);
    zero_capacity.write_i8(-1);
    zero_capacity.write_u16(2U);
    zero_capacity.write_i16(-2);
    zero_capacity.write_u32(3U);
    zero_capacity.write_i32(-3);
    zero_capacity.write_u64(4U);
    zero_capacity.write_i64(-4);
    zero_capacity.write_f32(1.0F);
    zero_capacity.write_f64(2.0);
    EXPECT_EQ(zero_capacity.status(), castle::status::full);
    EXPECT_EQ(zero_capacity.size(), 0U);

    payload_reader no_data(nullptr, 4U);
    EXPECT_EQ(no_data.status(), castle::status::invalid_argument);

    payload_reader empty_reader(nullptr, 0U);
    EXPECT_TRUE(empty_reader.ok());
    EXPECT_FALSE(empty_reader.read_bool());
    EXPECT_EQ(empty_reader.read_u8(), 0U);
    EXPECT_EQ(empty_reader.read_i8(), 0);
    EXPECT_EQ(empty_reader.read_u16(), 0U);
    EXPECT_EQ(empty_reader.read_i16(), 0);
    EXPECT_EQ(empty_reader.read_u32(), 0U);
    EXPECT_EQ(empty_reader.read_i32(), 0);
    EXPECT_EQ(empty_reader.read_u64(), 0U);
    EXPECT_EQ(empty_reader.read_i64(), 0);
    EXPECT_FLOAT_EQ(empty_reader.read_f32(), 0.0F);
    EXPECT_DOUBLE_EQ(empty_reader.read_f64(), 0.0);
    EXPECT_EQ(empty_reader.status(), castle::status::parse_error);
}

TEST(SomeipSerializer, AlignsCursorsAndKeepsFirstFailure)
{
    uint8_t buffer[8]{};
    payload_writer writer(buffer, sizeof(buffer));
    writer.align_to(1U);
    writer.align_to(0U);
    EXPECT_EQ(writer.size(), 0U);
    writer.write_u32(0x01020304U);
    writer.align_to(4U);
    EXPECT_EQ(writer.size(), 4U);
    writer.write_u8(0x55U);
    writer.align_to(4U);
    EXPECT_EQ(writer.size(), 8U);
    EXPECT_TRUE(writer.ok());

    writer.fail(castle::status::ok);
    EXPECT_TRUE(writer.ok());
    writer.fail(castle::status::full);
    writer.fail(castle::status::parse_error);
    EXPECT_EQ(writer.status(), castle::status::full);
    writer.reset();
    EXPECT_TRUE(writer.ok());

    uint8_t two[2]{};
    payload_writer tight(two, sizeof(two));
    tight.write_u8(0x01U);
    tight.align_to(4U);
    EXPECT_EQ(tight.status(), castle::status::full);
    EXPECT_EQ(tight.size(), 1U);
    tight.reset();
    tight.write_bytes(buffer, 4U);
    EXPECT_EQ(tight.status(), castle::status::full);

    const uint8_t data[6] = {0x01U, 0x02U, 0x03U, 0x04U, 0x05U, 0x06U};
    payload_reader reader(data, sizeof(data));
    reader.align_to(1U);
    EXPECT_EQ(reader.read_u32(), 0x01020304U);
    reader.align_to(4U);
    EXPECT_EQ(reader.read_u8(), 0x05U);
    reader.fail(castle::status::ok);
    EXPECT_TRUE(reader.ok());
    reader.fail(castle::status::out_of_range);
    reader.fail(castle::status::full);
    EXPECT_EQ(reader.status(), castle::status::out_of_range);
    EXPECT_EQ(reader.read_u8(), 0U);
}

TEST(SomeipSerializer, RejectsNulAndOversizedTextOnWrite)
{
    const char embedded_nul[4] = {'a', '\0', 'b', '\0'};
    char long_text[261]{};
    for (size_type i = 0U; i < 260U; ++i)
    {
        long_text[i] = 'x';
    }

    uint8_t buffer[320]{};
    payload_writer writer(buffer, sizeof(buffer));
    writer.write(castle::dsa::string_view(embedded_nul, 3U));
    EXPECT_EQ(writer.status(), castle::status::invalid_argument);

    payload_writer fixed(buffer, sizeof(buffer));
    fixed.write_fixed_string<8U>(castle::dsa::string_view("toolong!", 8U));
    EXPECT_EQ(fixed.status(), castle::status::out_of_range);

    payload_writer fixed_nul(buffer, sizeof(buffer));
    fixed_nul.write_fixed_string<8U>(castle::dsa::string_view(embedded_nul, 3U));
    EXPECT_EQ(fixed_nul.status(), castle::status::invalid_argument);

    payload_writer narrow(buffer, sizeof(buffer));
    narrow.write_string<8U>(castle::dsa::string_view(long_text, 260U));
    EXPECT_EQ(narrow.status(), castle::status::out_of_range);
    EXPECT_EQ(narrow.size(), 0U);
}

TEST(SomeipSerializer, RejectsUnionsThatCannotFitTheirLengthField)
{
    char long_text[261]{};
    for (size_type i = 0U; i < 260U; ++i)
    {
        long_text[i] = 'x';
    }
    castle::dsa::string<260U> huge_text{};
    ASSERT_EQ(huge_text.assign(castle::dsa::string_view(long_text, 260U)), castle::status::ok);
    castle::variant<castle::dsa::string<260U>> huge_union(huge_text);

    uint8_t buffer[320]{};
    payload_writer union_writer(buffer, sizeof(buffer));
    union_writer.write_union<8U, 8U>(huge_union);
    EXPECT_EQ(union_writer.status(), castle::status::out_of_range);

    // Capacity runs out before the 8-byte member: the length patch is skipped.
    uint8_t cramped[4]{};
    payload_writer cramped_writer(cramped, sizeof(cramped));
    castle::variant<uint16_t, uint64_t> wide(static_cast<uint64_t>(1ULL));
    cramped_writer.write_union<8U, 8U>(wide);
    EXPECT_EQ(cramped_writer.status(), castle::status::full);

    // A member whose bytes exceed the declared maximum is rejected by uniform padding.
    castle::variant<uint8_t, undersized_wire_struct> liar{};
    liar.emplace<1U>();
    payload_writer liar_writer(buffer, sizeof(buffer));
    liar_writer.write_union<0U, 8U, true>(liar);
    EXPECT_EQ(liar_writer.status(), castle::status::out_of_range);
}

TEST(SomeipSerializer, RoundTripsEmptyAndLargestUnionMembers)
{
    uint8_t wire[64]{};
    payload_writer writer(wire, sizeof(wire));

    castle::variant<uint16_t, uint64_t> empty_union(static_cast<uint16_t>(1U));
    empty_union.reset();
    ASSERT_TRUE(empty_union.valueless_by_exception());
    writer.write_union<0U, 8U, true>(empty_union);

    castle::variant<uint16_t, uint64_t> widest(static_cast<uint64_t>(0x0102030405060708ULL));
    writer.write_union<0U, 8U, true>(widest);
    ASSERT_TRUE(writer.ok());
    EXPECT_EQ(writer.size(), (1U + 8U) + (1U + 8U));

    payload_reader reader(wire, writer.size());
    castle::variant<uint16_t, uint64_t> decoded_empty(static_cast<uint16_t>(7U));
    reader.read_union<0U, 8U>(decoded_empty);
    ASSERT_TRUE(reader.ok());
    EXPECT_TRUE(decoded_empty.valueless_by_exception());

    castle::variant<uint16_t, uint64_t> decoded_widest(static_cast<uint16_t>(0U));
    reader.read_union<0U, 8U>(decoded_widest);
    ASSERT_TRUE(reader.ok());
    ASSERT_EQ(decoded_widest.index(), 1U);
    EXPECT_EQ(decoded_widest.get_value<1U>(), 0x0102030405060708ULL);
}

TEST(SomeipSerializer, RejectsMalformedUnionsAndStructsOnRead)
{
    castle::variant<uint16_t, castle::dsa::string<8U>> selected{};

    const uint8_t short_union[] = {0x0AU, 0x01U, 0x00U};
    payload_reader short_reader(short_union, sizeof(short_union));
    short_reader.read_union<8U, 8U>(selected);
    EXPECT_EQ(short_reader.status(), castle::status::parse_error);

    const uint8_t bad_member[] = {0x04U, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U};
    payload_reader bad_reader(bad_member, sizeof(bad_member));
    bad_reader.read_union<8U, 8U>(selected);
    EXPECT_EQ(bad_reader.status(), castle::status::parse_error);

    payload_reader failed_union(short_union, sizeof(short_union));
    failed_union.fail(castle::status::full);
    failed_union.read_union<8U, 8U>(selected);
    EXPECT_EQ(failed_union.status(), castle::status::full);

    extensible_v1 record{};
    const uint8_t short_struct[] = {0x08U, 0x00U, 0x01U};
    payload_reader struct_short(short_struct, sizeof(short_struct));
    struct_short.read_struct<8U>(record);
    EXPECT_EQ(struct_short.status(), castle::status::parse_error);

    const uint8_t partial_struct[] = {0x02U, 0x00U, 0x01U};
    payload_reader struct_partial(partial_struct, sizeof(partial_struct));
    struct_partial.read_struct<8U>(record);
    EXPECT_EQ(struct_partial.status(), castle::status::parse_error);

    payload_reader struct_failed(partial_struct, sizeof(partial_struct));
    struct_failed.fail(castle::status::full);
    struct_failed.read_struct<8U>(record);
    EXPECT_EQ(struct_failed.status(), castle::status::full);
}

TEST(SomeipSerializer, RejectsMalformedDynamicArraysAndStringsOnRead)
{
    castle::dsa::vector<uint32_t, 4U> values{};
    const uint8_t truncated_array[] = {0x00U, 0x00U, 0x00U, 0x64U, 0x01U};
    payload_reader array_reader(truncated_array, sizeof(truncated_array));
    array_reader.read(values);
    EXPECT_EQ(array_reader.status(), castle::status::parse_error);

    const uint8_t empty_array[] = {0x00U, 0x00U, 0x00U, 0x00U};
    payload_reader zero_reader(empty_array, sizeof(empty_array));
    zero_reader.read(values);
    EXPECT_TRUE(zero_reader.ok());
    EXPECT_EQ(values.size(), 0U);

    castle::dsa::string<8U> text{};
    const uint8_t short_string[] = {0x00U, 0x00U, 0x00U, 0x03U, 0xEFU, 0xBBU, 0xBFU};
    payload_reader failed_text(short_string, sizeof(short_string));
    failed_text.fail(castle::status::full);
    failed_text.read(text);
    EXPECT_EQ(failed_text.status(), castle::status::full);

    payload_reader failed_array(empty_array, sizeof(empty_array));
    failed_array.fail(castle::status::full);
    failed_array.read(values);
    EXPECT_EQ(failed_array.status(), castle::status::full);

    payload_reader short_text(short_string, sizeof(short_string));
    short_text.read(text);
    EXPECT_EQ(short_text.status(), castle::status::parse_error);

    const uint8_t bad_first_bom[] = {0x00U, 0x00U, 0x00U, 0x04U, 0x00U, 0xBBU, 0xBFU, 0x00U};
    payload_reader first_bom_reader(bad_first_bom, sizeof(bad_first_bom));
    first_bom_reader.read(text);
    EXPECT_EQ(first_bom_reader.status(), castle::status::parse_error);

    const uint8_t declared_too_long[] = {0x00U, 0x00U, 0x00U, 0x08U, 0xEFU, 0xBBU, 0xBFU, 0x61U};
    payload_reader long_reader(declared_too_long, sizeof(declared_too_long));
    long_reader.read(text);
    EXPECT_EQ(long_reader.status(), castle::status::parse_error);

    const uint8_t bad_second_bom[] = {0x00U, 0x00U, 0x00U, 0x04U, 0xEFU, 0x00U, 0xBFU, 0x00U};
    payload_reader second_bom_reader(bad_second_bom, sizeof(bad_second_bom));
    second_bom_reader.read(text);
    EXPECT_EQ(second_bom_reader.status(), castle::status::parse_error);

    const uint8_t bad_third_bom[] = {0x00U, 0x00U, 0x00U, 0x04U, 0xEFU, 0xBBU, 0x00U, 0x00U};
    payload_reader third_bom_reader(bad_third_bom, sizeof(bad_third_bom));
    third_bom_reader.read(text);
    EXPECT_EQ(third_bom_reader.status(), castle::status::parse_error);

    const uint8_t no_terminator[] = {0x00U, 0x00U, 0x00U, 0x04U, 0xEFU, 0xBBU, 0xBFU, 0x41U};
    payload_reader unterminated(no_terminator, sizeof(no_terminator));
    unterminated.read(text);
    EXPECT_EQ(unterminated.status(), castle::status::parse_error);

    const uint8_t embedded_nul[] = {0x00U, 0x00U, 0x00U, 0x05U, 0xEFU, 0xBBU, 0xBFU, 0x00U, 0x00U};
    payload_reader nul_reader(embedded_nul, sizeof(embedded_nul));
    nul_reader.read(text);
    EXPECT_EQ(nul_reader.status(), castle::status::parse_error);

    castle::dsa::string<2U> tiny{};
    const uint8_t overflow_text[] = {0x00U, 0x00U, 0x00U, 0x07U, 0xEFU, 0xBBU, 0xBFU, 0x61U, 0x62U, 0x63U, 0x00U};
    payload_reader overflow_reader(overflow_text, sizeof(overflow_text));
    overflow_reader.read(tiny);
    EXPECT_EQ(overflow_reader.status(), castle::status::full);

    castle::dsa::string<8U> fixed{};
    const uint8_t fixed_short[] = {0xEFU, 0xBBU, 0xBFU, 0x00U};
    payload_reader fixed_short_reader(fixed_short, sizeof(fixed_short));
    fixed_short_reader.read_fixed_string<8U>(fixed);
    EXPECT_EQ(fixed_short_reader.status(), castle::status::parse_error);

    const uint8_t fixed_bad_first[] = {0x00U, 0xBBU, 0xBFU, 0x61U, 0x00U, 0x00U, 0x00U, 0x00U};
    payload_reader fixed_first_reader(fixed_bad_first, sizeof(fixed_bad_first));
    fixed_first_reader.read_fixed_string<8U>(fixed);
    EXPECT_EQ(fixed_first_reader.status(), castle::status::parse_error);

    const uint8_t fixed_bad_bom[] = {0xEFU, 0x00U, 0xBFU, 0x61U, 0x00U, 0x00U, 0x00U, 0x00U};
    payload_reader fixed_bom_reader(fixed_bad_bom, sizeof(fixed_bad_bom));
    fixed_bom_reader.read_fixed_string<8U>(fixed);
    EXPECT_EQ(fixed_bom_reader.status(), castle::status::parse_error);

    const uint8_t fixed_no_nul[] = {0xEFU, 0xBBU, 0xBFU, 0x61U, 0x62U, 0x63U, 0x64U, 0x65U};
    payload_reader fixed_unterminated(fixed_no_nul, sizeof(fixed_no_nul));
    fixed_unterminated.read_fixed_string<8U>(fixed);
    EXPECT_EQ(fixed_unterminated.status(), castle::status::parse_error);

    castle::dsa::string<2U> fixed_tiny{};
    const uint8_t fixed_long[] = {0xEFU, 0xBBU, 0xBFU, 0x61U, 0x62U, 0x63U, 0x64U, 0x00U};
    payload_reader fixed_long_reader(fixed_long, sizeof(fixed_long));
    fixed_long_reader.read_fixed_string<8U>(fixed_tiny);
    EXPECT_EQ(fixed_long_reader.status(), castle::status::full);

    const uint8_t fixed_ok[] = {0xEFU, 0xBBU, 0xBFU, 0x61U, 0x62U, 0x00U, 0x00U, 0x00U};
    payload_reader fixed_ok_reader(fixed_ok, sizeof(fixed_ok));
    fixed_ok_reader.read_fixed_string<8U>(fixed);
    ASSERT_TRUE(fixed_ok_reader.ok());
    EXPECT_EQ(fixed, castle::dsa::string_view("ab"));
}

TEST(SomeipSerializer, RejectsUndersizedOrNullTopLevelBuffers)
{
    castle::dsa::vector<uint32_t, 4U> items{};
    (void)items.push_back(1U);
    (void)items.push_back(2U);

    uint8_t small[8]{};
    size_type written = 99U;
    EXPECT_EQ(serialize_payload(items, small, 4U, written), castle::status::full);
    EXPECT_EQ(written, 0U);
    EXPECT_EQ(serialize_payload(items, nullptr, 8U, written), castle::status::invalid_argument);
    EXPECT_EQ(written, 0U);
    EXPECT_EQ(serialize_payload(items, nullptr, 0U, written), castle::status::full);
    EXPECT_EQ(written, 0U);

    castle::dsa::vector<uint32_t, 4U> out{};
    EXPECT_EQ(deserialize_payload(nullptr, 4U, out), castle::status::invalid_argument);
    EXPECT_EQ(deserialize_payload(nullptr, 0U, out), castle::status::parse_error);
}

TEST(SomeipSerializer, RoundTripsOneByteLengthUnions)
{
    uint8_t wire[32]{};
    payload_writer writer(wire, sizeof(wire));
    castle::variant<uint16_t, uint64_t> wide(static_cast<uint64_t>(0x1122334455667788ULL));
    writer.write_union<8U, 8U>(wide);
    ASSERT_TRUE(writer.ok());
    EXPECT_EQ(writer.size(), 1U + 1U + 8U);
    EXPECT_EQ(wire[0], 8U);

    payload_reader reader(wire, writer.size());
    castle::variant<uint16_t, uint64_t> decoded(static_cast<uint16_t>(0U));
    reader.read_union<8U, 8U>(decoded);
    ASSERT_TRUE(reader.ok());
    ASSERT_EQ(decoded.index(), 1U);
    EXPECT_EQ(decoded.get_value<1U>(), 0x1122334455667788ULL);
}


#include "sample_support.hpp"
#include "castle_ext/protocols/someip/serializer.hpp"

namespace
{

enum class gear_state : uint8_t
{
    park = 0U,
    drive = 3U
};

struct wheel_speed
{
    uint16_t front_left_rpm = 0U;
    uint16_t front_right_rpm = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(front_left_rpm, front_right_rpm);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(front_left_rpm, front_right_rpm);
    }
};

struct vehicle_telemetry
{
    gear_state gear = gear_state::park;
    float speed_kmh = 0.0F;
    wheel_speed wheels{};
    castle::dsa::string<16U> vin{};
    castle::dsa::vector<int16_t, 4U> cell_temps{};
    castle::variant<uint32_t, float> diagnostic{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(gear, speed_kmh, wheels, vin, cell_temps, diagnostic);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(gear, speed_kmh, wheels, vin, cell_temps, diagnostic);
    }
};

} // namespace

int main()
{
    using namespace castle::protocols::someip;

    constexpr castle::size_type max_bytes = max_wire_size_v<vehicle_telemetry>;
    static_assert(max_bytes > 0U, "Compile-time SOME/IP max size");

    vehicle_telemetry tx{};
    tx.gear = gear_state::drive;
    tx.speed_kmh = 88.5F;
    tx.wheels.front_left_rpm = 1100U;
    tx.wheels.front_right_rpm = 1102U;
    tx.vin = "CASTLE2026ECU";
    (void)tx.cell_temps.push_back(28);
    (void)tx.cell_temps.push_back(31);
    tx.diagnostic = 13.8F;

    uint8_t wire[max_bytes]{};
    castle::size_type written = 0U;
    CASTLE_SAMPLE_CHECK(castle::succeeded(serialize_payload(tx, wire, sizeof(wire), written)));

    vehicle_telemetry rx{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(deserialize_payload(wire, written, rx)));
    CASTLE_SAMPLE_CHECK(rx.gear == gear_state::drive);
    CASTLE_SAMPLE_CHECK(rx.wheels.front_right_rpm == 1102U);
    CASTLE_SAMPLE_CHECK(rx.vin == castle::dsa::string_view("CASTLE2026ECU"));
    CASTLE_SAMPLE_CHECK(rx.cell_temps.size() == 2U && rx.cell_temps[1] == 31);
    CASTLE_SAMPLE_CHECK(rx.diagnostic.index() == 1U);
    return 0;
}

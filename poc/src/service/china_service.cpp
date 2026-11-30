#include "gnss/service/china_service.hpp"

#include "gnss/common/log.hpp"

#include "castle_ext/geodetic/transform.hpp"

namespace gnss
{
namespace service
{

namespace
{

constexpr const char* tag = "china";

/** @brief Axis-aligned latitude/longitude box: north, west, south, east [deg]. */
struct box
{
    double north;
    double west;
    double south;
    double east;
};

// Widely used mainland-China approximation for deciding whether GCJ-02 applies.
const castle::dsa::array<box, china_service::region_count> mainland{
    {49.220400, 79.446200, 42.889900, 96.330000},
    {54.141500, 109.687200, 39.374200, 135.000200},
    {42.889900, 73.124600, 29.529700, 124.143255},
    {29.529700, 82.968400, 26.718600, 97.035200},
    {29.529700, 97.025300, 20.414096, 124.367395},
    {20.414096, 107.975793, 17.871542, 111.744104},
};

const castle::dsa::array<box, china_service::exclusion_count> excluded{
    {25.398623, 119.921265, 21.785006, 122.497559},
    {22.284000, 101.865200, 20.098800, 106.665000},
    {21.542200, 106.452500, 20.487800, 108.051000},
    {55.817500, 109.032300, 50.325700, 119.127000},
    {55.817500, 127.456800, 49.557400, 137.022700},
    {44.892200, 131.266200, 42.569200, 137.022700},
};

template <typename Fence>
void build_fence(Fence& fence, const box& area) noexcept
{
    using point = castle::geodetic::geo_point<double>;
    fence.clear();
    static_cast<void>(fence.push_back(point(area.north, area.west)));
    static_cast<void>(fence.push_back(point(area.north, area.east)));
    static_cast<void>(fence.push_back(point(area.south, area.east)));
    static_cast<void>(fence.push_back(point(area.south, area.west)));
}

} // namespace

china_service::china_service(const config::china_config& config) noexcept
    : config_(config)
{
    for (castle::size_type i = 0U; i < region_count; ++i)
    {
        build_fence(regions_[i], mainland[i]);
    }
    for (castle::size_type i = 0U; i < exclusion_count; ++i)
    {
        build_fence(exclusions_[i], excluded[i]);
    }
}

castle::status china_service::init() noexcept
{
    log::info(tag, "WGS-84 -> GCJ-02 shift ", config_.enabled ? "enabled" : "disabled");
    static_cast<void>(lifecycle_.activate());
    return castle::status::ok;
}

castle::status china_service::suspend() noexcept
{
    static_cast<void>(lifecycle_.suspend());
    return castle::status::ok;
}

castle::status china_service::resume() noexcept
{
    static_cast<void>(lifecycle_.resume());
    return castle::status::ok;
}

castle::status china_service::shutdown() noexcept
{
    static_cast<void>(lifecycle_.stop());
    return castle::status::ok;
}

bool china_service::inside_china(const data::geo_position& wgs84) const noexcept
{
    const castle::geodetic::geo_point<double> point(wgs84.latitude.value(), wgs84.longitude.value());
    bool included = false;
    for (castle::size_type i = 0U; (i < region_count) && !included; ++i)
    {
        included = regions_[i].contains(point);
    }
    if (!included)
    {
        return false;
    }
    for (castle::size_type i = 0U; i < exclusion_count; ++i)
    {
        if (exclusions_[i].contains(point))
        {
            return false;
        }
    }
    return true;
}

china_service::shifted china_service::to_consumer(const data::geo_position& wgs84) const noexcept
{
    shifted result{};
    result.position = wgs84;
    if (!config_.enabled || !inside_china(wgs84))
    {
        return result;
    }
    const castle::geodetic::geo_point<double> point(wgs84.latitude.value(), wgs84.longitude.value());
    const castle::geodetic::geo_point<double> gcj02 = castle::geodetic::wgs84_to_gcj02(point);
    result.position.latitude = data::geo_degrees(gcj02.latitude());
    result.position.longitude = data::geo_degrees(gcj02.longitude());
    result.coordinate_datum = data::datum::gcj02;
    return result;
}

} // namespace service
} // namespace gnss

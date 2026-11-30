/**
 * @file china_service.hpp
 * @brief WGS-84 to GCJ-02 shift for positions inside mainland China.
 *
 * The receiver outputs WGS-84. Maps inside mainland China use GCJ-02, so every position is passed
 * through `to_consumer()` before it is published: consumers never see an unshifted Chinese
 * coordinate. The region test uses Castle polygon geofences (inclusion rectangles minus
 * exclusion rectangles: Taiwan, northern Vietnam/Laos, Mongolia/Russia borders) instead of the
 * coarse GCJ-02 bounding box, which also covers Korea, Japan and Vietnam. The shift itself is
 * `castle::geodetic::wgs84_to_gcj02()`. Stateless after construction: safe from any thread.
 */
#ifndef GNSS_SERVICE_CHINA_SERVICE_HPP
#define GNSS_SERVICE_CHINA_SERVICE_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"
#include "gnss/data/types.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle_ext/geodetic/geofence.hpp"

namespace gnss
{
namespace service
{

class china_service final : public core::component<china_service>
{
public:
    /** @brief Inclusion and exclusion rectangles of the mainland-China region table. */
    static constexpr castle::size_type region_count = 6U;
    static constexpr castle::size_type exclusion_count = 6U;

    struct shifted
    {
        data::geo_position position{};
        data::datum coordinate_datum = data::datum::wgs84;
    };

    explicit china_service(const config::china_config& config) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief True when the WGS-84 point lies in mainland China. */
    bool inside_china(const data::geo_position& wgs84) const noexcept;

    /** @brief Consumer coordinates: GCJ-02 inside mainland China (when enabled), WGS-84 elsewhere. */
    shifted to_consumer(const data::geo_position& wgs84) const noexcept;

private:
    using fence = castle::geodetic::polygon_geofence<double, 4U>;

    const config::china_config& config_;
    castle::dsa::array<fence, region_count> regions_{};
    castle::dsa::array<fence, exclusion_count> exclusions_{};
};

} // namespace service
} // namespace gnss

#endif // GNSS_SERVICE_CHINA_SERVICE_HPP

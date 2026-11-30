/**
 * @file location_service.hpp
 * @brief Root of the location service: one castle::patterns::object_graph owning every component.
 *
 * Declaration order of the graph = construction and init order = dependency order:
 *
 *   configs -> data store -> worker pool -> transport -> recorder -> china shift -> controller
 *   -> UBX/NMEA streams (per port) -> port receivers -> reset line -> gnss_hal
 *   -> logger, diagnostic, waypoint_list (features) -> tick source
 *
 * Power events walk the same graph through the composite returned by `objects()`:
 * suspend/shutdown in reverse order (consumers stop before producers, the tick stops first),
 * resume in declaration order (producers come back before consumers, the tick restarts last).
 * The tick walks every component's update hook with a static visitor.
 *
 * Usage (embedded Linux main, Android binder service, ...):
 * @code
 * auto service = gnss::components::location_service();
 * service.start();      // non-blocking: threads, ports, config sync, features
 * ...                   // host event loop / binder thread pool
 * service.shutdown();
 * @endcode
 */
#ifndef GNSS_COMPONENTS_LOCATION_SERVICE_HPP
#define GNSS_COMPONENTS_LOCATION_SERVICE_HPP

#include "gnss/common/signal_scope.hpp"
#include "gnss/config/service_config.hpp"
#include "gnss/core/visitors.hpp"
#include "gnss/data/store.hpp"
#include "gnss/ubx_hal/gnss_hal.hpp"
#include "gnss/ubx_hal/gnss_transport.hpp"
#include "gnss/ubx_hal/nmea_stream.hpp"
#include "gnss/ubx_hal/port_receiver.hpp"
#include "gnss/ubx_hal/recorder.hpp"
#include "gnss/ubx_hal/reset_line.hpp"
#include "gnss/ubx_hal/ubx_controller.hpp"
#include "gnss/ubx_hal/ubx_stream.hpp"
#include "gnss/platform/tick_source.hpp"
#include "gnss/platform/worker_pool.hpp"
#include "gnss/service/china_service.hpp"
#include "gnss/service/diagnostic.hpp"
#include "gnss/service/location_logger.hpp"
#include "gnss/service/statistic.hpp"
#include "gnss/service/waypoint_list.hpp"

#include "castle/core/status.hpp"
#include "castle/patterns/object_graph.hpp"
#include "castle/sync/atomic.hpp"

#include <stdint.h>

namespace gnss
{
namespace components
{

namespace dp = castle::patterns;

using service_graph = dp::object_graph<
    // Configuration (plain structs, production defaults, overridable before start()).
    config::transport_config,
    config::controller_config,
    config::recovery_config,
    config::diagnostic_config,
    config::statistic_config,
    config::waypoint_list_config,
    config::china_config,
    // Infrastructure.
    data::store,
    platform::worker_pool,
    // Hardware adaptation layer.
    dp::object<hal::gnss_transport, dp::init_with<config::transport_config>>,
    dp::object<hal::recorder, dp::init_with<config::transport_config>>,
    dp::object<service::china_service, dp::init_with<config::china_config>>,
    dp::object<hal::ubx_controller, dp::init_with<config::controller_config>, dp::uses<hal::gnss_transport>>,
    dp::object<hal::ubx_stream<0U>, dp::uses<data::store, service::china_service, hal::ubx_controller>>,
    dp::object<hal::nmea_stream<0U>, dp::uses<data::store, service::china_service>>,
    dp::object<hal::ubx_stream<1U>, dp::uses<data::store, service::china_service, hal::ubx_controller>>,
    dp::object<hal::nmea_stream<1U>, dp::uses<data::store, service::china_service>>,
    dp::object<hal::port_receiver<0U>, dp::uses<hal::gnss_transport, hal::recorder>,
               dp::owns<hal::ubx_stream<0U>, hal::nmea_stream<0U>>>,
    dp::object<hal::port_receiver<1U>, dp::uses<hal::gnss_transport, hal::recorder>,
               dp::owns<hal::ubx_stream<1U>, hal::nmea_stream<1U>>>,
    dp::object<hal::reset_line, dp::init_with<config::recovery_config>>,
    dp::object<hal::gnss_hal,
               dp::init_with<config::recovery_config>,
               dp::uses<data::store, hal::gnss_transport, hal::recorder>,
               dp::owns<hal::ubx_controller, hal::port_receiver<0U>, hal::port_receiver<1U>, hal::reset_line>>,
    // Service-layer features.
    dp::object<service::location_logger, dp::uses<data::store>>,
    dp::object<service::diagnostic, dp::init_with<config::diagnostic_config>,
               dp::uses<data::store, platform::worker_pool, hal::gnss_hal>>,
    dp::object<service::waypoint_list, dp::init_with<config::waypoint_list_config>,
               dp::uses<data::store, platform::worker_pool>>,
    dp::object<service::statistic, dp::init_with<config::statistic_config>, dp::uses<data::store>>,
    // Time base: last, so it starts after and stops before everything it drives.
    platform::tick_source>;

class location_service
{
public:
    /** @brief Builds the graph; its threads are created with asynchronous signals blocked. */
    location_service() noexcept;
    ~location_service();

    location_service(const location_service&) = delete;
    location_service& operator=(const location_service&) = delete;

    /** @brief Initializes every component in graph order and returns (non-blocking). */
    castle::status start() noexcept;

    /** @brief Power events (from the power-manager IPC). Resume only acts after suspend. */
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Typed access to graph objects: configuration before start(), the data store, ... */
    template <typename T>
    T& get() noexcept
    {
        return graph_.get<T>();
    }

    core::power_state state() const noexcept;

private:
    castle::status walk(core::power_event event) noexcept;
    void on_tick(const core::tick_context& context) noexcept;

    // Must stay the first member: active while graph_ creates its threads.
    async_signal_block signal_block_{};
    service_graph graph_{};
    core::lifecycle lifecycle_{};
};

} // namespace components
} // namespace gnss

#endif // GNSS_COMPONENTS_LOCATION_SERVICE_HPP

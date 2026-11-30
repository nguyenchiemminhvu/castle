/**
 * @file store.hpp
 * @brief Central data store: per-port `castle_ext::data::data_pool`s plus a global status pool.
 *
 * Receiver stream outputs (`location`, `satellites`, `dop`, `timing`, `attitude`, `dead_reckoning`,
 * `dead_reckoning_input`, `raw_measurements`, `rxm_tm`, `monitor`, `security`, `nmea_data`) live in
 * one `port_pool_type` per UART port (`0 .. max_ports - 1`), so simultaneous or staggered frames on
 * UART1 and UART2 never overwrite each other's snapshots, clobber merged state, or wake consumers
 * subscribed only to another port. Receiver/service-wide records (`datum_info`, `hal_status`,
 * `receiver_info`, `diagnostic_status`) live in `global_pool_type`.
 *
 * Publications are serialized per pool; readers never lock: snapshots are wait-free.
 * Observers are notified synchronously inside publish() and must return quickly.
 */
#ifndef GNSS_DATA_STORE_HPP
#define GNSS_DATA_STORE_HPP

#include "gnss/common/sync.hpp"
#include "gnss/data/types.hpp"

#include "castle/core/status.hpp"
#include "castle/core/traits.hpp"
#include "castle/dsa/array.hpp"
#include "castle_ext/data/data_pool.hpp"

namespace gnss
{
namespace data
{

/** @brief Maximum observers attached to the store (features, IPC bridges, ...). */
static constexpr castle::size_type max_observers = 10U;

namespace detail
{

template <typename... Ts>
struct type_list
{
    template <typename T>
    using contains = castle::meta::pack_contains<castle::meta::remove_cv_t<T>, Ts...>;
};

using port_value_types = type_list<
    location,
    satellites,
    dop,
    timing,
    attitude,
    dead_reckoning,
    dead_reckoning_input,
    raw_measurements,
    rxm_tm,
    monitor,
    security,
    nmea_data>;

using global_value_types = type_list<
    datum_info,
    hal_status,
    receiver_info,
    diagnostic_status>;

} // namespace detail

template <typename T>
using is_port_value = detail::port_value_types::contains<T>;

template <typename T>
using is_global_value = detail::global_value_types::contains<T>;

using port_pool_type = castle_ext::data::data_pool<
    max_observers,
    castle_ext::data::data_slot<location, 4U>,
    castle_ext::data::data_slot<satellites, 2U>,
    castle_ext::data::data_slot<dop, 2U>,
    castle_ext::data::data_slot<timing, 2U>,
    castle_ext::data::data_slot<attitude, 2U>,
    castle_ext::data::data_slot<dead_reckoning, 2U>,
    castle_ext::data::data_slot<dead_reckoning_input, 2U>,
    castle_ext::data::data_slot<raw_measurements, 2U>,
    castle_ext::data::data_slot<rxm_tm, 2U>,
    castle_ext::data::data_slot<monitor, 2U>,
    castle_ext::data::data_slot<security, 2U>,
    castle_ext::data::data_slot<nmea_data, 2U>>;

using global_pool_type = castle_ext::data::data_pool<
    max_observers,
    castle_ext::data::data_slot<datum_info, 2U>,
    castle_ext::data::data_slot<hal_status, 3U>,
    castle_ext::data::data_slot<receiver_info, 2U>,
    castle_ext::data::data_slot<diagnostic_status, 2U>>;

template <typename T>
using snapshot = castle_ext::data::snapshot<T>;

namespace detail
{

template <typename T>
struct slot_resource;

template <> struct slot_resource<location> { static constexpr resource_id value = resource_id::store_location; };
template <> struct slot_resource<satellites> { static constexpr resource_id value = resource_id::store_satellites; };
template <> struct slot_resource<dop> { static constexpr resource_id value = resource_id::store_dop; };
template <> struct slot_resource<timing> { static constexpr resource_id value = resource_id::store_timing; };
template <> struct slot_resource<attitude> { static constexpr resource_id value = resource_id::store_attitude; };
template <> struct slot_resource<dead_reckoning> { static constexpr resource_id value = resource_id::store_dead_reckoning; };
template <> struct slot_resource<dead_reckoning_input> { static constexpr resource_id value = resource_id::store_dead_reckoning_input; };
template <> struct slot_resource<raw_measurements> { static constexpr resource_id value = resource_id::store_raw_measurements; };
template <> struct slot_resource<rxm_tm> { static constexpr resource_id value = resource_id::store_rxm_tm; };
template <> struct slot_resource<monitor> { static constexpr resource_id value = resource_id::store_monitor; };
template <> struct slot_resource<security> { static constexpr resource_id value = resource_id::store_security; };
template <> struct slot_resource<datum_info> { static constexpr resource_id value = resource_id::store_datum_info; };
template <> struct slot_resource<nmea_data> { static constexpr resource_id value = resource_id::store_nmea_data; };
template <> struct slot_resource<hal_status> { static constexpr resource_id value = resource_id::store_hal_status; };
template <> struct slot_resource<receiver_info> { static constexpr resource_id value = resource_id::store_receiver_info; };
template <> struct slot_resource<diagnostic_status> { static constexpr resource_id value = resource_id::store_diagnostic_status; };

} // namespace detail

/** @brief Aggregated update notification across per-port stream pools and the global status pool. */
struct update_batch
{
    using port_set_type = port_pool_type::update_set_type;
    using global_set_type = global_pool_type::update_set_type;

    castle::dsa::array<port_set_type, max_ports> ports{};
    global_set_type global{};

    bool empty() const noexcept
    {
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            if (!ports[idx].empty())
            {
                return false;
            }
        }
        return global.empty();
    }

    /** @brief Returns whether per-port stream type `T` updated on `port_idx`. */
    template <typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, bool>
    contains(port_index port_idx) const noexcept
    {
        return (port_idx < max_ports) && ports[port_idx].template contains<T>();
    }

    /** @brief Returns whether per-port stream type `T` updated on compile-time `Port`. */
    template <port_index Port, typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, bool>
    contains_port() const noexcept
    {
        static_assert(Port < max_ports, "port index out of range");
        return ports[Port].template contains<T>();
    }

    /** @brief Returns whether per-port stream type `T` updated on any UART port. */
    template <typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, bool>
    contains_any_port() const noexcept
    {
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            if (ports[idx].template contains<T>())
            {
                return true;
            }
        }
        return false;
    }

    /** @brief Returns whether global type `T` (`hal_status`, `diagnostic_status`, ...) updated. */
    template <typename T>
    castle::meta::enable_if_t<is_global_value<T>::value, bool>
    contains() const noexcept
    {
        return global.template contains<T>();
    }

    const port_set_type& on_port(port_index port_idx) const noexcept
    {
        return ports[port_idx];
    }
};

class store
{
public:
    using port_update_set_type = port_pool_type::update_set_type;
    using port_observer_type = port_pool_type::observer_type;
    using port_inbox_type = port_pool_type::inbox_type;
    using port_dispatcher_type = port_pool_type::dispatcher_type;

    using global_update_set_type = global_pool_type::update_set_type;
    using global_observer_type = global_pool_type::observer_type;
    using global_inbox_type = global_pool_type::inbox_type;
    using global_dispatcher_type = global_pool_type::dispatcher_type;

    using update_set_type = update_batch;
    using observer_type = port_observer_type;
    using inbox_type = port_inbox_type;
    using dispatcher_type = port_dispatcher_type;

    store() noexcept
    {
        for (castle::atomic<uint32_t>& counter : requests_)
        {
            counter.store(0U, castle::memory_order_relaxed);
        }
    }
    store(const store&) = delete;
    store& operator=(const store&) = delete;

    /** @brief Registers an observer on one UART port's stream pool; call during initialization. */
    bool add_port_observer(port_index port_idx, port_observer_type* observer) noexcept
    {
        if (port_idx >= max_ports)
        {
            return false;
        }
        sync::scoped_lock guard(port_locks_[port_idx]);
        return port_pools_[port_idx].add_observer(observer);
    }

    bool remove_port_observer(port_index port_idx, port_observer_type* observer) noexcept
    {
        if (port_idx >= max_ports)
        {
            return false;
        }
        sync::scoped_lock guard(port_locks_[port_idx]);
        return port_pools_[port_idx].remove_observer(observer);
    }

    /** @brief Registers an observer on the global status pool; call during initialization. */
    bool add_global_observer(global_observer_type* observer) noexcept
    {
        sync::scoped_lock guard(global_lock_);
        return global_pool_.add_observer(observer);
    }

    bool remove_global_observer(global_observer_type* observer) noexcept
    {
        sync::scoped_lock guard(global_lock_);
        return global_pool_.remove_observer(observer);
    }

    /** @brief Convenience overload registering a stream observer on `control_port` (`0`). */
    bool add_observer(port_observer_type* observer) noexcept
    {
        return add_port_observer(control_port, observer);
    }

    bool remove_observer(port_observer_type* observer) noexcept
    {
        return remove_port_observer(control_port, observer);
    }

    /**
     * @brief Publishes a per-port stream value onto compile-time `Port` and notifies that port's observers.
     */
    template <port_index Port, typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, castle::status>
    publish(const T& value) noexcept
    {
        static_assert(Port < max_ports, "port index out of range");
        sync::scoped_lock guard(port_locks_[Port]);
        const castle::status result = port_pools_[Port].publish(value);
        if (result != castle::status::ok)
        {
            dropped_.fetch_add(1U, castle::memory_order_relaxed);
        }
        return result;
    }

    /**
     * @brief Publishes a per-port stream value onto runtime `port_idx` and notifies that port's observers.
     */
    template <typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, castle::status>
    publish(port_index port_idx, const T& value) noexcept
    {
        if (port_idx >= max_ports)
        {
            return castle::status::invalid_argument;
        }
        sync::scoped_lock guard(port_locks_[port_idx]);
        const castle::status result = port_pools_[port_idx].publish(value);
        if (result != castle::status::ok)
        {
            dropped_.fetch_add(1U, castle::memory_order_relaxed);
        }
        return result;
    }

    /**
     * @brief Publishes a global status/metadata value and notifies global observers.
     */
    template <typename T>
    castle::meta::enable_if_t<is_global_value<T>::value, castle::status>
    publish(const T& value) noexcept
    {
        sync::scoped_lock guard(global_lock_);
        const castle::status result = global_pool_.publish(value);
        if (result != castle::status::ok)
        {
            dropped_.fetch_add(1U, castle::memory_order_relaxed);
        }
        return result;
    }

    /** @brief Zero-copy read of the latest per-port value on compile-time `Port`. */
    template <typename T, port_index Port>
    castle::meta::enable_if_t<is_port_value<T>::value, snapshot<T>>
    get_snapshot() const noexcept
    {
        static_assert(Port < max_ports, "port index out of range");
        record_request(detail::slot_resource<T>::value);
        return port_pools_[Port].template get_snapshot<T>();
    }

    /** @brief Zero-copy read of the latest per-port value on `port_idx` (defaults to `control_port`). */
    template <typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, snapshot<T>>
    get_snapshot(port_index port_idx = control_port) const noexcept
    {
        if (port_idx >= max_ports)
        {
            return snapshot<T>{};
        }
        record_request(detail::slot_resource<T>::value);
        return port_pools_[port_idx].template get_snapshot<T>();
    }

    /** @brief Zero-copy read of the latest global value. */
    template <typename T>
    castle::meta::enable_if_t<is_global_value<T>::value, snapshot<T>>
    get_snapshot() const noexcept
    {
        record_request(detail::slot_resource<T>::value);
        return global_pool_.template get_snapshot<T>();
    }

    /** @brief Observer-neutral per-port read on compile-time `Port` used by internal statistics. */
    template <typename T, port_index Port>
    castle::meta::enable_if_t<is_port_value<T>::value, snapshot<T>>
    get_snapshot_untracked() const noexcept
    {
        static_assert(Port < max_ports, "port index out of range");
        return port_pools_[Port].template get_snapshot<T>();
    }

    /** @brief Observer-neutral per-port read on `port_idx` used by internal statistics. */
    template <typename T>
    castle::meta::enable_if_t<is_port_value<T>::value, snapshot<T>>
    get_snapshot_untracked(port_index port_idx = control_port) const noexcept
    {
        if (port_idx >= max_ports)
        {
            return snapshot<T>{};
        }
        return port_pools_[port_idx].template get_snapshot<T>();
    }

    /** @brief Observer-neutral global read used by internal statistics. */
    template <typename T>
    castle::meta::enable_if_t<is_global_value<T>::value, snapshot<T>>
    get_snapshot_untracked() const noexcept
    {
        return global_pool_.template get_snapshot<T>();
    }

    /** @brief Wait-free API/resource request accounting for `service::statistic`. */
    void record_request(resource_id id, uint32_t count = 1U) const noexcept
    {
        const castle::size_type idx = static_cast<castle::size_type>(id);
        if ((idx < resource_count) && (count != 0U))
        {
            requests_[idx].fetch_add(count, castle::memory_order_relaxed);
        }
    }

    uint32_t request_count(resource_id id) const noexcept
    {
        const castle::size_type idx = static_cast<castle::size_type>(id);
        return (idx < resource_count) ? requests_[idx].load(castle::memory_order_relaxed) : 0U;
    }

    uint32_t dropped() const noexcept
    {
        return dropped_.load(castle::memory_order_relaxed);
    }

private:
    castle::dsa::array<port_pool_type, max_ports> port_pools_{};
    global_pool_type global_pool_{};
    castle::dsa::array<sync::mutex, max_ports> port_locks_{};
    sync::mutex global_lock_{};
    castle::atomic<uint32_t> dropped_{0U};
    mutable castle::dsa::array<castle::atomic<uint32_t>, resource_count> requests_{};
};

} // namespace data
} // namespace gnss

#endif // GNSS_DATA_STORE_HPP

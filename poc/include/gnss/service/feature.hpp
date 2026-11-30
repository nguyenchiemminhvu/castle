/**
 * @file feature.hpp
 * @brief CRTP base of service-layer features: own event-handler thread + data-store subscription.
 *
 * Notification path (never blocks the publisher):
 *
 *   store.publish<Port>(T) --> port_dispatchers_[Port] (only subscribed ports/types are attached)
 *                          --> port_pending_[Port] inbox (coalesces per port; wakes on 0 -> pending)
 *                          --> post drain() to this feature's castle::events::event_handler
 *   store.publish(GlobalT) --> global_dispatcher_ --> global_pending_ inbox --> post drain()
 *   feature thread:        drain() -> Derived::on_updates(changes) -> read snapshots from store
 *
 * Each feature subscribes selectively per port (`subscribe_port`), across all receiver ports
 * (`subscribe_all_ports`), and/or to global status types (`subscribe_global` / `subscribe`), and
 * only attaches observers to the pools it actually uses. Power events run Derived hooks on the
 * feature thread and wait for completion.
 *
 * Derived requirements: `void on_updates(const update_set&) noexcept` and, optionally,
 * `on_suspend()`, `on_resume()`, `on_shutdown()`; declare `friend class feature<Derived, N>`.
 */
#ifndef GNSS_SERVICE_FEATURE_HPP
#define GNSS_SERVICE_FEATURE_HPP

#include "gnss/common/log.hpp"
#include "gnss/common/sync.hpp"
#include "gnss/core/component.hpp"
#include "gnss/data/store.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/utility/forward.hpp"

#include <stdint.h>

namespace gnss
{
namespace service
{

template <typename Derived, castle::size_type EventCapacity = 16U>
class feature : public core::component<Derived>, protected castle::events::event_handler<EventCapacity>
{
public:
    castle::status suspend() noexcept
    {
        if (!this->lifecycle_.suspend())
        {
            return castle::status::ok;
        }
        return run_hook(hook::suspend);
    }

    /** @brief Only effective after suspend(); then processes the updates accumulated meanwhile. */
    castle::status resume() noexcept
    {
        if (!this->lifecycle_.resume())
        {
            return castle::status::ok;
        }
        const castle::status result = run_hook(hook::resume);
        static_cast<void>(post([this]() noexcept { drain(); }));
        return result;
    }

    castle::status shutdown() noexcept
    {
        if (!this->lifecycle_.stop())
        {
            return castle::status::ok;
        }
        detach_observers();
        const castle::status flushed = run_hook(hook::shutdown);
        const castle::status joined = handler_type::shutdown();
        return (flushed != castle::status::ok) ? flushed : joined;
    }

protected:
    using handler_type = castle::events::event_handler<EventCapacity>;
    using update_set = data::store::update_set_type;
    using port_update_set = data::store::port_update_set_type;
    using global_update_set = data::store::global_update_set_type;

    feature(data::store& store, const char* name) noexcept
        : store_(store)
        , name_(name)
    {
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            port_pending_[idx].set_wake([this]() noexcept
            {
                static_cast<void>(post([this]() noexcept { drain(); }));
            });
        }
        global_pending_.set_wake([this]() noexcept
        {
            static_cast<void>(post([this]() noexcept { drain(); }));
        });
    }

    ~feature() = default;

    /** @brief Binds per-port stream types on one specific UART port (call before attach()). */
    template <typename... Ts>
    void subscribe_port(port_index port_idx = control_port) noexcept
    {
        static_assert(sizeof...(Ts) > 0U, "subscribe_port requires at least one type");
        static_assert((data::is_port_value<Ts>::value && ...),
                      "subscribe_port only accepts per-port stream types");
        if (port_idx >= max_ports)
        {
            return;
        }
        port_subscribed_[port_idx] = true;
        (port_dispatchers_[port_idx].template bind<Ts>([this, port_idx]() noexcept
        {
            port_pending_[port_idx].notify(port_update_set::template of<Ts>());
        }), ...);
    }

    /** @brief Binds per-port stream types on compile-time `Port` (call before attach()). */
    template <port_index Port, typename... Ts>
    void subscribe_port() noexcept
    {
        static_assert(Port < max_ports, "port index out of range");
        subscribe_port<Ts...>(Port);
    }

    /** @brief Binds per-port stream types across every UART port `0 .. max_ports - 1`. */
    template <typename... Ts>
    void subscribe_all_ports() noexcept
    {
        static_assert(sizeof...(Ts) > 0U, "subscribe_all_ports requires at least one type");
        static_assert((data::is_port_value<Ts>::value && ...),
                      "subscribe_all_ports only accepts per-port stream types");
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            subscribe_port<Ts...>(idx);
        }
    }

    /** @brief Binds global status/metadata types (`hal_status`, `diagnostic_status`, ...). */
    template <typename... Ts>
    void subscribe_global() noexcept
    {
        static_assert(sizeof...(Ts) > 0U, "subscribe_global requires at least one type");
        static_assert((data::is_global_value<Ts>::value && ...),
                      "use subscribe_port or subscribe_all_ports for per-port stream types");
        global_subscribed_ = true;
        (global_dispatcher_.template bind<Ts>([this]() noexcept
        {
            global_pending_.notify(global_update_set::template of<Ts>());
        }), ...);
    }

    /** @brief Alias for `subscribe_global<Ts...>()` on non-port-scoped store types. */
    template <typename... Ts>
    void subscribe() noexcept
    {
        subscribe_global<Ts...>();
    }

    /** @brief Registers bound dispatchers with the store and marks the feature active. */
    castle::status attach() noexcept
    {
        if (!handler_type::initialized())
        {
            log::error(name_, "event handler thread failed to start");
            return castle::status::system_call_error;
        }
        handler_type::set_thread_name(name_);
        static_cast<void>(this->lifecycle_.activate());
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            if (port_subscribed_[idx])
            {
                if (!store_.add_port_observer(idx, &port_dispatchers_[idx]))
                {
                    detach_observers();
                    log::error(name_, "data store port observer capacity exhausted");
                    return castle::status::full;
                }
                port_attached_[idx] = true;
            }
        }
        if (global_subscribed_)
        {
            if (!store_.add_global_observer(&global_dispatcher_))
            {
                detach_observers();
                log::error(name_, "data store global observer capacity exhausted");
                return castle::status::full;
            }
            global_attached_ = true;
        }
        return castle::status::ok;
    }

    /** @brief Posts work to this feature's own thread. */
    template <typename Callable>
    castle::status post(Callable&& callable) noexcept
    {
        return handler_type::post_event(CASTLE_FORWARD<Callable>(callable));
    }

    bool active() const noexcept
    {
        return this->lifecycle_.is_active();
    }

    // Default hooks; Derived hides them when it needs to flush or re-initialise.
    void on_suspend() noexcept
    {
    }

    void on_resume() noexcept
    {
    }

    void on_shutdown() noexcept
    {
    }

    data::store& store_;
    const char* name_;

private:
    enum class hook : uint8_t
    {
        suspend,
        resume,
        shutdown
    };

    static constexpr gnss::milliseconds hook_timeout{1000};

    void detach_observers() noexcept
    {
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            if (port_attached_[idx])
            {
                static_cast<void>(store_.remove_port_observer(idx, &port_dispatchers_[idx]));
                port_attached_[idx] = false;
            }
        }
        if (global_attached_)
        {
            static_cast<void>(store_.remove_global_observer(&global_dispatcher_));
            global_attached_ = false;
        }
    }

    update_set take_pending() noexcept
    {
        update_set changes{};
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            if (port_subscribed_[idx])
            {
                changes.ports[idx] = port_pending_[idx].take();
            }
        }
        if (global_subscribed_)
        {
            changes.global = global_pending_.take();
        }
        return changes;
    }

    void drain() noexcept
    {
        if (!active())
        {
            // Leave the bits pending: no further wake-ups until resume() drains them.
            return;
        }
        const update_set changes = take_pending();
        if (!changes.empty())
        {
            derived().on_updates(changes);
        }
    }

    castle::status run_hook(hook which) noexcept
    {
        const uint32_t ticket = hook_requested_.fetch_add(1U, castle::memory_order_acq_rel) + 1U;
        const castle::status posted = post([this, which, ticket]() noexcept
        {
            switch (which)
            {
                case hook::suspend:
                {
                    derived().on_suspend();
                    break;
                }
                case hook::resume:
                {
                    derived().on_resume();
                    break;
                }
                case hook::shutdown:
                {
                    derived().on_shutdown();
                    break;
                }
            }
            hook_completed_.store(ticket, castle::memory_order_release);
        });
        if (posted != castle::status::ok)
        {
            return posted;
        }
        const bool done = sync::wait_until([this, ticket]() noexcept
        {
            return hook_completed_.load(castle::memory_order_acquire) >= ticket;
        }, hook_timeout);
        if (!done)
        {
            log::warning(name_, "power hook did not complete within ", hook_timeout.count(), " ms");
            return castle::status::time_out;
        }
        return castle::status::ok;
    }

    Derived& derived() noexcept
    {
        return static_cast<Derived&>(*this);
    }

    castle::dsa::array<data::store::port_dispatcher_type, max_ports> port_dispatchers_{};
    castle::dsa::array<data::store::port_inbox_type, max_ports> port_pending_{};
    castle::dsa::array<bool, max_ports> port_subscribed_{};
    castle::dsa::array<bool, max_ports> port_attached_{};
    data::store::global_dispatcher_type global_dispatcher_{};
    data::store::global_inbox_type global_pending_{};
    bool global_subscribed_ = false;
    bool global_attached_ = false;
    castle::atomic<uint32_t> hook_requested_{0U};
    castle::atomic<uint32_t> hook_completed_{0U};
};

} // namespace service
} // namespace gnss

#endif // GNSS_SERVICE_FEATURE_HPP

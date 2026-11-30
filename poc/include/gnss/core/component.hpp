/**
 * @file component.hpp
 * @brief Static (CRTP, no virtual) component contract shared by every node of the service graph.
 *
 * A component is any graph object deriving from `component<Derived>`. It must provide
 * `castle::status suspend()`, `castle::status resume()` and `castle::status shutdown()`; the
 * power visitor enforces this at compile time. It may provide one tick hook among
 * `update(time_point)`, `update(milliseconds)`, `update(tick_count)` and `update()`.
 * Plain graph objects (configuration structs, the data store) are not components and are skipped
 * by every traversal.
 */
#ifndef GNSS_CORE_COMPONENT_HPP
#define GNSS_CORE_COMPONENT_HPP

#include "gnss/common/types.hpp"

#include "castle/core/traits.hpp"
#include "castle/sync/atomic.hpp"

#include <stdint.h>

namespace gnss
{
namespace core
{

/** @brief Marker base; identifies graph objects that take part in power and tick traversals. */
struct component_tag
{
};

/** @brief Power state of a component. Boot leaves every component active (no resume needed). */
enum class power_state : uint8_t
{
    created = 0U,
    active = 1U,
    suspended = 2U,
    stopped = 3U
};

/**
 * @brief Thread-safe power-state machine: created -> active <-> suspended -> stopped.
 *
 * Each transition helper returns true only for the caller that performed the transition, so a
 * component runs its suspend/resume/shutdown work exactly once even under concurrent requests.
 */
class lifecycle
{
public:
    bool activate() noexcept
    {
        return transition(power_state::created, power_state::active);
    }

    bool suspend() noexcept
    {
        return transition(power_state::active, power_state::suspended);
    }

    /** @brief Resume only has an effect after suspend. */
    bool resume() noexcept
    {
        return transition(power_state::suspended, power_state::active);
    }

    bool stop() noexcept
    {
        const uint8_t previous = state_.exchange(static_cast<uint8_t>(power_state::stopped),
                                                 castle::memory_order_acq_rel);
        return previous != static_cast<uint8_t>(power_state::stopped);
    }

    power_state state() const noexcept
    {
        return static_cast<power_state>(state_.load(castle::memory_order_acquire));
    }

    bool is_active() const noexcept
    {
        return state() == power_state::active;
    }

private:
    bool transition(power_state from, power_state to) noexcept
    {
        uint8_t expected = static_cast<uint8_t>(from);
        return state_.compare_exchange_strong(expected, static_cast<uint8_t>(to),
                                              castle::memory_order_acq_rel,
                                              castle::memory_order_acquire);
    }

    castle::atomic<uint8_t> state_{static_cast<uint8_t>(power_state::created)};
};

/** @brief CRTP base of every component; carries its lifecycle. */
template <typename Derived>
class component : public component_tag
{
public:
    component(const component&) = delete;
    component& operator=(const component&) = delete;

    power_state power() const noexcept
    {
        return lifecycle_.state();
    }

protected:
    component() noexcept = default;
    ~component() = default;

    lifecycle lifecycle_{};
};

/** @brief Strongly typed cumulative tick counter passed to `update(tick_count)` hooks. */
struct tick_count
{
    uint32_t value = 0U;
};

template <typename T>
struct is_component : castle::meta::is_base_of<component_tag, T>
{
};

} // namespace core
} // namespace gnss

#endif // GNSS_CORE_COMPONENT_HPP

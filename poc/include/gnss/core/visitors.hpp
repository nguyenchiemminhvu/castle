/**
 * @file visitors.hpp
 * @brief Static visitors applied to the service's object-graph composite.
 *
 * `power_visitor` delivers suspend/resume/shutdown to every component; `update_visitor`
 * delivers the periodic tick to every component exposing one of the supported update hooks.
 * Both are generic lambdas-in-a-struct resolved at compile time: no virtual dispatch, no
 * registration list to maintain. Adding a component to the graph is enough to wire it.
 */
#ifndef GNSS_CORE_VISITORS_HPP
#define GNSS_CORE_VISITORS_HPP

#include "gnss/core/component.hpp"

#include "castle/core/status.hpp"
#include "castle/core/traits.hpp"

#include <stdint.h>

namespace gnss
{
namespace core
{

/** @brief Values handed to the tick hooks for one tick-timer expiry. */
struct tick_context
{
    time_point now{};          /**< Steady-clock time of this expiry. */
    milliseconds delta{0};     /**< Time elapsed since the previous expiry. */
    tick_count ticks{};        /**< Cumulative number of expiries since start. */
};

namespace detail
{

template <typename T, typename = void>
struct has_update_now : castle::meta::false_type
{
};

template <typename T>
struct has_update_now<T, castle::meta::void_t<decltype(castle::meta::declval<T&>().update(castle::meta::declval<time_point>()))>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_update_delta : castle::meta::false_type
{
};

template <typename T>
struct has_update_delta<T, castle::meta::void_t<decltype(castle::meta::declval<T&>().update(castle::meta::declval<milliseconds>()))>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_update_ticks : castle::meta::false_type
{
};

template <typename T>
struct has_update_ticks<T, castle::meta::void_t<decltype(castle::meta::declval<T&>().update(castle::meta::declval<tick_count>()))>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_update_void : castle::meta::false_type
{
};

template <typename T>
struct has_update_void<T, castle::meta::void_t<decltype(castle::meta::declval<T&>().update())>>
    : castle::meta::true_type
{
};

template <typename T, typename = void>
struct has_power_api : castle::meta::false_type
{
};

template <typename T>
struct has_power_api<T, castle::meta::void_t<decltype(castle::meta::declval<T&>().suspend()),
                                             decltype(castle::meta::declval<T&>().resume()),
                                             decltype(castle::meta::declval<T&>().shutdown())>>
    : castle::meta::true_type
{
};

} // namespace detail

/** @brief Calls the best-matching update hook of a component: now > delta > ticks > void. */
struct update_visitor
{
    const tick_context& context;

    template <typename T>
    void operator()(T& item) const noexcept
    {
        if constexpr (is_component<T>::value)
        {
            if constexpr (detail::has_update_now<T>::value)
            {
                item.update(context.now);
            }
            else if constexpr (detail::has_update_delta<T>::value)
            {
                item.update(context.delta);
            }
            else if constexpr (detail::has_update_ticks<T>::value)
            {
                item.update(context.ticks);
            }
            else if constexpr (detail::has_update_void<T>::value)
            {
                item.update();
            }
        }
    }
};

enum class power_event : uint8_t
{
    suspend,
    resume,
    shutdown
};

inline const char* to_string(power_event event) noexcept
{
    switch (event)
    {
        case power_event::suspend:
        {
            return "suspend";
        }
        case power_event::resume:
        {
            return "resume";
        }
        case power_event::shutdown:
        {
            break;
        }
    }
    return "shutdown";
}

/** @brief Delivers one power event to a component; the composite reports the first failure. */
struct power_visitor
{
    power_event event;

    template <typename T>
    castle::status operator()(T& item) const noexcept
    {
        if constexpr (is_component<T>::value)
        {
            static_assert(detail::has_power_api<T>::value,
                          "every gnss component must implement suspend(), resume() and shutdown()");
            switch (event)
            {
                case power_event::suspend:
                {
                    return item.suspend();
                }
                case power_event::resume:
                {
                    return item.resume();
                }
                case power_event::shutdown:
                {
                    break;
                }
            }
            return item.shutdown();
        }
        else
        {
            static_cast<void>(item);
            return castle::status::ok;
        }
    }
};

} // namespace core
} // namespace gnss

#endif // GNSS_CORE_VISITORS_HPP

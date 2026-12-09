// MIT License
// Copyright (c) 2026 nguyenchiemminhvu

/**
 * @file thread_stack_config.hpp
 * @brief Process-wide default stack sizes and POSIX pthread stack attribute helpers.
 */
#ifndef CASTLE_EVENTS_DETAIL_THREAD_STACK_CONFIG_HPP
#define CASTLE_EVENTS_DETAIL_THREAD_STACK_CONFIG_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/types.hpp"
#include "castle/sync/atomic.hpp"

#if CASTLE_USING_PTHREAD
    #include <limits.h>
    #include <pthread.h>
    #include <stddef.h>
    #include <stdint.h>
    #include <unistd.h>
#endif

#if !defined(CASTLE_EVENT_HANDLER_STACK_SIZE)
    #if CASTLE_USING_ZEPHYR
        #define CASTLE_EVENT_HANDLER_STACK_SIZE 4096U
    #else
        #define CASTLE_EVENT_HANDLER_STACK_SIZE 131072U
    #endif
#endif

#if !defined(CASTLE_THREAD_POOL_STACK_SIZE)
    #if CASTLE_USING_ZEPHYR
        #define CASTLE_THREAD_POOL_STACK_SIZE 4096U
    #else
        #define CASTLE_THREAD_POOL_STACK_SIZE 131072U
    #endif
#endif

namespace castle
{
namespace events
{

/** @brief Sentinel `StackSize` template argument meaning "use runtime `default_stack_size()`". */
static CASTLE_CONSTEXPR size_type use_default_stack_size = 0U;

namespace detail
{

static CASTLE_CONSTEXPR size_type default_event_handler_template_stack_size =
    static_cast<size_type>(CASTLE_EVENT_HANDLER_STACK_SIZE);
static CASTLE_CONSTEXPR size_type default_thread_pool_template_stack_size =
    static_cast<size_type>(CASTLE_THREAD_POOL_STACK_SIZE);

CASTLE_INLINE size_type resolve_zephyr_stack_size(size_type requested_bytes,
                                                  size_type default_bytes,
                                                  size_type capacity_bytes) CASTLE_NOEXCEPT
{
    size_type chosen = (requested_bytes != 0U) ? requested_bytes : default_bytes;
    if ((chosen == 0U) || (chosen > capacity_bytes))
    {
        chosen = capacity_bytes;
    }
    return chosen;
}
class thread_stack_config
{
public:
    static void set_event_handler_default(size_type stack_bytes) CASTLE_NOEXCEPT
    {
        event_handler_slot().store(stack_bytes, castle::memory_order_release);
    }

    static size_type event_handler_default() CASTLE_NOEXCEPT
    {
        return event_handler_slot().load(castle::memory_order_acquire);
    }

    static void set_thread_pool_default(size_type stack_bytes) CASTLE_NOEXCEPT
    {
        thread_pool_slot().store(stack_bytes, castle::memory_order_release);
    }

    static size_type thread_pool_default() CASTLE_NOEXCEPT
    {
        return thread_pool_slot().load(castle::memory_order_acquire);
    }

private:
    static castle::atomic<size_type>& event_handler_slot() CASTLE_NOEXCEPT
    {
        static castle::atomic<size_type> instance{
            static_cast<size_type>(CASTLE_EVENT_HANDLER_STACK_SIZE)};
        return instance;
    }

    static castle::atomic<size_type>& thread_pool_slot() CASTLE_NOEXCEPT
    {
        static castle::atomic<size_type> instance{
            static_cast<size_type>(CASTLE_THREAD_POOL_STACK_SIZE)};
        return instance;
    }
};

#if CASTLE_USING_PTHREAD

CASTLE_INLINE size_type resolve_pthread_stack_size(size_type requested_bytes,
                                                   size_type default_bytes) CASTLE_NOEXCEPT
{
    CASTLE_CONST size_type chosen = (requested_bytes != 0U) ? requested_bytes : default_bytes;
    if (chosen == 0U)
    {
        return 0U;
    }

    auto effective = static_cast<size_t>(chosen);

    #if defined(_SC_THREAD_STACK_MIN)
    CASTLE_CONST auto min_stack = static_cast<int64_t>(::sysconf(_SC_THREAD_STACK_MIN));
    if ((min_stack > 0) && (effective < static_cast<size_t>(min_stack)))
    {
        effective = static_cast<size_t>(min_stack);
    }
    #elif defined(PTHREAD_STACK_MIN)
    CASTLE_CONST auto min_stack = static_cast<int64_t>(PTHREAD_STACK_MIN);
    if ((min_stack > 0) && (effective < static_cast<size_t>(min_stack)))
    {
        effective = static_cast<size_t>(min_stack);
    }
    #endif

    #if defined(_SC_PAGESIZE)
    CASTLE_CONST auto raw_page = static_cast<int64_t>(::sysconf(_SC_PAGESIZE));
    if (raw_page > 0)
    {
        CASTLE_CONST auto page = static_cast<size_t>(raw_page);
        CASTLE_CONST size_t remainder = effective % page;
        if (remainder != 0U)
        {
            effective += (page - remainder);
        }
    }
    #endif

    return static_cast<size_type>(effective);
}

CASTLE_INLINE bool create_pthread(pthread_t& thread,
                                  size_type effective_stack_bytes,
                                  void* (*entry)(void*),
                                  void* arg) CASTLE_NOEXCEPT
{
    if (effective_stack_bytes == 0U)
    {
        return ::pthread_create(&thread, nullptr, entry, arg) == 0;
    }

    pthread_attr_t attr;
    if (::pthread_attr_init(&attr) != 0) // LCOV_EXCL_BR_LINE
    {
        return false;
    }

    CASTLE_CONST int set_rc =
        ::pthread_attr_setstacksize(&attr, static_cast<size_t>(effective_stack_bytes));
    int create_rc = -1;
    if (set_rc == 0) // LCOV_EXCL_BR_LINE
    {
        create_rc = ::pthread_create(&thread, &attr, entry, arg);
    }
    static_cast<void>(::pthread_attr_destroy(&attr));
    return (set_rc == 0) && (create_rc == 0);
}

#endif // CASTLE_USING_PTHREAD

} // namespace detail

/**
 * @brief Sets the default worker stack size (in bytes) for both `event_handler` and `thread_pool`.
 * @note Applies to both POSIX and Zephyr instances constructed after this call that do not specify
 *       an explicit stack size. On POSIX, `0` selects the OS default pthread stack size and non-zero
 *       sizes are clamped to `PTHREAD_STACK_MIN` and page-aligned. On Zephyr, the effective stack size
 *       is bounded by the embedded `StackSize` buffer capacity.
 */
CASTLE_INLINE void set_default_stack_size(size_type stack_bytes) CASTLE_NOEXCEPT
{
    detail::thread_stack_config::set_event_handler_default(stack_bytes);
    detail::thread_stack_config::set_thread_pool_default(stack_bytes);
}

/** @brief Sets the default worker stack size (in bytes) for `event_handler`. */
CASTLE_INLINE void set_default_event_handler_stack_size(size_type stack_bytes) CASTLE_NOEXCEPT
{
    detail::thread_stack_config::set_event_handler_default(stack_bytes);
}

/** @brief Queries the current default worker stack size (in bytes) for `event_handler`. */
CASTLE_NODISCARD CASTLE_INLINE size_type default_event_handler_stack_size() CASTLE_NOEXCEPT
{
    return detail::thread_stack_config::event_handler_default();
}

/** @brief Sets the default worker stack size (in bytes) for `thread_pool`. */
CASTLE_INLINE void set_default_thread_pool_stack_size(size_type stack_bytes) CASTLE_NOEXCEPT
{
    detail::thread_stack_config::set_thread_pool_default(stack_bytes);
}

/** @brief Queries the current default worker stack size (in bytes) for `thread_pool`. */
CASTLE_NODISCARD CASTLE_INLINE size_type default_thread_pool_stack_size() CASTLE_NOEXCEPT
{
    return detail::thread_stack_config::thread_pool_default();
}

} // namespace events
} // namespace castle

#endif // CASTLE_EVENTS_DETAIL_THREAD_STACK_CONFIG_HPP

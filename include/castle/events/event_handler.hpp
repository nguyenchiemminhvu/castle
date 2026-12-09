// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file event_handler.hpp
 * @brief Fixed-capacity asynchronous event scheduler backed by one POSIX worker thread.
 * @details Use this component when embedded or systems code needs deterministic,
 * bounded background execution of immediate, delayed, or repeated callbacks
 * without Castle-managed heap allocation. Every accepted event occupies one of
 * `MaxEventCount` event slots until it completes. Posting is internally
 * synchronized and may be done from multiple producer threads, while callbacks
 * execute serially on the handler's dedicated pthread. Repeated events reuse
 * their original slot instead of expanding into multiple queued entries.
 *
 * This header is available only when `CASTLE_USING_PTHREAD` is enabled.
 * Destruction and `shutdown()` must not race with posting, and `shutdown()`
 * must not be called from the handler's own worker thread.
 *
 * @code
 * #include "castle/events/event_handler.hpp"
 *
 * struct worker
 * {
 *     void step(uint32_t value) { total += value; }
 *     uint32_t total = 0U;
 * };
 *
 * castle::events::event_handler<8U> handler;
 * worker w;
 *
 * handler.post_event(&worker::step, &w, 1U);
 * handler.post_delayed_event(10U, &worker::step, &w, 2U);
 * handler.post_repeated_event(3U, 25U, &worker::step, &w, 4U);
 * handler.shutdown();
 * @endcode
 */
#ifndef CASTLE_EVENTS_EVENT_HANDLER_HPP
#define CASTLE_EVENTS_EVENT_HANDLER_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/error_handler.hpp"
#include "castle/core/traits.hpp"
#include "castle/core/types.hpp"
#include "castle/core/status.hpp"
#include "castle/dsa/heap.hpp"
#include "castle/dsa/ring_buffer.hpp"
#include "castle/chrono/chrono.hpp"
#include "castle/utility/forward.hpp"
#include "castle/utility/move.hpp"
#include "castle/utility/tuple.hpp"
#include "castle/callbacks/function.hpp"

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR

#include <errno.h>
#include "castle/events/detail/thread_stack_config.hpp"
#if CASTLE_USING_PTHREAD
#include <pthread.h>
#if defined(__linux__)
#include "castle/events/detail/thread_stack_registry.hpp"
#endif
#elif CASTLE_USING_ZEPHYR
#include <zephyr/kernel.h>
#endif

#if !defined(CASTLE_EVENT_HANDLER_PRIORITY)
    #define CASTLE_EVENT_HANDLER_PRIORITY 7
#endif

namespace castle
{
namespace events
{

/**
 * @brief Fixed-capacity asynchronous event handler that owns one worker thread.
 * @tparam MaxEventCount Maximum number of events that may be pending or executing.
 * @tparam StorageSize Inline storage size reserved for each bound callback.
 * @tparam StorageAlignment Alignment of the inline callback storage.
 * @tparam StackSize Worker stack size in bytes (`use_default_stack_size` / `0` defers to `default_stack_size()`).
 * @note Immediate, delayed, and repeated events all consume from the same fixed slot pool.
 */
template <
    size_type MaxEventCount,
    size_type StorageSize = castle::inplace_storage_reserved,
    size_type StorageAlignment = castle::inplace_alignment_default,
    size_type StackSize = use_default_stack_size>
class event_handler
{
    static_assert(MaxEventCount > 0U,
                  "event_handler MaxEventCount must be greater than zero");
#if CASTLE_USING_ZEPHYR
    static CASTLE_CONSTEXPR size_type stack_storage_bytes_ =
        (StackSize != 0U) ? StackSize : detail::default_event_handler_template_stack_size;
    static_assert(stack_storage_bytes_ > 0U,
                  "event_handler stack capacity must be greater than zero on Zephyr");
#endif
public:
    /**
     * @brief Status type returned by posting and shutdown operations.
     */
    using status_type = castle::status;

    /**
     * @brief Stored task wrapper used internally for bound `void()` callbacks.
     */
    using task_type = castle::callbacks::function<void(), StorageSize, StorageAlignment>;

private:
    using steady_clock = castle::chrono::steady_clock;
    using time_point = typename steady_clock::time_point;
    using milliseconds = castle::chrono::milliseconds;
    using nanoseconds = castle::chrono::nanoseconds;

    /** @brief Compact storage type for event slot indices. */
    using index_type = meta::smallest_uint_t<MaxEventCount>;

    struct event_node
    {
        index_type slot = 0U;
        time_point due;
        uint64_t sequence = 0U;
    };

    /**
     * @brief Comparison functor for ordering event nodes in the scheduled queue.
     * @note Nodes with earlier due times are considered "smaller" and will be prioritized in the min-heap.
     * @tparam lhs Left-hand side event node.
     * @tparam rhs Right-hand side event node.
     * @return `true` if `lhs` should be ordered before `rhs`, `false` otherwise.
     */
    struct event_node_compare
    {
        bool operator()(CASTLE_CONST event_node& lhs,
                        CASTLE_CONST event_node& rhs) CASTLE_CONST CASTLE_NOEXCEPT
        {
            CASTLE_CONST auto lhs_ticks = lhs.due.time_since_epoch().count();
            CASTLE_CONST auto rhs_ticks = rhs.due.time_since_epoch().count();

            if (lhs_ticks != rhs_ticks) // LCOV_EXCL_BR_LINE
            {
                return lhs_ticks < rhs_ticks;
            }
            return lhs.sequence < rhs.sequence;
        }
    };

    struct event_slot
    {
        task_type task{};
        time_point due;
        uint64_t interval_ms = 0U;
        size_type repeat_remaining = 0U;
        bool repeating = false;
        bool occupied = false;
    };

    using scheduled_queue_type =
        castle::dsa::min_heap<event_node, MaxEventCount, event_node_compare>;
    using free_queue_type = castle::dsa::ring_buffer<index_type, MaxEventCount>;

    /**
     * @brief Wrapper for storing a callable and its bound arguments.
     * @tparam Callable The type of the callable object.
     * @tparam Args The types of the arguments to be bound to the callable.
     * @note The callable and its arguments are stored internally and invoked when the task is executed.
     */
    template <typename Callable, typename... Args>
    class bound_task
    {
    public:
        using callable_type = meta::decay_t<Callable>;
        using args_tuple_type = castle::tuple<meta::decay_t<Args>...>;

        /**
         * @brief Constructs a bound task by storing the callable and its arguments.
         * @param callable The callable object to be stored.
         * @param args The arguments to be bound to the callable.
         * @note The callable and its arguments are stored internally and invoked when the task is executed.
         */
        bound_task(Callable&& callable, Args&&... args)
            : callable_(CASTLE_FORWARD<Callable>(callable))
            , args_(CASTLE_FORWARD<Args>(args)...)
        {
        }

        /**
         * @brief Invokes the stored callable with its bound arguments.
         */
        void operator()()
        {
            invoke(castle::sequence::index_sequence_for<Args...>{});
        }

    private:
        /**
         * @brief Invokes the stored callable with its bound arguments.
         * @tparam Indices The indices of the arguments in the tuple.
         * @note This function is called internally by `operator()()`.
         */
        template <size_type... Indices>
        void invoke(castle::sequence::index_sequence<Indices...>)
        {
            callable_(castle::get<Indices>(args_)...);
        }

        callable_type callable_;
        args_tuple_type args_;
    };

    template <typename T, typename... Args>
    class member_bound_task
    {
    public:
        using member_type = void (T::*)(Args...);
        using args_tuple_type = castle::tuple<meta::decay_t<Args>...>;

        /**
         * @brief Constructs a member bound task by storing the object, member function, and its arguments.
         * @param object The object on which the member function will be called.
         * @param member The member function to be stored.
         */
        member_bound_task(T* object, member_type member, Args&&... args)
            : object_(object)
            , member_(member)
            , args_(CASTLE_FORWARD<Args>(args)...)
        {
        }

        /**
         * @brief Invokes the stored member function on the object with its bound arguments.
         * @note The member function is called internally by `operator()()`.
         * @param args The arguments to be bound to the member function.
         */
        void operator()()
        {
            invoke(castle::sequence::index_sequence_for<Args...>{});
        }

    private:
        /**
         * @brief Invokes the stored member function on the object with its bound arguments.
         * @tparam Indices The indices of the arguments in the tuple.
         * @note This function is called internally by `operator()()`.
         * @param args The arguments to be bound to the member function.
         */
        template <size_type... Indices>
        void invoke(castle::sequence::index_sequence<Indices...>)
        {
            (object_->*member_)(castle::get<Indices>(args_)...);
        }

        T* object_;
        member_type member_;
        args_tuple_type args_;
    };

public:

    /**
     * @brief Sets the default worker stack size (in bytes) for `event_handler` instances (POSIX and Zephyr).
     * @param stack_bytes Stack size in bytes.
     */
    static void set_default_stack_size(size_type stack_bytes) CASTLE_NOEXCEPT
    {
        detail::thread_stack_config::set_event_handler_default(stack_bytes);
    }

    /**
     * @brief Returns the current default worker stack size (in bytes) for `event_handler`.
     */
    CASTLE_NODISCARD static size_type default_stack_size() CASTLE_NOEXCEPT
    {
        return detail::thread_stack_config::event_handler_default();
    }

    /**
     * @brief Starts the worker thread using `StackSize` (or `default_stack_size()` when `use_default_stack_size`).
     * @note If initialization fails, `initialized()` returns `false` and posting reports `status_type::not_configured`.
     */
    event_handler() CASTLE_NOEXCEPT
        : event_handler(StackSize)
    {
    }

    /**
     * @brief Starts the worker thread with an explicit stack size override (POSIX and Zephyr) and prepares every event slot.
     * @param stack_bytes Requested worker stack size in bytes (`0` falls back to `StackSize` / `default_stack_size()`).
     */
    explicit event_handler(size_type stack_bytes) CASTLE_NOEXCEPT
        : thread_()
        , sequence_counter_(0U)
#if CASTLE_USING_PTHREAD
        , stack_size_(detail::resolve_pthread_stack_size(
              (stack_bytes != 0U) ? stack_bytes : StackSize,
              default_stack_size()))
#else
        , stack_size_(detail::resolve_zephyr_stack_size(
              (stack_bytes != 0U) ? stack_bytes : StackSize,
              default_stack_size(),
              stack_storage_bytes_))
#endif
        , running_(false)
        , initialized_(false)
        , thread_created_(false)
        , mutex_initialized_(false)
        , condition_initialized_(false)
    {
        initialize_free_slots();

        if (!initialize_synchronization()) // LCOV_EXCL_BR_LINE
        {
            return;
        }

        // Publish the running flag before thread creation to avoid a startup race.
        running_ = true;

        if (!start_thread()) // LCOV_EXCL_BR_LINE
        {
            running_ = false;
            destroy_synchronization();
            return;
        }

        initialized_ = true;
        thread_created_ = true;
    }
    /**
     * @brief Copy construction is disabled because the handler owns a worker thread and slot storage.
     */
    event_handler(CASTLE_CONST event_handler&) CASTLE_DELETE;
    /**
     * @brief Copy assignment is disabled because the handler owns a worker thread and slot storage.
     */
    event_handler& operator=(CASTLE_CONST event_handler&) CASTLE_DELETE;

    /**
     * @brief Move construction is disabled because the handler owns a worker thread and slot storage.
     */
    event_handler(event_handler&&) CASTLE_DELETE;
    /**
     * @brief Move assignment is disabled because the handler owns a worker thread and slot storage.
     */
    event_handler& operator=(event_handler&&) CASTLE_DELETE;

    /**
     * @brief Shuts down the worker thread and discards any pending events.
     * @note Destruction is equivalent to calling `shutdown()` and ignoring the returned status.
     */
    ~event_handler()
    {
        static_cast<void>(shutdown());
    } // LCOV_EXCL_BR_LINE

    /**
     * @brief Returns the total number of event slots compiled into the handler.
     * @return `MaxEventCount`.
     */
    static CASTLE_CONSTEXPR size_type capacity() CASTLE_NOEXCEPT
    {
        return MaxEventCount;
    }

    /**
     * @brief Returns the inline callback storage size for each event slot.
     * @return `StorageSize` in bytes.
     */
    static CASTLE_CONSTEXPR size_type callback_storage_size() CASTLE_NOEXCEPT
    {
        return StorageSize;
    }

    /**
     * @brief Returns the inline callback storage alignment for each event slot.
     * @return `StorageAlignment` in bytes.
     */
    static CASTLE_CONSTEXPR size_type callback_storage_alignment() CASTLE_NOEXCEPT
    {
        return StorageAlignment;
    }

    /**
     * @brief Returns the configured worker stack size in bytes (`0` when using OS default on POSIX).
     */
    CASTLE_NODISCARD size_type stack_size() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return stack_size_;
    }

    /**
     * @brief Reports whether the worker thread and synchronization primitives were created successfully.
     * @return `true` when the handler is ready to accept events; otherwise `false`.
     */
    bool initialized() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return initialized_;
    }

    /**
     * @brief Assigns an OS-visible name to the worker thread (truncated to 15 characters on Linux).
     * @param name Null-terminated thread name.
     */
    void set_thread_name(CASTLE_CONST char* name) CASTLE_NOEXCEPT
    {
        if ((name == nullptr) || !thread_created_)
        {
            return;
        }
        char short_name[16U] = {};
        for (size_type i = 0U; (i < 15U) && (name[i] != '\0'); ++i)
        {
            short_name[i] = name[i];
        }
#if CASTLE_USING_PTHREAD && defined(__linux__) && defined(_GNU_SOURCE)
        static_cast<void>(pthread_setname_np(thread_, short_name));
#elif CASTLE_USING_ZEPHYR && defined(CONFIG_THREAD_NAME)
        if (thread_id_ != nullptr)
        {
            static_cast<void>(k_thread_name_set(thread_id_, short_name));
        }
#else
        static_cast<void>(short_name);
#endif
    }

    /**
     * @brief Reports whether the handler is currently marked as running.
     * @return `true` while the worker loop is active; otherwise `false`.
     * @note Returns `false` when the state cannot be queried because synchronization is unavailable.
     */
    bool running() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || !lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            return false;
        }

        CASTLE_CONST bool result = running_;
        unlock_mutex();
        return result;
    }

    /**
     * @brief Returns the number of events currently scheduled in the timing queue.
     * @return Count of queued events that have not yet been popped for execution.
     */
    size_type pending() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || !lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            return 0U;
        }

        CASTLE_CONST size_type result = scheduled_queue_.size();
        unlock_mutex();
        return result;
    }

    /**
     * @brief Returns the number of free event slots available for new postings.
     * @return Free slot count.
     */
    size_type available() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || !lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            return 0U;
        }

        CASTLE_CONST size_type result = free_queue_.size();
        unlock_mutex();
        return result;
    }

    /**
     * @brief Posts one callable for immediate asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @param callable Callable object to execute on the worker thread.
     * @return `status_type::ok` on success; otherwise an error describing why the event could not be queued.
     * @warning The callable must fit within the configured inline callback storage.
     */
    template <typename Callable>
    status_type post_event(Callable&& callable) CASTLE_NOEXCEPT
    {
        return post_bound(
            task_type(CASTLE_FORWARD<Callable>(callable)),
            0U,
            false,
            0U
        );
    }

    /**
     * @brief Posts one callable plus bound arguments for immediate asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param callable Callable object to execute on the worker thread.
     * @param args Arguments bound into the stored task.
     * @return `status_type::ok` on success; otherwise an error describing why the event could not be queued.
     * @warning The bound callable and all stored arguments together must fit within the configured inline callback storage.
     */
    template <typename Callable, typename... Args>
    status_type post_event(Callable&& callable, Args&&... args) CASTLE_NOEXCEPT
    {
        using bound_type = bound_task<Callable, Args...>;

        return post_bound(
            task_type(bound_type(
                CASTLE_FORWARD<Callable>(callable),
                CASTLE_FORWARD<Args>(args)...)),
            0U,
            false,
            0U
        );
    }

    /**
     * @brief Posts one callable for delayed asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @param delay_ms Delay, in milliseconds, measured from the current steady-clock time.
     * @param callable Callable object to execute on the worker thread.
     * @return `status_type::ok` on success; otherwise an error describing why the event could not be queued.
     */
    template <typename Callable>
    status_type post_delayed_event(
        uint64_t delay_ms,
        Callable&& callable) CASTLE_NOEXCEPT
    {
        return post_bound(
            task_type(CASTLE_FORWARD<Callable>(callable)),
            delay_ms,
            false,
            0U
        );
    }
    
    /**
     * @brief Posts one callable plus bound arguments for delayed asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param delay_ms Delay, in milliseconds, measured from the current steady-clock time.
     * @param callable Callable object to execute on the worker thread.
     * @param args Arguments bound into the stored task.
     * @return `status_type::ok` on success; otherwise an error describing why the event could not be queued.
     */
    template <typename Callable, typename... Args>
    status_type post_delayed_event(
        uint64_t delay_ms,
        Callable&& callable,
        Args&&... args) CASTLE_NOEXCEPT
    {
        using bound_type = bound_task<Callable, Args...>;

        return post_bound(
            task_type(bound_type(
                CASTLE_FORWARD<Callable>(callable),
                CASTLE_FORWARD<Args>(args)...)),
            delay_ms,
            false,
            0U
        );
    }

    /**
     * @brief Posts one callable for repeated asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @param times Total number of executions to schedule.
     * @param duration_ms Milliseconds between scheduled executions.
     * @param callable Callable object to execute on the worker thread.
     * @return `status_type::ok` on success or when `times == 0`; otherwise an error describing why the event could not be queued.
     * @note The first execution is scheduled immediately.
     */
    template <typename Callable>
    status_type post_repeated_event(
        size_type times,
        uint64_t duration_ms,
        Callable&& callable) CASTLE_NOEXCEPT
    {
        if (times == 0U)
        {
            return status_type::ok;
        }

        return post_bound(
            task_type(CASTLE_FORWARD<Callable>(callable)),
            0U,
            true,
            duration_ms,
            times
        );
    }

    /**
     * @brief Posts one callable plus bound arguments for repeated asynchronous execution.
     * @tparam Callable Callable type stored in the handler slot.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param times Total number of executions to schedule.
     * @param duration_ms Milliseconds between scheduled executions.
     * @param callable Callable object to execute on the worker thread.
     * @param args Arguments bound into the stored task.
     * @return `status_type::ok` on success or when `times == 0`; otherwise an error describing why the event could not be queued.
     * @note The first execution is scheduled immediately.
     */
    template <typename Callable, typename... Args>
    status_type post_repeated_event(
        size_type times,
        uint64_t duration_ms,
        Callable&& callable,
        Args&&... args) CASTLE_NOEXCEPT
    {
        if (times == 0U)
        {
            return status_type::ok;
        }

        using bound_type = bound_task<Callable, Args...>;

        return post_bound(
            task_type(bound_type(
                CASTLE_FORWARD<Callable>(callable),
                CASTLE_FORWARD<Args>(args)...)),
            0U,
            true,
            duration_ms,
            times
        );
    }

    /**
     * @brief Posts one non-const member function for immediate execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param member Member function pointer to invoke.
     * @param object Target object pointer.
     * @param args Arguments forwarded to the member function.
     * @return Result of the corresponding object-first overload.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_event(
        void (T::*member)(Args...),
        T* object,
        Args&&... args) CASTLE_NOEXCEPT
    {
        return post_event(object, member, CASTLE_FORWARD<Args>(args)...);
    }

    /**
     * @brief Posts one non-const member function for delayed execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param delay_ms Delay, in milliseconds, measured from the current steady-clock time.
     * @param member Member function pointer to invoke.
     * @param object Target object pointer.
     * @param args Arguments forwarded to the member function.
     * @return Result of the corresponding object-first overload.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_delayed_event(
        uint64_t delay_ms,
        void (T::*member)(Args...),
        T* object,
        Args&&... args) CASTLE_NOEXCEPT
    {
        return post_delayed_event(
            delay_ms, object, member, CASTLE_FORWARD<Args>(args)...
        );
    }

    /**
     * @brief Posts one non-const member function for repeated execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param times Total number of executions to schedule.
     * @param duration_ms Milliseconds between scheduled executions.
     * @param member Member function pointer to invoke.
     * @param object Target object pointer.
     * @param args Arguments forwarded to the member function.
     * @return Result of the corresponding object-first overload.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_repeated_event(
        size_type times,
        uint64_t duration_ms,
        void (T::*member)(Args...),
        T* object,
        Args&&... args) CASTLE_NOEXCEPT
    {
        return post_repeated_event(
            times, duration_ms, object, member, CASTLE_FORWARD<Args>(args)...
        );
    }

    /**
     * @brief Posts one non-const member function for immediate execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param object Target object pointer.
     * @param member Member function pointer to invoke.
     * @param args Arguments forwarded to the member function.
     * @return `status_type::ok` on success, `status_type::invalid_argument` when `object` or `member` is null, or another status describing a queueing failure.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_event(
        T* object,
        void (T::*member)(Args...),
        Args&&... args) CASTLE_NOEXCEPT
    {
        if (object == nullptr || member == nullptr)
        {
            return status_type::invalid_argument;
        }

        using member_task_type = member_bound_task<T, Args...>;

        return post_bound(
            task_type(member_task_type(
                object,
                member,
                CASTLE_FORWARD<Args>(args)...)),
            0U,
            false,
            0U
        );
    }

    /**
     * @brief Posts one non-const member function for delayed execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param delay_ms Delay, in milliseconds, measured from the current steady-clock time.
     * @param object Target object pointer.
     * @param member Member function pointer to invoke.
     * @param args Arguments forwarded to the member function.
     * @return `status_type::ok` on success, `status_type::invalid_argument` when `object` or `member` is null, or another status describing a queueing failure.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_delayed_event(
        uint64_t delay_ms,
        T* object,
        void (T::*member)(Args...),
        Args&&... args) CASTLE_NOEXCEPT
    {
        if (object == nullptr || member == nullptr)
        {
            return status_type::invalid_argument;
        }

        using member_task_type = member_bound_task<T, Args...>;

        return post_bound(
            task_type(member_task_type(
                object,
                member,
                CASTLE_FORWARD<Args>(args)...)),
            delay_ms,
            false,
            0U
        );
    }

    /**
     * @brief Posts one non-const member function for repeated execution.
     * @tparam T Object type that owns the member function.
     * @tparam Args Argument types copied or moved into the bound task.
     * @param times Total number of executions to schedule.
     * @param duration_ms Milliseconds between scheduled executions.
     * @param object Target object pointer.
     * @param member Member function pointer to invoke.
     * @param args Arguments forwarded to the member function.
     * @return `status_type::ok` on success, `status_type::ok` when `times == 0`, `status_type::invalid_argument` when `object` or `member` is null, or another status describing a queueing failure.
     * @note The first execution is scheduled immediately when `times > 0`.
     * @warning `object` must remain alive until the callback finishes executing.
     */
    template <typename T, typename... Args>
    status_type post_repeated_event(
        size_type times,
        uint64_t duration_ms,
        T* object,
        void (T::*member)(Args...),
        Args&&... args) CASTLE_NOEXCEPT
    {
        if (times == 0U)
        {
            return status_type::ok;
        }

        if (object == nullptr || member == nullptr)
        {
            return status_type::invalid_argument;
        }

        using member_task_type = member_bound_task<T, Args...>;

        return post_bound(
            task_type(member_task_type(
                object,
                member,
                CASTLE_FORWARD<Args>(args)...)),
            0U,
            true,
            duration_ms,
            times
        );
    }

    /**
     * @brief Stops the worker thread and discards every pending event.
     * @return `status_type::ok` on successful shutdown or when already stopped; otherwise `status_type::system_call_error`.
     * @note Shutdown is idempotent.
     * @warning Do not call this function from a callback executing on the handler's own worker thread.
     */
    status_type shutdown() CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_)
        {
            return status_type::ok;
        }

        if (!lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            return status_type::system_call_error;
        }

        if (!thread_created_) // LCOV_EXCL_BR_LINE
        {
            unlock_mutex();
            initialized_ = false;
            destroy_synchronization();
            return status_type::ok;
        }

        running_ = false;
        scheduled_queue_.clear();

        // Join before releasing slot storage so an in-flight callback cannot access destroyed state.
        CASTLE_CONST bool broadcast_ok = broadcast_condition();
        unlock_mutex();

        if (is_current_thread())
        {
            return status_type::system_call_error;
        }

        CASTLE_CONST bool join_ok = join_thread();

        if (lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            release_all_slots_locked();
            unlock_mutex();
        }

        thread_created_ = false;
        initialized_ = false;
        destroy_synchronization();

        return (broadcast_ok && join_ok) // LCOV_EXCL_BR_LINE
               ? status_type::ok // LCOV_EXCL_BR_LINE
               : status_type::system_call_error;
    }

    /**
     * @brief Alias for `shutdown()`.
     * @return Result of `shutdown()`.
     */
    status_type stop() CASTLE_NOEXCEPT
    {
        return shutdown();
    }

    /**
     * @brief Alias for `running()`.
     * @return Result of `running()`.
     */
    bool is_running() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return running();
    }

private:
    static time_point now() CASTLE_NOEXCEPT
    {
        return steady_clock::now();
    }

    static time_point add_ms(
        CASTLE_CONST time_point& timestamp,
        uint64_t value) CASTLE_NOEXCEPT
    {
        CASTLE_CONST milliseconds delta_ms(static_cast<int64_t>(value));
        CASTLE_CONST auto delta =
            castle::chrono::duration_cast<typename time_point::duration>(delta_ms);

        time_point result(timestamp);
        result += delta;
        return result;
    }

#if CASTLE_USING_PTHREAD
    static bool to_timespec(
        CASTLE_CONST time_point& value,
        struct timespec& out) CASTLE_NOEXCEPT
    {
        using epoch_duration = typename time_point::duration;

        CASTLE_CONST int64_t count = value.time_since_epoch().count();
        if (count < 0) // LCOV_EXCL_BR_LINE
        {
            return false;
        }

        if ((epoch_duration::period::num == castle::units::nano::num) &&
            (epoch_duration::period::den == castle::units::nano::den))
        {
            out.tv_sec = static_cast<time_t>(count / 1000000000LL);
            out.tv_nsec = static_cast<long>(count % 1000000000LL);
            return true;
        }

        if (epoch_duration::period::num == 1LL)
        {
            CASTLE_CONST int64_t denominator = epoch_duration::period::den;
            CASTLE_CONST int64_t whole_seconds = count / denominator;
            CASTLE_CONST int64_t remainder = count % denominator;

            if (denominator <= 0 || whole_seconds < 0 || remainder < 0)
            {
                return false;
            }

            out.tv_sec = static_cast<time_t>(whole_seconds);
            out.tv_nsec = static_cast<long>((remainder * 1000000000LL) / denominator);
            return true;
        }

        return false;
    }
#endif

    bool lock_mutex() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_mutex_lock(&mutex_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_mutex_lock(&mutex_, K_FOREVER) == 0;
#endif
    }

    void unlock_mutex() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        static_cast<void>(pthread_mutex_unlock(&mutex_));
#elif CASTLE_USING_ZEPHYR
        static_cast<void>(k_mutex_unlock(&mutex_));
#endif
    }

    bool signal_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_signal(&condition_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_signal(&condition_) == 0;
#endif
    }

    bool broadcast_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_broadcast(&condition_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_broadcast(&condition_) >= 0;
#endif
    }

    bool wait_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_wait(&condition_, &mutex_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_wait(&condition_, &mutex_, K_FOREVER) == 0;
#endif
    }

    bool wait_condition_until(CASTLE_CONST time_point& due, CASTLE_CONST time_point& now_value) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        static_cast<void>(now_value);
        struct timespec timeout;
        if (!to_timespec(due, timeout)) // LCOV_EXCL_BR_LINE
        {
            return false;
        }
        CASTLE_CONST int wait_result = pthread_cond_timedwait(&condition_, &mutex_, &timeout);
        return (wait_result == 0) || (wait_result == ETIMEDOUT); // LCOV_EXCL_BR_LINE
#elif CASTLE_USING_ZEPHYR
        CASTLE_CONST auto remaining_ns =
            castle::chrono::duration_cast<nanoseconds>(due - now_value).count();
        if (remaining_ns <= 0)
        {
            return true;
        }
        CASTLE_CONST int wait_result = k_condvar_wait(&condition_, &mutex_, K_NSEC(remaining_ns));
        return (wait_result == 0) || (wait_result == -EAGAIN);
#endif
    }

    bool start_thread() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return detail::create_pthread(thread_, stack_size_, &event_handler::thread_entry, this);
#elif CASTLE_USING_ZEPHYR
        thread_id_ = k_thread_create(&thread_,
                                     stack_,
                                     stack_size_,
                                     &event_handler::zephyr_thread_entry,
                                     this,
                                     nullptr,
                                     nullptr,
                                     CASTLE_EVENT_HANDLER_PRIORITY,
                                     0U,
                                     K_NO_WAIT);
        return thread_id_ != nullptr;
#endif
    }

    bool is_current_thread() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_equal(pthread_self(), thread_) != 0;
#elif CASTLE_USING_ZEPHYR
        return k_current_get() == thread_id_;
#endif
    }

    bool join_thread() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_join(thread_, nullptr) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_thread_join(&thread_, K_FOREVER) == 0;
#endif
    }

    bool initialize_synchronization() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        if (pthread_mutex_init(&mutex_, nullptr) != 0) // LCOV_EXCL_BR_LINE
        {
            return false;
        }
        mutex_initialized_ = true;

        pthread_condattr_t attributes;
        if (pthread_condattr_init(&attributes) != 0) // LCOV_EXCL_BR_LINE
        {
            pthread_mutex_destroy(&mutex_);
            mutex_initialized_ = false;
            return false;
        }

        CASTLE_CONST int clock_result =
            pthread_condattr_setclock(&attributes, CLOCK_MONOTONIC);

        if (clock_result != 0 || pthread_cond_init(&condition_, &attributes) != 0) // LCOV_EXCL_BR_LINE
        {
            pthread_condattr_destroy(&attributes);
            pthread_mutex_destroy(&mutex_);
            mutex_initialized_ = false;
            return false;
        }

        pthread_condattr_destroy(&attributes);
        condition_initialized_ = true;
        return true;
#elif CASTLE_USING_ZEPHYR
        if (k_mutex_init(&mutex_) != 0)
        {
            return false;
        }
        mutex_initialized_ = true;
        if (k_condvar_init(&condition_) != 0)
        {
            mutex_initialized_ = false;
            return false;
        }
        condition_initialized_ = true;
        return true;
#endif
    }

    void destroy_synchronization() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        if (condition_initialized_) // LCOV_EXCL_BR_LINE
        {
            pthread_cond_destroy(&condition_);
            condition_initialized_ = false;
        }

        if (mutex_initialized_) // LCOV_EXCL_BR_LINE
        {
            pthread_mutex_destroy(&mutex_);
            mutex_initialized_ = false;
        }
#elif CASTLE_USING_ZEPHYR
        condition_initialized_ = false;
        mutex_initialized_ = false;
#endif
    }

    void initialize_free_slots() CASTLE_NOEXCEPT
    {
        for (size_type i = 0U; i < MaxEventCount; ++i)
        {
            if (!free_queue_.push(static_cast<index_type>(i))) // LCOV_EXCL_BR_LINE
            {
                CASTLE_ASSERT_FAIL(
                    CASTLE_ERROR_GENERIC("event_handler failed to initialize free event queue"));
                return;
            }
        }
    }

    void release_all_slots_locked() CASTLE_NOEXCEPT
    {
        free_queue_.clear();

        for (size_type i = 0U; i < MaxEventCount; ++i)
        {
            slots_[i].task = task_type();
            slots_[i].due = time_point();
            slots_[i].interval_ms = 0U;
            slots_[i].repeat_remaining = 0U;
            slots_[i].repeating = false;
            slots_[i].occupied = false;
            free_queue_.push(static_cast<index_type>(i));
        }
    }

    status_type post_bound(
        task_type&& task,
        uint64_t delay_ms,
        bool repeating,
        uint64_t interval_ms,
        size_type repeat_count = 0U) CASTLE_NOEXCEPT
    {
        if (!task)
        {
            return status_type::invalid_callback;
        }

        if (!mutex_initialized_)
        {
            return status_type::not_configured;
        }

        if (!lock_mutex()) // LCOV_EXCL_BR_LINE
        {
            return status_type::system_call_error;
        }

        if (!running_ || free_queue_.empty() || scheduled_queue_.full()) // LCOV_EXCL_BR_LINE
        {
            unlock_mutex();
            return status_type::full;
        }

        index_type slot = 0U;
        if (!free_queue_.pop(slot)) // LCOV_EXCL_BR_LINE
        {
            unlock_mutex();
            return status_type::system_call_error;
        }

        CASTLE_CONST time_point due = add_ms(now(), delay_ms);

        event_slot& target = slots_[slot];
        target.task = CASTLE_MOVE(task);
        target.due = due;
        target.interval_ms = interval_ms;
        target.repeat_remaining = repeat_count;
        target.repeating = repeating;
        target.occupied = true;

        event_node node;
        node.slot = slot;
        node.due = due;
        node.sequence = sequence_counter_++;

        CASTLE_CONST status_type queue_status = scheduled_queue_.push(node);
        if (queue_status != status_type::ok) // LCOV_EXCL_BR_LINE
        {
            target.task = task_type();
            target.due = time_point();
            target.interval_ms = 0U;
            target.repeat_remaining = 0U;
            target.repeating = false;
            target.occupied = false;
            free_queue_.push(slot);
            unlock_mutex();
            return queue_status;
        }

        CASTLE_CONST bool signaled = signal_condition();
        unlock_mutex();

        return signaled
               ? status_type::ok // LCOV_EXCL_BR_LINE
               : status_type::system_call_error;
    }

#if CASTLE_USING_PTHREAD
    static void* thread_entry(void* arg) CASTLE_NOEXCEPT
    {
#if defined(__linux__)
        detail::scoped_thread_stack_guard stack_guard{};
#endif
        event_handler* handler = static_cast<event_handler*>(arg);
        handler->run_loop();
        return nullptr;
    }
#elif CASTLE_USING_ZEPHYR
    static void zephyr_thread_entry(void* arg1, void* arg2, void* arg3) CASTLE_NOEXCEPT
    {
        static_cast<void>(arg2);
        static_cast<void>(arg3);
        event_handler* handler = static_cast<event_handler*>(arg1);
        handler->run_loop();
    }
#endif

    void run_loop() CASTLE_NOEXCEPT
    {
        while (true)
        {
            if (!lock_mutex()) // LCOV_EXCL_BR_LINE
            {
                return;
            }

            while (running_ && scheduled_queue_.empty())
            {
                if (!wait_condition()) // LCOV_EXCL_BR_LINE
                {
                    running_ = false;
                    unlock_mutex();
                    return;
                }
            }

            if (!running_)
            {
                unlock_mutex();
                return;
            }

            event_node top = scheduled_queue_.top();
            CASTLE_CONST time_point now_value = now();

            if (top.due.time_since_epoch().count() >
                now_value.time_since_epoch().count())
            {
                if (!wait_condition_until(top.due, now_value)) // LCOV_EXCL_BR_LINE
                {
                    running_ = false;
                    unlock_mutex();
                    return;
                }

                unlock_mutex();
                continue;
            }

            scheduled_queue_.pop();
            index_type slot = top.slot;
            event_slot& current = slots_[slot];
            task_type* task = &current.task;
            unlock_mutex();

            // Execute outside the mutex so callbacks can post additional work without deadlocking.
            (*task)();

            if (!lock_mutex()) // LCOV_EXCL_BR_LINE
            {
                return;
            }

            if (!current.occupied) // LCOV_EXCL_BR_LINE
            {
                unlock_mutex();
                continue;
            }

            if (current.repeating && current.repeat_remaining > 1U)
            {
                --current.repeat_remaining;
                current.due = add_ms(current.due, current.interval_ms);

                event_node next;
                next.slot = slot;
                next.due = current.due;
                next.sequence = sequence_counter_++;

                if (scheduled_queue_.push(next) == status_type::ok) // LCOV_EXCL_BR_LINE
                {
                    static_cast<void>(signal_condition());
                    unlock_mutex();
                    continue;
                }
            }

            // A failed requeue drops the repeating event instead of corrupting internal state.
            current.task = task_type();
            current.due = time_point();
            current.interval_ms = 0U;
            current.repeat_remaining = 0U;
            current.repeating = false;
            current.occupied = false;
            free_queue_.push(slot);

            unlock_mutex();
        }
    }

private:
#if CASTLE_USING_PTHREAD
    pthread_t thread_;
#elif CASTLE_USING_ZEPHYR
    struct k_thread thread_{};
    k_tid_t thread_id_ = nullptr;
    alignas(Z_KERNEL_STACK_OBJ_ALIGN) struct z_thread_stack_element stack_[K_KERNEL_STACK_LEN(stack_storage_bytes_)]{};
#endif

    event_slot slots_[MaxEventCount];
    free_queue_type free_queue_;
    scheduled_queue_type scheduled_queue_;

#if CASTLE_USING_PTHREAD
    CASTLE_MUTABLE pthread_mutex_t mutex_;
    pthread_cond_t condition_;
#elif CASTLE_USING_ZEPHYR
    CASTLE_MUTABLE struct k_mutex mutex_{};
    struct k_condvar condition_{};
#endif

    uint64_t sequence_counter_;
    size_type stack_size_;
    bool running_;
    bool initialized_;
    bool thread_created_;
    bool mutex_initialized_;
    bool condition_initialized_;
};

/**
 * @brief Convenience alias specifying capacity and worker stack size while keeping default callback storage.
 */
template <size_type MaxEventCount, size_type StackSize = use_default_stack_size>
using sized_event_handler = event_handler<MaxEventCount,
                                          castle::inplace_storage_reserved,
                                          castle::inplace_alignment_default,
                                          StackSize>;

}
}

#else

#error "castle::events::event_handler requires CASTLE_USING_PTHREAD or CASTLE_USING_ZEPHYR."

#endif
#endif 

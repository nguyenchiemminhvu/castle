// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @brief Fixed-size pthread worker pool with bounded task storage.
 *
 * Use this component when a POSIX target needs a small, pre-sized pool of
 * worker threads that execute void() tasks without Castle-managed heap
 * allocation. All Castle-owned storage is fixed at compile time: worker
 * handles, task slots, and queue state are embedded directly in the object.
 *
 * @note The pool uses pthread synchronization and is available only when
 * CASTLE_USING_PTHREAD is enabled.
 * @warning stop() prevents workers from taking additional queued tasks. Tasks
 * already executing may finish, but tasks still waiting in the queue are left
 * unexecuted.
 *
 * @code
 * #include "castle/events/thread_pool.hpp"
 *
 * int main()
 * {
 *     castle::events::thread_pool<1U, 2U> pool;
 *     volatile int finished = 0;
 *
 *     pool.submit([&finished]() { ++finished; });
 *
 *     while (finished != 1)
 *     {
 *     }
 *
 *     pool.stop();
 *     return 0;
 * }
 * @endcode
 */
#ifndef CASTLE_EVENTS_THREAD_POOL_HPP
#define CASTLE_EVENTS_THREAD_POOL_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/error_handler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/types.hpp"
#include "castle/core/traits.hpp"
#include "castle/dsa/ring_buffer.hpp"
#include "castle/callbacks/function.hpp"

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR

#include "castle/events/detail/thread_stack_config.hpp"
#if CASTLE_USING_PTHREAD
#include <pthread.h>
#if defined(__linux__)
#include "castle/events/detail/thread_stack_registry.hpp"
#endif
#elif CASTLE_USING_ZEPHYR
#include <zephyr/kernel.h>
#endif
#if !defined(CASTLE_THREAD_POOL_PRIORITY)
    #define CASTLE_THREAD_POOL_PRIORITY 8
#endif

namespace castle
{
namespace events
{

/**
 * @brief Bounded worker thread pool (POSIX pthreads or Zephyr kernel threads).
 *
 * @tparam ThreadCount Number of worker threads created during construction.
 * @tparam PendingTaskCount Number of task slots available for submitted work.
 * @tparam StorageSize Inline storage reserved for each submitted callable.
 * @tparam StorageAlignment Alignment of each task slot's inline storage.
 * @tparam StackSize Worker stack size in bytes (`use_default_stack_size` / `0` defers to `default_stack_size()`).
 */
template <size_type ThreadCount
        , size_type PendingTaskCount
        , size_type StorageSize = castle::inplace_storage_reserved
        , size_type StorageAlignment = castle::inplace_alignment_default
        , size_type StackSize = use_default_stack_size>
class thread_pool
{
    static_assert(ThreadCount > 0U, "thread_pool thread count must be non-zero");
    static_assert(PendingTaskCount > 0U, "thread_pool task count must be non-zero");
#if CASTLE_USING_ZEPHYR
    static CASTLE_CONSTEXPR size_type stack_storage_bytes_ =
        (StackSize != 0U) ? StackSize : detail::default_thread_pool_template_stack_size;
    static_assert(stack_storage_bytes_ > 0U, "thread_pool stack size must be non-zero on Zephyr");
#endif
public:
    /** @brief Type of task stored by the pool. */
    using task_type = castle::callbacks::function<void(), StorageSize, StorageAlignment>;

    /**
     * @brief Sets the default worker stack size (in bytes) for `thread_pool` instances (POSIX and Zephyr).
     * @param stack_bytes Stack size in bytes.
     */
    static void set_default_stack_size(size_type stack_bytes) CASTLE_NOEXCEPT
    {
        detail::thread_stack_config::set_thread_pool_default(stack_bytes);
    }

    /**
     * @brief Returns the current default worker stack size (in bytes) for `thread_pool`.
     */
    CASTLE_NODISCARD static size_type default_stack_size() CASTLE_NOEXCEPT
    {
        return detail::thread_stack_config::thread_pool_default();
    }

    /**
     * @brief Construct the pool and start worker threads immediately using `StackSize` (or `default_stack_size()`).
     *
     * @note Construction is best-effort because the type is noexcept. If mutex,
     * condition variable, or thread creation fails, the object remains valid
     * but may report running() == false and reject submissions.
     */
    thread_pool() CASTLE_NOEXCEPT
        : thread_pool(StackSize)
    {
    }

    /**
     * @brief Construct the pool with an explicit worker stack size override (POSIX and Zephyr).
     * @param stack_bytes Requested worker stack size in bytes (`0` falls back to `StackSize` / `default_stack_size()`).
     */
    explicit thread_pool(size_type stack_bytes) CASTLE_NOEXCEPT
#if CASTLE_USING_PTHREAD
        : stack_size_(detail::resolve_pthread_stack_size(
              (stack_bytes != 0U) ? stack_bytes : StackSize,
              default_stack_size()))
#else
        : stack_size_(detail::resolve_zephyr_stack_size(
              (stack_bytes != 0U) ? stack_bytes : StackSize,
              default_stack_size(),
              stack_storage_bytes_))
#endif
        , created_thread_count_(0U)
        , running_(false)
        , stop_requested_(false)
        , mutex_initialized_(false)
        , condition_initialized_(false)
    {
        for (size_type i = 0U; i < PendingTaskCount; ++i)
        {
            if (!free_queue_.push(static_cast<index_type>(i)))
            {
                CASTLE_ASSERT_FAIL(CASTLE_ERROR_GENERIC("thread_pool failed to initialize free task queue"));
                return;
            }
        }

        if (!initialize_synchronization())
        {
            CASTLE_ASSERT_FAIL(CASTLE_ERROR_GENERIC("thread_pool failed to initialize synchronization"));
            return;
        }

        for (size_type i = 0U; i < ThreadCount; ++i)
        {
            if (!start_worker(i))
            {
                shutdown_created_threads();
                return;
            }

            ++created_thread_count_;
        }

        running_ = true;
    }
    /** @brief Copy and move are disabled because worker threads keep the pool address. */
    thread_pool(CASTLE_CONST thread_pool&) CASTLE_DELETE;
    thread_pool& operator=(CASTLE_CONST thread_pool&) CASTLE_DELETE;

    thread_pool(thread_pool&&) CASTLE_DELETE;
    thread_pool& operator=(thread_pool&&) CASTLE_DELETE;

    /**
     * @brief Stop the pool if needed, then release synchronization resources.
     */
    ~thread_pool()
    {
        static_cast<void>(stop());
        destroy_synchronization();
    }

    /**
     * @brief Submit a pre-built task object.
     *
     * @param task Task to move into an available task slot.
     * @return true when the task is accepted, otherwise false.
     *
     * @note A task is rejected when the callback is empty, synchronization is
     * unavailable, stop() has been requested, no free slot exists, the pending
     * queue is full, or a pthread operation fails.
     * @warning Successful submission only means the task was queued. If stop()
     * is called before a worker pops that task, the task may never execute.
     */
    CASTLE_NODISCARD bool submit(task_type&& task) CASTLE_NOEXCEPT
    {
        if (!task || !mutex_initialized_)
        {
            return false;
        }

        if (!lock_mutex())
        {
            return false;
        }

        if (stop_requested_ || free_queue_.empty() || pending_queue_.full())
        {
            unlock_mutex();
            return false;
        }

        index_type task_index = 0U;

        if (!free_queue_.pop(task_index))
        {
            unlock_mutex();
            return false;
        }

        tasks_[task_index] = CASTLE_MOVE(task);

        if (!pending_queue_.push(task_index))
        {
            tasks_[task_index] = task_type();
            free_queue_.push(task_index);
            unlock_mutex();
            return false;
        }

        CASTLE_CONST bool signaled = signal_condition();

        unlock_mutex();

        return signaled;
    }

    /**
     * @brief Submit any callable convertible to task_type.
     *
     * @tparam Callable Callable type invocable as void().
     * @param callable Callable to store by value in the queue.
     * @return true when the task is accepted, otherwise false.
     */
    template <typename Callable>
    CASTLE_NODISCARD bool submit(Callable&& callable) CASTLE_NOEXCEPT
    {
        using callable_type = meta::decay_t<Callable>;

        static_assert(meta::is_same<meta::invoke_result_t<callable_type&>, void>::value,
                      "thread_pool task callable must return void and take no arguments"
        );

        return submit(task_type(CASTLE_FORWARD<Callable>(callable)));
    }

    /**
     * @brief Request shutdown and join every created worker thread.
     *
     * @return true when shutdown signaling and joins succeed, otherwise false.
     *
     * @note New submissions are rejected after stop_requested_ becomes true.
     * @note Workers already executing a task may finish that task before
     * joining completes.
     * @warning Workers exit as soon as they observe stop_requested_, even if
     * pending_queue_ still contains tasks.
     */
    CASTLE_NODISCARD bool stop() CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_)
        {
            return true;
        }

        if (!running_ && created_thread_count_ == 0U)
        {
            return true;
        }

        if (!lock_mutex())
        {
            return false;
        }

        stop_requested_ = true;

        CASTLE_CONST bool broadcast_ok = broadcast_condition();
        unlock_mutex();

        bool join_ok = broadcast_ok;

        for (size_type i = 0U; i < created_thread_count_; ++i)
        {
            join_ok = join_worker(i) && join_ok;
        }

        created_thread_count_ = 0U;
        running_ = false;

        return join_ok;
    }

    /**
     * @brief Report whether the pool is still accepting new work.
     *
     * @return true when initialization succeeded and stop() has not been
     * requested, otherwise false.
     */
    CASTLE_NODISCARD bool running() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_)
        {
            return false;
        }

        if (!lock_mutex())
        {
            return false;
        }

        CASTLE_CONST bool value = running_ && !stop_requested_;
        unlock_mutex();
        return value;
    }

    /**
     * @brief Count tasks still waiting in the pending queue.
     *
     * @return The current queue depth, or zero when synchronization is
     * unavailable.
     *
     * @note Tasks already moved into a worker-local variable are not counted.
     */
    CASTLE_NODISCARD size_type queued() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || !lock_mutex())
        {
            return 0U;
        }

        CASTLE_CONST size_type value = pending_queue_.size();
        unlock_mutex();
        return value;
    }

    /**
     * @brief Count currently free task slots.
     *
     * @return The number of reusable task slots, or zero when synchronization
     * is unavailable.
     *
     * @note A slot returns to the free queue immediately after a worker moves
     * the task into a local variable, before the callable starts running.
     */
    CASTLE_NODISCARD size_type available() CASTLE_CONST CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || !lock_mutex())
        {
            return 0U;
        }

        CASTLE_CONST size_type value = free_queue_.size();
        unlock_mutex();
        return value;
    }

    /**
     * @brief Query the compile-time worker count.
     *
     * @return ThreadCount.
     */
    static CASTLE_CONSTEXPR size_type thread_count() CASTLE_NOEXCEPT
    {
        return ThreadCount;
    }

    /**
     * @brief Query the compile-time task-slot capacity.
     *
     * @return PendingTaskCount.
     */
    static CASTLE_CONSTEXPR size_type task_capacity() CASTLE_NOEXCEPT
    {
        return PendingTaskCount;
    }


    /**
     * @brief Returns the configured worker stack size in bytes (`0` when using OS default on POSIX).
     */
    CASTLE_NODISCARD size_type stack_size() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return stack_size_;
    }
    /**
     * @brief Assigns numbered OS-visible names (`<prefix>0`, `<prefix>1`, ...) to worker threads.
     * @param prefix Null-terminated name prefix.
     */
    void set_thread_names(CASTLE_CONST char* prefix) CASTLE_NOEXCEPT
    {
        if (prefix == nullptr)
        {
            return;
        }
        for (size_type idx = 0U; idx < created_thread_count_; ++idx)
        {
            char short_name[16U] = {};
            size_type pos = 0U;
            for (; (pos < 12U) && (prefix[pos] != '\0'); ++pos)
            {
                short_name[pos] = prefix[pos];
            }
            if (idx >= 10U)
            {
                short_name[pos++] = static_cast<char>('0' + ((idx / 10U) % 10U));
            }
            short_name[pos++] = static_cast<char>('0' + (idx % 10U));
            short_name[pos] = '\0';
#if CASTLE_USING_PTHREAD && defined(__linux__) && defined(_GNU_SOURCE)
            static_cast<void>(pthread_setname_np(threads_[idx], short_name));
#elif CASTLE_USING_ZEPHYR && defined(CONFIG_THREAD_NAME)
            static_cast<void>(k_thread_name_set(&threads_[idx], short_name));
#else
            static_cast<void>(short_name);
#endif
        }
    }

private:
    /**
     * @brief Initialize the synchronization primitives (mutex and condition variable) used by the thread pool.
     * @return True if the synchronization primitives were successfully initialized, false otherwise.
     */
    bool lock_mutex() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_mutex_lock(&queue_mutex_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_mutex_lock(&queue_mutex_, K_FOREVER) == 0;
#endif
    }

    void unlock_mutex() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        static_cast<void>(pthread_mutex_unlock(&queue_mutex_));
#elif CASTLE_USING_ZEPHYR
        static_cast<void>(k_mutex_unlock(&queue_mutex_));
#endif
    }

    bool signal_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_signal(&queue_condition_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_signal(&queue_condition_) == 0;
#endif
    }

    bool broadcast_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_broadcast(&queue_condition_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_broadcast(&queue_condition_) >= 0;
#endif
    }

    bool wait_condition() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_cond_wait(&queue_condition_, &queue_mutex_) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_condvar_wait(&queue_condition_, &queue_mutex_, K_FOREVER) == 0;
#endif
    }

    bool start_worker(size_type index) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return detail::create_pthread(threads_[index], stack_size_, &thread_pool::worker_entry, this);
#elif CASTLE_USING_ZEPHYR
        return k_thread_create(&threads_[index],
                               stacks_[index],
                               stack_size_,
                               &thread_pool::zephyr_worker_entry,
                               this,
                               nullptr,
                               nullptr,
                               CASTLE_THREAD_POOL_PRIORITY,
                               0U,
                               K_NO_WAIT) != nullptr;
#endif
    }

    bool join_worker(size_type index) CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        return pthread_join(threads_[index], nullptr) == 0;
#elif CASTLE_USING_ZEPHYR
        return k_thread_join(&threads_[index], K_FOREVER) == 0;
#endif
    }

    CASTLE_NODISCARD bool initialize_synchronization() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_PTHREAD
        if (pthread_mutex_init(&queue_mutex_, nullptr) != 0)
        {
            return false;
        }

        mutex_initialized_ = true;

        if (pthread_cond_init(&queue_condition_, nullptr) != 0)
        {
            pthread_mutex_destroy(&queue_mutex_);
            mutex_initialized_ = false;
            return false;
        }

        condition_initialized_ = true;
        return true;
#elif CASTLE_USING_ZEPHYR
        if (k_mutex_init(&queue_mutex_) != 0)
        {
            return false;
        }
        mutex_initialized_ = true;
        if (k_condvar_init(&queue_condition_) != 0)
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
        if (condition_initialized_)
        {
            pthread_cond_destroy(&queue_condition_);
            condition_initialized_ = false;
        }

        if (mutex_initialized_)
        {
            pthread_mutex_destroy(&queue_mutex_);
            mutex_initialized_ = false;
        }
#elif CASTLE_USING_ZEPHYR
        condition_initialized_ = false;
        mutex_initialized_ = false;
#endif
    }

    void shutdown_created_threads() CASTLE_NOEXCEPT
    {
        if (!mutex_initialized_ || created_thread_count_ == 0U)
        {
            return;
        }

        if (lock_mutex())
        {
            stop_requested_ = true;
            static_cast<void>(broadcast_condition());
            unlock_mutex();
        }

        for (size_type i = 0U; i < created_thread_count_; ++i)
        {
            static_cast<void>(join_worker(i));
        }

        created_thread_count_ = 0U;
        running_ = false;

        destroy_synchronization();
    }

#if CASTLE_USING_PTHREAD
    static void* worker_entry(void* arg) CASTLE_NOEXCEPT
    {
#if defined(__linux__)
        detail::scoped_thread_stack_guard stack_guard{};
#endif
        thread_pool* pool = static_cast<thread_pool*>(arg);
        pool->worker_loop();
        return nullptr;
    }
#elif CASTLE_USING_ZEPHYR
    static void zephyr_worker_entry(void* arg1, void* arg2, void* arg3) CASTLE_NOEXCEPT
    {
        static_cast<void>(arg2);
        static_cast<void>(arg3);
        thread_pool* pool = static_cast<thread_pool*>(arg1);
        pool->worker_loop();
    }
#endif

    void worker_loop() CASTLE_NOEXCEPT
    {
        while (true)
        {
            if (!lock_mutex())
            {
                return;
            }

            while (pending_queue_.empty() && !stop_requested_)
            {
                if (!wait_condition())
                {
                    unlock_mutex();
                    return;
                }
            }

            if (stop_requested_)
            {
                unlock_mutex();
                return;
            }

            if (pending_queue_.empty())
            {
                unlock_mutex();
                return;
            }

            index_type task_index = 0U;
            pending_queue_.pop(task_index);

            task_type task = CASTLE_MOVE(tasks_[task_index]);

            // Recycle the slot before running user code so queue capacity is
            // bounded only by pending tasks, not by tasks currently executing.
            free_queue_.push(task_index);

            unlock_mutex();

            // Run outside the mutex so one task cannot block queue progress.
            task();
        }
    }

    /** @brief Compact storage type for task slot indices. */
    using index_type = meta::smallest_uint_t<PendingTaskCount>;

    /** @brief Compact storage type for the created worker thread count. */
    using thread_count_type = meta::smallest_uint_t<ThreadCount>;

#if CASTLE_USING_PTHREAD
    pthread_t threads_[ThreadCount];
#elif CASTLE_USING_ZEPHYR
    struct k_thread threads_[ThreadCount]{};
    alignas(Z_KERNEL_STACK_OBJ_ALIGN) struct z_thread_stack_element stacks_[ThreadCount][K_KERNEL_STACK_LEN(stack_storage_bytes_)]{};
#endif
    task_type tasks_[PendingTaskCount];
    castle::dsa::ring_buffer<index_type, PendingTaskCount> pending_queue_;
    castle::dsa::ring_buffer<index_type, PendingTaskCount> free_queue_;
#if CASTLE_USING_PTHREAD
    CASTLE_MUTABLE pthread_mutex_t queue_mutex_;
    pthread_cond_t queue_condition_;
#elif CASTLE_USING_ZEPHYR
    CASTLE_MUTABLE struct k_mutex queue_mutex_{};
    struct k_condvar queue_condition_{};
#endif
    size_type stack_size_;
    thread_count_type created_thread_count_;

    bool running_;
    bool stop_requested_;
    bool mutex_initialized_;
    bool condition_initialized_;
};

/**
 * @brief Convenience alias specifying thread count, task capacity, and worker stack size.
 */
template <size_type ThreadCount,
          size_type PendingTaskCount,
          size_type StackSize = use_default_stack_size>
using sized_thread_pool = thread_pool<ThreadCount,
                                      PendingTaskCount,
                                      castle::inplace_storage_reserved,
                                      castle::inplace_alignment_default,
                                      StackSize>;

} // namespace events
} // namespace castle

#else

#error "castle::thread_pool requires CASTLE_USING_PTHREAD or CASTLE_USING_ZEPHYR."

#endif // CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
#endif // CASTLE_EVENTS_THREAD_POOL_HPP

// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file perf_monitor.hpp
 * @brief Asynchronous self-process CPU and memory monitor backed by `event_handler` and `data_slot`.
 *
 * Owns one dedicated `castle::events::event_handler` worker thread, one stateful platform sampler,
 * embedded scratch summaries (kept off small RTOS worker stacks), and two wait-free
 * `castle_ext::data::data_slot` cells (`cpu_summary` + `memory_summary`).
 *
 * Sampling requests are coalesced atomically (`request_sample()`), so periodic tick callers can
 * trigger updates at any rate without overflowing the worker queue or blocking real-time threads.
 */
#ifndef CASTLE_EXT_PERF_PERF_MONITOR_HPP
#define CASTLE_EXT_PERF_PERF_MONITOR_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/data/data_slot.hpp"
#include "castle_ext/perf/types.hpp"

#if CASTLE_USING_ZEPHYR
    #include "castle_ext/perf/zephyr_perf.hpp"
#else
    #include "castle_ext/perf/linux_perf.hpp"
#endif

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR

namespace castle
{
namespace perf
{

/**
 * @brief Asynchronous background monitor for self-process CPU load, heap, and per-thread stacks.
 *
 * @tparam MaxThreads Maximum number of threads reported per snapshot.
 * @tparam MaxCores Maximum number of CPU cores reported per snapshot.
 * @tparam NameCapacity Maximum thread-name characters stored per entry.
 * @tparam MaxReaders Concurrent wait-free readers supported per `data_slot`.
 * @tparam EventQueueCapacity Event-slot capacity of the internal `event_handler`.
 * @tparam StackSize Worker stack size in bytes (`0` defers to `event_handler::default_stack_size()`).
 */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity,
          castle::size_type MaxReaders = 2U,
          castle::size_type EventQueueCapacity = 4U,
          castle::size_type StackSize = castle::events::use_default_stack_size>
class basic_perf_monitor CASTLE_FINAL
{
    static_assert(MaxThreads > 0U, "basic_perf_monitor requires MaxThreads > 0");
    static_assert(MaxCores > 0U, "basic_perf_monitor requires MaxCores > 0");
    static_assert(MaxReaders > 0U, "basic_perf_monitor requires MaxReaders > 0");
    static_assert(EventQueueCapacity > 0U, "basic_perf_monitor requires EventQueueCapacity > 0");

public:
    using cpu_summary_type = basic_cpu_summary<MaxThreads, MaxCores, NameCapacity>;
    using memory_summary_type = basic_memory_summary<MaxThreads, NameCapacity>;
#if CASTLE_USING_ZEPHYR
    using sampler_type = zephyr_sampler<MaxThreads, MaxCores, NameCapacity>;
#else
    using sampler_type = linux_sampler<MaxThreads, MaxCores, NameCapacity>;
#endif

    basic_perf_monitor() CASTLE_NOEXCEPT CASTLE_DEFAULT;

    /** @brief Constructs the monitor with an explicit worker stack size override (POSIX). */
    explicit basic_perf_monitor(castle::size_type stack_bytes) CASTLE_NOEXCEPT
        : worker_(stack_bytes)
    {
    }
    basic_perf_monitor(CASTLE_CONST basic_perf_monitor&) CASTLE_DELETE;
    basic_perf_monitor& operator=(CASTLE_CONST basic_perf_monitor&) CASTLE_DELETE;
    basic_perf_monitor(basic_perf_monitor&&) CASTLE_DELETE;
    basic_perf_monitor& operator=(basic_perf_monitor&&) CASTLE_DELETE;

    ~basic_perf_monitor()
    {
        static_cast<void>(shutdown());
    }

    /** @brief Reports whether the internal monitor thread initialized successfully. */
    CASTLE_NODISCARD bool initialized() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return worker_.initialized();
    }

    /** @brief Assigns an OS-visible name to the internal monitor thread. */
    void set_thread_name(CASTLE_CONST char* name) CASTLE_NOEXCEPT
    {
        worker_.set_thread_name(name);
    }

    /**
     * @brief Schedules a coalesced CPU + memory sample on the monitor thread (non-blocking).
     * @return `status::ok` when scheduled or when a sample is already pending in the queue.
     */
    castle::status request_sample() CASTLE_NOEXCEPT
    {
        if (sample_posted_.exchange(true, castle::memory_order_acq_rel))
        {
            return castle::status::ok;
        }
        CASTLE_CONST castle::status posted = worker_.post_event([this]() CASTLE_NOEXCEPT
        {
            run_sample();
        });
        if (posted != castle::status::ok)
        {
            sample_posted_.store(false, castle::memory_order_release);
        }
        return posted;
    }

    /** @brief Asynchronously resets CPU window baselines and peak heap watermark on the monitor thread. */
    castle::status request_reset() CASTLE_NOEXCEPT
    {
        return worker_.post_event([this]() CASTLE_NOEXCEPT
        {
            sampler_.reset();
        });
    }

    /** @brief Asynchronously resets baselines and immediately captures a fresh baseline sample. */
    castle::status request_reset_and_sample() CASTLE_NOEXCEPT
    {
        return worker_.post_event([this]() CASTLE_NOEXCEPT
        {
            sampler_.reset();
            run_sample();
        });
    }

    /** @brief Stops and joins the internal monitor thread. */
    castle::status shutdown() CASTLE_NOEXCEPT
    {
        return worker_.shutdown();
    }

    /** @brief Wait-free zero-copy snapshot of the latest published `cpu_summary`. */
    CASTLE_NODISCARD castle_ext::data::snapshot<cpu_summary_type> cpu_snapshot() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return cpu_slot_.get_snapshot();
    }

    /** @brief Wait-free zero-copy snapshot of the latest published `memory_summary`. */
    CASTLE_NODISCARD castle_ext::data::snapshot<memory_summary_type> memory_snapshot() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return memory_slot_.get_snapshot();
    }

private:
    using worker_type = castle::events::event_handler<EventQueueCapacity,
                                                      castle::inplace_storage_reserved,
                                                      castle::inplace_alignment_default,
                                                      StackSize>;

    void run_sample() CASTLE_NOEXCEPT
    {
        sample_posted_.store(false, castle::memory_order_release);
        if (sampler_.sample(cpu_scratch_, memory_scratch_) == castle::status::ok) // LCOV_EXCL_BR_LINE
        {
            static_cast<void>(cpu_slot_.publish(cpu_scratch_));
            static_cast<void>(memory_slot_.publish(memory_scratch_));
        }
    }

    worker_type worker_{};
    sampler_type sampler_{};
    cpu_summary_type cpu_scratch_{};
    memory_summary_type memory_scratch_{};
    castle_ext::data::data_slot<cpu_summary_type, MaxReaders> cpu_slot_{};
    castle_ext::data::data_slot<memory_summary_type, MaxReaders> memory_slot_{};
    castle::atomic<bool> sample_posted_{false};
};

using perf_monitor = basic_perf_monitor<>;

} // namespace perf
} // namespace castle

#endif // CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR

#endif // CASTLE_EXT_PERF_PERF_MONITOR_HPP

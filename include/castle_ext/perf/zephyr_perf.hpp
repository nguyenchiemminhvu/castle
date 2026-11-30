// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file zephyr_perf.hpp
 * @brief Allocation-free Zephyr RTOS kernel CPU, system heap, and per-thread stack sampler.
 *
 * Uses `cpu_load_metric_get` (`CONFIG_CPU_LOAD_METRIC`), `k_thread_runtime_stats_all_get` /
 * `k_thread_runtime_stats_get` (`CONFIG_THREAD_RUNTIME_STATS`), `k_thread_foreach_unlocked`
 * (`CONFIG_THREAD_MONITOR`), `k_thread_stack_space_get` (`CONFIG_THREAD_STACK_INFO`), and
 * `sys_heap_runtime_stats_get` (`CONFIG_SYS_HEAP_RUNTIME_STATS`) without dynamic allocation.
 */
#ifndef CASTLE_EXT_PERF_ZEPHYR_PERF_HPP
#define CASTLE_EXT_PERF_ZEPHYR_PERF_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/core/types.hpp"
#include "castle_ext/perf/types.hpp"

#include <stdint.h>

#if CASTLE_USING_ZEPHYR
    #include "castle/dsa/string.hpp"
    #include "castle/dsa/vector.hpp"
    #include "castle/math/clamp.hpp"
    #include "castle/utility/bit_cast.hpp"

    #include <zephyr/kernel.h>
    #include <zephyr/sys/sys_heap.h>
    #if defined(CONFIG_CPU_LOAD_METRIC)
        #include <zephyr/sys/cpu_load.h>
    #endif
    #if defined(K_HEAP_MEM_POOL_SIZE) && (K_HEAP_MEM_POOL_SIZE > 0)
extern "C"
{
extern struct k_heap _system_heap;
}
    #endif
#endif

namespace castle
{
namespace perf
{

/** @brief True when this build targets Zephyr RTOS kernel telemetry APIs. */
static CASTLE_CONSTEXPR bool zephyr_perf_available = (CASTLE_USING_ZEPHYR != 0);

#if CASTLE_USING_ZEPHYR

namespace detail
{

template <castle::size_type MaxThreads, castle::size_type NameCapacity>
struct zephyr_walk_ctx
{
    castle::dsa::vector<basic_thread_cpu_stat<NameCapacity>, MaxThreads>* cpu_out;
    castle::dsa::vector<basic_thread_stack_stat<NameCapacity>, MaxThreads>* stack_out;
    uint64_t* stack_used_sum;
    uint64_t* stack_total_sum;
};

template <castle::size_type NameCapacity>
CASTLE_INLINE void populate_zephyr_thread_name(k_tid_t tid,
                                               castle::dsa::string<NameCapacity>& out) CASTLE_NOEXCEPT
{
    #if defined(CONFIG_THREAD_NAME)
    CASTLE_CONST char* tname = k_thread_name_get(tid);
    if ((tname != nullptr) && (tname[0U] != '\0'))
    {
        static_cast<void>(out.assign(tname));
        return;
    }
    static_cast<void>(out.assign("unnamed"));
    #else
    static_cast<void>(tid);
    static_cast<void>(out.assign("k_thread"));
    #endif
}

#if defined(CONFIG_THREAD_MONITOR)
template <castle::size_type MaxThreads, castle::size_type NameCapacity>
CASTLE_INLINE void collect_zephyr_thread_cb(CASTLE_CONST struct k_thread* thread,
                                            void* user_data) CASTLE_NOEXCEPT
{
    using walk_type = zephyr_walk_ctx<MaxThreads, NameCapacity>;
    walk_type* ctx = static_cast<walk_type*>(user_data);
    if ((ctx == nullptr) || (thread == nullptr))
    {
        return;
    }
    CASTLE_CONST k_tid_t tid = castle::bit_cast<k_tid_t>(thread);
    CASTLE_CONST uint32_t id32 = static_cast<uint32_t>(castle::bit_cast<uintptr_t>(thread) & 0xFFFFFFFFULL);

    #if defined(CONFIG_THREAD_RUNTIME_STATS)
    if ((ctx->cpu_out != nullptr) && (ctx->cpu_out->size() < MaxThreads))
    {
        k_thread_runtime_stats_t stats{};
        if (k_thread_runtime_stats_get(tid, &stats) == 0)
        {
            basic_thread_cpu_stat<NameCapacity> entry{};
            entry.thread_id = id32;
            entry.priority = static_cast<int16_t>(k_thread_priority_get(tid));
        #if defined(CONFIG_SMP)
            entry.cpu_core = static_cast<int16_t>(thread->base.cpu);
        #else
            entry.cpu_core = 0;
        #endif
            entry.execution_units = stats.execution_cycles;
            populate_zephyr_thread_name(tid, entry.name);
            static_cast<void>(ctx->cpu_out->push_back(entry));
        }
    }
    #endif

    #if defined(CONFIG_INIT_STACKS) && defined(CONFIG_THREAD_STACK_INFO) && !defined(CONFIG_NO_UNUSED_STACK_INSPECTION)
    if ((ctx->stack_out != nullptr) && (ctx->stack_out->size() < MaxThreads))
    {
        size_t unused = 0U;
        if (k_thread_stack_space_get(thread, &unused) == 0)
        {
            CASTLE_CONST size_t total = thread->stack_info.size;
            CASTLE_CONST size_t used = (total >= unused) ? (total - unused) : 0U;
            basic_thread_stack_stat<NameCapacity> stack_entry{};
            stack_entry.thread_id = id32;
            populate_zephyr_thread_name(tid, stack_entry.name);
            stack_entry.used_bytes = static_cast<uint64_t>(used);
            stack_entry.total_bytes = static_cast<uint64_t>(total);
            stack_entry.free_bytes = static_cast<uint64_t>(unused);
            if (total > 0U)
            {
                stack_entry.usage_percent = castle::math::clamp(
                    static_cast<float>((static_cast<double>(used) * 100.0) / static_cast<double>(total)),
                    0.0F,
                    100.0F);
            }
            if (ctx->stack_used_sum != nullptr)
            {
                *ctx->stack_used_sum += stack_entry.used_bytes;
            }
            if (ctx->stack_total_sum != nullptr)
            {
                *ctx->stack_total_sum += stack_entry.total_bytes;
            }
            static_cast<void>(ctx->stack_out->push_back(stack_entry));
        }
    }
    #endif
}
#endif // CONFIG_THREAD_MONITOR

CASTLE_INLINE void sample_zephyr_heap(heap_stat& out) CASTLE_NOEXCEPT
{
    #if defined(CONFIG_SYS_HEAP_RUNTIME_STATS) && defined(K_HEAP_MEM_POOL_SIZE) && (K_HEAP_MEM_POOL_SIZE > 0)
    struct sys_memory_stats hstats{};
    if (sys_heap_runtime_stats_get(&_system_heap.heap, &hstats) == 0)
    {
        out.available = true;
        out.allocated_bytes = static_cast<uint64_t>(hstats.allocated_bytes);
        out.free_bytes = static_cast<uint64_t>(hstats.free_bytes);
        out.max_allocated_bytes = static_cast<uint64_t>(hstats.max_allocated_bytes);
    }
    #else
    static_cast<void>(out);
    #endif
}

} // namespace detail

#endif // CASTLE_USING_ZEPHYR

/**
 * @brief Stateful, zero-thread Zephyr RTOS CPU and memory sampler.
 *
 * Keeps thread cycle baselines embedded in the sampler object so small RTOS worker stacks are
 * never burdened with scratch arrays.
 */
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
class zephyr_sampler
{
    static_assert(MaxThreads > 0U, "zephyr_sampler requires MaxThreads > 0");
    static_assert(MaxCores > 0U, "zephyr_sampler requires MaxCores > 0");

public:
    using cpu_summary_type = basic_cpu_summary<MaxThreads, MaxCores, NameCapacity>;
    using memory_summary_type = basic_memory_summary<MaxThreads, NameCapacity>;
    using sample_type = basic_perf_sample<MaxThreads, MaxCores, NameCapacity>;
    using thread_cpu_stat_type = basic_thread_cpu_stat<NameCapacity>;

    zephyr_sampler() CASTLE_NOEXCEPT CASTLE_DEFAULT;
    ~zephyr_sampler() CASTLE_NOEXCEPT CASTLE_DEFAULT;

    zephyr_sampler(CASTLE_CONST zephyr_sampler&) CASTLE_DELETE;
    zephyr_sampler& operator=(CASTLE_CONST zephyr_sampler&) CASTLE_DELETE;
    zephyr_sampler(zephyr_sampler&&) CASTLE_DELETE;
    zephyr_sampler& operator=(zephyr_sampler&&) CASTLE_DELETE;
    /** @brief Clears CPU cycle baselines and resets the Zephyr system heap high-water mark. */
    void reset() CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR
        cpu_baseline_valid_ = false;
        prev_threads_.clear();
        prev_all_cycles_ = 0U;
    #if defined(CONFIG_SYS_HEAP_RUNTIME_STATS) && defined(K_HEAP_MEM_POOL_SIZE) && (K_HEAP_MEM_POOL_SIZE > 0)
        static_cast<void>(sys_heap_runtime_stats_reset_max(&_system_heap.heap));
    #endif
#endif
    }

    /** @brief True after at least one CPU baseline sample has been recorded since construction or `reset()`. */
    CASTLE_NODISCARD bool baseline_ready() CASTLE_CONST CASTLE_NOEXCEPT
    {
#if CASTLE_USING_ZEPHYR
        return cpu_baseline_valid_;
#else
        return false;
#endif
    }

    /** @brief Samples Zephyr CPU load, thread runtime cycles, heap, and thread stacks in one kernel walk. */
    castle::status sample(cpu_summary_type& cpu_out, memory_summary_type& memory_out) CASTLE_NOEXCEPT
    {
        CASTLE_CONST castle::chrono::milliseconds now = detail::monotonic_now_ms();
        detail::clear_cpu_summary(cpu_out, now);
        detail::clear_memory_summary(memory_out, now);

#if CASTLE_USING_ZEPHYR
    #if defined(CONFIG_THREAD_MONITOR)
        detail::zephyr_walk_ctx<MaxThreads, NameCapacity> walk{
            &cpu_out.threads,
            &memory_out.stacks,
            &memory_out.stack_used_bytes,
            &memory_out.stack_total_bytes};
        k_thread_foreach_unlocked(&detail::collect_zephyr_thread_cb<MaxThreads, NameCapacity>, &walk);
    #endif
        finalize_cpu_window(cpu_out);
        detail::sample_zephyr_heap(memory_out.heap);
        detail::sort_threads_by_usage(cpu_out.threads);
        detail::sort_stacks_by_usage(memory_out.stacks);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

    /** @brief Samples Zephyr CPU and memory into a combined `basic_perf_sample`. */
    castle::status sample(sample_type& out) CASTLE_NOEXCEPT
    {
        return sample(out.cpu, out.memory);
    }

    /** @brief Samples Zephyr CPU load and per-thread execution cycles without touching memory stats. */
    castle::status sample_cpu(cpu_summary_type& cpu_out) CASTLE_NOEXCEPT
    {
        detail::clear_cpu_summary(cpu_out, detail::monotonic_now_ms());
#if CASTLE_USING_ZEPHYR
    #if defined(CONFIG_THREAD_MONITOR)
        detail::zephyr_walk_ctx<MaxThreads, NameCapacity> walk{
            &cpu_out.threads,
            nullptr,
            nullptr,
            nullptr};
        k_thread_foreach_unlocked(&detail::collect_zephyr_thread_cb<MaxThreads, NameCapacity>, &walk);
    #endif
        finalize_cpu_window(cpu_out);
        detail::sort_threads_by_usage(cpu_out.threads);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

    /** @brief Samples Zephyr system heap and per-thread stack watermarks without advancing CPU baselines. */
    castle::status sample_memory(memory_summary_type& memory_out) CASTLE_NOEXCEPT
    {
        detail::clear_memory_summary(memory_out, detail::monotonic_now_ms());
#if CASTLE_USING_ZEPHYR
    #if defined(CONFIG_THREAD_MONITOR)
        detail::zephyr_walk_ctx<MaxThreads, NameCapacity> walk{
            nullptr,
            &memory_out.stacks,
            &memory_out.stack_used_bytes,
            &memory_out.stack_total_bytes};
        k_thread_foreach_unlocked(&detail::collect_zephyr_thread_cb<MaxThreads, NameCapacity>, &walk);
    #endif
        detail::sample_zephyr_heap(memory_out.heap);
        detail::sort_stacks_by_usage(memory_out.stacks);
        return castle::status::ok;
#else
        return castle::status::unsupported;
#endif
    }

private:
#if CASTLE_USING_ZEPHYR
    void finalize_cpu_window(cpu_summary_type& summary) CASTLE_NOEXCEPT
    {
    #if defined(CONFIG_MP_MAX_NUM_CPUS) && (CONFIG_MP_MAX_NUM_CPUS > 0)
        summary.online_cores = static_cast<uint32_t>(CONFIG_MP_MAX_NUM_CPUS);
    #else
        summary.online_cores = 1U;
    #endif

        uint64_t all_cycles = 0U;
    #if defined(CONFIG_THREAD_RUNTIME_STATS)
        k_thread_runtime_stats_t total_stats{};
        if (k_thread_runtime_stats_all_get(&total_stats) == 0)
        {
            all_cycles = total_stats.execution_cycles;
        }
    #endif
        summary.total_execution_units = all_cycles;

        CASTLE_CONST uint64_t window_total =
            (cpu_baseline_valid_ && (all_cycles >= prev_all_cycles_)) ? (all_cycles - prev_all_cycles_) : all_cycles;

    #if defined(CONFIG_CPU_LOAD_METRIC)
        CASTLE_CONST uint32_t core_limit =
            (summary.online_cores < MaxCores) ? summary.online_cores : static_cast<uint32_t>(MaxCores);
        double load_sum = 0.0;
        uint32_t valid_cores = 0U;
        for (uint32_t core_idx = 0U; core_idx < core_limit; ++core_idx)
        {
            CASTLE_CONST int load = cpu_load_metric_get(static_cast<int>(core_idx));
            if (load >= 0)
            {
                CASTLE_CONST float clamped = castle::math::clamp(static_cast<float>(load), 0.0F, 100.0F);
                summary.core_usage_percent[core_idx] = clamped;
                load_sum += static_cast<double>(clamped);
                ++valid_cores;
            }
        }
        if (valid_cores > 0U)
        {
            summary.system_usage_percent =
                castle::math::clamp(static_cast<float>(load_sum / static_cast<double>(valid_cores)), 0.0F, 100.0F);
        }
    #endif

        next_prev_scratch_.clear();
        for (castle::size_type i = 0U; i < summary.threads.size(); ++i)
        {
            thread_cpu_stat_type& thr = summary.threads[i];
            bool found = false;
            CASTLE_CONST uint64_t prev_units = detail::lookup_prev_thread(prev_threads_, thr.thread_id, found);
            thr.window_units = (cpu_baseline_valid_ && found && (thr.execution_units >= prev_units))
                             ? (thr.execution_units - prev_units)
                             : thr.execution_units;
            if (window_total > 0U)
            {
                thr.usage_percent = castle::math::clamp(
                    static_cast<float>((static_cast<double>(thr.window_units) * 100.0)
                                       / static_cast<double>(window_total)),
                    0.0F,
                    100.0F);
            }
            detail::prev_thread_entry saved{};
            saved.thread_id = thr.thread_id;
            saved.execution_units = thr.execution_units;
            static_cast<void>(next_prev_scratch_.push_back(saved));
        }
        prev_threads_ = next_prev_scratch_;
        prev_all_cycles_ = all_cycles;
        cpu_baseline_valid_ = true;
    }

    castle::dsa::vector<detail::prev_thread_entry, MaxThreads> prev_threads_{};
    castle::dsa::vector<detail::prev_thread_entry, MaxThreads> next_prev_scratch_{};
    uint64_t prev_all_cycles_ = 0U;
    bool cpu_baseline_valid_ = false;
#endif
};

} // namespace perf
} // namespace castle

#endif // CASTLE_EXT_PERF_ZEPHYR_PERF_HPP

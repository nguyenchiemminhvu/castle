// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file perf.hpp
 * @brief Umbrella header for CASTLE's allocation-free self-process CPU and memory telemetry.
 *
 * Includes platform-neutral telemetry structures (`types.hpp`), selects the active platform
 * sampler (`linux_sampler` on POSIX/Linux or `zephyr_sampler` on Zephyr RTOS) at compile time,
 * and exposes `basic_perf_monitor` / `perf_monitor` when worker threads are enabled.
 *
 * @code
 * #include "castle_ext/perf/perf.hpp"
 *
 * // Synchronous / polled sampling:
 * castle::perf::sampler sampler;
 * castle::perf::perf_sample snap;
 * sampler.sample(snap);
 *
 * // Asynchronous background monitor with wait-free snapshots:
 * castle::perf::perf_monitor monitor;
 * monitor.set_thread_name("perf_mon");
 * monitor.request_sample();
 * auto cpu = monitor.cpu_snapshot();
 * auto mem = monitor.memory_snapshot();
 * @endcode
 */
#ifndef CASTLE_EXT_PERF_PERF_HPP
#define CASTLE_EXT_PERF_PERF_HPP

#include "castle/core/config.hpp"
#include "castle_ext/perf/types.hpp" // IWYU pragma: export

#if CASTLE_USING_ZEPHYR
    #include "castle_ext/perf/zephyr_perf.hpp" // IWYU pragma: export
#else
    #include "castle_ext/perf/linux_perf.hpp" // IWYU pragma: export
#endif

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
    #include "castle_ext/perf/perf_monitor.hpp" // IWYU pragma: export
#endif

namespace castle
{
namespace perf
{

#if CASTLE_USING_ZEPHYR
static CASTLE_CONSTEXPR bool perf_available = zephyr_perf_available;

template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
using basic_sampler = zephyr_sampler<MaxThreads, MaxCores, NameCapacity>;
#else
static CASTLE_CONSTEXPR bool perf_available = linux_perf_available;

template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity>
using basic_sampler = linux_sampler<MaxThreads, MaxCores, NameCapacity>;
#endif

using sampler = basic_sampler<>;

} // namespace perf
} // namespace castle

#endif // CASTLE_EXT_PERF_PERF_HPP

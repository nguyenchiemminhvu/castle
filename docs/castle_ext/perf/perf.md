# Perf Umbrella

## Overview
`castle_ext/perf/perf.hpp` is the single-include umbrella header for CASTLE's allocation-free self-process CPU load, heap, and per-thread stack telemetry. It exports the platform-neutral telemetry records (`types.hpp`), selects the active platform sampler at compile time (`zephyr_sampler` on Zephyr RTOS or `linux_sampler` on Embedded Linux / POSIX), and exposes `basic_perf_monitor` / `perf_monitor` when worker threads are enabled.

| Condition | Included Backend | `basic_sampler` Alias | `perf_available` |
|---|---|---|---|
| `CASTLE_USING_ZEPHYR` | `zephyr_perf.hpp` | `zephyr_sampler<...>` | `zephyr_perf_available` |
| Otherwise (Linux / POSIX / host) | `linux_perf.hpp` | `linux_sampler<...>` | `linux_perf_available` |
| `CASTLE_USING_PTHREAD \|\| CASTLE_USING_ZEPHYR` | `perf_monitor.hpp` | Provides `basic_perf_monitor` / `perf_monitor` | — |

## Header
`#include "castle_ext/perf/perf.hpp"`

## Dependencies
- [`castle/core/config.hpp`](../../castle/core/config.md)
- [`types.md`](types.md)
- [`linux_perf.md`](linux_perf.md) (non-Zephyr targets)
- [`zephyr_perf.md`](zephyr_perf.md) (Zephyr targets)
- [`perf_monitor.md`](perf_monitor.md) (when `CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR`)

## Public API
All public symbols reside in namespace `castle::perf`.

| API | Description |
|---|---|
| `perf_available` | Compile-time `bool` indicating whether the active platform telemetry backend is supported. |
| `basic_sampler<MaxThreads = default_max_threads, MaxCores = default_max_cores, NameCapacity = default_thread_name_capacity>` | Alias to `zephyr_sampler` on Zephyr or `linux_sampler` on non-Zephyr targets. |
| `sampler` | Alias for `basic_sampler<>`. |
| `basic_perf_monitor`, `perf_monitor` | Re-exported from [`perf_monitor.md`](perf_monitor.md) when `CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR` is enabled. |
| `basic_cpu_summary`, `cpu_summary`, `basic_memory_summary`, `memory_summary`, `basic_perf_sample`, `perf_sample`, `heap_stat`, `basic_thread_cpu_stat`, `thread_cpu_stat`, `basic_thread_stack_stat`, `thread_stack_stat`, `append_byte_size` | Re-exported from [`types.md`](types.md). |

## Usage Example
```cpp
#include "castle_ext/perf/perf.hpp"
#include <assert.h>

int main()
{
    castle::perf::sampler sampler;
    castle::perf::perf_sample snap{};

    if (castle::perf::perf_available)
    {
        assert(sampler.sample(snap) == castle::status::ok);
        assert(sampler.baseline_ready());
    }
    return 0;
}
```
See [`samples/castle_ext/perf/perf.cpp`](../../../samples/castle_ext/perf/perf.cpp) for a standalone sample.

## Constraints & Notes
- Include `perf.hpp` in portable application services that run across Embedded Linux and Zephyr RTOS.
- On single-threaded builds (`CASTLE_USING_PTHREAD == 0` and `CASTLE_USING_ZEPHYR == 0`), synchronous polling via `castle::perf::sampler` remains available while `perf_monitor` is omitted.
- No heap allocation, exceptions, RTTI, virtual functions, or STL headers are used.

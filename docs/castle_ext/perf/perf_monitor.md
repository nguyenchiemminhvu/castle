# Perf Monitor

## Overview
`castle::perf::basic_perf_monitor` (`castle::perf::perf_monitor`) is an asynchronous background self-process CPU and memory monitor. It pairs a dedicated [`castle::events::event_handler`](../../castle/events/event_handler.md) worker thread and embedded platform sampler with two wait-free [`castle_ext::data::data_slot`](../data/data_slot.md) cells (`cpu_summary` and `memory_summary`).

Real-time or periodic tick threads trigger sampling via `request_sample()`, which atomically coalesces overlapping requests so callers never block on `/proc` reads or RTOS thread walks and never overflow the worker event queue. Any thread can read the latest published CPU or memory summary without copying or locking via `cpu_snapshot()` and `memory_snapshot()`.

## Header
`#include "castle_ext/perf/perf_monitor.hpp"`

## Dependencies
- [`castle/core/compiler.hpp`](../../castle/core/compiler.md)
- [`castle/core/config.hpp`](../../castle/core/config.md)
- [`castle/core/status.hpp`](../../castle/core/status.md)
- [`castle/core/types.hpp`](../../castle/core/types.md)
- [`castle/events/event_handler.hpp`](../../castle/events/event_handler.md)
- [`castle/sync/atomic.hpp`](../../castle/sync/atomic.md)
- [`../data/data_slot.md`](../data/data_slot.md)
- [`types.md`](types.md)
- [`linux_perf.md`](linux_perf.md) (non-Zephyr targets) or [`zephyr_perf.md`](zephyr_perf.md) (Zephyr targets)

## Public API
Available in namespace `castle::perf` when `CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR` is enabled.

### Class Template and Alias

```cpp
template <castle::size_type MaxThreads = default_max_threads,
          castle::size_type MaxCores = default_max_cores,
          castle::size_type NameCapacity = default_thread_name_capacity,
          castle::size_type MaxReaders = 2U,
          castle::size_type EventQueueCapacity = 4U,
          castle::size_type StackSize = CASTLE_EVENT_HANDLER_STACK_SIZE>
class basic_perf_monitor final;

using perf_monitor = basic_perf_monitor<>;
```

### Member Types and Methods

| API | Description |
|---|---|
| `cpu_summary_type`, `memory_summary_type` | `basic_cpu_summary` and `basic_memory_summary` specializations published by this monitor. |
| `sampler_type` | `zephyr_sampler` on Zephyr or `linux_sampler` on Linux/POSIX targets. |
| `basic_perf_monitor() noexcept` | Starts the internal worker thread and initializes empty `data_slot` cells (`generation() == 0U`). Copy and move operations are deleted. |
| `~basic_perf_monitor()` | Calls `shutdown()` to stop and join the worker thread cleanly. |
| `bool initialized() const noexcept` | Returns `true` while the internal worker thread is active. |
| `void set_thread_name(const char* name) noexcept` | Assigns an OS-visible name to the internal monitor thread. |
| `status request_sample() noexcept` | Atomically coalesces and posts a CPU + memory sample job to the worker thread. Returns `status::ok` immediately if a sample is already pending, or forwards `post_event()` status (clearing the pending flag on failure). |
| `status request_reset() noexcept` | Posts an asynchronous `sampler_.reset()` job to the worker thread. |
| `status request_reset_and_sample() noexcept` | Posts an asynchronous job that resets baselines and immediately captures and publishes a fresh baseline sample. |
| `status shutdown() noexcept` | Stops and joins the internal worker thread. Safe to call explicitly before destruction. |
| `castle_ext::data::snapshot<cpu_summary_type> cpu_snapshot() const noexcept` | Acquires a wait-free, zero-copy move-only snapshot of the latest published `cpu_summary_type`. |
| `castle_ext::data::snapshot<memory_summary_type> memory_snapshot() const noexcept` | Acquires a wait-free, zero-copy move-only snapshot of the latest published `memory_summary_type`. |

## Usage Example
```cpp
#include "castle_ext/perf/perf_monitor.hpp"
#include <assert.h>

int main()
{
#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
    castle::perf::perf_monitor monitor;
    assert(monitor.initialized());
    monitor.set_thread_name("perf_mon");

    assert(monitor.request_sample() == castle::status::ok);
    const auto cpu = monitor.cpu_snapshot();
    const auto mem = monitor.memory_snapshot();
    assert(static_cast<bool>(cpu) && static_cast<bool>(mem));

    assert(monitor.shutdown() == castle::status::ok);
#endif
    return 0;
}
```
See [`samples/castle_ext/perf/perf_monitor.cpp`](../../../samples/castle_ext/perf/perf_monitor.cpp) for a standalone sample.

## Constraints & Notes
- **Availability:** Defined only when `CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR` is non-zero. Enforce `MaxThreads > 0`, `MaxCores > 0`, `MaxReaders > 0`, and `EventQueueCapacity > 0` at compile time.
- **Memory footprint:** Owns `MaxReaders + 2` buffers of `cpu_summary_type` and `MaxReaders + 2` buffers of `memory_summary_type` inside its `data_slot` members, plus one scratch copy of each summary inside the monitor object so small RTOS worker stacks are never burdened with large temporary structs.
- **Snapshot lifetime and capacity:** Returned `snapshot` handles must not outlive the `basic_perf_monitor` object. Before the first sample completes, snapshots expose default-initialized summaries with `generation() == 0U`. Holding more than `MaxReaders` older snapshots simultaneously causes subsequent `publish()` calls on that slot to drop updates without blocking the worker.
- **Thread-safety:** `request_sample()`, `cpu_snapshot()`, and `memory_snapshot()` are lock-free / wait-free and safe to call concurrently from multiple threads. `shutdown()` must not race with concurrent `request_*()` calls and must never be invoked from the monitor's own worker thread.

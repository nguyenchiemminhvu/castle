# Zephyr Perf Sampler

## Overview
`castle::perf::zephyr_sampler` is a stateful, zero-thread, allocation-free CPU, system heap, and per-thread stack sampler for Zephyr RTOS targets. It walks kernel threads via `k_thread_foreach_unlocked` and queries Zephyr runtime statistics, CPU load metrics, thread stack high-water marks, and `_system_heap` statistics according to the active Kconfig options.

For portable code targeting both Embedded Linux and Zephyr RTOS, include [`perf.md`](perf.md).

## Header
`#include "castle_ext/perf/zephyr_perf.hpp"`

## Dependencies
- [`castle/core/compiler.hpp`](../../castle/core/compiler.md)
- [`castle/core/config.hpp`](../../castle/core/config.md)
- [`castle/core/status.hpp`](../../castle/core/status.md)
- [`castle/core/types.hpp`](../../castle/core/types.md)
- [`types.md`](types.md)
- [`castle/dsa/string.hpp`](../../castle/dsa/string.md), [`castle/dsa/vector.hpp`](../../castle/dsa/vector.md), [`castle/math/clamp.hpp`](../../castle/math/clamp.md), and [`castle/utility/bit_cast.hpp`](../../castle/utility/bit_cast.md) (when `CASTLE_USING_ZEPHYR` is enabled)
- Zephyr `<zephyr/kernel.h>`, `<zephyr/sys/sys_heap.h>`, and `<zephyr/sys/cpu_load.h>` (when `CASTLE_USING_ZEPHYR` is enabled)
- `stdint.h`

## Public API
All public symbols reside in namespace `castle::perf`.

| API | Description |
|---|---|
| `zephyr_perf_available` | Compile-time `bool` flag equal to `(CASTLE_USING_ZEPHYR != 0)`. |
| `zephyr_sampler<MaxThreads = default_max_threads, MaxCores = default_max_cores, NameCapacity = default_thread_name_capacity>` | Stateful, non-copyable, non-movable sampler keeping thread cycle baselines embedded inside the object rather than on RTOS caller stacks. |
| `cpu_summary_type`, `memory_summary_type`, `sample_type`, `thread_cpu_stat_type` | Member type aliases matching `MaxThreads`, `MaxCores`, and `NameCapacity`. |
| `void reset() noexcept` | Clears stored thread and total cycle baselines and resets `_system_heap` peak allocation statistics when `CONFIG_SYS_HEAP_RUNTIME_STATS` is enabled. |
| `bool baseline_ready() const noexcept` | Returns `true` once at least one CPU sample has been captured since construction or `reset()` (`false` on non-Zephyr builds). |
| `status sample(cpu_summary_type& cpu_out, memory_summary_type& memory_out) noexcept` | Collects CPU load, thread runtime cycles, system heap, and thread stack watermarks in one unlocked thread walk. Returns `status::ok` on Zephyr or `status::unsupported` otherwise. |
| `status sample(sample_type& out) noexcept` | Convenience overload populating `out.cpu` and `out.memory`. |
| `status sample_cpu(cpu_summary_type& cpu_out) noexcept` | Collects CPU load and per-thread execution cycles without inspecting heap or stack space. |
| `status sample_memory(memory_summary_type& memory_out) noexcept` | Collects system heap and per-thread stack high-water marks without advancing CPU baselines. |

## Usage Example
```cpp
#include "castle_ext/perf/zephyr_perf.hpp"
#include <assert.h>

int main()
{
    castle::perf::zephyr_sampler<12U, 4U> sampler;
    castle::perf::basic_perf_sample<12U, 4U> snap{};

#if CASTLE_USING_ZEPHYR
    assert(sampler.sample(snap) == castle::status::ok);
    assert(sampler.baseline_ready());
#else
    assert(!castle::perf::zephyr_perf_available);
    assert(sampler.sample(snap) == castle::status::unsupported);
    assert(!sampler.baseline_ready());
#endif
    return 0;
}
```
See [`samples/castle_ext/perf/zephyr_perf.cpp`](../../../samples/castle_ext/perf/zephyr_perf.cpp) for a standalone sample.

## Constraints & Notes
- **Host fallback:** On non-Zephyr builds (`!CASTLE_USING_ZEPHYR`), the header compiles cleanly without Zephyr SDK headers; sampling calls clear output summaries with a monotonic timestamp and return `status::unsupported`.
- **Relevant Zephyr Kconfig options:**
  - `CONFIG_THREAD_MONITOR` — enables `k_thread_foreach_unlocked` enumeration of up to `MaxThreads` threads.
  - `CONFIG_THREAD_RUNTIME_STATS` — enables per-thread and total execution cycle counters.
  - `CONFIG_THREAD_NAME` — populates thread names (`"unnamed"` when unset; `"k_thread"` if disabled).
  - `CONFIG_CPU_LOAD_METRIC` — populates per-core and averaged system CPU load percentages.
  - `CONFIG_INIT_STACKS` and `CONFIG_THREAD_STACK_INFO` (without `CONFIG_NO_UNUSED_STACK_INSPECTION`) — enables per-thread stack watermark inspection via `k_thread_stack_space_get`.
  - `CONFIG_SYS_HEAP_RUNTIME_STATS` with `K_HEAP_MEM_POOL_SIZE > 0` — enables `_system_heap` allocation telemetry (`rss_bytes` and `rss_peak_bytes` remain `0` on RTOS).
- **Stack-friendly storage:** Scratch baseline vectors live inside `zephyr_sampler`, keeping stack usage small on constrained RTOS worker threads.
- **Thread-safety:** Not internally synchronized; serialize calls to a single `zephyr_sampler` externally or wrap it with [`perf_monitor.md`](perf_monitor.md).

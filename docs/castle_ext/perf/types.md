# Perf Types

## Overview
Platform-neutral, fixed-capacity data structures and byte-size formatting utilities for self-process CPU load, heap watermark, and per-thread stack telemetry in `castle::perf`. Including this header pulls in no POSIX, Linux `/proc`, or RTOS kernel headers, allowing application data stores, loggers, and diagnostic components to consume telemetry snapshots portably.

## Header
`#include "castle_ext/perf/types.hpp"`

## Dependencies
- [`castle/chrono/clocks.hpp`](../../castle/chrono/clocks.md)
- [`castle/chrono/duration.hpp`](../../castle/chrono/duration.md)
- [`castle/core/compiler.hpp`](../../castle/core/compiler.md)
- [`castle/core/types.hpp`](../../castle/core/types.md)
- [`castle/dsa/array.hpp`](../../castle/dsa/array.md)
- [`castle/dsa/string.hpp`](../../castle/dsa/string.md)
- [`castle/dsa/vector.hpp`](../../castle/dsa/vector.md)
- `stdint.h`

## Public API
All public symbols reside in namespace `castle::perf`.

### Constants

| Constant | Value | Description |
|---|---|---|
| `default_max_threads` | `24U` | Default maximum number of threads stored per CPU or stack summary. |
| `default_max_cores` | `16U` | Default maximum number of CPU cores stored per CPU summary. |
| `default_thread_name_capacity` | `20U` | Default thread-name character capacity (excluding the null terminator). |

### Types and Aliases

| Type | Description |
|---|---|
| `basic_thread_cpu_stat<NameCapacity = default_thread_name_capacity>` | Per-thread CPU record: `thread_id` (`uint32_t`), `priority` (`int16_t`), `cpu_core` (`int16_t`, `-1` if unknown), `name` (`castle::dsa::string<NameCapacity>`), cumulative `execution_units` (`uint64_t`, jiffies on Linux or cycles on Zephyr), delta `window_units` (`uint64_t`), and `usage_percent` (`float` in `[0, 100]`). |
| `thread_cpu_stat` | Alias for `basic_thread_cpu_stat<>`. |
| `basic_cpu_summary<MaxThreads = default_max_threads, MaxCores = default_max_cores, NameCapacity = default_thread_name_capacity>` | System, per-core, and per-thread CPU snapshot: `sampled_at` (`castle::chrono::milliseconds`), `online_cores` (`uint32_t`), `system_usage_percent` (`float`), `total_execution_units` (`uint64_t`), `core_usage_percent` (`castle::dsa::array<float, MaxCores>`), and `threads` (`castle::dsa::vector<thread_stat_type, MaxThreads>`). |
| `cpu_summary` | Alias for `basic_cpu_summary<>`. |
| `basic_thread_stack_stat<NameCapacity = default_thread_name_capacity>` | Per-thread stack record: `thread_id` (`uint32_t`), `name` (`castle::dsa::string<NameCapacity>`), `used_bytes` (`uint64_t`), `total_bytes` (`uint64_t`), `free_bytes` (`uint64_t`), and `usage_percent` (`float` in `[0, 100]`). |
| `thread_stack_stat` | Alias for `basic_thread_stack_stat<>`. |
| `heap_stat` | Process or RTOS heap and resident-set summary: `available` (`bool`), `allocated_bytes` (`uint64_t`), `free_bytes` (`uint64_t`), `max_allocated_bytes` (`uint64_t`), `rss_bytes` (`uint64_t`, Linux `VmRSS` or `0` on RTOS), and `rss_peak_bytes` (`uint64_t`, Linux `VmHWM` or `0` on RTOS). |
| `basic_memory_summary<MaxThreads = default_max_threads, NameCapacity = default_thread_name_capacity>` | Combined heap and per-thread stack snapshot: `sampled_at` (`castle::chrono::milliseconds`), `heap` (`heap_stat`), `stack_used_bytes` (`uint64_t`), `stack_total_bytes` (`uint64_t`), and `stacks` (`castle::dsa::vector<stack_stat_type, MaxThreads>`). |
| `memory_summary` | Alias for `basic_memory_summary<>`. |
| `basic_perf_sample<MaxThreads = default_max_threads, MaxCores = default_max_cores, NameCapacity = default_thread_name_capacity>` | Combined telemetry snapshot holding `cpu` (`cpu_summary_type`) and `memory` (`memory_summary_type`). |
| `perf_sample` | Alias for `basic_perf_sample<>`. |

### Functions

| Function | Description |
|---|---|
| `template <typename Builder> void append_byte_size(Builder& builder, uint64_t bytes) noexcept` | Appends a human-readable binary size (`B`, `KiB`, or `MiB`) to a `castle::string_builder`-compatible `Builder`. Exact multiples of `1024` or `1048576` omit decimals (`4KiB`, `2MiB`); non-exact KiB/MiB values format with one decimal place (`1.5KiB`, `1.5MiB`); values below `1024` format as `<N>B`. Complexity: $O(1)$. |

## Usage Example
```cpp
#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/types.hpp"
#include <assert.h>

int main()
{
    castle::perf::perf_sample sample{};
    sample.memory.heap.available = true;
    sample.memory.heap.allocated_bytes = 4096U;

    castle::string_builder<32U> text;
    castle::perf::append_byte_size(text, sample.memory.heap.allocated_bytes);
    assert(text.view() == castle::dsa::string_view("4KiB"));
    return 0;
}
```
See [`samples/castle_ext/perf/types.cpp`](../../../samples/castle_ext/perf/types.cpp) for a standalone sample.

## Constraints & Notes
- **Compile-time bounds:** `basic_cpu_summary` enforces `MaxThreads > 0` and `MaxCores > 0` via `static_assert`; `basic_memory_summary` enforces `MaxThreads > 0`.
- **Zero heap allocation:** All strings, per-core arrays, and per-thread vectors use inline fixed-capacity storage. Thread names longer than `NameCapacity` are truncated deterministically when assigned.
- **Sorting order:** Platform samplers order `cpu.threads` by descending `window_units` (breaking ties by `execution_units`) and `memory.stacks` by descending `used_bytes` (breaking ties by `usage_percent`) using a bounded $O(N^2)$ insertion sort over at most `MaxThreads` entries.
- **Thread-safety:** Telemetry structs are plain value aggregates with no internal synchronization; concurrent access to a shared instance must be externally synchronized or mediated through [`perf_monitor.md`](perf_monitor.md).

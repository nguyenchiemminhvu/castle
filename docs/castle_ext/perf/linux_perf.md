# Linux Perf Sampler

## Overview
`castle::perf::linux_sampler` is a stateful, zero-thread, allocation-free CPU, heap, and per-thread stack sampler for Embedded Linux and POSIX targets. It reads `/proc/stat`, enumerates `/proc/self/task` directly via `SYS_getdents64` (avoiding `opendir()` heap allocation), parses `/proc/self/task/<tid>/stat`, `/proc/self/status`, and `/proc/self/maps`, queries glibc `mallinfo2()` / `mallinfo()`, and inspects resident stack pages with `mincore()`.

For portable code targeting both Embedded Linux and Zephyr RTOS, include [`perf.md`](perf.md).

## Header
`#include "castle_ext/perf/linux_perf.hpp"`

## Dependencies
- [`castle/core/compiler.hpp`](../../castle/core/compiler.md)
- [`castle/core/config.hpp`](../../castle/core/config.md)
- [`castle/core/status.hpp`](../../castle/core/status.md)
- [`castle/core/types.hpp`](../../castle/core/types.md)
- [`castle/dsa/array.hpp`](../../castle/dsa/array.md)
- [`castle/dsa/array_view.hpp`](../../castle/dsa/array_view.md)
- [`castle/dsa/string.hpp`](../../castle/dsa/string.md)
- [`castle/dsa/string_view.hpp`](../../castle/dsa/string_view.md)
- [`castle/dsa/vector.hpp`](../../castle/dsa/vector.md)
- [`castle/math/clamp.hpp`](../../castle/math/clamp.md)
- [`castle/utility/bit_cast.hpp`](../../castle/utility/bit_cast.md)
- [`castle/utility/bytes.hpp`](../../castle/utility/bytes.md)
- [`castle/utility/string_builder.hpp`](../../castle/utility/string_builder.md)
- [`types.md`](types.md)
- [`../io/fd/descriptor.md`](../io/fd/descriptor.md) and [`../io/file/file.md`](../io/file/file.md) (when `CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR`)
- `stdint.h` (plus Linux/POSIX `<fcntl.h>`, `<unistd.h>`, `<sys/mman.h>`, `<sys/resource.h>`, `<sys/syscall.h>`, and `<malloc.h>` when enabled)

## Public API
All public symbols reside in namespace `castle::perf`.

| API | Description |
|---|---|
| `linux_perf_available` | Compile-time `bool` flag equal to `(CASTLE_USING_POSIX_APIS != 0) && !CASTLE_USING_ZEPHYR`. |
| `linux_sampler<MaxThreads = default_max_threads, MaxCores = default_max_cores, NameCapacity = default_thread_name_capacity>` | Stateful, non-copyable, non-movable sampler storing previous core and per-thread jiffy baselines and peak heap watermark in-object. |
| `cpu_summary_type`, `memory_summary_type`, `sample_type`, `thread_cpu_stat_type` | Member type aliases matching the `MaxThreads`, `MaxCores`, and `NameCapacity` template parameters. |
| `void reset() noexcept` | Clears stored CPU jiffy baselines and resets the tracked peak heap watermark to `0`. |
| `bool baseline_ready() const noexcept` | Returns `true` once at least one CPU sample has been captured since construction or `reset()`. |
| `status sample(cpu_summary_type& cpu_out, memory_summary_type& memory_out) noexcept` | Captures CPU, heap, and per-thread stack metrics in a single `/proc/self/task` pass. Returns `status::ok` on Linux/POSIX or `status::unsupported` otherwise. |
| `status sample(sample_type& out) noexcept` | Convenience overload populating `out.cpu` and `out.memory`. |
| `status sample_cpu(cpu_summary_type& cpu_out) noexcept` | Captures system, per-core, and per-thread CPU metrics and advances CPU window baselines without reading heap or stack maps. |
| `status sample_memory(memory_summary_type& memory_out) noexcept` | Captures heap/RSS metrics and per-thread resident stack usage without advancing CPU baselines. |

## Usage Example
```cpp
#include "castle_ext/perf/linux_perf.hpp"
#include <assert.h>

int main()
{
    castle::perf::linux_sampler<16U, 8U> sampler;
    castle::perf::basic_perf_sample<16U, 8U> snap{};

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    assert(!sampler.baseline_ready());
    assert(sampler.sample(snap) == castle::status::ok);
    assert(sampler.baseline_ready());
    assert(sampler.sample(snap) == castle::status::ok);
    assert(snap.cpu.online_cores >= 1U);
#else
    assert(sampler.sample(snap) == castle::status::unsupported);
#endif
    return 0;
}
```
See [`samples/castle_ext/perf/linux_perf.cpp`](../../../samples/castle_ext/perf/linux_perf.cpp) for a standalone sample.

## Constraints & Notes
- **Two-sample CPU window:** The first call to `sample()` or `sample_cpu()` records baseline jiffies (`system_usage_percent`, `core_usage_percent`, and `window_units` start at `0`). Subsequent calls compute utilisation deltas over the elapsed window.
- **Capacity limits:** Enforces `MaxThreads > 0` and `MaxCores > 0` at compile time. At most `MaxThreads` tasks from `/proc/self/task` and core indices `< MaxCores` from `/proc/stat` are stored; extras are ignored without error.
- **Stack discovery on Linux:** Worker threads started by `castle::events::event_handler` or `castle::events::thread_pool` register their pthread stack bounds in `thread_stack_registry` (when `CASTLE_USING_PTHREAD` is enabled). The main thread falls back to the `[stack]` VMA in `/proc/self/maps` paired with `RLIMIT_STACK`. Unregistered raw `pthread_create` threads without stack metadata are skipped in `memory.stacks`.
- **Heap telemetry:** Uses `mallinfo2()` on glibc $\ge 2.33$, `mallinfo()` on older glibc, and `/proc/self/status` `VmData` + `VmRSS` on non-glibc C libraries (such as musl).
- **Determinism & thread-safety:** Zero heap allocation, exceptions, RTTI, virtual functions, or STL containers. `linux_sampler` mutates internal baseline arrays on `sample()`, `sample_cpu()`, `sample_memory()`, and `reset()`, so a single sampler instance is not safe for unsynchronized concurrent calls.

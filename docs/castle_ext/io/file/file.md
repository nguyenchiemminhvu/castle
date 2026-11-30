# File Umbrella

## Overview
The file umbrella header includes the platform-neutral file types (`types.hpp`) and selects the active platform implementation at compile time, exposing it as `castle::io::file::basic_file`.

| Condition | Included Header | `basic_file` Alias |
|---|---|---|
| `CASTLE_USING_ZEPHYR` | `zephyr_file.hpp` | `zephyr_file` |
| Otherwise (Embedded Linux / POSIX) | `linux_file.hpp` | `linux_file` |

## Header
`#include "castle_ext/io/file/file.hpp"`

## Dependencies
- `castle/core/config.hpp`
- [`types.md`](types.md)
- [`linux_file.md`](linux_file.md) (non-Zephyr targets)
- [`zephyr_file.md`](zephyr_file.md) (Zephyr targets)

## Public API
| API | Description |
|---|---|
| `file_available` | Compile-time availability flag for the selected platform file backend. |
| `basic_file` | Alias to `zephyr_file` on Zephyr or `linux_file` on Linux/POSIX targets. |
| `seek_origin`, `file_config`, `validate_config` | Re-exported from [`types.md`](types.md). |

## Usage Example
```cpp
#include "castle_ext/io/file/file.hpp"
#include <assert.h>

int main()
{
    castle::io::file::basic_file file;
    const castle::io::file::file_config cfg(
        "/tmp/castle_capture.bin", true, true, true, true);
    assert(file.open(cfg) == castle::status::ok);

    const char bytes[] = {'U', 'B', 'X'};
    castle::size_type written = 0U;
    assert(file.write_all(bytes, sizeof(bytes), written) == castle::status::ok);
    assert(written == sizeof(bytes));
    assert(file.sync() == castle::status::ok);
    assert(file.close() == castle::status::ok);
}
```
See `samples/castle_ext/io/file/file.cpp` for a standalone sample.

## Constraints & Notes
- Include `file.hpp` in portable application code that should compile unchanged on both Embedded Linux and Zephyr RTOS.
- Include `linux_file.hpp` or `zephyr_file.hpp` directly when targeting a single platform explicitly.

# Zephyr File

## Overview
`zephyr_file` is a move-only, allocation-free owner for Zephyr RTOS file handles (`struct fs_file_t`) backed by `<zephyr/fs/fs.h>`. It provides bounded byte I/O plus seek, size, truncate, and sync operations using the same interface as `linux_file`.

## Header
`#include "castle_ext/io/file/zephyr_file.hpp"`

## Dependencies
- `castle/core/config.hpp`
- `castle/core/compiler.hpp`
- `castle/core/types.hpp`
- `castle/core/status.hpp`
- [`types.md`](types.md)
- Zephyr `<zephyr/fs/fs.h>` when `CASTLE_USING_ZEPHYR` and `CONFIG_FILE_SYSTEM` are enabled.

## Public API
| API | Description |
|---|---|
| `zephyr_file_available` | Compile-time flag indicating `CASTLE_USING_ZEPHYR && defined(CONFIG_FILE_SYSTEM)`. |
| `zephyr_file` | Move-only owner exposing `open`, `close`, `is_open`, `native_handle`, `configuration`. |
| `read_some`, `read_exact` | Reads a partial or exact number of bytes through `fs_read()`. |
| `write_some`, `write_all` | Writes a partial or complete buffer through `fs_write()`. |
| `seek`, `tell`, `size` | Changes or queries file position (`fs_seek()` / `fs_tell()`) and size (`fs_stat()`). |
| `truncate`, `sync` | Changes file length (`fs_truncate()`) or flushes buffers (`fs_sync()`). |

## Usage Example
```cpp
#include "castle_ext/io/file/zephyr_file.hpp"
#include <assert.h>

int main()
{
    castle::io::file::zephyr_file file;
    const castle::io::file::file_config cfg("/lfs/capture.bin", true, true, true, true);
    assert(castle::io::file::validate_config(cfg) == castle::status::ok);
    (void)file;
}
```
See `samples/castle_ext/io/file/zephyr_file.cpp` for a standalone sample.

## Constraints & Notes
- Requires `CASTLE_USING_ZEPHYR` and `CONFIG_FILE_SYSTEM`; on builds where either is absent, the header remains parseable and `open()` returns `unsupported` while operations on a closed object return `not_configured`.
- `non_blocking` is not supported by Zephyr's `fs_open()` and returns `unsupported`.
- `exclusive` checks path existence via `fs_stat()` before opening.
- `native_handle()` returns `0` while open and `-1` when closed.
- No heap allocation, exceptions, RTTI, virtual functions, STL types, or internal locking.

# File Types

## Overview
Platform-neutral file configuration types and stateless flag validation shared by `linux_file` and `zephyr_file`. Including this header pulls in no OS or filesystem headers.

## Header
`#include "castle_ext/io/file/types.hpp"`

## Dependencies
- `castle/core/compiler.hpp`
- `castle/core/status.hpp`

## Public API
| API | Description |
|---|---|
| `seek_origin` | Selects `begin`, `current`, or `end` as the seek origin. |
| `file_config` | Fixed-size path, access mode, create/truncate/append/exclusive/non-blocking flags, and permissions. |
| `validate_config(config)` | Validates path and access-flag consistency without making a system call. |

## Constraints & Notes
- `path` is a borrowed null-terminated string; no dynamic string ownership or heap allocation is introduced.
- `truncate`, `append`, and `exclusive` require `writable == true`; `exclusive` also requires `create == true`.

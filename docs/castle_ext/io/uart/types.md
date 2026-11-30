# UART Types

## Overview
Platform-neutral UART framing enums, `uart_config`, and generic field validation shared by `linux_uart` and `zephyr_uart`. Including this header pulls in no OS or driver headers.

## Header
`#include "castle_ext/io/uart/types.hpp"`

## Dependencies
- `castle/core/compiler.hpp`
- `castle/core/status.hpp`

## Public API
| API | Description |
|---|---|
| `data_bits` | Character width (`five`, `six`, `seven`, `eight`). |
| `parity` | Parity mode (`none`, `even`, `odd`, `mark`, `space`). |
| `stop_bits` | Stop-bit count (`one`, `two`). |
| `flow_control` | Flow-control mode (`none`, `software`, `hardware`). |
| `uart_config` | Fixed-size POD-style configuration holding borrowed `device_path`, `baud_rate`, framing, flow control, `VMIN`/`VTIME`, non-blocking, error-ignore, and settle delay. |

## Constraints & Notes
- `device_path` is a borrowed null-terminated string; no dynamic string ownership or heap allocation is introduced.

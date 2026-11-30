# UART Umbrella

## Overview
The UART umbrella header includes the platform-neutral UART configuration types (`types.hpp`) and selects the active platform implementation at compile time:

| Condition | Included Header | Implementation |
|---|---|---|
| `CASTLE_USING_ZEPHYR` | `zephyr_uart.hpp` | `zephyr_uart<...>` (DMA/IRQ + `ring_buf`) |
| Otherwise (Embedded Linux / POSIX) | `linux_uart.hpp` | `basic_uart` / `linux_uart` / `uart` (`termios`) |

## Header
`#include "castle_ext/io/uart/uart.hpp"`

## Dependencies
- `castle/core/config.hpp`
- [`types.md`](types.md)
- [`linux_uart.md`](linux_uart.md) (non-Zephyr targets)
- [`zephyr_uart.md`](zephyr_uart.md) (Zephyr targets)

## Public API
| API | Description |
|---|---|
| `data_bits`, `parity`, `stop_bits`, `flow_control`, `uart_config` | Platform-neutral serial framing and configuration types from [`types.md`](types.md). |
| `validate_config(config)` | Validates UART configuration fields (plus POSIX termios support on Linux/POSIX builds). |
| `uart_available` | Compile-time availability flag for the selected platform UART backend. |
| `basic_uart` / `linux_uart` / `uart` | Linux/POSIX termios UART implementation (when `!CASTLE_USING_ZEPHYR`); see [`linux_uart.md`](linux_uart.md). |
| `zephyr_uart<...>` | Zephyr RTOS DMA/IRQ UART implementation (when `CASTLE_USING_ZEPHYR`); see [`zephyr_uart.md`](zephyr_uart.md). |

## Usage Example
```cpp
#include "castle_ext/io/uart/uart.hpp"
#include <assert.h>

int main()
{
    const castle::io::uart::uart_config cfg("/dev/ttyS0", 115200U);
    assert(castle::io::uart::validate_config(cfg) == castle::status::ok);

#if !CASTLE_USING_ZEPHYR
    castle::io::uart::basic_uart serial;
    // On the target BSP, open the configured UART device:
    // assert(serial.open(cfg) == castle::status::ok);
    // const char command[] = {'O', 'K'};
    // castle::size_type sent = 0U;
    // assert(serial.write_all(command, sizeof(command), sent) == castle::status::ok);
    (void)serial;
#endif
}
```
See `samples/castle_ext/io/uart/uart.cpp` for a standalone sample.

## Constraints & Notes
- Include `uart.hpp` in portable code or applications that conditionally target both Embedded Linux and Zephyr RTOS.
- Include `linux_uart.hpp` or `zephyr_uart.hpp` directly when targeting a single platform explicitly.
- See [`linux_uart.md`](linux_uart.md) and [`zephyr_uart.md`](zephyr_uart.md) for platform-specific details and constraints.

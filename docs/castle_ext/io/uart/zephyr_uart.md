# Zephyr UART

## Overview
`zephyr_uart` is an allocation-free Zephyr RTOS UART transport backed by DMA async or IRQ reception, a dedicated high-priority `dma_feeder` thread, and a Zephyr kernel ring buffer (`struct ring_buf`). Transmission uses `uart_tx()` with `UART_TX_DONE` synchronization when `CONFIG_UART_ASYNC_API` is enabled, falling back to `uart_poll_out()`.

## Header
`#include "castle_ext/io/uart/zephyr_uart.hpp"`

## Dependencies
- `castle/core/config.hpp`
- [`types.md`](types.md)
- When `CASTLE_USING_ZEPHYR` is enabled:
  - `castle/core/compiler.hpp`
  - `castle/core/status.hpp`
  - `castle/core/types.hpp`
  - `castle/sync/atomic.hpp`
  - Zephyr `<zephyr/device.h>`, `<zephyr/drivers/uart.h>`, `<zephyr/kernel.h>`, `<zephyr/sys/ring_buffer.h>`

## Public API
| API | Description |
|---|---|
| `zephyr_uart_available` | Compile-time flag indicating `CASTLE_USING_ZEPHYR != 0`. |
| `CASTLE_ZEPHYR_UART_DMA_PRIORITY` | Configurable priority for the internal `dma_feeder` thread (default `5`). |
| `zephyr_uart<RingBytes, DmaBufferBytes, TxChunkBytes, DmaThreadStackBytes>` | Non-copyable, non-movable Zephyr UART transport exposing `open`, `configure`, `close`, `is_open`, `native_device`, `configuration`, `wait_readable`, `wake_reader`, `read_some`, `write_all`, `flush_input`, `dropped_bytes`. |

## Usage Example
```cpp
#include "castle_ext/io/uart/zephyr_uart.hpp"

// On Zephyr:
// castle::io::uart::zephyr_uart<4096U, 256U> serial;
// const castle::io::uart::uart_config cfg("zephyr,gnss-uart", 115200U);
// serial.open(DEVICE_DT_GET(DT_CHOSEN(zephyr_gnss_uart)), cfg);
```
See `samples/castle_ext/io/uart/zephyr_uart.cpp` for a host-safe standalone sample.

## Constraints & Notes
- When `CASTLE_USING_ZEPHYR == 0`, the header remains parseable without Zephyr SDK headers, exposes `types.hpp` and `zephyr_uart_available == false`, and omits the Zephyr-only `zephyr_uart` class template.
- All buffers (DMA ping-pong buffers, TX chunk buffer, ISR staging ring, RX ring, and `dma_feeder` thread stack) are statically sized inside the object with zero heap allocation.
- `zephyr_uart` is non-copyable and non-movable because ISR callbacks and the `dma_feeder` thread retain the object's `this` pointer.

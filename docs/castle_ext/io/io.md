# I/O Umbrella

## Overview
The I/O umbrella header collects CASTLE's POSIX descriptor owner and the file, UART, SPI, I2C, RPMsg and CAN components. Applications can include a single header for the supported Linux I/O building blocks, or include only the transport they need.

## Header
`#include "castle_ext/io/io.hpp"`

## Dependencies
- [`fd/descriptor.md`](fd/descriptor.md)
- [`fd/control.md`](fd/control.md)
- [`fd/poll.md`](fd/poll.md)
- [`file/file.md`](file/file.md) ([`types.md`](file/types.md), [`linux_file.md`](file/linux_file.md), [`zephyr_file.md`](file/zephyr_file.md))
- [`uart/uart.md`](uart/uart.md) ([`types.md`](uart/types.md), [`linux_uart.md`](uart/linux_uart.md), [`zephyr_uart.md`](uart/zephyr_uart.md))
- [`spi/spi.md`](spi/spi.md)
- [`i2c/i2c.md`](i2c/i2c.md)
- [`rpmsg/rpmsg.md`](rpmsg/rpmsg.md)

## Public API
This is an umbrella header and adds no runtime types or functions. It exposes:
- `castle::io::fd` — POSIX descriptor control, ownership, byte I/O and `poll()` event dispatch.
- `castle::io::file` — `basic_file` umbrella selecting `linux_file` (POSIX) or `zephyr_file` (Zephyr `fs_file_t`) at compile time.
- `castle::io::uart` — `uart.hpp` umbrella selecting `linux_uart` / `basic_uart` (POSIX termios) or `zephyr_uart` (Zephyr DMA/IRQ + `ring_buf`) at compile time.
- `castle::io::spi` — `basic_spi` / `spi` for Linux spidev.
- `castle::io::i2c` — `basic_i2c` / `i2c` for Linux i2c-dev.
- `castle::io::rpmsg` — RPMsg device, endpoint, message, name service and backend contract. The OpenAMP backend is opt-in via `CASTLE_RPMSG_ENABLE_OPENAMP`; the mock backend is for host tests and samples.

## Usage Example
```cpp
#include "castle_ext/io/io.hpp"
#include <assert.h>

int main()
{
    castle::io::fd::basic_fd descriptor;
    castle::io::uart::uart_config serial("/dev/ttyS0", 115200U);
    assert(castle::io::uart::validate_config(serial) == castle::status::ok);
    (void)descriptor;
}
```
See `samples/castle_ext/io/io.cpp` for a standalone sample.

## Constraints & Notes
- No component introduces heap allocation, exceptions, RTTI, virtual functions or STL dependencies.
- Paths and buffer pointers are non-owning; callers control their lifetime.
- POSIX functions and headers are guarded by `CASTLE_USING_POSIX_APIS`. SPI and I2C additionally require Linux UAPI headers.
- Device access is synchronous. No hidden threads, callbacks, mutexes, reconnection policy or protocol-specific framing are introduced.
- Individual operations return `castle::status`; inspect transfer counts and optional `errno` outputs as well.

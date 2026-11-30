#include <assert.h>

#include "castle_ext/io/uart/zephyr_uart.hpp"

int main()
{
    const castle::io::uart::uart_config cfg("zephyr,gnss-uart", 115200U,
                                            castle::io::uart::data_bits::eight,
                                            castle::io::uart::parity::none,
                                            castle::io::uart::stop_bits::one,
                                            castle::io::uart::flow_control::none);
    assert(cfg.baud_rate == 115200U);

#if CASTLE_USING_ZEPHYR
    // On a Zephyr target, bind a devicetree UART device and open zephyr_uart:
    // castle::io::uart::zephyr_uart<> serial;
    // assert(serial.open(dev, cfg) == castle::status::ok);
    assert(castle::io::uart::zephyr_uart_available);
#else
    // Host builds can include this header without pulling in the Zephyr SDK.
    assert(!castle::io::uart::zephyr_uart_available);
#endif
    return 0;
}

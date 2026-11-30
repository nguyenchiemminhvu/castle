#include <gtest/gtest.h>

#include "castle_ext/io/uart/zephyr_uart.hpp"

namespace
{

using namespace castle::io::uart;

#if !CASTLE_USING_ZEPHYR

TEST(ZephyrUart, HeaderRemainsAvailableWhenZephyrIsDisabled)
{
    EXPECT_FALSE(zephyr_uart_available);
    const uart_config cfg("zephyr,gnss-uart", 115200U, data_bits::eight,
                          parity::none, stop_bits::one, flow_control::none);
    EXPECT_EQ(cfg.baud_rate, 115200U);
    EXPECT_EQ(detail::validate_common_config(cfg), castle::status::ok);
}

#endif

} // namespace

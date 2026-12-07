#include <gtest/gtest.h>

#include "castle_ext/protocols/someip/someip.hpp"

TEST(SomeipUmbrella, ExposesCoreTypesSerializerSdAndRuntime)
{
    castle::protocols::someip::message<32U> msg{};
    castle::protocols::someip::sd_message<4U, 4U> sd{};
    EXPECT_EQ(msg.size, 0U);
    EXPECT_EQ(sd.entry_count, 0U);
    EXPECT_EQ(castle::protocols::someip::max_wire_size_v<uint64_t>, 8U);

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL
    castle::protocols::someip::runtime node{};
    EXPECT_FALSE(node.is_sd_open());
    EXPECT_EQ(node.service_count(), 0U);
#endif
}

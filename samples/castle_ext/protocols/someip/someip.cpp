#include "sample_support.hpp"
#include "castle_ext/protocols/someip/someip.hpp"

int main()
{
    castle::protocols::someip::message<64U> msg{};
    CASTLE_SAMPLE_CHECK(msg.size == 0U);
    CASTLE_SAMPLE_CHECK(castle::protocols::someip::max_wire_size_v<uint32_t> == 4U);
#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL
    castle::protocols::someip::runtime node{};
    CASTLE_SAMPLE_CHECK(!node.is_sd_open());
    CASTLE_SAMPLE_CHECK(node.service_count() == 0U);
#endif
    return 0;
}

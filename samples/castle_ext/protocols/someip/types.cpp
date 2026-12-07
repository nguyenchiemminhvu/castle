#include "sample_support.hpp"
#include "castle_ext/protocols/someip/types.hpp"

int main()
{
    using namespace castle::protocols::someip;

    CASTLE_SAMPLE_CHECK(is_method_id(0x0001U));
    CASTLE_SAMPLE_CHECK(is_event_id(0x8001U));

    session_counter sessions(1U);
    CASTLE_SAMPLE_CHECK(sessions.reboot_flag());
    CASTLE_SAMPLE_CHECK(sessions.next() == 1U);
    CASTLE_SAMPLE_CHECK(sessions.next() == 2U);

    message<32U> msg{};
    msg.hdr.service_id = 0x1234U;
    msg.hdr.method_id = 0x0001U;
    const uint8_t payload[4] = {0x10U, 0x20U, 0x30U, 0x40U};
    CASTLE_SAMPLE_CHECK(castle::succeeded(msg.set_payload(payload, sizeof(payload))));
    CASTLE_SAMPLE_CHECK(msg.hdr.payload_size() == 4U);
    CASTLE_SAMPLE_CHECK(to_status(return_code::ok) == castle::status::ok);
    return 0;
}

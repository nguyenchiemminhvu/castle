#include "sample_support.hpp"
#include "castle_ext/protocols/someip/codec.hpp"

int main()
{
    using namespace castle::protocols::someip;

    header req{};
    req.service_id = 0x2000U;
    req.method_id = 0x0010U;
    req.client_id = 0x0100U;
    req.session_id = 0x0001U;
    req.type = message_type::request;

    const uint8_t body[3] = {0xAAU, 0xBBU, 0xCCU};
    uint8_t wire[32]{};
    castle::size_type written = 0U;
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(encode_frame(req, body, sizeof(body), wire, sizeof(wire), written, true)));
    CASTLE_SAMPLE_CHECK(written == 19U);

    tcp_stream_reader<64U> stream;
    castle::size_type accepted = 0U;
    CASTLE_SAMPLE_CHECK(castle::succeeded(stream.push(wire, 7U, accepted)));

    header decoded{};
    castle::dsa::array_view<const uint8_t> payload{};
    CASTLE_SAMPLE_CHECK(stream.peek_frame(decoded, payload) == castle::status::empty);

    CASTLE_SAMPLE_CHECK(castle::succeeded(stream.push(wire + 7U, written - 7U, accepted)));
    CASTLE_SAMPLE_CHECK(stream.peek_frame(decoded, payload) == castle::status::ok);
    CASTLE_SAMPLE_CHECK(decoded.service_id == 0x2000U);
    CASTLE_SAMPLE_CHECK(payload.size() == 3U);
    CASTLE_SAMPLE_CHECK(payload[2] == 0xCCU);
    CASTLE_SAMPLE_CHECK(castle::succeeded(stream.consume_frame()));
    return 0;
}

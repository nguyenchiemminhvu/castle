#include "sample_support.hpp"
#include "castle_ext/protocols/someip/sd.hpp"

int main()
{
    using namespace castle::protocols::someip;

    sd_message<4U, 4U> offer{};
    const castle::net::endpoint udp_ep = castle::net::endpoint::ipv4(192U, 168U, 1U, 20U, 30509U);
    const sd_option opt = sd_option::make_endpoint(udp_ep, transport_protocol::udp);

    CASTLE_SAMPLE_CHECK(
        castle::succeeded(offer.add_entry_with_endpoints(
            sd_entry::make_offer_service(0x1234U, 0x0001U, 1U, 0U, 10U), &opt)));

    session_counter counter(1U);
    uint8_t wire[128]{};
    castle::size_type written = 0U;
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(encode_sd_frame(offer, counter, wire, sizeof(wire), written)));

    header hdr{};
    sd_message<4U, 4U> decoded{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(decode_sd_frame(wire, written, hdr, decoded)));
    CASTLE_SAMPLE_CHECK(decoded.entry_count == 1U);

    sd_resolved_endpoints eps{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(decoded.resolve_endpoints(decoded.entries[0], eps)));
    CASTLE_SAMPLE_CHECK(eps.has_udp && eps.udp_endpoint == udp_ep);
    return 0;
}

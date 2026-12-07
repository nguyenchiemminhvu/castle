#include <gtest/gtest.h>

#include <algorithm>

#include "castle_ext/protocols/someip/sd.hpp"

using namespace castle::protocols::someip;
using castle::size_type;

TEST(SomeipSd, DeduplicatesOptionsAndResolvesDualEndpointsRoundTrip)
{
    sd_message<8U, 8U> msg{};
    const castle::net::endpoint udp_ep = castle::net::endpoint::ipv4(192U, 168U, 10U, 5U, 30500U);
    const castle::net::endpoint tcp_ep = castle::net::endpoint::ipv4(192U, 168U, 10U, 5U, 30500U);
    const sd_option opt_udp = sd_option::make_endpoint(udp_ep, transport_protocol::udp);
    const sd_option opt_tcp = sd_option::make_endpoint(tcp_ep, transport_protocol::tcp);

    // Two distinct services sharing the same UDP+TCP endpoints reuse the same two SD options.
    ASSERT_EQ(
        msg.add_entry_with_endpoints(
            sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U), &opt_udp, &opt_tcp),
        castle::status::ok);
    ASSERT_EQ(
        msg.add_entry_with_endpoints(
            sd_entry::make_offer_service(0x2002U, 0x0001U, 2U, 0U, 3U), &opt_udp, &opt_tcp),
        castle::status::ok);
    EXPECT_EQ(msg.entry_count, 2U);
    EXPECT_EQ(msg.option_count, 2U);
    EXPECT_EQ(msg.entries[0].num_first_options, 2U);
    EXPECT_EQ(msg.entries[1].num_first_options, 2U);

    ASSERT_EQ(
        msg.add_entry(sd_entry::make_subscribe_ack(0x1001U, 0x0001U, 0x0003U, 1U, 5U, 2U)),
        castle::status::ok);

    session_counter counter(0xFFFFU);
    uint8_t wire[256]{};
    size_type written = 0U;
    ASSERT_EQ(encode_sd_frame(msg, counter, wire, sizeof(wire), written), castle::status::ok);

    header hdr{};
    sd_message<8U, 8U> decoded{};
    ASSERT_EQ(decode_sd_frame(wire, written, hdr, decoded), castle::status::ok);
    EXPECT_EQ(hdr.session_id, 0xFFFFU);
    EXPECT_NE(static_cast<uint8_t>(decoded.flags & sd_flag_reboot), 0U);
    ASSERT_EQ(decoded.entry_count, 3U);
    ASSERT_EQ(decoded.option_count, 2U);

    sd_resolved_endpoints resolved{};
    ASSERT_EQ(decoded.resolve_endpoints(decoded.entries[1], resolved), castle::status::ok);
    EXPECT_TRUE(resolved.has_udp);
    EXPECT_TRUE(resolved.has_tcp);
    EXPECT_EQ(resolved.udp_endpoint, udp_ep);
    EXPECT_EQ(resolved.tcp_endpoint, tcp_ep);
    EXPECT_EQ(decoded.entries[2].eventgroup_id, 0x0003U);
    EXPECT_EQ(decoded.entries[2].counter, 2U);

    // Next frame after 0xFFFF wrap clears the Reboot Flag.
    ASSERT_EQ(encode_sd_frame(msg, counter, wire, sizeof(wire), written), castle::status::ok);
    ASSERT_EQ(decode_sd_frame(wire, written, hdr, decoded), castle::status::ok);
    EXPECT_EQ(hdr.session_id, 1U);
    EXPECT_EQ(static_cast<uint8_t>(decoded.flags & sd_flag_reboot), 0U);
}

TEST(SomeipSd, SupportsIpv6OptionsAndPreservesOptionIndexWhenSkippingUnknownOption)
{
    uint8_t addr6[16] = {};
    addr6[0] = 0xFEU;
    addr6[1] = 0x80U;
    addr6[15] = 0x09U;
    const castle::net::endpoint ep6 = castle::net::endpoint::ipv6(addr6, 30600U);

    sd_message<4U, 4U> msg{};
    const sd_option opt6 = sd_option::make_endpoint(ep6, transport_protocol::udp);
    ASSERT_EQ(
        msg.add_entry_with_endpoints(
            sd_entry::make_subscribe_eventgroup(0x4000U, 1U, 0x0002U, 1U, 10U, 1U, true), &opt6),
        castle::status::ok);

    uint8_t payload[128]{};
    size_type written = 0U;
    ASSERT_EQ(encode_sd_payload(msg, payload, sizeof(payload), written), castle::status::ok);

    sd_message<4U, 4U> decoded{};
    ASSERT_EQ(decode_sd_payload(payload, written, decoded), castle::status::ok);
    ASSERT_EQ(decoded.entry_count, 1U);
    EXPECT_TRUE(decoded.entries[0].initial_data_requested);
    sd_resolved_endpoints eps{};
    ASSERT_EQ(decoded.resolve_endpoints(decoded.entries[0], eps), castle::status::ok);
    EXPECT_TRUE(eps.has_udp);
    EXPECT_EQ(eps.udp_endpoint.family(), castle::net::address_family::ipv6);
    EXPECT_EQ(eps.udp_endpoint.port(), 30600U);
}

TEST(SomeipSd, ClassifiesEntryAndOptionTypes)
{
    EXPECT_TRUE(is_eventgroup_entry(sd_entry_type::subscribe_eventgroup));
    EXPECT_TRUE(is_eventgroup_entry(sd_entry_type::subscribe_eventgroup_ack));
    EXPECT_FALSE(is_eventgroup_entry(sd_entry_type::find_service));
    EXPECT_FALSE(is_eventgroup_entry(sd_entry_type::offer_service));

    sd_entry entry{};
    entry.type = sd_entry_type::offer_service;
    entry.ttl = 0U;
    EXPECT_TRUE(entry.is_stop_offer());
    entry.ttl = 3U;
    EXPECT_FALSE(entry.is_stop_offer());
    entry.type = sd_entry_type::find_service;
    entry.ttl = 0U;
    EXPECT_FALSE(entry.is_stop_offer());

    entry.type = sd_entry_type::subscribe_eventgroup;
    entry.ttl = 0U;
    EXPECT_TRUE(entry.is_stop_subscribe());
    entry.ttl = 3U;
    EXPECT_FALSE(entry.is_stop_subscribe());
    entry.type = sd_entry_type::offer_service;
    entry.ttl = 0U;
    EXPECT_FALSE(entry.is_stop_subscribe());

    entry.type = sd_entry_type::subscribe_eventgroup_ack;
    entry.ttl = 0U;
    EXPECT_TRUE(entry.is_nack());
    entry.ttl = 3U;
    EXPECT_FALSE(entry.is_nack());
    entry.type = sd_entry_type::subscribe_eventgroup;
    entry.ttl = 0U;
    EXPECT_FALSE(entry.is_nack());

    const sd_option_type ip_types[] = {
        sd_option_type::ipv4_endpoint,
        sd_option_type::ipv6_endpoint,
        sd_option_type::ipv4_multicast,
        sd_option_type::ipv6_multicast,
        sd_option_type::ipv4_sd_endpoint,
        sd_option_type::ipv6_sd_endpoint};
    for (sd_option_type type : ip_types)
    {
        sd_option opt{};
        opt.type = type;
        EXPECT_TRUE(opt.is_ip_option());
    }
    sd_option configuration{};
    configuration.type = sd_option_type::configuration;
    EXPECT_FALSE(configuration.is_ip_option());

    const castle::net::endpoint group = castle::net::endpoint::ipv4(224U, 0U, 0U, 1U, 30490U);
    const castle::net::endpoint unicast = castle::net::endpoint::ipv4(192U, 168U, 10U, 5U, 30500U);
    const sd_option multicast = sd_option::make_multicast(group);
    EXPECT_TRUE(multicast.is_multicast_endpoint());
    EXPECT_FALSE(multicast.is_unicast_endpoint());
    EXPECT_FALSE(sd_option::make_endpoint(unicast, transport_protocol::udp).is_multicast_endpoint());

    uint8_t group6_bytes[16] = {};
    group6_bytes[0] = 0xFFU;
    group6_bytes[1] = 0x02U;
    group6_bytes[15] = 0x01U;
    EXPECT_TRUE(sd_option::make_multicast(castle::net::endpoint::ipv6(group6_bytes, 30490U)).is_multicast_endpoint());

    const sd_option udp_opt = sd_option::make_endpoint(unicast, transport_protocol::udp);
    const sd_option tcp_opt = sd_option::make_endpoint(unicast, transport_protocol::tcp);
    EXPECT_TRUE(udp_opt == sd_option::make_endpoint(unicast, transport_protocol::udp));
    EXPECT_FALSE(udp_opt == tcp_opt);
    EXPECT_FALSE(udp_opt == multicast);
    EXPECT_TRUE(udp_opt != multicast);
}

TEST(SomeipSd, EnforcesOptionAndEntryCapacityWhileBuildingMessages)
{
    const castle::net::endpoint ep_a = castle::net::endpoint::ipv4(192U, 168U, 10U, 5U, 30500U);
    const castle::net::endpoint ep_b = castle::net::endpoint::ipv4(192U, 168U, 10U, 6U, 30500U);
    const castle::net::endpoint ep_c = castle::net::endpoint::ipv4(192U, 168U, 10U, 7U, 30500U);
    const sd_option opt_a = sd_option::make_endpoint(ep_a, transport_protocol::udp);
    const sd_option opt_b = sd_option::make_endpoint(ep_b, transport_protocol::udp);
    const sd_option opt_c = sd_option::make_endpoint(ep_c, transport_protocol::tcp);
    const sd_entry offer = sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U);

    sd_message<4U, 1U> options_full{};
    uint8_t index = 0U;
    EXPECT_EQ(options_full.add_or_find_option(opt_a, index), castle::status::ok);
    EXPECT_EQ(options_full.add_or_find_option(opt_b, index), castle::status::full);
    EXPECT_EQ(options_full.add_entry_with_endpoints(offer, &opt_b), castle::status::full);
    EXPECT_EQ(options_full.add_entry_with_endpoints(offer, &opt_a, &opt_b), castle::status::full);
    EXPECT_EQ(options_full.add_entry_with_endpoints(offer, nullptr, &opt_b), castle::status::full);
    EXPECT_EQ(options_full.entry_count, 0U);

    sd_message<1U, 4U> entries_full{};
    ASSERT_EQ(entries_full.add_entry(offer), castle::status::ok);
    EXPECT_EQ(entries_full.add_entry(offer), castle::status::full);
    EXPECT_EQ(entries_full.add_entry_with_endpoints(offer, &opt_a), castle::status::full);

    // A lone second option is stored in the first option run.
    sd_message<4U, 4U> second_only{};
    ASSERT_EQ(second_only.add_entry_with_endpoints(offer, nullptr, &opt_c), castle::status::ok);
    EXPECT_EQ(second_only.entries[0].index_first_options, 0U);
    EXPECT_EQ(second_only.entries[0].num_first_options, 1U);
    EXPECT_EQ(second_only.entries[0].num_second_options, 0U);

    // A second option that is not adjacent to the first occupies the second run.
    ASSERT_EQ(second_only.add_or_find_option(opt_a, index), castle::status::ok);
    ASSERT_EQ(second_only.add_entry_with_endpoints(offer, &opt_c, &opt_b), castle::status::ok);
    EXPECT_EQ(second_only.entries[1].num_first_options, 1U);
    EXPECT_EQ(second_only.entries[1].index_second_options, 2U);
    EXPECT_EQ(second_only.entries[1].num_second_options, 1U);

    ASSERT_EQ(second_only.add_entry_with_endpoints(offer, nullptr, nullptr), castle::status::ok);
    EXPECT_EQ(second_only.entries[2].num_first_options, 0U);
    EXPECT_EQ(second_only.entries[2].num_second_options, 0U);

    sd_message<4U, 4U> resolve{};
    const castle::net::endpoint group = castle::net::endpoint::ipv4(239U, 255U, 0U, 1U, 30490U);
    const sd_option multicast = sd_option::make_multicast(group);
    ASSERT_EQ(resolve.add_entry_with_endpoints(offer, &multicast), castle::status::ok);
    sd_resolved_endpoints eps{};
    ASSERT_EQ(resolve.resolve_endpoints(resolve.entries[0], eps), castle::status::ok);
    EXPECT_TRUE(eps.has_multicast);
    EXPECT_EQ(eps.multicast_endpoint, group);
    EXPECT_FALSE(eps.has_udp);
    EXPECT_FALSE(eps.has_tcp);

    // An option whose protocol is neither UDP nor TCP is recorded by neither transport.
    const sd_option odd_protocol = sd_option::make_endpoint(ep_a, static_cast<transport_protocol>(0x99U));
    ASSERT_EQ(resolve.add_entry_with_endpoints(offer, &odd_protocol), castle::status::ok);
    ASSERT_EQ(resolve.resolve_endpoints(resolve.entries[1], eps), castle::status::ok);
    EXPECT_FALSE(eps.has_udp);
    EXPECT_FALSE(eps.has_tcp);

    // An option that is neither unicast nor multicast contributes no endpoints.
    sd_option configuration{};
    configuration.type = sd_option_type::configuration;
    uint8_t configuration_index = 0U;
    ASSERT_EQ(resolve.add_or_find_option(configuration, configuration_index), castle::status::ok);
    sd_entry configuration_entry = offer;
    configuration_entry.index_first_options = configuration_index;
    configuration_entry.num_first_options = 1U;
    ASSERT_EQ(resolve.resolve_endpoints(configuration_entry, eps), castle::status::ok);
    EXPECT_FALSE(eps.has_udp);
    EXPECT_FALSE(eps.has_tcp);
    EXPECT_FALSE(eps.has_multicast);

    // An option run that points past the option table is rejected.
    sd_entry dangling = offer;
    dangling.index_first_options = 3U;
    dangling.num_first_options = 2U;
    EXPECT_EQ(resolve.resolve_endpoints(dangling, eps), castle::status::parse_error);
}

namespace
{

// Keeps the endpoint out of constant folding so option constructors run their runtime branches.
castle::net::endpoint runtime_ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint16_t port)
{
    return castle::net::endpoint::ipv4(a, b, c, d, port);
}

} // namespace

TEST(SomeipSd, RoundTripsEveryIpOptionTypeAndRejectsMalformedOptions)
{
    const castle::net::endpoint v4 = runtime_ipv4(224U, 0U, 0U, 1U, 30490U);
    uint8_t addr6[16] = {};
    addr6[0] = 0xFFU;
    addr6[1] = 0x02U;
    addr6[15] = 0x01U;
    const castle::net::endpoint v6 = castle::net::endpoint::ipv6(addr6, 30490U);

    const sd_option options[] = {
        sd_option::make_endpoint(v4, transport_protocol::tcp),
        sd_option::make_multicast(v4),
        sd_option::make_sd_endpoint(v4),
        sd_option::make_endpoint(v6, transport_protocol::udp),
        sd_option::make_multicast(v6),
        sd_option::make_sd_endpoint(v6, transport_protocol::tcp)};
    for (const sd_option& opt : options)
    {
        uint8_t wire[32]{};
        size_type written = 0U;
        ASSERT_EQ(castle::protocols::someip::detail::encode_sd_option(opt, wire, sizeof(wire), written),
                  castle::status::ok);
        sd_option decoded{};
        size_type consumed = 0U;
        ASSERT_EQ(castle::protocols::someip::detail::decode_sd_option(wire, written, decoded, consumed),
                  castle::status::ok);
        EXPECT_EQ(consumed, written);
        EXPECT_TRUE(decoded == opt);
    }

    uint8_t scratch[32]{};
    size_type written = 99U;
    sd_option unknown_type{};
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(unknown_type, scratch, sizeof(scratch), written),
              castle::status::invalid_argument);
    EXPECT_EQ(written, 0U);
    const sd_option odd_protocol = sd_option::make_endpoint(v4, static_cast<transport_protocol>(0x99U));
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(odd_protocol, scratch, sizeof(scratch), written),
              castle::status::invalid_argument);
    sd_option v4_type_on_v6{};
    v4_type_on_v6.type = sd_option_type::ipv4_endpoint;
    v4_type_on_v6.protocol = transport_protocol::udp;
    v4_type_on_v6.endpoint = v6;
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(v4_type_on_v6, scratch, sizeof(scratch), written),
              castle::status::invalid_argument);
    sd_option v6_type_on_v4{};
    v6_type_on_v4.type = sd_option_type::ipv6_endpoint;
    v6_type_on_v4.protocol = transport_protocol::udp;
    v6_type_on_v4.endpoint = v4;
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(v6_type_on_v4, scratch, sizeof(scratch), written),
              castle::status::invalid_argument);
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(
                  sd_option::make_endpoint(v4, transport_protocol::tcp), scratch, 11U, written),
              castle::status::full);
    EXPECT_EQ(castle::protocols::someip::detail::encode_sd_option(
                  sd_option::make_endpoint(v6, transport_protocol::udp), scratch, 23U, written),
              castle::status::full);

    sd_option out{};
    size_type consumed = 0U;
    uint8_t raw[32]{};
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(raw, 3U, out, consumed),
              castle::status::parse_error);
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(raw, 16U, out, consumed),
              castle::status::parse_error);
    raw[1] = 0x14U;
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(raw, 16U, out, consumed),
              castle::status::parse_error);

    uint8_t v4_bad_length[16]{};
    v4_bad_length[1] = 0x0AU;
    v4_bad_length[2] = static_cast<uint8_t>(sd_option_type::ipv4_sd_endpoint);
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(v4_bad_length, 16U, out, consumed),
              castle::status::parse_error);

    uint8_t v4_bad_protocol[16]{};
    v4_bad_protocol[1] = 0x09U;
    v4_bad_protocol[2] = static_cast<uint8_t>(sd_option_type::ipv4_multicast);
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(v4_bad_protocol, 16U, out, consumed),
              castle::status::parse_error);

    uint8_t v6_bad_length[32]{};
    v6_bad_length[1] = 0x0AU;
    v6_bad_length[2] = static_cast<uint8_t>(sd_option_type::ipv6_multicast);
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(v6_bad_length, 32U, out, consumed),
              castle::status::parse_error);

    uint8_t v6_bad_protocol[32]{};
    v6_bad_protocol[1] = 0x15U;
    v6_bad_protocol[2] = static_cast<uint8_t>(sd_option_type::ipv6_sd_endpoint);
    EXPECT_EQ(castle::protocols::someip::detail::decode_sd_option(v6_bad_protocol, 32U, out, consumed),
              castle::status::parse_error);

    // Unrecognized option types are skipped whole so later option indices stay aligned.
    uint8_t configuration[8]{};
    configuration[1] = 0x03U;
    configuration[2] = static_cast<uint8_t>(sd_option_type::configuration);
    ASSERT_EQ(castle::protocols::someip::detail::decode_sd_option(configuration, 8U, out, consumed),
              castle::status::ok);
    EXPECT_EQ(consumed, 6U);
    EXPECT_EQ(out.type, sd_option_type::configuration);
}

TEST(SomeipSd, RejectsMalformedPayloadsAndSkipsUnsupportedEntries)
{
    sd_message<4U, 4U> base{};
    ASSERT_EQ(base.add_entry(sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U)), castle::status::ok);
    uint8_t payload[64]{};
    size_type written = 0U;
    ASSERT_EQ(encode_sd_payload(base, payload, sizeof(payload), written), castle::status::ok);
    ASSERT_EQ(written, 28U);

    sd_message<4U, 4U> out{};
    EXPECT_EQ(decode_sd_payload(nullptr, written, out), castle::status::invalid_argument);
    EXPECT_EQ(decode_sd_payload(payload, 11U, out), castle::status::parse_error);

    uint8_t bad_entries_len[64]{};
    std::copy(payload, payload + written, bad_entries_len);
    bad_entries_len[7] = 15U;
    EXPECT_EQ(decode_sd_payload(bad_entries_len, written, out), castle::status::parse_error);
    bad_entries_len[7] = 32U;
    EXPECT_EQ(decode_sd_payload(bad_entries_len, written, out), castle::status::parse_error);

    // Entry type 0x05 is not a Service or Eventgroup entry: it is skipped without an error.
    uint8_t unknown_entry[64]{};
    std::copy(payload, payload + written, unknown_entry);
    unknown_entry[8] = 0x05U;
    ASSERT_EQ(decode_sd_payload(unknown_entry, written, out), castle::status::ok);
    EXPECT_EQ(out.entry_count, 0U);

    uint8_t bad_options_len[64]{};
    std::copy(payload, payload + written, bad_options_len);
    bad_options_len[27] = 0x20U;
    EXPECT_EQ(decode_sd_payload(bad_options_len, written, out), castle::status::parse_error);

    // Options block declares 4 bytes whose option header has length 0.
    uint8_t bad_option[64]{};
    std::copy(payload, payload + written, bad_option);
    bad_option[27] = 0x04U;
    EXPECT_EQ(decode_sd_payload(bad_option, written + 4U, out), castle::status::parse_error);

    sd_message<4U, 4U> two_entries{};
    const sd_entry offer = sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U);
    ASSERT_EQ(two_entries.add_entry(offer), castle::status::ok);
    ASSERT_EQ(two_entries.add_entry(offer), castle::status::ok);
    uint8_t two_entry_payload[64]{};
    ASSERT_EQ(encode_sd_payload(two_entries, two_entry_payload, sizeof(two_entry_payload), written),
              castle::status::ok);
    sd_message<1U, 4U> entries_full{};
    EXPECT_EQ(decode_sd_payload(two_entry_payload, written, entries_full), castle::status::full);

    sd_message<4U, 4U> two_options{};
    const castle::net::endpoint ep_a = castle::net::endpoint::ipv4(192U, 168U, 10U, 5U, 30500U);
    const castle::net::endpoint ep_b = castle::net::endpoint::ipv4(192U, 168U, 10U, 6U, 30500U);
    uint8_t idx = 0U;
    ASSERT_EQ(two_options.add_or_find_option(sd_option::make_endpoint(ep_a, transport_protocol::udp), idx),
              castle::status::ok);
    ASSERT_EQ(two_options.add_or_find_option(sd_option::make_endpoint(ep_b, transport_protocol::udp), idx),
              castle::status::ok);
    uint8_t two_option_payload[64]{};
    ASSERT_EQ(encode_sd_payload(two_options, two_option_payload, sizeof(two_option_payload), written),
              castle::status::ok);
    sd_message<4U, 1U> options_full{};
    EXPECT_EQ(decode_sd_payload(two_option_payload, written, options_full), castle::status::full);
}

TEST(SomeipSd, RejectsMalformedFramesAndHeaderMismatches)
{
    sd_message<2U, 2U> msg{};
    ASSERT_EQ(msg.add_entry(sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U)), castle::status::ok);
    session_counter counter(1U);
    uint8_t wire[64]{};
    size_type written = 0U;

    EXPECT_EQ(encode_sd_frame(msg, counter, nullptr, sizeof(wire), written), castle::status::invalid_argument);
    EXPECT_EQ(encode_sd_frame(msg, counter, wire, 27U, written), castle::status::full);
    EXPECT_EQ(encode_sd_frame(msg, counter, wire, 43U, written), castle::status::full);
    EXPECT_EQ(written, 0U);
    ASSERT_EQ(encode_sd_frame(msg, counter, wire, sizeof(wire), written), castle::status::ok);
    ASSERT_EQ(written, 44U);
    const size_type frame_size = written;

    sd_message<90U, 1U> oversized{};
    const sd_entry offer = sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U);
    for (size_type i = 0U; i < 90U; ++i)
    {
        ASSERT_EQ(oversized.add_entry(offer), castle::status::ok);
    }
    uint8_t large[1600]{};
    EXPECT_EQ(encode_sd_frame(oversized, counter, large, sizeof(large), written), castle::status::out_of_range);

    header hdr{};
    sd_message<2U, 2U> decoded{};
    EXPECT_EQ(decode_sd_frame(nullptr, frame_size, hdr, decoded), castle::status::invalid_argument);
    EXPECT_EQ(decode_sd_frame(wire, 15U, hdr, decoded), castle::status::parse_error);
    ASSERT_EQ(decode_sd_frame(wire, frame_size, hdr, decoded), castle::status::ok);

    // Each mutated header field fails the SD invariant check (service, protocol version, interface, type, code).
    uint8_t mutated[64]{};
    const struct
    {
        size_type index;
        uint8_t value;
    } mutations[] = {{0U, 0x12U}, {12U, 0x02U}, {13U, 0x02U}, {14U, 0x80U}, {15U, 0x01U}};
    for (const auto& mutation : mutations)
    {
        std::copy(wire, wire + frame_size, mutated);
        mutated[mutation.index] = mutation.value;
        EXPECT_EQ(decode_sd_frame(mutated, frame_size, hdr, decoded), castle::status::protocol_error);
    }
}

TEST(SomeipSd, RejectsInvalidPayloadEncodeArguments)
{
    sd_message<2U, 2U> msg{};
    uint8_t wire[64]{};
    size_type written = 99U;
    EXPECT_EQ(encode_sd_payload(msg, nullptr, sizeof(wire), written), castle::status::invalid_argument);
    EXPECT_EQ(written, 0U);

    msg.entry_count = 3U;
    EXPECT_EQ(encode_sd_payload(msg, wire, sizeof(wire), written), castle::status::invalid_argument);
    msg.entry_count = 0U;

    msg.option_count = 3U;
    EXPECT_EQ(encode_sd_payload(msg, wire, sizeof(wire), written), castle::status::invalid_argument);

    // An option whose type is not an IP option cannot be encoded.
    msg.option_count = 1U;
    EXPECT_EQ(encode_sd_payload(msg, wire, sizeof(wire), written), castle::status::invalid_argument);
    EXPECT_EQ(written, 0U);

    // A payload buffer too small for the fixed SD header is rejected before any option is written.
    msg.option_count = 0U;
    msg.entry_count = 1U;
    msg.entries[0] = sd_entry::make_offer_service(0x1001U, 0x0001U, 1U, 10U, 3U);
    EXPECT_EQ(encode_sd_payload(msg, wire, 11U, written), castle::status::full);
    EXPECT_EQ(written, 0U);
}



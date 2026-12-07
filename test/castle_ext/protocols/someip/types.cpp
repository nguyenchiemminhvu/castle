#include <gtest/gtest.h>

#include "castle_ext/protocols/someip/types.hpp"

using namespace castle::protocols::someip;

TEST(SomeipTypes, IdentifierAndMessageTypePredicates)
{
    EXPECT_TRUE(is_method_id(0x0000U));
    EXPECT_TRUE(is_method_id(0x0123U));
    EXPECT_TRUE(is_method_id(0x7FFFU));
    EXPECT_FALSE(is_event_id(0x7FFFU));

    EXPECT_TRUE(is_event_id(0x8000U));
    EXPECT_TRUE(is_event_id(0x8001U));
    EXPECT_TRUE(is_event_id(sd_method_id));
    EXPECT_FALSE(is_method_id(0x8001U));

    EXPECT_FALSE(has_tp_flag(message_type::request));
    EXPECT_TRUE(has_tp_flag(message_type::tp_request));
    EXPECT_EQ(without_tp_flag(message_type::tp_response), message_type::response);
    EXPECT_EQ(without_tp_flag(message_type::notification), message_type::notification);

    EXPECT_TRUE(is_valid_message_type(static_cast<uint8_t>(message_type::request)));
    EXPECT_TRUE(is_valid_message_type(static_cast<uint8_t>(message_type::tp_notification)));
    EXPECT_TRUE(is_valid_message_type(static_cast<uint8_t>(message_type::error)));
    EXPECT_FALSE(is_valid_message_type(0x03U));
    EXPECT_FALSE(is_valid_message_type(0xFFU));
}

TEST(SomeipTypes, MulticastEndpointDetectionAndReturnCodeMapping)
{
    EXPECT_TRUE(is_multicast_endpoint(castle::net::endpoint::ipv4(224U, 0U, 0U, 1U, 30490U)));
    EXPECT_TRUE(is_multicast_endpoint(castle::net::endpoint::ipv4(239U, 255U, 255U, 251U, 30490U)));
    EXPECT_FALSE(is_multicast_endpoint(castle::net::endpoint::loopback_ipv4(30490U)));
    EXPECT_FALSE(is_multicast_endpoint(castle::net::endpoint::ipv4(240U, 0U, 0U, 1U, 30490U)));

    uint8_t mcast_v6[16] = {};
    mcast_v6[0] = 0xFFU;
    mcast_v6[1] = 0x02U;
    mcast_v6[15] = 0xFBU;
    EXPECT_TRUE(is_multicast_endpoint(castle::net::endpoint::ipv6(mcast_v6, 30490U)));
    EXPECT_FALSE(is_multicast_endpoint(castle::net::endpoint::loopback_ipv6(30490U)));

    EXPECT_EQ(to_status(return_code::ok), castle::status::ok);
    EXPECT_EQ(to_status(return_code::unknown_service), castle::status::not_found);
    EXPECT_EQ(to_status(return_code::unknown_method), castle::status::not_found);
    EXPECT_EQ(to_status(return_code::not_ready), castle::status::unavailable);
    EXPECT_EQ(to_status(return_code::not_reachable), castle::status::unavailable);
    EXPECT_EQ(to_status(return_code::timeout), castle::status::time_out);
    EXPECT_EQ(to_status(return_code::wrong_protocol_version), castle::status::unsupported);
    EXPECT_EQ(to_status(return_code::wrong_interface_version), castle::status::unsupported);
    EXPECT_EQ(to_status(return_code::malformed_message), castle::status::parse_error);
    EXPECT_EQ(to_status(return_code::e2e_no_new_data), castle::status::empty);
    EXPECT_EQ(to_status(return_code::not_ok), castle::status::protocol_error);
    EXPECT_EQ(to_status(return_code::wrong_message_type), castle::status::protocol_error);
}

TEST(SomeipTypes, CompositeIdsSessionCounterAndMessageBuffer)
{
    const message_id mid(0x1234U, 0x5678U);
    EXPECT_EQ(mid.to_u32(), 0x12345678UL);
    EXPECT_EQ(message_id::from_u32(0x12345678UL), mid);
    EXPECT_NE(message_id(0x1234U, 0x0001U), mid);

    const request_id rid(0x0042U, 0x0099U);
    EXPECT_EQ(rid.to_u32(), 0x00420099UL);
    EXPECT_EQ(request_id::from_u32(0x00420099UL), rid);
    EXPECT_NE(request_id(0x0042U, 0x0001U), rid);

    session_counter counter(0U);
    EXPECT_EQ(counter.current(), 1U);
    EXPECT_TRUE(counter.reboot_flag());
    EXPECT_EQ(counter.next(), 1U);
    EXPECT_EQ(counter.next(), 2U);

    counter.reset(0xFFFFU);
    EXPECT_TRUE(counter.reboot_flag());
    EXPECT_EQ(counter.next(), 0xFFFFU);
    EXPECT_FALSE(counter.reboot_flag());
    EXPECT_EQ(counter.next(), 1U);

    header req_hdr{};
    req_hdr.service_id = 0x1001U;
    req_hdr.method_id = 0x0002U;
    req_hdr.client_id = 0x0300U;
    req_hdr.session_id = 0x0007U;
    const header rep_hdr = req_hdr.make_reply(return_code::ok, message_type::response, 12U);
    EXPECT_EQ(rep_hdr.service_id, 0x1001U);
    EXPECT_EQ(rep_hdr.method_id, 0x0002U);
    EXPECT_EQ(rep_hdr.client_id, 0x0300U);
    EXPECT_EQ(rep_hdr.session_id, 0x0007U);
    EXPECT_EQ(rep_hdr.payload_size(), 12U);
    EXPECT_EQ(rep_hdr.type, message_type::response);

    message<8U> msg;
    const uint8_t bytes[4] = {1U, 2U, 3U, 4U};
    EXPECT_EQ(msg.set_payload(nullptr, 1U), castle::status::invalid_argument);
    EXPECT_EQ(msg.set_payload(bytes, 9U), castle::status::full);
    EXPECT_EQ(msg.set_payload(bytes, 4U), castle::status::ok);
    EXPECT_EQ(msg.hdr.length, 12U);
    EXPECT_EQ(msg.payload_view().size(), 4U);
    msg.clear();
    EXPECT_EQ(msg.size, 0U);
}

TEST(SomeipTypes, RecognizesEveryDefinedMessageTypeIncludingTpVariants)
{
    const message_type defined[] = {
        message_type::request,
        message_type::request_no_return,
        message_type::notification,
        message_type::request_ack,
        message_type::response,
        message_type::error,
        message_type::response_ack,
        message_type::error_ack,
        message_type::tp_request,
        message_type::tp_request_no_return,
        message_type::tp_notification,
        message_type::tp_request_ack,
        message_type::tp_response,
        message_type::tp_error,
        message_type::tp_response_ack,
        message_type::tp_error_ack};
    for (message_type type : defined)
    {
        EXPECT_TRUE(is_valid_message_type(static_cast<uint8_t>(type)));
    }
    EXPECT_FALSE(is_valid_message_type(0x41U));
    EXPECT_FALSE(is_valid_message_type(0xA2U));
}

TEST(SomeipTypes, IdentityComparisonsRequireEveryComponentToMatch)
{
    const message_id mid(0x1234U, 0x5678U);
    EXPECT_TRUE(mid == message_id(0x1234U, 0x5678U));
    EXPECT_FALSE(message_id(0x1235U, 0x5678U) == mid);
    EXPECT_TRUE(message_id(0x1235U, 0x5678U) != mid);

    const request_id rid(0x0042U, 0x0099U);
    EXPECT_TRUE(rid == request_id(0x0042U, 0x0099U));
    EXPECT_FALSE(request_id(0x0043U, 0x0099U) == rid);
    EXPECT_TRUE(request_id(0x0043U, 0x0099U) != rid);

    const castle::net::endpoint loopback = castle::net::endpoint::loopback_ipv4(30490U);
    const transport_endpoint udp_ep(loopback, transport_protocol::udp);
    const transport_endpoint tcp_ep(loopback, transport_protocol::tcp);
    EXPECT_TRUE(udp_ep == transport_endpoint(loopback, transport_protocol::udp));
    EXPECT_FALSE(udp_ep == tcp_ep);
    EXPECT_TRUE(udp_ep != tcp_ep);
}

TEST(SomeipTypes, SessionCounterSeedsAndResetsFromNonZeroAndZero)
{
    // Volatile seeds keep the constructor from being folded at compile time.
    volatile uint16_t runtime_seed = 5U;
    session_counter seeded(runtime_seed);
    EXPECT_EQ(seeded.current(), 5U);
    EXPECT_TRUE(seeded.reboot_flag());

    volatile uint16_t runtime_zero = 0U;
    session_counter zero_seeded(runtime_zero);
    EXPECT_EQ(zero_seeded.current(), 1U);

    seeded.reset(0U);
    EXPECT_EQ(seeded.current(), 1U);
    EXPECT_TRUE(seeded.reboot_flag());
}

TEST(SomeipTypes, IdentifiesMagicCookieAndServiceDiscoveryHeaders)
{
    header cookie{};
    cookie.service_id = magic_cookie_service_id;
    cookie.method_id = magic_cookie_client_method_id;
    cookie.length = magic_cookie_length;
    EXPECT_TRUE(cookie.is_magic_cookie());
    cookie.method_id = magic_cookie_server_method_id;
    EXPECT_TRUE(cookie.is_magic_cookie());
    cookie.method_id = 0x1234U;
    EXPECT_FALSE(cookie.is_magic_cookie());
    cookie.method_id = magic_cookie_client_method_id;
    cookie.length = magic_cookie_length + 1U;
    EXPECT_FALSE(cookie.is_magic_cookie());
    cookie.length = magic_cookie_length;
    cookie.service_id = 0x1234U;
    EXPECT_FALSE(cookie.is_magic_cookie());

    header sd_hdr{};
    sd_hdr.service_id = sd_service_id;
    sd_hdr.method_id = sd_method_id;
    EXPECT_TRUE(sd_hdr.is_sd());
    sd_hdr.method_id = 0x0001U;
    EXPECT_FALSE(sd_hdr.is_sd());
    sd_hdr.service_id = 0x0001U;
    sd_hdr.method_id = sd_method_id;
    EXPECT_FALSE(sd_hdr.is_sd());
}

TEST(SomeipTypes, MessagePayloadAcceptsEmptyNullSpan)
{
    message<4U> msg;
    EXPECT_EQ(msg.set_payload(nullptr, 0U), castle::status::ok);
    EXPECT_EQ(msg.size, 0U);
}

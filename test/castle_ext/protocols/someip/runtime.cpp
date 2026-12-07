#include <gtest/gtest.h>

#include "castle_ext/protocols/someip/runtime.hpp"

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

#include <sys/resource.h>

using namespace castle::protocols::someip;
using castle::size_type;
using castle::net::endpoint;

namespace
{

struct test_runtime_config : default_runtime_config
{
    static CASTLE_CONSTEXPR size_type max_services = 4U;
    static CASTLE_CONSTEXPR size_type max_clients = 4U;
    static CASTLE_CONSTEXPR size_type max_tcp_payload_size = 3200U;
    static CASTLE_CONSTEXPR size_type tcp_recv_chunk_size = 512U;
};

using node_t = basic_runtime<test_runtime_config>;

struct tiny_bindings_config : test_runtime_config
{
    static CASTLE_CONSTEXPR size_type max_udp_bindings = 2U;
    static CASTLE_CONSTEXPR size_type max_tcp_bindings = 1U;
    static CASTLE_CONSTEXPR size_type max_tcp_client_conns = 1U;
};

using tiny_node_t = basic_runtime<tiny_bindings_config>;

struct math_request
{
    int32_t lhs = 0;
    int32_t rhs = 0;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(lhs, rhs);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(lhs, rhs);
    }
};

struct math_response
{
    int64_t sum = 0;
    int64_t product = 0;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(sum, product);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(sum, product);
    }
};

struct bulk_scan_chunk
{
    uint32_t frame_seq = 0U;
    castle::dsa::string<24U> sensor_tag{};
    castle::dsa::vector<uint32_t, 500U> bins{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(frame_seq, sensor_tag, bins);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(frame_seq, sensor_tag, bins);
    }
};

void pump_pair(node_t& server_node, node_t& client_node, uint32_t& now_ms, size_type rounds = 6U)
{
    for (size_type i = 0U; i < rounds; ++i)
    {
        now_ms += 5U;
        (void)server_node.poll(now_ms, 2);
        (void)client_node.poll(now_ms, 2);
    }
}

using sd_message_t = sd_message<16U, 16U>;
constexpr size_type raw_capacity = 2048U;

// Plain UDP socket acting as a peer the runtime talks to without owning the other end.
struct raw_udp
{
    castle::net::udp_socket sock{};
    uint8_t buffer[raw_capacity] = {};
    size_type size = 0U;
    endpoint from{};
    session_counter sd_session{1U};

    castle::status open(endpoint const& local = endpoint::loopback_ipv4(0U))
    {
        castle::status st = sock.open(local.family(), true);
        if (!castle::succeeded(st))
        {
            return st;
        }
        return sock.bind(local);
    }

    endpoint local_address()
    {
        endpoint ep{};
        (void)sock.local_endpoint(ep);
        return ep;
    }

    castle::status send_raw(endpoint const& to, uint8_t const* data, size_type len)
    {
        size_type sent = 0U;
        castle::status st = sock.send_to(data, len, to, sent);
        if (castle::succeeded(st) && sent != len)
        {
            return castle::status::data_loss;
        }
        return st;
    }

    void send(endpoint const& to, uint8_t const* data, size_type len)
    {
        ASSERT_EQ(send_raw(to, data, len), castle::status::ok);
    }

    bool receive()
    {
        size = 0U;
        return castle::succeeded(sock.receive_from(buffer, sizeof(buffer), size, from));
    }

    size_type drain()
    {
        size_type count = 0U;
        while (receive())
        {
            ++count;
        }
        return count;
    }

    void send_sd(endpoint const& to, sd_message_t const& msg)
    {
        size_type len = 0U;
        ASSERT_EQ(encode_sd_frame(msg, sd_session, buffer, sizeof(buffer), len), castle::status::ok);
        send(to, buffer, len);
    }

    bool receive_sd(header& hdr, sd_message_t& msg)
    {
        return receive() && castle::succeeded(decode_sd_frame(buffer, size, hdr, msg));
    }
};

header make_rpc_header(uint16_t service, uint16_t method, uint16_t session, message_type type)
{
    header hdr{};
    hdr.service_id = service;
    hdr.method_id = method;
    hdr.client_id = 0x0777U;
    hdr.session_id = session;
    hdr.proto_version = protocol_version;
    hdr.interface_version = default_interface_version;
    hdr.type = type;
    hdr.code = return_code::ok;
    return hdr;
}

size_type encode_rpc(header const& hdr, uint8_t const* payload, size_type payload_size,
                     uint8_t* out, size_type capacity)
{
    size_type len = 0U;
    EXPECT_EQ(encode_frame(hdr, payload, payload_size, out, capacity, len), castle::status::ok);
    return len;
}

constexpr uint8_t ipv6_multicast_group[16] = {
    0xFFU, 0x02U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U,
    0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0x00U, 0xFBU};

struct oversized_blob
{
    castle::dsa::array<uint8_t, 3300U> bytes{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(bytes);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(bytes);
    }
};

void connect_unicast_sd_pair(node_t& a, node_t& b)
{
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 500U;
    cfg.find_retry_ms = 200U;

    ASSERT_EQ(a.open_sd(cfg), castle::status::ok);
    ASSERT_EQ(b.open_sd(cfg), castle::status::ok);
    ASSERT_EQ(a.add_sd_peer(b.sd_local_endpoint()), castle::status::ok);
    ASSERT_EQ(b.add_sd_peer(a.sd_local_endpoint()), castle::status::ok);
}

// Sends one RPC frame from `peer`, lets `node` process it synchronously, and decodes the reply if one was sent.
bool send_rpc_and_poll(node_t& node, raw_udp& peer, endpoint const& target, header const& hdr,
                       uint8_t const* payload, size_type payload_size, header& reply)
{
    uint8_t frame[raw_capacity] = {};
    size_type len = encode_rpc(hdr, payload, payload_size, frame, sizeof(frame));
    peer.drain();
    peer.send(target, frame, len);
    (void)node.poll(0U, 0);
    return peer.receive() && castle::succeeded(decode_header(peer.buffer, peer.size, reply));
}

sd_message_t single_entry_message(sd_entry const& entry, sd_option const* first = nullptr,
                                  sd_option const* second = nullptr)
{
    sd_message_t msg{};
    (void)msg.add_entry_with_endpoints(entry, first, second);
    return msg;
}

// Delivers a provider-side SD message to `client_sd` and lets `client` process it.
void deliver_sd(node_t& client, raw_udp& provider, endpoint const& client_sd, sd_message_t const& msg,
                uint32_t now_ms)
{
    provider.send_sd(client_sd, msg);
    (void)client.poll(now_ms, 0);
}

// Listening TCP socket the runtime connects to; accepted peers are owned by the test.
struct raw_tcp_listener
{
    castle::net::tcp_socket listener{};

    castle::status open()
    {
        castle::status st = listener.open(castle::net::address_family::ipv4, true);
        if (!castle::succeeded(st))
        {
            return st;
        }
        st = listener.bind(endpoint::loopback_ipv4(0U));
        if (!castle::succeeded(st))
        {
            return st;
        }
        return listener.listen(8);
    }

    endpoint address()
    {
        endpoint ep{};
        (void)listener.local_endpoint(ep);
        return ep;
    }

    castle::status accept(castle::net::tcp_socket& peer)
    {
        castle::status st = listener.wait_readable(1000);
        if (!castle::succeeded(st))
        {
            return st;
        }
        endpoint remote{};
        st = listener.accept(peer, remote);
        if (castle::succeeded(st))
        {
            (void)peer.set_no_delay(true);
        }
        return st;
    }
};

size_type read_tcp(castle::net::tcp_socket& sock, uint8_t* buffer, size_type capacity, int timeout_ms)
{
    size_type received = 0U;
    if (castle::succeeded(sock.wait_readable(timeout_ms)))
    {
        (void)sock.receive_some(buffer, capacity, received);
    }
    return received;
}

void write_tcp(castle::net::tcp_socket& sock, uint8_t const* data, size_type size)
{
    size_type sent = 0U;
    ASSERT_EQ(sock.send_all(data, size, sent), castle::status::ok);
    ASSERT_EQ(sent, size);
}

void append_bytes(uint8_t* dst, size_type& size, uint8_t const* src, size_type count)
{
    for (size_type i = 0U; i < count; ++i)
    {
        dst[size + i] = src[i];
    }
    size += count;
}

// Lowers the soft descriptor limit so that socket creation fails with EMFILE until destruction.
class descriptor_limit_guard
{
public:
    explicit descriptor_limit_guard(rlim_t allowed)
    {
        (void)getrlimit(RLIMIT_NOFILE, &saved_);
        rlimit lowered = saved_;
        lowered.rlim_cur = allowed;
        (void)setrlimit(RLIMIT_NOFILE, &lowered);
    }

    ~descriptor_limit_guard()
    {
        (void)setrlimit(RLIMIT_NOFILE, &saved_);
    }

    descriptor_limit_guard(descriptor_limit_guard const&) = delete;
    descriptor_limit_guard& operator=(descriptor_limit_guard const&) = delete;

private:
    rlimit saved_{};
};

} // namespace

TEST(SomeipRuntime, EnforcesPrsSomeip00162PortSharingAndMultiInstanceIsolation)
{
    node_t server_node;
    node_t client_node;
    connect_unicast_sd_pair(server_node, client_node);

    // Service 0x1001 Instance 1 opens an ephemeral UDP port.
    service_handle svc_a_inst1{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc_a_inst1),
        castle::status::ok);

    service_instance_info info_a1{};
    ASSERT_EQ(server_node.service_info(svc_a_inst1, info_a1), castle::status::ok);
    ASSERT_NE(info_a1.udp_endpoint.port(), 0U);

    // Duplicate (service_id, instance_id) is rejected.
    service_handle dup{};
    EXPECT_EQ(
        server_node.create_service(
            service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), dup),
        castle::status::already_exists);

    // PRS_SOMEIP_00162: Second instance of the SAME Service ID on the SAME port is rejected.
    service_handle bad_same_port{};
    EXPECT_EQ(
        server_node.create_service(
            service_config::udp(0x1001U, 2U, info_a1.udp_endpoint), bad_same_port),
        castle::status::invalid_config);

    // PRS_SOMEIP_00162: Different Service ID (0x2002) CAN share the exact same UDP port!
    service_handle svc_b_shared{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x2002U, 1U, info_a1.udp_endpoint), svc_b_shared),
        castle::status::ok);

    // Second instance of Service 0x1001 (Instance 2) on a DIFFERENT UDP port succeeds.
    service_handle svc_a_inst2{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x1001U, 2U, endpoint::loopback_ipv4(0U)), svc_a_inst2),
        castle::status::ok);

    ASSERT_EQ(
        (server_node.register_typed_method<math_request, math_response>(
            svc_a_inst1, 0x0001U,
            [](message_view const&, math_request const& req, math_response& res)
            {
                res.sum = static_cast<int64_t>(req.lhs) + req.rhs;
                res.product = 101;
                return return_code::ok;
            })),
        castle::status::ok);

    ASSERT_EQ(
        (server_node.register_typed_method<math_request, math_response>(
            svc_a_inst2, 0x0001U,
            [](message_view const&, math_request const& req, math_response& res)
            {
                res.sum = static_cast<int64_t>(req.lhs) + req.rhs;
                res.product = 202;
                return return_code::ok;
            })),
        castle::status::ok);

    ASSERT_EQ(
        (server_node.register_typed_method<math_request, math_response>(
            svc_b_shared, 0x0001U,
            [](message_view const&, math_request const& req, math_response& res)
            {
                res.sum = static_cast<int64_t>(req.lhs) - req.rhs;
                res.product = 999;
                return return_code::ok;
            })),
        castle::status::ok);

    uint32_t now_ms = 10U;
    ASSERT_EQ(server_node.offer_service(svc_a_inst1, now_ms), castle::status::ok);
    ASSERT_EQ(server_node.offer_service(svc_a_inst2, now_ms), castle::status::ok);
    ASSERT_EQ(server_node.offer_service(svc_b_shared, now_ms), castle::status::ok);

    // Client node creates three clients sharing one client UDP socket.
    client_handle cli_a1{};
    client_handle cli_a2{};
    client_handle cli_b1{};
    ASSERT_EQ(client_node.create_client(client_config::udp(0x0101U, 0x1001U, 1U), cli_a1), castle::status::ok);
    ASSERT_EQ(client_node.create_client(client_config::udp(0x0102U, 0x1001U, 2U), cli_a2), castle::status::ok);
    ASSERT_EQ(client_node.create_client(client_config::udp(0x0103U, 0x2002U, 1U), cli_b1), castle::status::ok);

    pump_pair(server_node, client_node, now_ms, 8U);
    ASSERT_TRUE(client_node.is_service_available(cli_a1));
    ASSERT_TRUE(client_node.is_service_available(cli_a2));
    ASSERT_TRUE(client_node.is_service_available(cli_b1));

    int64_t tag_a1 = 0;
    int64_t tag_a2 = 0;
    int64_t tag_b1 = 0;
    math_request req{15, 5};
    ASSERT_EQ(
        (client_node.request_typed<math_request, math_response>(
            cli_a1, 0x0001U, req,
            [&tag_a1](message_view const& v, castle::status st, math_response const* res)
            {
                if (castle::succeeded(st) && res != nullptr && v.instance_id == 1U)
                {
                    tag_a1 = res->sum + res->product;
                }
            })),
        castle::status::ok);
    ASSERT_EQ(
        (client_node.request_typed<math_request, math_response>(
            cli_a2, 0x0001U, req,
            [&tag_a2](message_view const& v, castle::status st, math_response const* res)
            {
                if (castle::succeeded(st) && res != nullptr && v.instance_id == 2U)
                {
                    tag_a2 = res->sum + res->product;
                }
            })),
        castle::status::ok);
    ASSERT_EQ(
        (client_node.request_typed<math_request, math_response>(
            cli_b1, 0x0001U, req,
            [&tag_b1](message_view const&, castle::status st, math_response const* res)
            {
                if (castle::succeeded(st) && res != nullptr)
                {
                    tag_b1 = res->sum + res->product;
                }
            })),
        castle::status::ok);

    pump_pair(server_node, client_node, now_ms, 8U);
    EXPECT_EQ(tag_a1, 20 + 101);
    EXPECT_EQ(tag_a2, 20 + 202);
    EXPECT_EQ(tag_b1, 10 + 999);
}

TEST(SomeipRuntime, MultiEventGroupEventsDeduplicateNotificationsAndHandleUnsubscribe)
{
    node_t server_node;
    node_t client_node;
    connect_unicast_sd_pair(server_node, client_node);

    service_handle svc{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x3000U, 1U, endpoint::loopback_ipv4(0U), 2U, 5U), svc),
        castle::status::ok);

    // Event 0x8001 belongs to BOTH EventGroup 1 and EventGroup 2; Event 0x8002 belongs to Group 2 only.
    const uint16_t both_groups[2] = {0x0001U, 0x0002U};
    ASSERT_EQ(server_node.register_event(svc, 0x8001U, both_groups), castle::status::ok);
    ASSERT_EQ(server_node.register_event(svc, 0x8002U, 0x0002U), castle::status::ok);

    client_handle cli_both{};
    client_handle cli_g1_only{};
    ASSERT_EQ(
        client_node.create_client(client_config::udp(0x0201U, 0x3000U, 1U, endpoint::loopback_ipv4(0U), 2U), cli_both),
        castle::status::ok);
    ASSERT_EQ(
        client_node.create_client(client_config::udp(0x0202U, 0x3000U, 1U, endpoint::loopback_ipv4(0U), 2U),
                                  cli_g1_only),
        castle::status::ok);

    size_type c1_ev1_count = 0U;
    size_type c1_ev2_count = 0U;
    size_type c2_ev1_count = 0U;
    size_type c2_ev2_count = 0U;
    subscription_state rejected_state = subscription_state::unsubscribed;

    ASSERT_EQ(
        client_node.register_typed_event_handler<uint32_t>(
            cli_both, 0x8001U, [&](message_view const&, uint32_t val) { if (val == 77U) { ++c1_ev1_count; } }),
        castle::status::ok);
    ASSERT_EQ(
        client_node.register_typed_event_handler<uint32_t>(
            cli_both, 0x8002U, [&](message_view const&, uint32_t val) { if (val == 88U) { ++c1_ev2_count; } }),
        castle::status::ok);
    ASSERT_EQ(
        client_node.register_typed_event_handler<uint32_t>(
            cli_g1_only, 0x8001U, [&](message_view const&, uint32_t val) { if (val == 77U) { ++c2_ev1_count; } }),
        castle::status::ok);
    ASSERT_EQ(
        client_node.register_typed_event_handler<uint32_t>(
            cli_g1_only, 0x8002U, [&](message_view const&, uint32_t) { ++c2_ev2_count; }),
        castle::status::ok);

    ASSERT_EQ(client_node.subscribe_event_group(cli_both, 0x0001U), castle::status::ok);
    ASSERT_EQ(client_node.subscribe_event_group(cli_both, 0x0002U), castle::status::ok);
    // Group 0x0099 does not exist on server -> expects Nack (rejected).
    ASSERT_EQ(
        client_node.subscribe_event_group(
            cli_both, 0x0099U, transport_protocol::udp, 10U,
            [&rejected_state](uint16_t, subscription_state st) { rejected_state = st; }),
        castle::status::ok);
    ASSERT_EQ(client_node.subscribe_event_group(cli_g1_only, 0x0001U), castle::status::ok);

    uint32_t now_ms = 50U;
    ASSERT_EQ(server_node.offer_service(svc, now_ms), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 10U);

    subscription_state g1_state = subscription_state::unsubscribed;
    ASSERT_EQ(client_node.event_group_state(cli_both, 0x0001U, g1_state), castle::status::ok);
    EXPECT_EQ(g1_state, subscription_state::subscribed);
    EXPECT_EQ(rejected_state, subscription_state::rejected);

    // Publish Event 0x8001 (in Groups 1 & 2) -> cli_both MUST receive it ONCE, not twice.
    ASSERT_EQ(server_node.notify_typed_event(svc, 0x8001U, static_cast<uint32_t>(77U)), castle::status::ok);
    ASSERT_EQ(server_node.notify_typed_event(svc, 0x8002U, static_cast<uint32_t>(88U)), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);

    EXPECT_EQ(c1_ev1_count, 1U);
    EXPECT_EQ(c1_ev2_count, 1U);
    EXPECT_EQ(c2_ev1_count, 1U);
    EXPECT_EQ(c2_ev2_count, 0U);

    // Unsubscribing Group 1 on cli_both leaves Group 2 active, so Event 0x8001 still arrives.
    ASSERT_EQ(client_node.unsubscribe_event_group(cli_both, 0x0001U), castle::status::ok);
    ASSERT_EQ(client_node.unsubscribe_event_group(cli_g1_only, 0x0001U), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);

    ASSERT_EQ(server_node.notify_typed_event(svc, 0x8001U, static_cast<uint32_t>(77U)), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);
    EXPECT_EQ(c1_ev1_count, 2U);
    EXPECT_EQ(c2_ev1_count, 1U);

    // StopOfferService transitions clients offline.
    ASSERT_EQ(server_node.stop_offer_service(svc), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);
    EXPECT_FALSE(client_node.is_service_available(cli_both));
}

TEST(SomeipRuntime, EnforcesUdp1400LimitAndTransfersSegmentedLargePayloadsOverTcp)
{
    node_t server_node;
    node_t client_node;
    connect_unicast_sd_pair(server_node, client_node);

    service_handle svc{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::dual(
                0x4500U, 1U, endpoint::loopback_ipv4(0U), endpoint::loopback_ipv4(0U)),
            svc),
        castle::status::ok);

    ASSERT_EQ(server_node.register_event(svc, 0x8010U, 0x0001U), castle::status::ok);
    ASSERT_EQ(
        (server_node.register_typed_method<bulk_scan_chunk, bulk_scan_chunk>(
            svc, 0x0010U,
            [&server_node, svc](
                message_view const&, bulk_scan_chunk const& req, bulk_scan_chunk& res)
            {
                res = req;
                res.frame_seq = req.frame_seq + 100U;
                for (size_type i = 0U; i < res.bins.size(); ++i)
                {
                    res.bins[i] += 1U;
                }
                // Re-entrant TCP notification (> 1400 bytes) from inside the RPC method handler!
                (void)server_node.notify_typed_event(svc, 0x8010U, res);
                return return_code::ok;
            })),
        castle::status::ok);

    uint32_t fire_forget_value = 0U;
    ASSERT_EQ(
        server_node.register_typed_fire_and_forget<uint32_t>(
            svc, 0x0011U,
            [&fire_forget_value](message_view const&, uint32_t val) { fire_forget_value = val; }),
        castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(
        client_node.create_client(client_config::dual(0x0301U, 0x4500U, 1U), cli),
        castle::status::ok);

    uint32_t event_seq_received = 0U;
    size_type event_bins_received = 0U;
    ASSERT_EQ(
        client_node.register_typed_event_handler<bulk_scan_chunk>(
            cli, 0x8010U,
            [&](message_view const& v, bulk_scan_chunk const& chunk)
            {
                if (v.protocol == transport_protocol::tcp)
                {
                    event_seq_received = chunk.frame_seq;
                    event_bins_received = chunk.bins.size();
                }
            }),
        castle::status::ok);

    ASSERT_EQ(
        client_node.subscribe_event_group(cli, 0x0001U, transport_protocol::tcp),
        castle::status::ok);

    uint32_t now_ms = 100U;
    ASSERT_EQ(server_node.offer_service(svc, now_ms), castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 12U);
    ASSERT_TRUE(client_node.is_service_available(cli));

    // Build a ~2040-byte payload (> 1400-byte UDP limit, spans four 512-byte TCP chunks).
    bulk_scan_chunk large_req{};
    large_req.frame_seq = 7U;
    large_req.sensor_tag = "lidar_roof_main";
    for (uint32_t i = 0U; i < 500U; ++i)
    {
        ASSERT_EQ(large_req.bins.push_back(i * 3U), castle::status::ok);
    }

    // Over UDP, > 1400 bytes is deterministically rejected with out_of_range.
    EXPECT_EQ(
        (client_node.request_typed<bulk_scan_chunk, bulk_scan_chunk>(
            cli, 0x0010U, large_req,
            [](message_view const&, castle::status, bulk_scan_chunk const*) {},
            transport_protocol::udp)),
        castle::status::out_of_range);

    // Over TCP, the 2040-byte request and 2040-byte response + notification succeed end-to-end.
    bool rpc_ok = false;
    uint32_t rpc_seq = 0U;
    uint32_t last_bin = 0U;
    ASSERT_EQ(
        (client_node.request_typed<bulk_scan_chunk, bulk_scan_chunk>(
            cli, 0x0010U, large_req,
            [&](message_view const& v, castle::status st, bulk_scan_chunk const* res)
            {
                if (castle::succeeded(st) && res != nullptr && v.protocol == transport_protocol::tcp)
                {
                    rpc_ok = true;
                    rpc_seq = res->frame_seq;
                    last_bin = res->bins[499U];
                }
            },
            transport_protocol::tcp)),
        castle::status::ok);

    ASSERT_EQ(
        client_node.fire_and_forget_typed<uint32_t>(
            cli, 0x0011U, 0xCAFE1234UL, transport_protocol::udp),
        castle::status::ok);

    pump_pair(server_node, client_node, now_ms, 12U);

    EXPECT_TRUE(rpc_ok);
    EXPECT_EQ(rpc_seq, 107U);
    EXPECT_EQ(last_bin, (499U * 3U) + 1U);
    EXPECT_EQ(event_seq_received, 107U);
    EXPECT_EQ(event_bins_received, 500U);
    EXPECT_EQ(fire_forget_value, 0xCAFE1234UL);
}

TEST(SomeipRuntime, ReportsProtocolErrorsAndRequestTimeouts)
{
    node_t server_node;
    node_t client_node;

    service_handle svc{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x5000U, 1U, endpoint::loopback_ipv4(0U), 2U), svc),
        castle::status::ok);

    service_instance_info remote{};
    ASSERT_EQ(server_node.service_info(svc, remote), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(
        client_node.create_client(client_config::udp(0x0401U, 0x5000U, 1U, endpoint::loopback_ipv4(0U), 2U), cli),
        castle::status::ok);
    ASSERT_EQ(client_node.set_remote_service(cli, remote), castle::status::ok);

    // Service not yet offered -> E_NOT_READY -> status::unavailable.
    uint32_t now_ms = 10U;
    castle::status observed = castle::status::ok;
    return_code observed_rc = return_code::ok;
    ASSERT_EQ(
        client_node.request(
            cli, 0x0099U, nullptr, 0U,
            [&](message_view const& v, castle::status st)
            {
                observed = st;
                observed_rc = v.hdr.code;
            },
            transport_protocol::udp, 500U, now_ms),
        castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);
    EXPECT_EQ(observed, castle::status::unavailable);
    EXPECT_EQ(observed_rc, return_code::not_ready);

    // Service offered, but method 0x0099 unregistered -> E_UNKNOWN_METHOD -> status::not_found.
    ASSERT_EQ(server_node.offer_service(svc, now_ms), castle::status::ok);
    ASSERT_EQ(
        client_node.request(
            cli, 0x0099U, nullptr, 0U,
            [&](message_view const& v, castle::status st)
            {
                observed = st;
                observed_rc = v.hdr.code;
            },
            transport_protocol::udp, 500U, now_ms),
        castle::status::ok);
    pump_pair(server_node, client_node, now_ms, 6U);
    EXPECT_EQ(observed, castle::status::not_found);
    EXPECT_EQ(observed_rc, return_code::unknown_method);

    // Unreachable blackhole server -> deadline expires -> status::time_out.
    service_instance_info dead_remote = remote;
    dead_remote.udp_endpoint = endpoint::loopback_ipv4(65431U);
    ASSERT_EQ(client_node.set_remote_service(cli, dead_remote), castle::status::ok);

    bool timed_out = false;
    ASSERT_EQ(
        client_node.request(
            cli, 0x0001U, nullptr, 0U,
            [&timed_out](message_view const&, castle::status st)
            {
                timed_out = (st == castle::status::time_out);
            },
            transport_protocol::udp, 100U, now_ms),
        castle::status::ok);
    now_ms += 150U;
    ASSERT_EQ(client_node.poll(now_ms), castle::status::ok);
    EXPECT_TRUE(timed_out);
}

TEST(SomeipRuntime, SupportsLoopbackUdpMulticastServiceDiscovery)
{
    node_t server_node;
    node_t client_node;

    sd_config mcast_cfg{};
    mcast_cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    mcast_cfg.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 251U, 39490U);
    mcast_cfg.multicast_interface = endpoint::loopback_ipv4(0U);

    if (!castle::succeeded(server_node.open_sd(mcast_cfg)) ||
        !castle::succeeded(client_node.open_sd(mcast_cfg)))
    {
        // Skip gracefully if the container/kernel lacks multicast routing on loopback.
        return;
    }

    service_handle svc{};
    ASSERT_EQ(
        server_node.create_service(
            service_config::udp(0x6100U, 1U, endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(
        client_node.create_client(client_config::udp(0x0601U, 0x6100U, 1U), cli),
        castle::status::ok);

    uint32_t now_ms = 20U;
    if (castle::succeeded(server_node.offer_service(svc, now_ms)))
    {
        pump_pair(server_node, client_node, now_ms, 8U);
        EXPECT_TRUE(client_node.is_service_available(cli));
    }
}

TEST(SomeipRuntime, OpenSdValidatesConfigurationAndReportsBindFailures)
{
    node_t node;

    sd_config any_local{};
    any_local.local_endpoint = endpoint::any_ipv4(0U);
    any_local.multicast_endpoint = endpoint::any_ipv4(0U);
    EXPECT_EQ(node.open_sd(any_local), castle::status::invalid_config);
    EXPECT_FALSE(node.is_sd_open());

    // A plain UDP socket owning the port makes the SD unicast bind fail.
    raw_udp holder{};
    ASSERT_EQ(holder.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    sd_config taken{};
    taken.local_endpoint = holder.local_address();
    taken.multicast_endpoint = endpoint::any_ipv4(0U);
    EXPECT_NE(node.open_sd(taken), castle::status::ok);
    EXPECT_FALSE(node.is_sd_open());

    // A unicast address in the multicast slot is not a group.
    sd_config unicast_group{};
    unicast_group.local_endpoint = endpoint::loopback_ipv4(0U);
    unicast_group.multicast_endpoint = endpoint::loopback_ipv4(39490U);
    EXPECT_EQ(node.open_sd(unicast_group), castle::status::invalid_config);

    // An IPv6 group cannot be joined from an IPv4 SD socket.
    sd_config family_mismatch{};
    family_mismatch.local_endpoint = endpoint::loopback_ipv4(0U);
    family_mismatch.multicast_endpoint = endpoint::ipv6(ipv6_multicast_group, 39490U);
    EXPECT_EQ(node.open_sd(family_mismatch), castle::status::invalid_config);
    EXPECT_FALSE(node.is_sd_open());

    // A plain socket on the wildcard port forces the multicast listener bind to fail.
    raw_udp wildcard_holder{};
    ASSERT_EQ(wildcard_holder.open(endpoint::any_ipv4(0U)), castle::status::ok);
    sd_config mcast_taken{};
    mcast_taken.local_endpoint = endpoint::loopback_ipv4(0U);
    mcast_taken.multicast_endpoint =
        endpoint::ipv4(239U, 255U, 255U, 250U, wildcard_holder.local_address().port());
    EXPECT_NE(node.open_sd(mcast_taken), castle::status::ok);
    EXPECT_FALSE(node.is_sd_open());

    // Joining through an interface address that is not configured on this host fails.
    sd_config no_interface{};
    no_interface.local_endpoint = endpoint::loopback_ipv4(0U);
    no_interface.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 251U, 39491U);
    no_interface.multicast_interface = endpoint::ipv4(192U, 0U, 2U, 1U, 0U);
    EXPECT_NE(node.open_sd(no_interface), castle::status::ok);
    EXPECT_FALSE(node.is_sd_open());

    sd_config unicast_only{};
    unicast_only.local_endpoint = endpoint::loopback_ipv4(0U);
    unicast_only.multicast_endpoint = endpoint::any_ipv4(0U);
    ASSERT_EQ(node.open_sd(unicast_only), castle::status::ok);
    EXPECT_TRUE(node.is_sd_open());
    EXPECT_EQ(node.open_sd(unicast_only), castle::status::invalid_state);
}

TEST(SomeipRuntime, AddSdPeerRejectsInvalidEndpointsAndDeduplicatesWithinCapacity)
{
    node_t node;
    EXPECT_EQ(node.add_sd_peer(endpoint::loopback_ipv4(0U)), castle::status::invalid_argument);
    EXPECT_EQ(node.add_sd_peer(endpoint::any_ipv4(9000U)), castle::status::invalid_argument);

    for (uint16_t port = 9001U; port <= 9004U; ++port)
    {
        EXPECT_EQ(node.add_sd_peer(endpoint::loopback_ipv4(port)), castle::status::ok);
    }
    EXPECT_EQ(node.add_sd_peer(endpoint::loopback_ipv4(9002U)), castle::status::ok);
    EXPECT_EQ(node.add_sd_peer(endpoint::loopback_ipv4(9005U)), castle::status::full);
}

TEST(SomeipRuntime, CreateServiceRejectsInvalidConfigurationAndDuplicateTcpPorts)
{
    node_t node;
    service_handle svc{};

    EXPECT_EQ(node.create_service(service_config::udp(0U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::invalid_config);
    EXPECT_EQ(node.create_service(service_config::udp(0xFFFFU, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::invalid_config);
    EXPECT_EQ(node.create_service(service_config::udp(0x1001U, 0U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::invalid_config);
    EXPECT_EQ(node.create_service(service_config::udp(0x1001U, 0xFFFFU, endpoint::loopback_ipv4(0U)), svc),
              castle::status::invalid_config);

    service_config no_transport{};
    no_transport.service_id = 0x1001U;
    no_transport.instance_id = 1U;
    EXPECT_EQ(node.create_service(no_transport, svc), castle::status::invalid_config);

    EXPECT_EQ(node.create_service(service_config::udp(0x1001U, 1U, endpoint::any_ipv4(0U)), svc),
              castle::status::invalid_config);
    EXPECT_EQ(node.create_service(service_config::tcp(0x1001U, 1U, endpoint::any_ipv4(0U)), svc),
              castle::status::invalid_config);
    EXPECT_EQ(svc, service_handle{});
    EXPECT_EQ(node.service_count(), 0U);

    // PRS_SOMEIP_00162: a second instance of the same Service ID cannot reuse the TCP port.
    service_handle tcp_a{};
    ASSERT_EQ(node.create_service(service_config::tcp(0x2002U, 1U, endpoint::loopback_ipv4(0U)), tcp_a),
              castle::status::ok);
    service_instance_info tcp_a_info{};
    ASSERT_EQ(node.service_info(tcp_a, tcp_a_info), castle::status::ok);
    ASSERT_NE(tcp_a_info.tcp_endpoint.port(), 0U);
    EXPECT_EQ(node.create_service(service_config::tcp(0x2002U, 2U, tcp_a_info.tcp_endpoint), svc),
              castle::status::invalid_config);
    EXPECT_EQ(node.service_count(), 1U);
}

TEST(SomeipRuntime, CreateServiceReportsBindFailuresAndRollsBackUdpBinding)
{
    node_t node;

    raw_udp udp_holder{};
    ASSERT_EQ(udp_holder.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    service_handle svc{};
    EXPECT_NE(node.create_service(service_config::udp(0x3001U, 1U, udp_holder.local_address()), svc),
              castle::status::ok);
    EXPECT_EQ(node.service_count(), 0U);

    // The TCP listener bind fails after the UDP binding was created, so the UDP binding is released.
    castle::net::tcp_socket tcp_holder{};
    ASSERT_EQ(tcp_holder.open(castle::net::address_family::ipv4, true), castle::status::ok);
    ASSERT_EQ(tcp_holder.bind(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint tcp_held{};
    ASSERT_EQ(tcp_holder.local_endpoint(tcp_held), castle::status::ok);
    EXPECT_NE(
        node.create_service(
            service_config::dual(0x3002U, 1U, endpoint::loopback_ipv4(0U), tcp_held), svc),
        castle::status::ok);
    EXPECT_EQ(node.service_count(), 0U);

    ASSERT_EQ(
        node.create_service(service_config::udp(0x3002U, 1U, endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);
    EXPECT_EQ(node.service_count(), 1U);
}

TEST(SomeipRuntime, CreateServiceNormalizesTtlAndReportsCapacityExhaustion)
{
    node_t node;
    service_instance_info info{};

    service_handle ttl_zero{};
    ASSERT_EQ(
        node.create_service(
            service_config::udp(0x5001U, 1U, endpoint::loopback_ipv4(0U), default_interface_version, 0U, 0U),
            ttl_zero),
        castle::status::ok);
    ASSERT_EQ(node.service_info(ttl_zero, info), castle::status::ok);
    EXPECT_EQ(info.ttl_seconds, infinite_ttl_seconds);

    service_handle ttl_masked{};
    ASSERT_EQ(
        node.create_service(
            service_config::udp(0x5002U, 1U, endpoint::loopback_ipv4(0U), default_interface_version, 0U, 0x01000005U),
            ttl_masked),
        castle::status::ok);
    ASSERT_EQ(node.service_info(ttl_masked, info), castle::status::ok);
    EXPECT_EQ(info.ttl_seconds, 5U);

    service_handle third{};
    service_handle fourth{};
    ASSERT_EQ(node.create_service(service_config::udp(0x5003U, 1U, endpoint::loopback_ipv4(0U)), third),
              castle::status::ok);
    ASSERT_EQ(node.create_service(service_config::udp(0x5004U, 1U, endpoint::loopback_ipv4(0U)), fourth),
              castle::status::ok);

    service_handle overflow{};
    EXPECT_EQ(node.create_service(service_config::udp(0x5005U, 1U, endpoint::loopback_ipv4(0U)), overflow),
              castle::status::full);
    EXPECT_EQ(node.service_count(), 4U);
}

TEST(SomeipRuntime, RejectsInvalidAndStaleServiceAndClientHandles)
{
    node_t node;
    service_instance_info info{};
    auto echo = [](message_view const&, payload_writer&) { return return_code::ok; };

    service_handle stale_svc{};
    ASSERT_EQ(
        node.create_service(service_config::udp(0x4001U, 1U, endpoint::loopback_ipv4(0U)), stale_svc),
        castle::status::ok);
    ASSERT_EQ(node.close(), castle::status::ok);

    // The closed slot is no longer used, so its old handle is rejected.
    EXPECT_EQ(node.service_info(stale_svc, info), castle::status::not_found);
    EXPECT_EQ(node.offer_service(stale_svc), castle::status::not_found);
    EXPECT_EQ(node.register_method(stale_svc, 0x0001U, echo), castle::status::not_found);

    service_handle fresh_svc{};
    ASSERT_EQ(
        node.create_service(service_config::udp(0x4002U, 1U, endpoint::loopback_ipv4(0U)), fresh_svc),
        castle::status::ok);
    EXPECT_EQ(fresh_svc.index, stale_svc.index);
    EXPECT_NE(fresh_svc.generation, stale_svc.generation);
    EXPECT_NE(fresh_svc, stale_svc);
    EXPECT_NE(service_handle{}, fresh_svc);

    // The slot was reused with a newer generation, so the old handle must not resolve to the new service.
    EXPECT_EQ(node.service_info(stale_svc, info), castle::status::not_found);
    EXPECT_EQ(node.offer_service(stale_svc), castle::status::not_found);
    EXPECT_EQ(node.stop_offer_service(stale_svc), castle::status::not_found);
    EXPECT_EQ(node.register_method(stale_svc, 0x0001U, echo), castle::status::not_found);
    EXPECT_EQ(node.service_info(service_handle{}, info), castle::status::not_found);
    EXPECT_EQ(node.service_info(service_handle(4U, 1U), info), castle::status::not_found);
    EXPECT_EQ(node.service_info(service_handle(0U, 0U), info), castle::status::not_found);
    EXPECT_EQ(node.register_method(service_handle(9U, 1U), 0x0001U, echo), castle::status::not_found);
    EXPECT_EQ(node.service_info(fresh_svc, info), castle::status::ok);

    client_handle stale_cli{};
    ASSERT_EQ(node.create_client(client_config::udp(1U, 0x4002U, 1U), stale_cli), castle::status::ok);
    ASSERT_EQ(node.close(), castle::status::ok);
    EXPECT_FALSE(node.is_service_available(stale_cli));
    EXPECT_EQ(node.subscribe_event_group(stale_cli, 0x0001U), castle::status::not_found);
    client_handle fresh_cli{};
    ASSERT_EQ(node.create_client(client_config::udp(2U, 0x4002U, 1U), fresh_cli), castle::status::ok);

    service_instance_info remote{};
    remote.service_id = 0x4002U;
    remote.instance_id = 1U;
    remote.udp_endpoint = endpoint::loopback_ipv4(65431U);
    remote.has_udp = true;
    subscription_state state = subscription_state::subscribed;

    EXPECT_FALSE(node.is_service_available(stale_cli));
    EXPECT_FALSE(node.is_service_available(client_handle{}));
    EXPECT_FALSE(node.is_service_available(client_handle(0U, 0U)));
    EXPECT_FALSE(node.is_service_available(client_handle(9U, 1U)));
    EXPECT_EQ(node.set_remote_service(stale_cli, remote), castle::status::not_found);
    EXPECT_EQ(node.set_remote_service(client_handle{}, remote), castle::status::not_found);
    EXPECT_EQ(node.set_remote_service(client_handle(9U, 1U), remote), castle::status::not_found);
    EXPECT_EQ(node.event_group_state(stale_cli, 0x0001U, state), castle::status::not_found);
    EXPECT_EQ(node.event_group_state(client_handle{}, 0x0001U, state), castle::status::not_found);
    EXPECT_EQ(node.subscribe_event_group(stale_cli, 0x0001U), castle::status::not_found);
    EXPECT_EQ(node.unsubscribe_event_group(stale_cli, 0x0001U), castle::status::not_found);
    EXPECT_EQ(node.register_event_handler(stale_cli, 0x8001U, [](message_view const&) {}),
              castle::status::not_found);
    EXPECT_EQ(node.on_availability(stale_cli, [](service_instance_info const&, bool) {}),
              castle::status::not_found);
    EXPECT_FALSE(node.is_service_available(fresh_cli));
    EXPECT_NE(client_handle{}, fresh_cli);
    EXPECT_NE(stale_cli, fresh_cli);

    service_instance_info found{};
    EXPECT_EQ(node.discovered_service(client_handle{}, found), castle::status::not_found);
    EXPECT_EQ(node.discovered_service(stale_cli, found), castle::status::not_found);
    EXPECT_EQ(node.discovered_service(fresh_cli, found), castle::status::unavailable);
}

TEST(SomeipRuntime, RegisterMethodValidatesIdentifiersCallbacksAndCapacity)
{
    node_t node;
    service_handle svc{};
    ASSERT_EQ(node.create_service(service_config::udp(0x6001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);

    auto echo = [](message_view const&, payload_writer&) { return return_code::ok; };
    EXPECT_EQ(node.register_method(svc, 0x8000U, echo), castle::status::invalid_argument);
    EXPECT_EQ(node.register_method(svc, 0x0001U, nullptr), castle::status::invalid_callback);

    for (uint16_t method = 1U; method <= 16U; ++method)
    {
        ASSERT_EQ(node.register_method(svc, method, echo), castle::status::ok);
    }
    // Re-registering an existing method replaces its handler and does not need a free slot.
    EXPECT_EQ(node.register_method(svc, 0x0001U, echo), castle::status::ok);
    EXPECT_EQ(node.register_method(svc, 0x0011U, echo), castle::status::full);
}

TEST(SomeipRuntime, RegisterEventValidatesIdentifiersEventGroupsAndCapacity)
{
    node_t node;
    service_handle svc{};
    ASSERT_EQ(node.create_service(service_config::udp(0x6002U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);

    EXPECT_EQ(node.register_event(service_handle{}, 0x8001U, 0x0001U), castle::status::not_found);
    EXPECT_EQ(node.register_event(svc, 0x0100U, 0x0001U), castle::status::invalid_argument);
    EXPECT_EQ(node.register_event(svc, sd_method_id, 0x0001U), castle::status::invalid_argument);
    EXPECT_EQ(node.register_event(svc, 0x8001U, castle::dsa::array_view<uint16_t const>()),
              castle::status::invalid_argument);
    EXPECT_EQ(node.register_event(svc, 0x8001U, 0x0000U), castle::status::invalid_argument);
    EXPECT_EQ(node.register_event(svc, 0x8001U, any_instance_id), castle::status::invalid_argument);

    // Eight EventGroups fill the per-service table; a ninth is rejected.
    const uint16_t eight_groups[8] = {1U, 2U, 3U, 4U, 5U, 6U, 7U, 8U};
    EXPECT_EQ(node.register_event(svc, 0x8001U, eight_groups), castle::status::ok);
    EXPECT_EQ(node.register_event(svc, 0x8002U, 0x0009U), castle::status::full);

    // Registering an existing event unions EventGroups without consuming another event slot.
    EXPECT_EQ(node.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    EXPECT_EQ(node.add_event_to_group(svc, 0x8001U, 0x0002U), castle::status::ok);

    for (uint16_t event = 0x8002U; event <= 0x8010U; ++event)
    {
        ASSERT_EQ(node.register_event(svc, event, 0x0001U), castle::status::ok);
    }
    EXPECT_EQ(node.register_event(svc, 0x8011U, 0x0001U), castle::status::full);
}

TEST(SomeipRuntime, OfferAndStopOfferHandleUnknownServicesAndClosedSd)
{
    node_t node;
    service_handle svc{};
    ASSERT_EQ(node.create_service(service_config::udp(0x7001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);

    // Withdrawing a service that was never offered is a no-op.
    EXPECT_EQ(node.stop_offer_service(svc), castle::status::ok);
    // Without SD the offer is recorded locally and nothing is announced.
    EXPECT_EQ(node.offer_service(svc, 10U), castle::status::ok);
    EXPECT_EQ(node.stop_offer_service(svc), castle::status::ok);

    EXPECT_EQ(node.offer_service(service_handle{}, 10U), castle::status::not_found);
    EXPECT_EQ(node.stop_offer_service(service_handle{}), castle::status::not_found);
    EXPECT_EQ(node.on_subscription_changed(service_handle{}, [](uint16_t, transport_endpoint const&, bool) {}),
              castle::status::not_found);
    EXPECT_EQ(node.on_subscription_changed(svc, nullptr), castle::status::invalid_callback);
    EXPECT_EQ(node.poll(20U, 0), castle::status::ok);
}

TEST(SomeipRuntime, NotifyEventValidatesServiceStateEventAndPayloadLimits)
{
    node_t node;
    service_handle udp_only{};
    ASSERT_EQ(node.create_service(service_config::udp(0x8001U, 1U, endpoint::loopback_ipv4(0U)), udp_only),
              castle::status::ok);
    ASSERT_EQ(node.register_event(udp_only, 0x8001U, 0x0001U), castle::status::ok);

    uint8_t payload[3201] = {};

    EXPECT_EQ(node.notify_event(udp_only, 0x8001U, nullptr, 4U), castle::status::invalid_argument);
    EXPECT_EQ(node.notify_event(service_handle{}, 0x8001U, payload, 4U), castle::status::not_found);
    EXPECT_EQ(node.notify_event(udp_only, 0x8001U, payload, 4U), castle::status::invalid_state);

    ASSERT_EQ(node.offer_service(udp_only, 0U), castle::status::ok);
    EXPECT_EQ(node.notify_event(udp_only, 0x8001U, nullptr, 0U), castle::status::ok);
    EXPECT_EQ(node.notify_event(udp_only, 0x8001U, payload, sizeof(payload)), castle::status::out_of_range);
    EXPECT_EQ(node.notify_event(udp_only, 0x8001U, payload, 1401U), castle::status::out_of_range);
    EXPECT_EQ(node.notify_event(udp_only, 0x8002U, payload, 4U), castle::status::not_found);
}

TEST(SomeipRuntime, TypedPayloadsLargerThanScratchBufferFailBeforeTransmission)
{
    node_t node;
    service_handle svc{};
    ASSERT_EQ(node.create_service(service_config::udp(0x8002U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(node.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    client_handle cli{};
    ASSERT_EQ(node.create_client(client_config::udp(1U, 0x8002U, 1U), cli), castle::status::ok);

    oversized_blob blob{};
    EXPECT_EQ(node.notify_typed_event(svc, 0x8001U, blob), castle::status::full);
    EXPECT_EQ(
        (node.request_typed<oversized_blob, math_response>(
            cli, 0x0001U, blob, [](message_view const&, castle::status, math_response const*) {})),
        castle::status::full);
    EXPECT_EQ(node.fire_and_forget_typed(cli, 0x0001U, blob), castle::status::full);
}

TEST(SomeipRuntime, CreateClientValidatesConfigurationCapacityAndBindFailures)
{
    node_t node;
    client_handle cli{};

    EXPECT_EQ(node.create_client(client_config{}, cli), castle::status::invalid_config);
    EXPECT_EQ(node.create_client(client_config::udp(0U, 0x1001U, 1U), cli), castle::status::invalid_config);
    EXPECT_EQ(node.create_client(client_config::udp(1U, 0U, 1U), cli), castle::status::invalid_config);
    EXPECT_EQ(node.create_client(client_config::udp(1U, 0xFFFFU, 1U), cli), castle::status::invalid_config);
    EXPECT_EQ(node.create_client(client_config::udp(1U, 0x1001U, 0U), cli), castle::status::invalid_config);
    EXPECT_EQ(node.create_client(client_config::udp(1U, 0x1001U, 1U, endpoint::any_ipv4(0U)), cli),
              castle::status::invalid_config);

    client_config no_transport = client_config::udp(1U, 0x1001U, 1U);
    no_transport.has_udp = false;
    EXPECT_EQ(node.create_client(no_transport, cli), castle::status::invalid_config);
    EXPECT_EQ(cli, client_handle{});

    raw_udp holder{};
    ASSERT_EQ(holder.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    EXPECT_NE(node.create_client(client_config::udp(1U, 0x1001U, 1U, holder.local_address()), cli),
              castle::status::ok);
    EXPECT_EQ(node.client_count(), 0U);

    client_handle handles[4]{};
    for (uint16_t id = 1U; id <= 4U; ++id)
    {
        ASSERT_EQ(node.create_client(client_config::udp(id, 0x1001U, 1U), handles[id - 1U]),
                  castle::status::ok);
    }
    EXPECT_EQ(node.create_client(client_config::udp(5U, 0x1001U, 1U), cli), castle::status::full);
    EXPECT_EQ(node.client_count(), 4U);
}

TEST(SomeipRuntime, ClientSubscriptionAndHandlerApisValidateArgumentsAndCapacity)
{
    node_t node;
    client_handle cli{};
    ASSERT_EQ(node.create_client(client_config::dual(1U, 0x1001U, 1U), cli), castle::status::ok);

    service_instance_info remote{};
    remote.service_id = 0x1001U;
    remote.instance_id = 1U;
    remote.udp_endpoint = endpoint::loopback_ipv4(65431U);
    remote.has_udp = true;

    service_instance_info wrong_service = remote;
    wrong_service.service_id = 0x2002U;
    EXPECT_EQ(node.set_remote_service(cli, wrong_service), castle::status::invalid_argument);
    EXPECT_FALSE(node.is_service_available(cli));

    int up_events = 0;
    ASSERT_EQ(
        node.on_availability(
            cli, [&up_events](service_instance_info const&, bool up) { up_events += up ? 1 : 0; }),
        castle::status::ok);
    EXPECT_EQ(node.on_availability(cli, nullptr), castle::status::invalid_callback);
    ASSERT_EQ(node.set_remote_service(cli, remote), castle::status::ok);
    EXPECT_EQ(up_events, 1);
    EXPECT_TRUE(node.is_service_available(cli));

    EXPECT_EQ(node.subscribe_event_group(cli, 0U), castle::status::invalid_argument);
    EXPECT_EQ(node.subscribe_event_group(cli, any_instance_id), castle::status::invalid_argument);
    EXPECT_EQ(node.subscribe_event_group(cli, 0x0001U, transport_protocol::udp, 0U),
              castle::status::invalid_argument);

    client_handle udp_only{};
    client_handle tcp_only{};
    ASSERT_EQ(node.create_client(client_config::udp(2U, 0x1001U, 1U), udp_only), castle::status::ok);
    ASSERT_EQ(node.create_client(client_config::tcp(3U, 0x1001U, 1U), tcp_only), castle::status::ok);
    EXPECT_EQ(node.subscribe_event_group(udp_only, 0x0001U, transport_protocol::tcp),
              castle::status::invalid_config);
    EXPECT_EQ(node.subscribe_event_group(tcp_only, 0x0001U, transport_protocol::udp),
              castle::status::invalid_config);

    // Eight subscriptions fit per client; re-subscribing an existing EventGroup reuses its slot.
    for (uint16_t group = 1U; group <= 8U; ++group)
    {
        ASSERT_EQ(node.subscribe_event_group(cli, group), castle::status::ok);
    }
    EXPECT_EQ(node.subscribe_event_group(cli, 1U), castle::status::ok);
    EXPECT_EQ(node.subscribe_event_group(cli, 9U), castle::status::full);

    subscription_state state = subscription_state::subscribed;
    EXPECT_EQ(node.event_group_state(cli, 0x0009U, state), castle::status::not_found);
    EXPECT_EQ(state, subscription_state::unsubscribed);
    EXPECT_EQ(node.event_group_state(cli, 0x0001U, state), castle::status::ok);
    EXPECT_EQ(state, subscription_state::requested);

    EXPECT_EQ(node.unsubscribe_event_group(cli, 0x0009U), castle::status::not_found);
    EXPECT_EQ(node.unsubscribe_event_group(cli, 0x0001U), castle::status::ok);
    EXPECT_EQ(node.event_group_state(cli, 0x0001U, state), castle::status::not_found);

    auto noop = [](message_view const&) {};
    EXPECT_EQ(node.register_event_handler(cli, 0x0100U, noop), castle::status::invalid_argument);
    EXPECT_EQ(node.register_event_handler(cli, sd_method_id, noop), castle::status::invalid_argument);
    EXPECT_EQ(node.register_event_handler(cli, 0x8001U, nullptr), castle::status::invalid_callback);
    for (uint16_t event = 0x8001U; event <= 0x8010U; ++event)
    {
        ASSERT_EQ(node.register_event_handler(cli, event, noop), castle::status::ok);
    }
    EXPECT_EQ(node.register_event_handler(cli, 0x8001U, noop), castle::status::ok);
    EXPECT_EQ(node.register_event_handler(cli, 0x8011U, noop), castle::status::full);
}

TEST(SomeipRuntime, RequestAndFireAndForgetValidateBeforeTransmission)
{
    node_t node;
    client_handle cli{};
    ASSERT_EQ(node.create_client(client_config::dual(1U, 0x1001U, 1U), cli), castle::status::ok);
    auto on_done = [](message_view const&, castle::status) {};

    uint8_t big[3201] = {};
    EXPECT_EQ(node.request(cli, 0x0001U, nullptr, 4U, on_done), castle::status::invalid_argument);
    EXPECT_EQ(node.request(cli, 0x8000U, nullptr, 0U, on_done), castle::status::invalid_argument);
    EXPECT_EQ(node.request(client_handle{}, 0x0001U, nullptr, 0U, on_done), castle::status::not_found);
    EXPECT_EQ(node.request(cli, 0x0001U, nullptr, 0U, on_done), castle::status::unavailable);
    EXPECT_EQ(node.fire_and_forget(cli, 0x0001U, nullptr, 0U), castle::status::unavailable);

    // Requests against a live peer: the peer never answers, so each request stays pending.
    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x1001U;
    remote.instance_id = 1U;
    remote.udp_endpoint = peer.local_address();
    remote.has_udp = true;
    ASSERT_EQ(node.set_remote_service(cli, remote), castle::status::ok);

    EXPECT_EQ(node.request(cli, 0x0001U, nullptr, 0U, nullptr), castle::status::invalid_callback);
    EXPECT_EQ(node.request(cli, 0x0001U, big, 1401U, on_done, transport_protocol::udp),
              castle::status::out_of_range);
    EXPECT_EQ(node.request(cli, 0x0001U, big, 3201U, on_done, transport_protocol::tcp),
              castle::status::out_of_range);
    EXPECT_EQ(node.fire_and_forget(cli, 0x0001U, big, 1401U), castle::status::out_of_range);
    EXPECT_EQ(node.fire_and_forget(cli, 0x0001U, big, 3201U, transport_protocol::tcp),
              castle::status::out_of_range);
    EXPECT_EQ(node.fire_and_forget(cli, 0x8000U, nullptr, 0U), castle::status::invalid_argument);
    EXPECT_EQ(node.fire_and_forget(cli, 0x0001U, nullptr, 4U), castle::status::invalid_argument);
    EXPECT_EQ(node.fire_and_forget(client_handle{}, 0x0001U, nullptr, 0U), castle::status::not_found);

    uint16_t session = 0U;
    ASSERT_EQ(node.request(cli, 0x0001U, nullptr, 0U, on_done, transport_protocol::udp, 60000U, 0U, &session),
              castle::status::ok);
    header wire{};
    ASSERT_TRUE(peer.receive());
    ASSERT_EQ(decode_header(peer.buffer, peer.size, wire), castle::status::ok);
    EXPECT_EQ(wire.session_id, session);
    EXPECT_EQ(wire.type, message_type::request);
    EXPECT_EQ(wire.method_id, 0x0001U);

    // A peer address of another family cannot be reached from this IPv4 socket and allocates no pending slot.
    client_handle v6_cli{};
    ASSERT_EQ(node.create_client(client_config::udp(2U, 0x1001U, 1U), v6_cli), castle::status::ok);
    remote.udp_endpoint = endpoint::loopback_ipv6(40000U);
    ASSERT_EQ(node.set_remote_service(v6_cli, remote), castle::status::ok);
    EXPECT_NE(node.request(v6_cli, 0x0001U, nullptr, 0U, on_done), castle::status::ok);

    using pending_limit = node_t::config_type;
    for (size_type i = 1U; i < pending_limit::max_pending_requests; ++i)
    {
        ASSERT_EQ(node.request(cli, 0x0001U, nullptr, 0U, on_done, transport_protocol::udp, 60000U, 0U),
                  castle::status::ok);
    }
    EXPECT_EQ(node.request(cli, 0x0001U, nullptr, 0U, on_done), castle::status::full);

    peer.drain();
    ASSERT_EQ(node.fire_and_forget(cli, 0x0002U, nullptr, 0U), castle::status::ok);
    ASSERT_TRUE(peer.receive());
    ASSERT_EQ(decode_header(peer.buffer, peer.size, wire), castle::status::ok);
    EXPECT_EQ(wire.type, message_type::request_no_return);
}

TEST(SomeipRuntime, ServerAnswersMisdirectedRpcFramesOnlyWhenAReplyIsRequired)
{
    node_t server;
    service_handle svc{};
    ASSERT_EQ(
        server.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);
    service_handle hidden{};
    ASSERT_EQ(
        server.create_service(service_config::udp(0x2002U, 1U, endpoint::loopback_ipv4(0U)), hidden),
        castle::status::ok);
    ASSERT_EQ(server.offer_service(svc, 0U), castle::status::ok);

    size_type fire_and_forget_hits = 0U;
    size_type fire_and_forget_only_hits = 0U;
    ASSERT_EQ(
        server.register_method(
            svc, 0x0001U,
            [](message_view const& view, payload_writer& writer) {
                writer.write_bytes(view.payload.data(), view.payload.size());
                return return_code::ok;
            }),
        castle::status::ok);
    ASSERT_EQ(
        server.register_method(
            svc, 0x0003U, [](message_view const&, payload_writer&) { return return_code::ok; }),
        castle::status::ok);
    ASSERT_EQ(
        server.register_fire_and_forget(
            svc, 0x0002U, [&fire_and_forget_hits](message_view const&) { ++fire_and_forget_hits; }),
        castle::status::ok);
    ASSERT_EQ(
        server.register_fire_and_forget(
            svc, 0x0004U,
            [&fire_and_forget_only_hits](message_view const&) { ++fire_and_forget_only_hits; }),
        castle::status::ok);
    ASSERT_EQ(
        server.register_method(
            svc, 0x0005U,
            [](message_view const&, payload_writer& writer) {
                uint8_t blob[1500] = {};
                writer.write_bytes(blob, sizeof(blob));
                return return_code::ok;
            }),
        castle::status::ok);

    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    service_instance_info svc_info{};
    ASSERT_EQ(server.service_info(svc, svc_info), castle::status::ok);
    service_instance_info hidden_info{};
    ASSERT_EQ(server.service_info(hidden, hidden_info), castle::status::ok);
    const endpoint target = svc_info.udp_endpoint;
    const endpoint hidden_target = hidden_info.udp_endpoint;

    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x2AU};
    header reply{};

    // Protocol version mismatch: requests get an error, fire-and-forget gets silence.
    header bad_version = make_rpc_header(0x1001U, 0x0002U, 1U, message_type::request);
    bad_version.proto_version = 2U;
    ASSERT_TRUE(send_rpc_and_poll(server, peer, target, bad_version, payload, 4U, reply));
    EXPECT_EQ(reply.type, message_type::error);
    EXPECT_EQ(reply.code, return_code::wrong_protocol_version);
    bad_version.type = message_type::request_no_return;
    EXPECT_FALSE(send_rpc_and_poll(server, peer, target, bad_version, payload, 4U, reply));
    EXPECT_EQ(fire_and_forget_hits, 0U);

    // A TP-flagged message type is not a request, so nothing is answered.
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0001U, 2U, message_type::tp_request),
        payload, 4U, reply));

    // Unknown service: error for requests, silence for fire-and-forget.
    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x7777U, 0x0001U, 3U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.code, return_code::unknown_service);
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x7777U, 0x0001U, 4U, message_type::request_no_return),
        payload, 4U, reply));

    // Known service that is registered but not offered.
    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, hidden_target, make_rpc_header(0x2002U, 0x0001U, 5U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.code, return_code::not_ready);
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, hidden_target,
        make_rpc_header(0x2002U, 0x0001U, 6U, message_type::request_no_return), payload, 4U, reply));

    // Interface version mismatch.
    header wrong_interface = make_rpc_header(0x1001U, 0x0001U, 7U, message_type::request);
    wrong_interface.interface_version = 2U;
    ASSERT_TRUE(send_rpc_and_poll(server, peer, target, wrong_interface, payload, 4U, reply));
    EXPECT_EQ(reply.code, return_code::wrong_interface_version);
    wrong_interface.type = message_type::request_no_return;
    EXPECT_FALSE(send_rpc_and_poll(server, peer, target, wrong_interface, payload, 4U, reply));

    // Unknown method: error for requests, silence for fire-and-forget.
    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0099U, 8U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.code, return_code::unknown_method);
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0099U, 9U, message_type::request_no_return),
        payload, 4U, reply));

    // A fire-and-forget-only method rejects requests but still runs its fire-and-forget handler.
    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0004U, 10U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.code, return_code::unknown_method);
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0004U, 11U, message_type::request_no_return),
        payload, 4U, reply));
    EXPECT_EQ(fire_and_forget_only_hits, 1U);

    // A request-only method silently drops fire-and-forget messages.
    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0003U, 12U, message_type::request_no_return),
        payload, 4U, reply));

    // A reply body that exceeds the 1400-byte UDP budget is replaced by an error.
    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0005U, 13U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.type, message_type::error);
    EXPECT_EQ(reply.code, return_code::not_ok);

    ASSERT_TRUE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0001U, 14U, message_type::request),
        payload, 4U, reply));
    EXPECT_EQ(reply.type, message_type::response);
    EXPECT_EQ(reply.code, return_code::ok);
    EXPECT_EQ(reply.length, minimum_length_field + 4U);

    EXPECT_FALSE(send_rpc_and_poll(
        server, peer, target, make_rpc_header(0x1001U, 0x0002U, 15U, message_type::request_no_return),
        payload, 4U, reply));
    EXPECT_EQ(fire_and_forget_hits, 1U);
}

TEST(SomeipRuntime, TypedRpcFailuresReachClientCallbacksWithMappedStatus)
{
    node_t server;
    node_t client;

    service_handle svc{};
    ASSERT_EQ(
        server.create_service(
            service_config::dual(0x3003U, 1U, endpoint::loopback_ipv4(0U), endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);
    ASSERT_EQ(
        (server.register_typed_method<math_request, math_response>(
            svc, 0x0001U,
            [](message_view const&, math_request const& req, math_response& res) {
                res.sum = static_cast<int64_t>(req.lhs) + req.rhs;
                res.product = 0;
                return return_code::ok;
            })),
        castle::status::ok);
    // Responds with one byte, which the client cannot decode as math_response.
    ASSERT_EQ(
        (server.register_typed_method<math_request, uint8_t>(
            svc, 0x0002U,
            [](message_view const&, math_request const&, uint8_t& res) {
                res = 7U;
                return return_code::ok;
            })),
        castle::status::ok);
    ASSERT_EQ(
        (server.register_typed_method<math_request, math_response>(
            svc, 0x0003U,
            [](message_view const&, math_request const& req, math_response&) {
                return (req.lhs < 0) ? return_code::not_ok : return_code::ok;
            })),
        castle::status::ok);
    ASSERT_EQ(
        (server.register_typed_method<uint32_t, bulk_scan_chunk>(
            svc, 0x0004U,
            [](message_view const&, uint32_t const& count, bulk_scan_chunk& res) {
                res.frame_seq = count;
                for (uint32_t i = 0U; i < 500U; ++i)
                {
                    (void)res.bins.push_back(i);
                }
                return return_code::ok;
            })),
        castle::status::ok);

    uint32_t last_value = 0U;
    size_type typed_fire_and_forget_hits = 0U;
    ASSERT_EQ(
        server.register_typed_fire_and_forget<uint32_t>(
            svc, 0x0005U,
            [&last_value, &typed_fire_and_forget_hits](message_view const&, uint32_t const& value) {
                last_value = value;
                ++typed_fire_and_forget_hits;
            }),
        castle::status::ok);

    // Fire-and-forget registration shares the method table with request handlers.
    auto noop = [](message_view const&) {};
    EXPECT_EQ(server.register_fire_and_forget(svc, 0x8000U, noop), castle::status::invalid_argument);
    EXPECT_EQ(server.register_fire_and_forget(service_handle{}, 0x0006U, noop), castle::status::not_found);
    EXPECT_EQ(server.register_fire_and_forget(svc, 0x0006U, nullptr), castle::status::invalid_callback);
    for (uint16_t method = 0x0006U; method <= 0x0010U; ++method)
    {
        ASSERT_EQ(
            server.register_method(
                svc, method, [](message_view const&, payload_writer&) { return return_code::ok; }),
            castle::status::ok);
    }
    EXPECT_EQ(server.register_fire_and_forget(svc, 0x0011U, noop), castle::status::full);

    service_instance_info remote{};
    ASSERT_EQ(server.service_info(svc, remote), castle::status::ok);
    ASSERT_EQ(server.offer_service(svc, 0U), castle::status::ok);
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x3003U, 1U), cli), castle::status::ok);
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    uint32_t now_ms = 10U;
    castle::status undecodable = castle::status::ok;
    bool undecodable_has_value = true;
    ASSERT_EQ(
        (client.request_typed<math_request, math_response>(
            cli, 0x0002U, math_request{15, 5},
            [&undecodable, &undecodable_has_value](
                message_view const&, castle::status st, math_response const* res) {
                undecodable = st;
                undecodable_has_value = (res != nullptr);
            },
            transport_protocol::udp, 500U, now_ms)),
        castle::status::ok);

    castle::status app_error = castle::status::ok;
    ASSERT_EQ(
        (client.request_typed<math_request, math_response>(
            cli, 0x0003U, math_request{-1, 5},
            [&app_error](message_view const&, castle::status st, math_response const*) {
                app_error = st;
            },
            transport_protocol::udp, 500U, now_ms)),
        castle::status::ok);

    castle::status unknown_method = castle::status::ok;
    ASSERT_EQ(
        (client.request_typed<math_request, math_response>(
            cli, 0x0099U, math_request{1, 1},
            [&unknown_method](message_view const&, castle::status st, math_response const*) {
                unknown_method = st;
            },
            transport_protocol::udp, 500U, now_ms)),
        castle::status::ok);

    // The 500-element response exceeds the 1400-byte UDP reply budget, so the server answers with an error.
    castle::status udp_overflow = castle::status::ok;
    ASSERT_EQ(
        (client.request_typed<uint32_t, bulk_scan_chunk>(
            cli, 0x0004U, 9U,
            [&udp_overflow](message_view const&, castle::status st, bulk_scan_chunk const*) {
                udp_overflow = st;
            },
            transport_protocol::udp, 500U, now_ms)),
        castle::status::ok);

    castle::status tcp_bulk = castle::status::time_out;
    size_type tcp_bulk_bins = 0U;
    ASSERT_EQ(
        (client.request_typed<uint32_t, bulk_scan_chunk>(
            cli, 0x0004U, 9U,
            [&tcp_bulk, &tcp_bulk_bins](message_view const&, castle::status st, bulk_scan_chunk const* res) {
                tcp_bulk = st;
                if (res != nullptr)
                {
                    tcp_bulk_bins = res->bins.size();
                }
            },
            transport_protocol::tcp, 500U, now_ms)),
        castle::status::ok);

    castle::status malformed = castle::status::ok;
    uint8_t one_byte[1] = {0x01U};
    ASSERT_EQ(
        client.request(
            cli, 0x0001U, one_byte, 1U,
            [&malformed](message_view const&, castle::status st) { malformed = st; },
            transport_protocol::udp, 500U, now_ms),
        castle::status::ok);

    castle::status unknown_typed = castle::status::ok;
    ASSERT_EQ(
        (client.request_typed<math_request, math_response>(
            cli, 0x0077U, math_request{2, 2},
            [&unknown_typed](message_view const&, castle::status st, math_response const*) {
                unknown_typed = st;
            },
            transport_protocol::udp, 500U, now_ms)),
        castle::status::ok);

    pump_pair(server, client, now_ms, 8U);

    EXPECT_NE(undecodable, castle::status::ok);
    EXPECT_FALSE(undecodable_has_value);
    EXPECT_EQ(app_error, castle::status::protocol_error);
    EXPECT_EQ(unknown_method, castle::status::not_found);
    EXPECT_EQ(udp_overflow, castle::status::protocol_error);
    EXPECT_EQ(tcp_bulk, castle::status::ok);
    EXPECT_EQ(tcp_bulk_bins, 500U);
    EXPECT_EQ(malformed, castle::status::parse_error);
    EXPECT_EQ(unknown_typed, castle::status::not_found);

    // Typed and raw fire-and-forget: a truncated payload is dropped; the typed send is delivered.
    uint8_t truncated[1] = {0x01U};
    ASSERT_EQ(client.fire_and_forget(cli, 0x0005U, truncated, 1U), castle::status::ok);
    ASSERT_EQ(client.fire_and_forget(cli, 0x0005U, truncated, 1U, transport_protocol::tcp), castle::status::ok);
    ASSERT_EQ(client.fire_and_forget_typed<uint32_t>(cli, 0x0005U, 0xCAFEU), castle::status::ok);
    pump_pair(server, client, now_ms, 8U);
    EXPECT_EQ(typed_fire_and_forget_hits, 1U);
    EXPECT_EQ(last_value, 0xCAFEU);
}

TEST(SomeipRuntime, ClientDropsUnsolicitedMismatchedAndForeignFrames)
{
    node_t client;
    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U), cli), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x1001U;
    remote.instance_id = 1U;
    remote.udp_endpoint = provider.local_address();
    remote.has_udp = true;
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x01U};
    size_type calls = 0U;
    castle::status last_status = castle::status::time_out;
    size_type last_size = 0U;
    auto on_reply = [&](message_view const& view, castle::status st) {
        ++calls;
        last_status = st;
        last_size = view.payload.size();
    };

    uint32_t now_ms = 0U;
    uint16_t session = 0U;
    ASSERT_EQ(
        client.request(cli, 0x0001U, payload, 4U, on_reply, transport_protocol::udp, 60000U, now_ms, &session),
        castle::status::ok);
    ASSERT_TRUE(provider.receive());
    header request_hdr{};
    ASSERT_EQ(decode_header(provider.buffer, provider.size, request_hdr), castle::status::ok);
    ASSERT_EQ(request_hdr.session_id, session);
    const endpoint client_addr = provider.from;

    auto answer = [&](header const& hdr, uint8_t const* body, size_type body_size) {
        uint8_t frame[raw_capacity] = {};
        size_type len = encode_rpc(hdr, body, body_size, frame, sizeof(frame));
        provider.send(client_addr, frame, len);
        (void)client.poll(now_ms, 0);
    };

    header response = request_hdr;
    response.type = message_type::response;
    response.code = return_code::ok;

    // A response with a foreign protocol version, an unknown session, or another method does not complete the request.
    header wrong_version = response;
    wrong_version.proto_version = 2U;
    answer(wrong_version, payload, 4U);
    header unsolicited = response;
    unsolicited.session_id = 0x7777U;
    answer(unsolicited, payload, 4U);
    header other_method = response;
    other_method.method_id = 0x0002U;
    answer(other_method, payload, 4U);
    EXPECT_EQ(calls, 0U);

    answer(response, payload, 4U);
    EXPECT_EQ(calls, 1U);
    EXPECT_EQ(last_status, castle::status::ok);
    EXPECT_EQ(last_size, 4U);

    // A non-OK response code and an ERROR message both complete the request with a mapped status.
    provider.drain();
    ASSERT_EQ(client.request(cli, 0x0001U, payload, 4U, on_reply, transport_protocol::udp, 60000U, now_ms),
              castle::status::ok);
    ASSERT_TRUE(provider.receive());
    header failed = request_hdr;
    ASSERT_EQ(decode_header(provider.buffer, provider.size, failed), castle::status::ok);
    failed.type = message_type::response;
    failed.code = return_code::not_ok;
    answer(failed, nullptr, 0U);
    EXPECT_EQ(calls, 2U);
    EXPECT_EQ(last_status, castle::status::protocol_error);

    provider.drain();
    ASSERT_EQ(client.request(cli, 0x0001U, payload, 4U, on_reply, transport_protocol::udp, 60000U, now_ms),
              castle::status::ok);
    ASSERT_TRUE(provider.receive());
    header rejected = request_hdr;
    ASSERT_EQ(decode_header(provider.buffer, provider.size, rejected), castle::status::ok);
    rejected.type = message_type::error;
    rejected.code = return_code::unknown_method;
    answer(rejected, nullptr, 0U);
    EXPECT_EQ(calls, 3U);
    EXPECT_EQ(last_status, castle::status::not_found);

    // Notifications are delivered only from the provider endpoint of an available client.
    size_type event_hits = 0U;
    ASSERT_EQ(
        client.register_event_handler(cli, 0x8001U, [&event_hits](message_view const&) { ++event_hits; }),
        castle::status::ok);
    size_type typed_hits = 0U;
    ASSERT_EQ(
        client.register_typed_event_handler<uint32_t>(
            cli, 0x8002U, [&typed_hits](message_view const&, uint32_t const&) { ++typed_hits; }),
        castle::status::ok);

    header notification = make_rpc_header(0x1001U, 0x8001U, 1U, message_type::notification);
    notification.client_id = 0U;
    answer(notification, payload, 4U);
    EXPECT_EQ(event_hits, 1U);

    raw_udp stranger{};
    ASSERT_EQ(stranger.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    uint8_t frame[raw_capacity] = {};
    size_type frame_len = encode_rpc(notification, payload, 4U, frame, sizeof(frame));
    stranger.send(client_addr, frame, frame_len);
    (void)client.poll(now_ms, 0);
    EXPECT_EQ(event_hits, 1U);

    // A notification for another service is ignored, including by an unavailable client with no discovered service.
    client_handle idle{};
    ASSERT_EQ(client.create_client(client_config::udp(2U, 0x1001U, 1U), idle), castle::status::ok);
    header foreign_service = notification;
    foreign_service.service_id = 0x0000U;
    answer(foreign_service, payload, 4U);
    EXPECT_EQ(event_hits, 1U);
    EXPECT_FALSE(client.is_service_available(idle));

    // Typed handlers ignore notifications whose payload does not decode.
    header typed_notification = make_rpc_header(0x1001U, 0x8002U, 2U, message_type::notification);
    typed_notification.client_id = 0U;
    const uint8_t truncated[1] = {0x01U};
    answer(typed_notification, truncated, 1U);
    EXPECT_EQ(typed_hits, 0U);
    answer(typed_notification, payload, 4U);
    EXPECT_EQ(typed_hits, 1U);
}

TEST(SomeipRuntime, IdleNodePollReturnsWithoutSockets)
{
    node_t idle;
    EXPECT_EQ(idle.poll(10U, 5), castle::status::ok);
    EXPECT_EQ(idle.poll(20U, 0), castle::status::ok);
    EXPECT_EQ(idle.close(), castle::status::ok);
}

TEST(SomeipRuntime, SdFindRepliesOnlyWhenEveryCriterionMatches)
{
    node_t provider;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(cfg), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(
        provider.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);

    raw_udp seeker{};
    ASSERT_EQ(seeker.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    const endpoint sd_endpoint = provider.sd_local_endpoint();

    auto find_replies = [&](sd_entry const& find) {
        sd_message_t msg{};
        (void)msg.add_entry(find);
        seeker.send_sd(sd_endpoint, msg);
        (void)provider.poll(0U, 0);
        return seeker.drain();
    };

    EXPECT_EQ(
        find_replies(sd_entry::make_find_service(any_service_id, any_instance_id, any_major_version, any_minor_version)),
        1U);
    EXPECT_EQ(
        find_replies(sd_entry::make_find_service(0x1001U, any_instance_id, any_major_version, any_minor_version)), 1U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x1001U, 2U, any_major_version, any_minor_version)), 0U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x1001U, any_instance_id, 2U, any_minor_version)), 0U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x1001U, any_instance_id, any_major_version, 5U)), 0U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x1001U, any_instance_id, any_major_version, 0U)), 1U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x2222U)), 0U);
    EXPECT_EQ(find_replies(sd_entry::make_find_service(0x1001U, 1U, 1U, 0U)), 1U);

    sd_message_t reply{};
    header reply_hdr{};
    sd_message_t find_msg{};
    (void)find_msg.add_entry(sd_entry::make_find_service(0x1001U));
    seeker.send_sd(sd_endpoint, find_msg);
    (void)provider.poll(0U, 0);
    ASSERT_TRUE(seeker.receive_sd(reply_hdr, reply));
    ASSERT_EQ(reply.entry_count, 1U);
    EXPECT_EQ(reply.entries[0].type, sd_entry_type::offer_service);
    EXPECT_EQ(reply.entries[0].service_id, 0x1001U);
}

TEST(SomeipRuntime, SdProviderAcknowledgesRejectsAndExpiresSubscriptions)
{
    node_t provider;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(cfg), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8002U, 0x0002U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);

    service_handle hidden{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x4004U, 1U, endpoint::loopback_ipv4(0U)), hidden),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(hidden, 0x8001U, 0x0001U), castle::status::ok);

    service_handle tcp_only{};
    ASSERT_EQ(provider.create_service(service_config::tcp(0x2002U, 1U, endpoint::loopback_ipv4(0U)), tcp_only),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(tcp_only, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(tcp_only, 0U), castle::status::ok);

    service_handle crowded{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x3001U, 1U, endpoint::loopback_ipv4(0U)), crowded),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(crowded, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(crowded, 0U), castle::status::ok);

    size_type subscribed_events = 0U;
    size_type withdrawn_events = 0U;
    endpoint last_target{};
    ASSERT_EQ(
        provider.on_subscription_changed(
            svc,
            [&](uint16_t, transport_endpoint const& target, bool subscribed) {
                last_target = target.endpoint;
                if (subscribed)
                {
                    ++subscribed_events;
                }
                else
                {
                    ++withdrawn_events;
                }
            }),
        castle::status::ok);

    raw_udp subscriber{};
    ASSERT_EQ(subscriber.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    const endpoint self = subscriber.local_address();
    const endpoint tcp_target = endpoint::loopback_ipv4(40010U);
    const endpoint finite_target = endpoint::loopback_ipv4(40011U);
    const endpoint sd_endpoint = provider.sd_local_endpoint();

    uint32_t now = 1000U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);

    auto exchange = [&](sd_entry const& entry, endpoint const& option_target, transport_protocol proto,
                        sd_message_t& reply) {
        sd_message_t msg{};
        sd_option opt = sd_option::make_endpoint(option_target, proto);
        (void)msg.add_entry_with_endpoints(entry, &opt);
        subscriber.send_sd(sd_endpoint, msg);
        (void)provider.poll(now, 0);
        header hdr{};
        return subscriber.receive_sd(hdr, reply);
    };

    sd_message_t reply{};
    // Unknown service: NACK for a subscribe, silence for the matching stop.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x3333U, 1U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    ASSERT_EQ(reply.entry_count, 1U);
    EXPECT_EQ(reply.entries[0].type, sd_entry_type::subscribe_eventgroup_ack);
    EXPECT_TRUE(reply.entries[0].is_nack());
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x3333U, 1U, 0x0001U, 1U), self,
                          transport_protocol::udp, reply));

    // Unknown EventGroup on a known service: NACK for a subscribe, silence for the matching stop.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0009U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x1001U, 1U, 0x0009U, 1U), self,
                          transport_protocol::udp, reply));

    // A subscription must match the offered major version and instance.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 2U), self,
                         transport_protocol::udp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 2U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x4004U, 1U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());

    // A TCP-only service cannot be subscribed through a UDP endpoint; a UDP-only service cannot take TCP.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x2002U, 1U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x2002U, 1U, 0x0001U, 1U), self,
                          transport_protocol::udp, reply));
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U), tcp_target,
                         transport_protocol::tcp, reply));
    EXPECT_TRUE(reply.entries[0].is_nack());

    // An entry whose option run points past the option table cannot be resolved and is ignored.
    sd_entry dangling = sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U);
    dangling.num_first_options = 1U;
    sd_message_t dangling_msg{};
    (void)dangling_msg.add_entry(dangling);
    subscriber.send_sd(sd_endpoint, dangling_msg);
    (void)provider.poll(now, 0);
    header hdr{};
    EXPECT_FALSE(subscriber.receive_sd(hdr, reply));

    // A valid subscription is acknowledged with its TTL, and a repeat from the same subscriber does not re-report it.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_FALSE(reply.entries[0].is_nack());
    EXPECT_EQ(reply.entries[0].ttl, infinite_ttl_seconds);
    EXPECT_EQ(subscribed_events, 1U);
    EXPECT_EQ(last_target, self);
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U), self,
                         transport_protocol::udp, reply));
    EXPECT_EQ(subscribed_events, 1U);

    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x09U};
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, payload, 4U), castle::status::ok);
    ASSERT_TRUE(subscriber.receive());
    header note{};
    ASSERT_EQ(decode_header(subscriber.buffer, subscriber.size, note), castle::status::ok);
    EXPECT_EQ(note.type, message_type::notification);
    EXPECT_EQ(note.method_id, 0x8001U);

    // A stop for an EventGroup this subscriber does not hold leaves its subscription in place.
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x1001U, 1U, 0x0002U, 1U), self,
                          transport_protocol::udp, reply));
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, payload, 4U), castle::status::ok);
    ASSERT_TRUE(subscriber.receive());

    // A stop from the subscriber withdraws it silently; later notifications do not reach it.
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U), self,
                          transport_protocol::udp, reply));
    EXPECT_EQ(withdrawn_events, 1U);
    // A stop from a subscriber that is no longer registered changes nothing.
    EXPECT_FALSE(exchange(sd_entry::make_stop_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U), self,
                          transport_protocol::udp, reply));
    EXPECT_EQ(withdrawn_events, 1U);
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, payload, 4U), castle::status::ok);
    EXPECT_FALSE(subscriber.receive());

    // A finite TTL lapses on its own and is reported as withdrawn.
    ASSERT_TRUE(exchange(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U, 1U), finite_target,
                         transport_protocol::udp, reply));
    EXPECT_EQ(reply.entries[0].ttl, 1U);
    EXPECT_EQ(subscribed_events, 2U);
    now += 1500U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    EXPECT_EQ(withdrawn_events, 2U);

    // The ninth distinct subscriber for a service with eight slots is refused with a NACK.
    sd_message_t burst{};
    for (uint16_t i = 0U; i < 9U; ++i)
    {
        sd_option opt = sd_option::make_endpoint(endpoint::loopback_ipv4(static_cast<uint16_t>(41000U + i)),
                                                 transport_protocol::udp);
        (void)burst.add_entry_with_endpoints(sd_entry::make_subscribe_eventgroup(0x3001U, 1U, 0x0001U, 1U), &opt);
    }
    subscriber.send_sd(sd_endpoint, burst);
    (void)provider.poll(now, 0);
    ASSERT_TRUE(subscriber.receive_sd(hdr, reply));
    ASSERT_EQ(reply.entry_count, 9U);
    size_type nacks = 0U;
    for (size_type i = 0U; i < reply.entry_count; ++i)
    {
        nacks += reply.entries[i].is_nack() ? 1U : 0U;
    }
    EXPECT_EQ(nacks, 1U);
}

TEST(SomeipRuntime, SdAnnouncementsCarryTransportEndpointsAndTolerateBrokenPeers)
{
    node_t provider;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(cfg), castle::status::ok);

    raw_udp listener{};
    ASSERT_EQ(listener.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    ASSERT_EQ(provider.add_sd_peer(listener.local_address()), castle::status::ok);
    // An IPv6 peer cannot be reached from the IPv4 SD socket, so announcements to it report failure.
    ASSERT_EQ(provider.add_sd_peer(endpoint::loopback_ipv6(40020U)), castle::status::ok);
    ASSERT_EQ(provider.add_sd_peer(endpoint::loopback_ipv6(40021U)), castle::status::ok);

    service_handle tcp_only{};
    ASSERT_EQ(provider.create_service(service_config::tcp(0x4004U, 1U, endpoint::loopback_ipv4(0U)), tcp_only),
              castle::status::ok);
    EXPECT_NE(provider.offer_service(tcp_only, 0U), castle::status::ok);

    header hdr{};
    sd_message_t msg{};
    ASSERT_TRUE(listener.receive_sd(hdr, msg));
    ASSERT_EQ(msg.entry_count, 1U);
    EXPECT_EQ(msg.entries[0].service_id, 0x4004U);
    EXPECT_FALSE(msg.entries[0].is_stop_offer());
    ASSERT_EQ(msg.option_count, 1U);
    EXPECT_EQ(msg.options[0].protocol, transport_protocol::tcp);

    service_handle dual{};
    ASSERT_EQ(
        provider.create_service(
            service_config::dual(0x4005U, 1U, endpoint::loopback_ipv4(0U), endpoint::loopback_ipv4(0U)), dual),
        castle::status::ok);
    EXPECT_NE(provider.offer_service(dual, 0U), castle::status::ok);
    ASSERT_TRUE(listener.receive_sd(hdr, msg));
    ASSERT_EQ(msg.entry_count, 1U);
    EXPECT_EQ(msg.entries[0].service_id, 0x4005U);
    ASSERT_EQ(msg.option_count, 2U);
    EXPECT_EQ(msg.options[0].protocol, transport_protocol::udp);
    EXPECT_EQ(msg.options[1].protocol, transport_protocol::tcp);

    EXPECT_NE(provider.stop_offer_service(tcp_only), castle::status::ok);
    ASSERT_TRUE(listener.receive_sd(hdr, msg));
    EXPECT_TRUE(msg.entries[0].is_stop_offer());
}

TEST(SomeipRuntime, SdClientAcceptsOnlyOffersMatchingItsRequirements)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();

    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle major_mismatch{};
    client_handle instance_mismatch{};
    client_handle any_instance{};
    client_handle dual_client{};
    ASSERT_EQ(client.create_client(client_config::udp(2U, 0x1001U, 1U, endpoint::loopback_ipv4(0U), 2U),
                                   major_mismatch),
              castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::udp(3U, 0x1001U, 5U), instance_mismatch), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::udp(4U, 0x1001U, any_instance_id), any_instance),
              castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::dual(5U, 0x1001U, 1U), dual_client), castle::status::ok);

    size_type ups = 0U;
    size_type downs = 0U;
    ASSERT_EQ(
        client.on_availability(
            dual_client,
            [&ups, &downs](service_instance_info const&, bool up) {
                if (up)
                {
                    ++ups;
                }
                else
                {
                    ++downs;
                }
            }),
        castle::status::ok);

    // A subscription requested before any offer is sent once the provider is discovered.
    ASSERT_EQ(client.subscribe_event_group(dual_client, 0x0001U), castle::status::ok);

    uint32_t now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);

    // An offer without endpoints cannot make anyone available.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_FALSE(client.is_service_available(dual_client));
    EXPECT_FALSE(client.is_service_available(any_instance));

    // An offer whose option run points past the option table is unusable as well.
    sd_entry dangling_offer = sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U);
    dangling_offer.num_first_options = 1U;
    deliver_sd(client, provider, client_sd, single_entry_message(dangling_offer), now);
    EXPECT_FALSE(client.is_service_available(dual_client));

    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40100U), transport_protocol::udp);
    const sd_option tcp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40101U), transport_protocol::tcp);

    // Offer for instance 1 with UDP and TCP endpoints: only clients whose requirements match become available.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt, &tcp_opt), now);
    EXPECT_FALSE(client.is_service_available(major_mismatch));
    EXPECT_FALSE(client.is_service_available(instance_mismatch));
    EXPECT_TRUE(client.is_service_available(any_instance));
    EXPECT_TRUE(client.is_service_available(dual_client));
    EXPECT_EQ(ups, 1U);

    service_instance_info found{};
    ASSERT_EQ(client.discovered_service(dual_client, found), castle::status::ok);
    EXPECT_EQ(found.udp_endpoint, endpoint::loopback_ipv4(40100U));
    EXPECT_TRUE(found.has_tcp);

    // The pending subscription went out to the provider's SD endpoint.
    header hdr{};
    sd_message_t msg{};
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    ASSERT_EQ(msg.entry_count, 1U);
    EXPECT_EQ(msg.entries[0].type, sd_entry_type::subscribe_eventgroup);
    EXPECT_EQ(msg.entries[0].service_id, 0x1001U);
    EXPECT_EQ(msg.entries[0].eventgroup_id, 0x0001U);

    // An offer for another instance does not replace the instance an any-instance client already uses.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 2U, 1U, 0U), &udp_opt), now);
    ASSERT_EQ(client.discovered_service(any_instance, found), castle::status::ok);
    EXPECT_EQ(found.instance_id, 1U);
    ASSERT_EQ(client.discovered_service(dual_client, found), castle::status::ok);
    EXPECT_EQ(found.instance_id, 1U);

    // A stop for an instance that is not in use changes nothing; a stop for the in-use instance withdraws it.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 2U, 1U, 0U)), now);
    EXPECT_TRUE(client.is_service_available(any_instance));
    EXPECT_EQ(downs, 0U);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_FALSE(client.is_service_available(any_instance));
    EXPECT_FALSE(client.is_service_available(dual_client));
    EXPECT_EQ(downs, 1U);

    // Withdrawing again changes nothing for clients that are already unavailable.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_EQ(downs, 1U);

    // Re-offering brings the withdrawn clients back and reports availability again.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    EXPECT_TRUE(client.is_service_available(dual_client));
    EXPECT_EQ(ups, 2U);
    EXPECT_EQ(downs, 1U);
}

TEST(SomeipRuntime, StaticRemoteServicesIgnoreProviderOffers)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();

    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle pinned{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U), pinned), castle::status::ok);
    service_instance_info pinned_remote{};
    pinned_remote.service_id = 0x1001U;
    pinned_remote.instance_id = 1U;
    pinned_remote.udp_endpoint = endpoint::loopback_ipv4(40200U);
    pinned_remote.has_udp = true;
    ASSERT_EQ(client.set_remote_service(pinned, pinned_remote), castle::status::ok);

    uint32_t now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40300U), transport_protocol::udp);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);

    service_instance_info found{};
    EXPECT_TRUE(client.is_service_available(pinned));
    ASSERT_EQ(client.discovered_service(pinned, found), castle::status::ok);
    EXPECT_EQ(found.udp_endpoint, pinned_remote.udp_endpoint);
}

TEST(SomeipRuntime, SdClientOfferTtlExpiresUnrefreshedAvailability)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();

    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U), cli), castle::status::ok);
    size_type downs = 0U;
    ASSERT_EQ(
        client.on_availability(cli, [&downs](service_instance_info const&, bool up) {
            if (!up)
            {
                ++downs;
            }
        }),
        castle::status::ok);

    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40300U), transport_protocol::udp);
    uint32_t now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);

    // A two-second offer lapses unless it is refreshed.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U, 2U), &udp_opt), now);
    ASSERT_TRUE(client.is_service_available(cli));
    now = 2500U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    EXPECT_TRUE(client.is_service_available(cli));
    EXPECT_EQ(downs, 0U);
    now = 3100U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    EXPECT_FALSE(client.is_service_available(cli));
    EXPECT_EQ(downs, 1U);

    // A TTL beyond the millisecond horizon saturates rather than wrapping, so the offer stays valid for hours.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U, 0x800000U), &udp_opt), now);
    ASSERT_TRUE(client.is_service_available(cli));
    now = 3600000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    EXPECT_TRUE(client.is_service_available(cli));
    EXPECT_EQ(downs, 1U);
}

TEST(SomeipRuntime, SdClientTracksSubscriptionAcknowledgementsAndRenewals)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();

    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle cli{};
    client_handle udp_only_remote{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x1001U, 1U), cli), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::dual(2U, 0x1001U, 1U), udp_only_remote), castle::status::ok);

    subscription_state seen[8] = {};
    size_type seen_count = 0U;
    auto on_status = [&seen, &seen_count](uint16_t, subscription_state st) {
        if (seen_count < 8U)
        {
            seen[seen_count] = st;
        }
        ++seen_count;
    };

    uint32_t now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    ASSERT_EQ(client.subscribe_event_group(cli, 0x0001U, transport_protocol::udp, infinite_ttl_seconds, on_status),
              castle::status::ok);

    // The provider offers a UDP-only service; the first offer triggers the pending SubscribeEventgroup.
    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40400U), transport_protocol::udp);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    header hdr{};
    sd_message_t msg{};
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    ASSERT_EQ(msg.entry_count, 1U);
    EXPECT_EQ(msg.entries[0].type, sd_entry_type::subscribe_eventgroup);

    // A TCP subscription needs a TCP endpoint in the offer, so the UDP-only provider refuses it.
    EXPECT_EQ(client.subscribe_event_group(udp_only_remote, 0x0002U, transport_protocol::tcp),
              castle::status::unavailable);

    // Acknowledgements for another service or EventGroup are ignored; a finite ACK subscribes with expiry.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x9999U, 1U, 0x0001U, 1U, infinite_ttl_seconds)), now);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x1001U, 1U, 0x0009U, 1U, infinite_ttl_seconds)), now);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x1001U, 2U, 0x0001U, 1U, infinite_ttl_seconds)), now);
    EXPECT_EQ(seen_count, 0U);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x1001U, 1U, 0x0001U, 1U, 1U)), now);
    ASSERT_EQ(seen_count, 1U);
    EXPECT_EQ(seen[0], subscription_state::subscribed);

    // Losing the provider drops subscriptions back to requested and reports both transitions.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);
    ASSERT_EQ(seen_count, 2U);
    EXPECT_EQ(seen[1], subscription_state::requested);
    EXPECT_FALSE(client.is_service_available(cli));

    // Re-offering resends the pending subscription; an infinite ACK clears any expiry.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    EXPECT_EQ(msg.entries[0].type, sd_entry_type::subscribe_eventgroup);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x1001U, 1U, 0x0001U, 1U, infinite_ttl_seconds)), now);
    ASSERT_EQ(seen_count, 3U);
    EXPECT_EQ(seen[2], subscription_state::subscribed);

    // A refreshed offer does not resend a subscription that is already active.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    EXPECT_FALSE(provider.receive());

    // A finite ACK expires after its TTL; the client renews by sending a fresh SubscribeEventgroup.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_ack(0x1001U, 1U, 0x0001U, 1U, 1U)), now);
    ASSERT_EQ(seen_count, 4U);
    now += 1100U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    EXPECT_EQ(msg.entries[0].type, sd_entry_type::subscribe_eventgroup);
    subscription_state state = subscription_state::unsubscribed;
    ASSERT_EQ(client.event_group_state(cli, 0x0001U, state), castle::status::ok);
    EXPECT_EQ(state, subscription_state::requested);

    // A NACK rejects the subscription.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_subscribe_nack(0x1001U, 1U, 0x0001U, 1U)), now);
    ASSERT_EQ(seen_count, 5U);
    EXPECT_EQ(seen[4], subscription_state::rejected);

    // Unsubscribing a rejected EventGroup sends nothing to the provider.
    ASSERT_EQ(client.unsubscribe_event_group(cli, 0x0001U), castle::status::ok);
    EXPECT_FALSE(provider.receive());

    // Re-subscribing sends a new request, and unsubscribing while it is pending sends a StopSubscribe.
    ASSERT_EQ(client.subscribe_event_group(cli, 0x0001U, transport_protocol::udp, infinite_ttl_seconds, on_status),
              castle::status::ok);
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    EXPECT_EQ(msg.entries[0].type, sd_entry_type::subscribe_eventgroup);
    ASSERT_EQ(client.unsubscribe_event_group(cli, 0x0001U), castle::status::ok);
    ASSERT_TRUE(provider.receive_sd(hdr, msg));
    ASSERT_EQ(msg.entry_count, 1U);
    EXPECT_TRUE(msg.entries[0].is_stop_subscribe());
    EXPECT_EQ(client.event_group_state(cli, 0x0001U, state), castle::status::not_found);
}

TEST(SomeipRuntime, CyclicOffersAndFindRetriesFollowConfiguredPeriods)
{
    node_t provider;
    node_t client;

    raw_udp offer_sink{};
    ASSERT_EQ(offer_sink.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    raw_udp find_sink{};
    ASSERT_EQ(find_sink.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    sd_config provider_cfg{};
    provider_cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    provider_cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    provider_cfg.cyclic_offer_ms = 500U;
    provider_cfg.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(provider_cfg), castle::status::ok);
    ASSERT_EQ(provider.add_sd_peer(offer_sink.local_address()), castle::status::ok);

    sd_config client_cfg{};
    client_cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    client_cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    client_cfg.cyclic_offer_ms = 0U;
    client_cfg.find_retry_ms = 200U;
    ASSERT_EQ(client.open_sd(client_cfg), castle::status::ok);
    ASSERT_EQ(client.add_sd_peer(find_sink.local_address()), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 1000U), castle::status::ok);
    EXPECT_EQ(offer_sink.drain(), 1U);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U), cli), castle::status::ok);
    EXPECT_EQ(find_sink.drain(), 1U);

    // The announcement repeats only once the cyclic period has elapsed.
    ASSERT_EQ(provider.poll(1400U, 0), castle::status::ok);
    EXPECT_EQ(offer_sink.drain(), 0U);
    ASSERT_EQ(provider.poll(1600U, 0), castle::status::ok);
    EXPECT_EQ(offer_sink.drain(), 1U);

    // An unavailable client repeats its find once the retry interval has elapsed.
    ASSERT_EQ(client.poll(150U, 0), castle::status::ok);
    EXPECT_EQ(find_sink.drain(), 0U);
    ASSERT_EQ(client.poll(250U, 0), castle::status::ok);
    EXPECT_EQ(find_sink.drain(), 1U);
    EXPECT_FALSE(client.is_service_available(cli));
}

TEST(SomeipRuntime, TcpServerReassemblesResynchronizesAndBoundsPerPollWork)
{
    node_t server;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(server.open_sd(sd), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(server.create_service(service_config::tcp(0x5005U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(
        server.register_method(
            svc, 0x0001U,
            [](message_view const& view, payload_writer& writer) {
                writer.write_bytes(view.payload.data(), view.payload.size());
                return return_code::ok;
            }),
        castle::status::ok);
    size_type fire_and_forget_hits = 0U;
    ASSERT_EQ(
        server.register_fire_and_forget(
            svc, 0x0002U, [&fire_and_forget_hits](message_view const&) { ++fire_and_forget_hits; }),
        castle::status::ok);
    ASSERT_EQ(server.offer_service(svc, 0U), castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(server.service_info(svc, info), castle::status::ok);

    // Four connections are established before the first poll, so one poll accepts the whole peer table.
    castle::net::tcp_client<512U> link{};
    castle::net::tcp_client<512U> spare[3]{};
    ASSERT_EQ(link.connect(info.tcp_endpoint, 1000, true), castle::status::ok);
    ASSERT_EQ(link.socket().set_no_delay(true), castle::status::ok);
    for (castle::net::tcp_client<512U>& conn : spare)
    {
        ASSERT_EQ(conn.connect(info.tcp_endpoint, 1000, true), castle::status::ok);
    }

    uint32_t now = 10U;
    uint8_t inbox[16384] = {};
    size_type inbox_size = 0U;
    auto pump = [&](int rounds) {
        for (int round = 0; round < rounds; ++round)
        {
            now += 5U;
            (void)server.poll(now, 2);
            size_type got = 0U;
            do
            {
                got = read_tcp(link.socket(), inbox + inbox_size, sizeof(inbox) - inbox_size, 0);
                inbox_size += got;
            } while (got > 0U);
        }
    };
    // Replies can be held back by Nagle's algorithm until the previous segment is acknowledged, so wait for the bytes.
    auto pump_until = [&](size_type expected_bytes) {
        for (int round = 0; round < 250 && inbox_size < expected_bytes; ++round)
        {
            pump(1);
        }
    };
    auto expect_replies = [&](uint16_t first_session, size_type count, size_type payload_size) {
        datagram_reader walker(inbox, inbox_size);
        for (size_type i = 0U; i < count; ++i)
        {
            header reply{};
            castle::dsa::array_view<uint8_t const> body{};
            ASSERT_EQ(walker.next(reply, body), castle::status::ok);
            EXPECT_EQ(reply.type, message_type::response);
            EXPECT_EQ(reply.session_id, static_cast<uint16_t>(first_session + i));
            EXPECT_EQ(body.size(), payload_size);
        }
        inbox_size = 0U;
    };

    const uint8_t word[4] = {0x00U, 0x00U, 0x00U, 0x2AU};
    uint8_t frame[4096] = {};
    size_type len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, 1U, message_type::request), word, 4U,
                               frame, sizeof(frame));
    write_tcp(link.socket(), frame, len);
    pump_until(header_size + 4U);
    expect_replies(1U, 1U, 4U);

    // A frame split across two segments is held until it is complete.
    len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, 2U, message_type::request), word, 4U, frame, sizeof(frame));
    write_tcp(link.socket(), frame, 9U);
    pump(3);
    EXPECT_EQ(inbox_size, 0U);
    write_tcp(link.socket(), frame + 9U, len - 9U);
    pump_until(header_size + 4U);
    expect_replies(2U, 1U, 4U);

    // Bytes without a magic cookie reset the stream; the next well-formed frame is served.
    const uint8_t garbage[16] = {};
    write_tcp(link.socket(), garbage, sizeof(garbage));
    pump(2);
    len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, 3U, message_type::request), word, 4U, frame, sizeof(frame));
    write_tcp(link.socket(), frame, len);
    pump_until(header_size + 4U);
    expect_replies(3U, 1U, 4U);

    // Garbage followed by a magic cookie resynchronizes onto the frame behind it.
    header cookie = make_rpc_header(0xFFFFU, 0x0000U, 0U, message_type::notification);
    cookie.client_id = 0U;
    uint8_t burst[16384] = {};
    size_type burst_len = 0U;
    append_bytes(burst, burst_len, garbage, sizeof(garbage));
    len = encode_rpc(cookie, nullptr, 0U, frame, sizeof(frame));
    append_bytes(burst, burst_len, frame, len);
    len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, 4U, message_type::request), word, 4U, frame, sizeof(frame));
    append_bytes(burst, burst_len, frame, len);
    write_tcp(link.socket(), burst, burst_len);
    pump_until(header_size + 4U);
    expect_replies(4U, 1U, 4U);

    // Fire-and-forget frames over TCP are executed without a reply.
    len = encode_rpc(make_rpc_header(0x5005U, 0x0002U, 5U, message_type::request_no_return), word, 4U,
                     frame, sizeof(frame));
    write_tcp(link.socket(), frame, len);
    pump(3);
    EXPECT_EQ(inbox_size, 0U);
    EXPECT_EQ(fire_and_forget_hits, 1U);

    // Three 3000-byte requests arrive in one segment; a single poll reads at most a bounded number of chunks.
    const uint8_t blob[3000] = {};
    burst_len = 0U;
    for (uint16_t session = 6U; session <= 8U; ++session)
    {
        len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, session, message_type::request), blob, sizeof(blob),
                         frame, sizeof(frame));
        append_bytes(burst, burst_len, frame, len);
    }
    write_tcp(link.socket(), burst, burst_len);
    pump_until(3U * (header_size + 3000U));
    expect_replies(6U, 3U, 3000U);

    // Peers that disconnect release their slots while the remaining peer keeps working.
    (void)spare[0].close();
    (void)spare[1].close();
    pump(4);
    len = encode_rpc(make_rpc_header(0x5005U, 0x0001U, 9U, message_type::request), word, 4U, frame, sizeof(frame));
    write_tcp(link.socket(), frame, len);
    pump_until(header_size + 4U);
    expect_replies(9U, 1U, 4U);
}

TEST(SomeipRuntime, TcpClientConnectionDropsGarbageAndRecoversOnPeerClose)
{
    node_t client;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(sd), castle::status::ok);

    raw_tcp_listener peer{};
    ASSERT_EQ(peer.open(), castle::status::ok);
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::tcp(1U, 0x5005U, 1U), cli), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x5005U;
    remote.instance_id = 1U;
    remote.tcp_endpoint = peer.address();
    remote.has_tcp = true;
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    uint32_t now = 0U;
    auto pump = [&](int rounds) {
        for (int round = 0; round < rounds; ++round)
        {
            now += 5U;
            (void)client.poll(now, 2);
        }
    };

    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x2AU};
    uint8_t inbox[512] = {};
    uint8_t frame[256] = {};
    uint8_t reply_frame[256] = {};
    uint8_t wire[512] = {};

    castle::status first_status = castle::status::ok;
    ASSERT_EQ(
        client.request(
            cli, 0x0001U, payload, 4U,
            [&first_status](message_view const&, castle::status st) { first_status = st; },
            transport_protocol::tcp, 300U, now),
        castle::status::ok);
    castle::net::tcp_socket link{};
    ASSERT_EQ(peer.accept(link), castle::status::ok);
    ASSERT_GE(read_tcp(link, inbox, sizeof(inbox), 1000), header_size + 4U);

    // Garbage without a magic cookie makes the client drop its stream state; the first request stays pending.
    const uint8_t garbage[16] = {};
    write_tcp(link, garbage, sizeof(garbage));
    pump(3);
    EXPECT_EQ(first_status, castle::status::ok);

    castle::status second_status = castle::status::time_out;
    size_type second_size = 0U;
    uint16_t second_session = 0U;
    ASSERT_EQ(
        client.request(
            cli, 0x0001U, payload, 4U,
            [&second_status, &second_size](message_view const& view, castle::status st) {
                second_status = st;
                second_size = view.payload.size();
            },
            transport_protocol::tcp, 1000U, now, &second_session),
        castle::status::ok);
    ASSERT_EQ(read_tcp(link, inbox, sizeof(inbox), 1000), header_size + 4U);
    header request_hdr{};
    ASSERT_EQ(decode_header(inbox, header_size + 4U, request_hdr), castle::status::ok);
    ASSERT_EQ(request_hdr.session_id, second_session);

    // Garbage, a magic cookie, and the matching response arrive together: the client resynchronizes and completes.
    header response = request_hdr;
    response.type = message_type::response;
    response.code = return_code::ok;
    size_type wire_len = 0U;
    append_bytes(wire, wire_len, garbage, sizeof(garbage));
    header cookie = make_rpc_header(0xFFFFU, 0x0000U, 0U, message_type::notification);
    cookie.client_id = 0U;
    size_type cookie_len = encode_rpc(cookie, nullptr, 0U, frame, sizeof(frame));
    append_bytes(wire, wire_len, frame, cookie_len);
    size_type reply_len = encode_rpc(response, payload, 4U, reply_frame, sizeof(reply_frame));
    append_bytes(wire, wire_len, reply_frame, reply_len);
    write_tcp(link, wire, wire_len);
    pump(3);
    EXPECT_EQ(second_status, castle::status::ok);
    EXPECT_EQ(second_size, 4U);

    // The peer closing releases the connection; the next request reconnects.
    (void)link.close();
    pump(3);
    castle::net::tcp_socket reconnected{};
    castle::status third_status = castle::status::time_out;
    uint16_t third_session = 0U;
    ASSERT_EQ(
        client.request(
            cli, 0x0001U, payload, 4U,
            [&third_status](message_view const&, castle::status st) { third_status = st; },
            transport_protocol::tcp, 1000U, now, &third_session),
        castle::status::ok);
    ASSERT_EQ(peer.accept(reconnected), castle::status::ok);
    ASSERT_EQ(read_tcp(reconnected, inbox, sizeof(inbox), 1000), header_size + 4U);
    response.session_id = third_session;
    reply_len = encode_rpc(response, payload, 4U, reply_frame, sizeof(reply_frame));
    write_tcp(reconnected, reply_frame, reply_len);
    pump(3);
    EXPECT_EQ(third_status, castle::status::ok);

    // The first request, which never got a usable reply, expires at its deadline.
    now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);
    EXPECT_EQ(first_status, castle::status::time_out);
}

TEST(SomeipRuntime, TcpAndUdpRoutingRejectsRemotesWithoutTheRequiredTransport)
{
    node_t client;

    // A bound socket that never listens refuses connections.
    castle::net::tcp_socket refused{};
    ASSERT_EQ(refused.open(castle::net::address_family::ipv4, true), castle::status::ok);
    ASSERT_EQ(refused.bind(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint refused_ep{};
    ASSERT_EQ(refused.local_endpoint(refused_ep), castle::status::ok);

    service_instance_info both{};
    both.service_id = 0x5005U;
    both.instance_id = 1U;
    both.udp_endpoint = endpoint::loopback_ipv4(65431U);
    both.has_udp = true;
    both.tcp_endpoint = refused_ep;
    both.has_tcp = true;

    service_instance_info udp_remote = both;
    udp_remote.has_tcp = false;
    service_instance_info tcp_remote = both;
    tcp_remote.has_udp = false;

    client_handle dual{};
    client_handle udp_client{};
    client_handle tcp_client{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x5005U, 1U), dual), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::udp(2U, 0x5005U, 1U), udp_client), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::tcp(3U, 0x5005U, 1U), tcp_client), castle::status::ok);

    auto on_done = [](message_view const&, castle::status) {};
    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x2AU};

    // A refused TCP connection fails the request and frees its connection slot again.
    ASSERT_EQ(client.set_remote_service(dual, both), castle::status::ok);
    EXPECT_NE(client.request(dual, 0x0001U, payload, 4U, on_done, transport_protocol::tcp, 500U, 0U),
              castle::status::ok);
    EXPECT_NE(client.fire_and_forget(dual, 0x0001U, payload, 4U, transport_protocol::tcp), castle::status::ok);

    // Each transport needs a matching endpoint on both the client and the remote service.
    ASSERT_EQ(client.set_remote_service(dual, udp_remote), castle::status::ok);
    EXPECT_EQ(client.request(dual, 0x0001U, payload, 4U, on_done, transport_protocol::tcp, 500U, 0U),
              castle::status::unavailable);
    ASSERT_EQ(client.set_remote_service(dual, tcp_remote), castle::status::ok);
    EXPECT_EQ(client.request(dual, 0x0001U, payload, 4U, on_done, transport_protocol::udp, 500U, 0U),
              castle::status::unavailable);
    ASSERT_EQ(client.set_remote_service(tcp_client, tcp_remote), castle::status::ok);
    EXPECT_EQ(client.fire_and_forget(tcp_client, 0x0001U, payload, 4U, transport_protocol::udp),
              castle::status::unavailable);
    ASSERT_EQ(client.set_remote_service(udp_client, udp_remote), castle::status::ok);
    EXPECT_EQ(client.fire_and_forget(udp_client, 0x0001U, payload, 4U, transport_protocol::tcp),
              castle::status::unavailable);
}

TEST(SomeipRuntime, TcpSendReportsBackpressureWhenThePeerStopsReading)
{
    node_t server;
    service_handle svc{};
    ASSERT_EQ(server.create_service(service_config::tcp(0x5005U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(server.service_info(svc, info), castle::status::ok);

    // The server never polls, so its kernel socket buffers fill up and stop accepting data.
    node_t client;
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::tcp(1U, 0x5005U, 1U), cli), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x5005U;
    remote.instance_id = 1U;
    remote.tcp_endpoint = info.tcp_endpoint;
    remote.has_tcp = true;
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    uint8_t payload[3000] = {};
    castle::status st = castle::status::ok;
    size_type accepted_frames = 0U;
    for (size_type i = 0U; i < 20000U && castle::succeeded(st); ++i)
    {
        st = client.fire_and_forget(cli, 0x0002U, payload, sizeof(payload), transport_protocol::tcp);
        if (castle::succeeded(st))
        {
            ++accepted_frames;
        }
    }
    EXPECT_EQ(st, castle::status::full);
    EXPECT_GT(accepted_frames, 0U);
}

TEST(SomeipRuntime, TcpSubscriberBackpressureAndDisconnectAreReportedByNotify)
{
    node_t provider;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(sd), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::tcp(0x6006U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(provider.service_info(svc, info), castle::status::ok);

    castle::net::tcp_client<512U> subscriber{};
    ASSERT_EQ(subscriber.connect(info.tcp_endpoint, 1000, true), castle::status::ok);
    uint32_t now = 10U;
    ASSERT_EQ(provider.poll(now, 2), castle::status::ok);
    endpoint subscriber_ep{};
    ASSERT_EQ(subscriber.socket().local_endpoint(subscriber_ep), castle::status::ok);

    // The subscriber identifies its TCP endpoint in a SubscribeEventgroup.
    raw_udp sd_peer{};
    ASSERT_EQ(sd_peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    sd_option tcp_opt = sd_option::make_endpoint(subscriber_ep, transport_protocol::tcp);
    sd_message_t subscribe{};
    (void)subscribe.add_entry_with_endpoints(sd_entry::make_subscribe_eventgroup(0x6006U, 1U, 0x0001U, 1U), &tcp_opt);
    sd_peer.send_sd(provider.sd_local_endpoint(), subscribe);
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    header hdr{};
    sd_message_t reply{};
    ASSERT_TRUE(sd_peer.receive_sd(hdr, reply));
    ASSERT_EQ(reply.entry_count, 1U);
    EXPECT_FALSE(reply.entries[0].is_nack());

    // Notifications queue up until the subscriber's socket buffers are full.
    uint8_t payload[3000] = {};
    castle::status st = castle::status::ok;
    size_type delivered = 0U;
    for (size_type i = 0U; i < 20000U && castle::succeeded(st); ++i)
    {
        st = provider.notify_event(svc, 0x8001U, payload, sizeof(payload));
        if (castle::succeeded(st))
        {
            ++delivered;
        }
    }
    EXPECT_EQ(st, castle::status::full);
    EXPECT_GT(delivered, 0U);

    // After the subscriber disconnects and the provider notices, its endpoint no longer has a peer.
    ASSERT_EQ(subscriber.close(), castle::status::ok);
    now += 5U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    EXPECT_EQ(provider.notify_event(svc, 0x8001U, payload, 16U), castle::status::unavailable);
}

TEST(SomeipRuntime, UdpSubscribersAreLimitedToDatagramSizedEvents)
{
    node_t provider;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(sd), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(
        provider.create_service(
            service_config::dual(0x7007U, 1U, endpoint::loopback_ipv4(0U), endpoint::loopback_ipv4(0U)), svc),
        castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);

    raw_udp listener{};
    ASSERT_EQ(listener.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    sd_option udp_opt = sd_option::make_endpoint(listener.local_address(), transport_protocol::udp);
    sd_message_t subscribe{};
    (void)subscribe.add_entry_with_endpoints(sd_entry::make_subscribe_eventgroup(0x7007U, 1U, 0x0001U, 1U), &udp_opt);
    listener.send_sd(provider.sd_local_endpoint(), subscribe);
    ASSERT_EQ(provider.poll(10U, 0), castle::status::ok);
    header hdr{};
    sd_message_t reply{};
    ASSERT_TRUE(listener.receive_sd(hdr, reply));
    EXPECT_FALSE(reply.entries[0].is_nack());

    // A UDP subscriber caps the event at one datagram even though the service also offers TCP.
    uint8_t big[2000] = {};
    uint8_t small[1000] = {};
    EXPECT_EQ(provider.notify_event(svc, 0x8001U, big, sizeof(big)), castle::status::out_of_range);
    EXPECT_EQ(listener.drain(), 0U);
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, small, sizeof(small)), castle::status::ok);
    ASSERT_TRUE(listener.receive());
    header note{};
    ASSERT_EQ(decode_header(listener.buffer, listener.size, note), castle::status::ok);
    EXPECT_EQ(note.type, message_type::notification);
    EXPECT_EQ(note.length, minimum_length_field + sizeof(small));
}

TEST(SomeipRuntime, UdpAndSdPollsProcessAtMostOneBatchPerCall)
{
    node_t server;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(server.open_sd(sd), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(server.create_service(service_config::udp(0x8008U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(
        server.register_method(
            svc, 0x0001U, [](message_view const&, payload_writer&) { return return_code::ok; }),
        castle::status::ok);
    ASSERT_EQ(server.offer_service(svc, 0U), castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(server.service_info(svc, info), castle::status::ok);

    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    uint8_t frame[raw_capacity] = {};
    for (uint16_t session = 1U; session <= 17U; ++session)
    {
        size_type len = encode_rpc(make_rpc_header(0x8008U, 0x0001U, session, message_type::request), nullptr, 0U,
                                   frame, sizeof(frame));
        peer.send(info.udp_endpoint, frame, len);
    }
    ASSERT_EQ(server.poll(10U, 0), castle::status::ok);
    EXPECT_EQ(peer.drain(), 16U);
    ASSERT_EQ(server.poll(15U, 0), castle::status::ok);
    EXPECT_EQ(peer.drain(), 1U);

    // Seventeen queued finds for an unknown service are never answered, and the SD loop also yields after one batch.
    for (uint16_t i = 0U; i < 17U; ++i)
    {
        sd_message_t find{};
        (void)find.add_entry(sd_entry::make_find_service(0x7777U));
        peer.send_sd(server.sd_local_endpoint(), find);
    }
    ASSERT_EQ(server.poll(20U, 0), castle::status::ok);
    ASSERT_EQ(server.poll(25U, 0), castle::status::ok);
    EXPECT_EQ(peer.drain(), 0U);
}

TEST(SomeipRuntime, UdpBindingPoolSharesIdenticalEndpointsAndReportsExhaustion)
{
    tiny_node_t node;
    service_handle first{};
    ASSERT_EQ(node.create_service(service_config::udp(0x9101U, 1U, endpoint::loopback_ipv4(0U)), first),
              castle::status::ok);
    service_instance_info first_info{};
    ASSERT_EQ(node.service_info(first, first_info), castle::status::ok);

    service_handle shared{};
    ASSERT_EQ(node.create_service(service_config::udp(0x9102U, 1U, first_info.udp_endpoint), shared),
              castle::status::ok);
    service_handle second{};
    ASSERT_EQ(node.create_service(service_config::udp(0x9103U, 1U, endpoint::loopback_ipv4(0U)), second),
              castle::status::ok);

    service_handle third{};
    EXPECT_EQ(node.create_service(service_config::udp(0x9104U, 1U, endpoint::loopback_ipv4(0U)), third),
              castle::status::full);

    // A specific port that no binding owns is refused once the pool is exhausted.
    raw_udp holder{};
    ASSERT_EQ(holder.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint free_ep = holder.local_address();
    (void)holder.sock.close();
    service_handle specific{};
    EXPECT_EQ(node.create_service(service_config::udp(0x9105U, 1U, free_ep), specific), castle::status::full);
    EXPECT_EQ(node.service_count(), 3U);
}

TEST(SomeipRuntime, TcpBindingAndConnectionPoolsShareAndReportExhaustion)
{
    tiny_node_t server;
    service_handle first{};
    ASSERT_EQ(server.create_service(service_config::tcp(0x9201U, 1U, endpoint::loopback_ipv4(0U)), first),
              castle::status::ok);
    service_instance_info first_info{};
    ASSERT_EQ(server.service_info(first, first_info), castle::status::ok);

    // A different service may share the listening port of another.
    service_handle shared{};
    ASSERT_EQ(server.create_service(service_config::tcp(0x9202U, 1U, first_info.tcp_endpoint), shared),
              castle::status::ok);
    service_handle other{};
    EXPECT_EQ(server.create_service(service_config::tcp(0x9203U, 1U, endpoint::loopback_ipv4(0U)), other),
              castle::status::full);

    raw_udp holder{};
    ASSERT_EQ(holder.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint free_ep = holder.local_address();
    (void)holder.sock.close();
    EXPECT_EQ(server.create_service(service_config::tcp(0x9204U, 1U, free_ep), other), castle::status::full);
    EXPECT_EQ(server.service_count(), 2U);

    // Client connections are pooled per remote; a second remote is refused while the single slot is busy.
    raw_tcp_listener peer_a{};
    raw_tcp_listener peer_b{};
    ASSERT_EQ(peer_a.open(), castle::status::ok);
    ASSERT_EQ(peer_b.open(), castle::status::ok);

    tiny_node_t client;
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::tcp(1U, 0x9201U, 1U), cli), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x9201U;
    remote.instance_id = 1U;
    remote.tcp_endpoint = peer_a.address();
    remote.has_tcp = true;
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x2AU};
    ASSERT_EQ(client.fire_and_forget(cli, 0x0001U, payload, 4U, transport_protocol::tcp), castle::status::ok);
    ASSERT_EQ(client.fire_and_forget(cli, 0x0001U, payload, 4U, transport_protocol::tcp), castle::status::ok);

    remote.tcp_endpoint = peer_b.address();
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);
    EXPECT_EQ(client.fire_and_forget(cli, 0x0001U, payload, 4U, transport_protocol::tcp), castle::status::full);
}

TEST(SomeipRuntime, SocketCreationFailuresAreReportedWithoutLeakingBindings)
{
    node_t node;

    // The lowest free descriptor number: any new socket must get this number or higher.
    castle::net::udp_socket probe{};
    ASSERT_EQ(probe.open(castle::net::address_family::ipv4, true), castle::status::ok);
    const rlim_t next_free = static_cast<rlim_t>(probe.native_handle());
    (void)probe.close();

    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    {
        descriptor_limit_guard no_new_descriptors(next_free);
        EXPECT_NE(node.open_sd(cfg), castle::status::ok);
        EXPECT_FALSE(node.is_sd_open());
        service_handle svc{};
        EXPECT_NE(node.create_service(service_config::udp(0x9301U, 1U, endpoint::loopback_ipv4(0U)), svc),
                  castle::status::ok);
        EXPECT_EQ(node.service_count(), 0U);
    }

    // The unicast socket opens but the multicast listener cannot: the unicast socket must be released again.
    sd_config mcast{};
    mcast.local_endpoint = endpoint::loopback_ipv4(0U);
    mcast.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 251U, 39492U);
    {
        descriptor_limit_guard one_descriptor(next_free + 1U);
        EXPECT_NE(node.open_sd(mcast), castle::status::ok);
        EXPECT_FALSE(node.is_sd_open());
    }

    ASSERT_EQ(node.open_sd(cfg), castle::status::ok);
    EXPECT_TRUE(node.is_sd_open());
}

TEST(SomeipRuntime, SdReceiverIgnoresUndecodableDatagrams)
{
    node_t provider;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(sd), castle::status::ok);
    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);

    raw_udp seeker{};
    ASSERT_EQ(seeker.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    const endpoint sd_endpoint = provider.sd_local_endpoint();

    // Bytes that are not a SOME/IP-SD frame are dropped silently.
    const uint8_t junk[5] = {0x12U, 0x34U, 0x56U, 0x78U, 0x9AU};
    seeker.send(sd_endpoint, junk, sizeof(junk));
    ASSERT_EQ(provider.poll(10U, 0), castle::status::ok);
    EXPECT_EQ(seeker.drain(), 0U);

    // A frame whose entry type is not part of the supported set is dropped as well.
    sd_message_t unknown{};
    sd_entry odd = sd_entry::make_find_service(0x1001U);
    odd.type = static_cast<sd_entry_type>(0x05U);
    (void)unknown.add_entry(odd);
    seeker.send_sd(sd_endpoint, unknown);
    ASSERT_EQ(provider.poll(20U, 0), castle::status::ok);
    EXPECT_EQ(seeker.drain(), 0U);

    // The receiver keeps serving well-formed finds afterwards.
    sd_message_t find{};
    (void)find.add_entry(sd_entry::make_find_service(0x1001U));
    seeker.send_sd(sd_endpoint, find);
    ASSERT_EQ(provider.poll(30U, 0), castle::status::ok);
    EXPECT_EQ(seeker.drain(), 1U);
}

TEST(SomeipRuntime, SdSubscriptionOverRefusedTcpEndpointReportsConnectFailure)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();

    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    // A bound socket that never listens refuses the TCP connection the subscription needs.
    castle::net::tcp_socket refused{};
    ASSERT_EQ(refused.open(castle::net::address_family::ipv4, true), castle::status::ok);
    ASSERT_EQ(refused.bind(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint refused_ep{};
    ASSERT_EQ(refused.local_endpoint(refused_ep), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x1001U, 1U), cli), castle::status::ok);
    uint32_t now = 1000U;
    ASSERT_EQ(client.poll(now, 0), castle::status::ok);

    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40600U), transport_protocol::udp);
    const sd_option tcp_opt = sd_option::make_endpoint(refused_ep, transport_protocol::tcp);
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt, &tcp_opt), now);
    ASSERT_TRUE(client.is_service_available(cli));

    EXPECT_NE(client.subscribe_event_group(cli, 0x0001U, transport_protocol::tcp), castle::status::ok);
    EXPECT_FALSE(provider.receive());
}

TEST(SomeipRuntime, TcpNotificationsAreDeliveredOnlyFromTheConsumedEndpoint)
{
    node_t client;
    raw_tcp_listener provider_a{};
    raw_tcp_listener provider_b{};
    ASSERT_EQ(provider_a.open(), castle::status::ok);
    ASSERT_EQ(provider_b.open(), castle::status::ok);

    service_instance_info a_info{};
    a_info.service_id = 0x9001U;
    a_info.instance_id = 1U;
    a_info.tcp_endpoint = provider_a.address();
    a_info.has_tcp = true;
    service_instance_info b_info = a_info;
    b_info.instance_id = 2U;
    b_info.tcp_endpoint = provider_b.address();

    service_instance_info udp_info{};
    udp_info.service_id = 0x9001U;
    udp_info.instance_id = 1U;
    udp_info.udp_endpoint = endpoint::loopback_ipv4(40700U);
    udp_info.has_udp = true;

    client_handle inst1{};
    client_handle inst2{};
    client_handle udp_only{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x9001U, 1U), inst1), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::dual(2U, 0x9001U, 2U), inst2), castle::status::ok);
    ASSERT_EQ(client.create_client(client_config::udp(3U, 0x9001U, 1U), udp_only), castle::status::ok);
    ASSERT_EQ(client.set_remote_service(inst1, a_info), castle::status::ok);
    ASSERT_EQ(client.set_remote_service(inst2, b_info), castle::status::ok);
    ASSERT_EQ(client.set_remote_service(udp_only, udp_info), castle::status::ok);

    size_type inst1_hits = 0U;
    size_type inst2_hits = 0U;
    size_type udp_hits = 0U;
    ASSERT_EQ(client.register_event_handler(inst1, 0x8001U, [&inst1_hits](message_view const&) { ++inst1_hits; }),
              castle::status::ok);
    ASSERT_EQ(client.register_event_handler(inst2, 0x8001U, [&inst2_hits](message_view const&) { ++inst2_hits; }),
              castle::status::ok);
    ASSERT_EQ(client.register_event_handler(udp_only, 0x8001U, [&udp_hits](message_view const&) { ++udp_hits; }),
              castle::status::ok);

    // A request to provider B (never answered) opens the connection its notifications will arrive on.
    const uint8_t payload[4] = {0x00U, 0x00U, 0x00U, 0x2AU};
    uint32_t now = 0U;
    ASSERT_EQ(client.request(inst2, 0x0001U, payload, 4U, [](message_view const&, castle::status) {},
                             transport_protocol::tcp, 60000U, now),
              castle::status::ok);
    castle::net::tcp_socket link_b{};
    ASSERT_EQ(provider_b.accept(link_b), castle::status::ok);
    uint8_t inbox[512] = {};
    ASSERT_GT(read_tcp(link_b, inbox, sizeof(inbox), 1000), 0U);

    // Provider B sends a request (ignored by clients) and then a notification for the shared service id.
    uint8_t wire[256] = {};
    uint8_t frame[256] = {};
    size_type wire_len = 0U;
    size_type len = encode_rpc(make_rpc_header(0x9001U, 0x0001U, 2U, message_type::request), nullptr, 0U,
                               frame, sizeof(frame));
    append_bytes(wire, wire_len, frame, len);
    header note = make_rpc_header(0x9001U, 0x8001U, 1U, message_type::notification);
    note.client_id = 0U;
    len = encode_rpc(note, payload, 4U, frame, sizeof(frame));
    append_bytes(wire, wire_len, frame, len);
    write_tcp(link_b, wire, wire_len);

    for (int round = 0; round < 100 && inst2_hits == 0U; ++round)
    {
        now += 5U;
        (void)client.poll(now, 2);
    }
    EXPECT_EQ(inst2_hits, 1U);
    EXPECT_EQ(inst1_hits, 0U);
    EXPECT_EQ(udp_hits, 0U);
}

TEST(SomeipRuntime, TcpRequestsReachTheInstanceListeningOnTheirOwnPort)
{
    node_t server;
    auto report_instance = [](message_view const& view, payload_writer& writer) {
        writer.write(static_cast<uint8_t>(view.instance_id));
        return return_code::ok;
    };
    service_handle first{};
    service_handle second{};
    ASSERT_EQ(server.create_service(service_config::tcp(0x6601U, 1U, endpoint::loopback_ipv4(0U)), first),
              castle::status::ok);
    ASSERT_EQ(server.create_service(service_config::tcp(0x6601U, 2U, endpoint::loopback_ipv4(0U)), second),
              castle::status::ok);
    ASSERT_EQ(server.register_method(first, 0x0001U, report_instance), castle::status::ok);
    ASSERT_EQ(server.register_method(second, 0x0001U, report_instance), castle::status::ok);
    ASSERT_EQ(server.offer_service(first, 0U), castle::status::ok);
    ASSERT_EQ(server.offer_service(second, 0U), castle::status::ok);
    service_instance_info second_info{};
    ASSERT_EQ(server.service_info(second, second_info), castle::status::ok);

    node_t client;
    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::tcp(1U, 0x6601U, 2U), cli), castle::status::ok);
    service_instance_info remote = second_info;
    ASSERT_EQ(client.set_remote_service(cli, remote), castle::status::ok);

    castle::status outcome = castle::status::time_out;
    uint8_t answered_by = 0U;
    uint32_t now = 10U;
    ASSERT_EQ(
        (client.request_typed<uint8_t, uint8_t>(
            cli, 0x0001U, uint8_t{0U},
            [&outcome, &answered_by](message_view const&, castle::status st, uint8_t const* res) {
                outcome = st;
                if (res != nullptr)
                {
                    answered_by = *res;
                }
            },
            transport_protocol::tcp, 500U, now)),
        castle::status::ok);
    pump_pair(server, client, now, 8U);
    EXPECT_EQ(outcome, castle::status::ok);
    EXPECT_EQ(answered_by, 2U);
}

TEST(SomeipRuntime, TcpSubscribersThatDisappearReportUnavailable)
{
    node_t provider;
    sd_config sd{};
    sd.local_endpoint = endpoint::loopback_ipv4(0U);
    sd.multicast_endpoint = endpoint::any_ipv4(0U);
    sd.cyclic_offer_ms = 0U;
    sd.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(sd), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::tcp(0x6007U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(provider.service_info(svc, info), castle::status::ok);

    castle::net::tcp_client<512U> first{};
    castle::net::tcp_client<512U> second{};
    ASSERT_EQ(first.connect(info.tcp_endpoint, 1000, true), castle::status::ok);
    ASSERT_EQ(second.connect(info.tcp_endpoint, 1000, true), castle::status::ok);
    uint32_t now = 10U;
    ASSERT_EQ(provider.poll(now, 2), castle::status::ok);
    endpoint first_ep{};
    endpoint second_ep{};
    ASSERT_EQ(first.socket().local_endpoint(first_ep), castle::status::ok);
    ASSERT_EQ(second.socket().local_endpoint(second_ep), castle::status::ok);

    raw_udp sd_peer{};
    ASSERT_EQ(sd_peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    sd_option first_opt = sd_option::make_endpoint(first_ep, transport_protocol::tcp);
    sd_option second_opt = sd_option::make_endpoint(second_ep, transport_protocol::tcp);
    sd_message_t subscribe{};
    (void)subscribe.add_entry_with_endpoints(sd_entry::make_subscribe_eventgroup(0x6007U, 1U, 0x0001U, 1U), &first_opt);
    (void)subscribe.add_entry_with_endpoints(
        sd_entry::make_subscribe_eventgroup(0x6007U, 1U, 0x0001U, 1U), &second_opt);
    sd_peer.send_sd(provider.sd_local_endpoint(), subscribe);
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    header hdr{};
    sd_message_t reply{};
    ASSERT_TRUE(sd_peer.receive_sd(hdr, reply));
    ASSERT_EQ(reply.entry_count, 2U);
    EXPECT_FALSE(reply.entries[0].is_nack());
    EXPECT_FALSE(reply.entries[1].is_nack());

    // Both subscribers disconnect; the provider releases their peers and every notification reports unavailable.
    ASSERT_EQ(first.close(), castle::status::ok);
    ASSERT_EQ(second.close(), castle::status::ok);
    now += 5U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    uint8_t payload[16] = {};
    EXPECT_EQ(provider.notify_event(svc, 0x8001U, payload, sizeof(payload)), castle::status::unavailable);
}

TEST(SomeipRuntime, CreateServiceFailureKeepsSharedUdpBinding)
{
    node_t node;
    service_handle first{};
    ASSERT_EQ(node.create_service(service_config::udp(0xA001U, 1U, endpoint::loopback_ipv4(0U)), first),
              castle::status::ok);
    service_instance_info first_info{};
    ASSERT_EQ(node.service_info(first, first_info), castle::status::ok);

    // Port 0 never clashes with another instance of the same service id.
    service_handle sibling{};
    ASSERT_EQ(node.create_service(service_config::udp(0xA001U, 2U, endpoint::loopback_ipv4(0U)), sibling),
              castle::status::ok);

    castle::net::tcp_socket tcp_holder{};
    ASSERT_EQ(tcp_holder.open(castle::net::address_family::ipv4, true), castle::status::ok);
    ASSERT_EQ(tcp_holder.bind(endpoint::loopback_ipv4(0U)), castle::status::ok);
    endpoint tcp_held{};
    ASSERT_EQ(tcp_holder.local_endpoint(tcp_held), castle::status::ok);

    // The UDP endpoint is shared with an existing binding, so a failed TCP bind must leave that binding intact.
    service_handle dual{};
    EXPECT_NE(node.create_service(service_config::dual(0xA002U, 1U, first_info.udp_endpoint, tcp_held), dual),
              castle::status::ok);
    EXPECT_EQ(node.service_count(), 2U);

    service_handle third{};
    ASSERT_EQ(node.create_service(service_config::udp(0xA003U, 1U, first_info.udp_endpoint), third),
              castle::status::ok);
    EXPECT_EQ(node.service_count(), 3U);
}

TEST(SomeipRuntime, RequestWithoutTimeoutNeverExpires)
{
    node_t node;
    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    client_handle cli{};
    ASSERT_EQ(node.create_client(client_config::udp(1U, 0x1001U, 1U), cli), castle::status::ok);
    service_instance_info remote{};
    remote.service_id = 0x1001U;
    remote.instance_id = 1U;
    remote.udp_endpoint = peer.local_address();
    remote.has_udp = true;
    ASSERT_EQ(node.set_remote_service(cli, remote), castle::status::ok);

    size_type callbacks = 0U;
    ASSERT_EQ(
        node.request(
            cli, 0x0001U, nullptr, 0U,
            [&callbacks](message_view const&, castle::status) { ++callbacks; },
            transport_protocol::udp, 0U, 0U),
        castle::status::ok);
    EXPECT_EQ(node.poll(10U, 0), castle::status::ok);
    EXPECT_EQ(node.poll(4000000000U, 0), castle::status::ok);
    EXPECT_EQ(callbacks, 0U);
}

TEST(SomeipRuntime, SdClientAcceptsAnyMajorVersionRequirement)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U, endpoint::loopback_ipv4(0U), any_major_version),
                                   cli),
              castle::status::ok);
    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40800U), transport_protocol::udp);
    uint32_t now = 10U;
    deliver_sd(client, provider, client.sd_local_endpoint(),
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 3U, 0U), &udp_opt), now);
    EXPECT_TRUE(client.is_service_available(cli));
}

TEST(SomeipRuntime, SdClientIgnoresIncompleteOffersAndTracksAvailabilityWithoutCallbacks)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    const endpoint client_sd = client.sd_local_endpoint();
    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::udp(1U, 0x1001U, 1U), cli), castle::status::ok);
    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40900U), transport_protocol::udp);
    uint32_t now = 10U;

    // An offer that advertises neither a UDP nor a TCP endpoint cannot be used.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_FALSE(client.is_service_available(cli));

    // Withdrawing a service that was never available changes nothing.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_FALSE(client.is_service_available(cli));

    // Availability is tracked even when no availability callback is registered.
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    ASSERT_TRUE(client.is_service_available(cli));
    deliver_sd(client, provider, client_sd,
               single_entry_message(sd_entry::make_stop_offer_service(0x1001U, 1U, 1U, 0U)), now);
    EXPECT_FALSE(client.is_service_available(cli));
}

TEST(SomeipRuntime, SubscriptionLapseWithoutCallbackStopsNotifications)
{
    node_t provider;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(provider.open_sd(cfg), castle::status::ok);

    service_handle svc{};
    ASSERT_EQ(provider.create_service(service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    ASSERT_EQ(provider.register_event(svc, 0x8001U, 0x0001U), castle::status::ok);
    ASSERT_EQ(provider.offer_service(svc, 0U), castle::status::ok);
    uint32_t now = 1000U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);

    raw_udp subscriber{};
    ASSERT_EQ(subscriber.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    const sd_option self_opt = sd_option::make_endpoint(subscriber.local_address(), transport_protocol::udp);
    sd_message_t subscribe{};
    (void)subscribe.add_entry_with_endpoints(sd_entry::make_subscribe_eventgroup(0x1001U, 1U, 0x0001U, 1U, 1U),
                                             &self_opt);
    subscriber.send_sd(provider.sd_local_endpoint(), subscribe);
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    header hdr{};
    sd_message_t ack{};
    ASSERT_TRUE(subscriber.receive_sd(hdr, ack));
    ASSERT_EQ(ack.entry_count, 1U);
    EXPECT_FALSE(ack.entries[0].is_nack());

    const uint8_t payload[4] = {1U, 2U, 3U, 4U};
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, payload, 4U), castle::status::ok);
    EXPECT_TRUE(subscriber.receive());

    // The lapsed subscription is dropped silently when no subscription callback is registered.
    now += 1500U;
    ASSERT_EQ(provider.poll(now, 0), castle::status::ok);
    ASSERT_EQ(provider.notify_event(svc, 0x8001U, payload, 4U), castle::status::ok);
    EXPECT_FALSE(subscriber.receive());
}

TEST(SomeipRuntime, TypedMethodsRejectUndecodableRequests)
{
    node_t server;
    service_handle svc{};
    ASSERT_EQ(server.create_service(service_config::udp(0x3004U, 1U, endpoint::loopback_ipv4(0U)), svc),
              castle::status::ok);
    size_type handler_calls = 0U;
    ASSERT_EQ(
        (server.register_typed_method<math_request, math_response>(
            svc, 0x0001U,
            [&handler_calls](message_view const&, math_request const&, math_response&) {
                ++handler_calls;
                return return_code::ok;
            })),
        castle::status::ok);
    size_type fire_calls = 0U;
    ASSERT_EQ(
        server.register_typed_fire_and_forget<math_request>(
            svc, 0x0002U, [&fire_calls](message_view const&, math_request const&) { ++fire_calls; }),
        castle::status::ok);
    ASSERT_EQ(server.offer_service(svc, 0U), castle::status::ok);
    service_instance_info info{};
    ASSERT_EQ(server.service_info(svc, info), castle::status::ok);

    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    // One byte cannot hold a math_request, so neither handler may run.
    const uint8_t short_payload[1] = {0x7FU};
    header reply{};
    ASSERT_TRUE(send_rpc_and_poll(server, peer, info.udp_endpoint,
                                  make_rpc_header(0x3004U, 0x0001U, 1U, message_type::request),
                                  short_payload, sizeof(short_payload), reply));
    EXPECT_EQ(reply.type, message_type::error);
    EXPECT_EQ(reply.code, return_code::malformed_message);
    EXPECT_EQ(handler_calls, 0U);

    EXPECT_FALSE(send_rpc_and_poll(server, peer, info.udp_endpoint,
                                   make_rpc_header(0x3004U, 0x0002U, 2U, message_type::request_no_return),
                                   short_payload, sizeof(short_payload), reply));
    EXPECT_EQ(fire_calls, 0U);
}

TEST(SomeipRuntime, SameServiceIdInstancesConflictOnlyOnSharedUdpEndpoints)
{
    node_t node;
    service_handle first{};
    ASSERT_EQ(node.create_service(service_config::udp(0x5005U, 1U, endpoint::loopback_ipv4(0U)), first),
              castle::status::ok);
    service_instance_info first_info{};
    ASSERT_EQ(node.service_info(first, first_info), castle::status::ok);

    // A TCP-only instance on the same port number does not share the UDP endpoint.
    service_handle tcp_only{};
    EXPECT_EQ(node.create_service(service_config::tcp(0x5005U, 2U, first_info.udp_endpoint), tcp_only),
              castle::status::ok);

    // Port 0 requests an ephemeral port, so it never collides with another instance.
    service_handle ephemeral{};
    EXPECT_EQ(node.create_service(service_config::udp(0x5005U, 3U, endpoint::loopback_ipv4(0U)), ephemeral),
              castle::status::ok);
    service_handle tcp_ephemeral{};
    EXPECT_EQ(node.create_service(service_config::tcp(0x5005U, 5U, endpoint::loopback_ipv4(0U)), tcp_ephemeral),
              castle::status::ok);

    // A second UDP instance on the same concrete endpoint is refused.
    service_handle clash{};
    EXPECT_EQ(node.create_service(service_config::udp(0x5005U, 4U, first_info.udp_endpoint), clash),
              castle::status::invalid_config);
}

TEST(SomeipRuntime, RequestsOverTransportsTheRemoteDoesNotOffer)
{
    node_t node;
    raw_udp peer{};
    ASSERT_EQ(peer.open(endpoint::loopback_ipv4(0U)), castle::status::ok);
    auto ignore_reply = [](message_view const&, castle::status) {};

    // A UDP-only client cannot reach a remote that advertises only TCP.
    client_handle udp_cli{};
    ASSERT_EQ(node.create_client(client_config::udp(1U, 0x1001U, 1U), udp_cli), castle::status::ok);
    service_instance_info tcp_remote{};
    tcp_remote.service_id = 0x1001U;
    tcp_remote.instance_id = 1U;
    tcp_remote.major_version = default_interface_version;
    tcp_remote.tcp_endpoint = peer.local_address();
    tcp_remote.has_tcp = true;
    ASSERT_EQ(node.set_remote_service(udp_cli, tcp_remote), castle::status::ok);
    EXPECT_EQ(node.request(udp_cli, 0x0001U, nullptr, 0U, ignore_reply, transport_protocol::udp, 0U, 0U),
              castle::status::unavailable);

    // A TCP-only client cannot send over UDP at all.
    client_handle tcp_cli{};
    ASSERT_EQ(node.create_client(client_config::tcp(2U, 0x1001U, 1U), tcp_cli), castle::status::ok);
    service_instance_info udp_remote{};
    udp_remote.service_id = 0x1001U;
    udp_remote.instance_id = 1U;
    udp_remote.major_version = default_interface_version;
    udp_remote.udp_endpoint = peer.local_address();
    udp_remote.has_udp = true;
    ASSERT_EQ(node.set_remote_service(tcp_cli, udp_remote), castle::status::ok);
    EXPECT_EQ(node.request(tcp_cli, 0x0001U, nullptr, 0U, ignore_reply, transport_protocol::udp, 0U, 0U),
              castle::status::unavailable);
}

TEST(SomeipRuntime, TcpSubscriptionsRequireAnOfferedTcpEndpoint)
{
    node_t client;
    sd_config cfg{};
    cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    cfg.cyclic_offer_ms = 0U;
    cfg.find_retry_ms = 0U;
    ASSERT_EQ(client.open_sd(cfg), castle::status::ok);
    raw_udp provider{};
    ASSERT_EQ(provider.open(endpoint::loopback_ipv4(0U)), castle::status::ok);

    client_handle cli{};
    ASSERT_EQ(client.create_client(client_config::dual(1U, 0x1001U, 1U), cli), castle::status::ok);
    const sd_option udp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40950U), transport_protocol::udp);
    uint32_t now = 10U;
    deliver_sd(client, provider, client.sd_local_endpoint(),
               single_entry_message(sd_entry::make_offer_service(0x1001U, 1U, 1U, 0U), &udp_opt), now);
    ASSERT_TRUE(client.is_service_available(cli));

    // A TCP-only offer makes a TCP-only client available.
    client_handle tcp_cli{};
    ASSERT_EQ(client.create_client(client_config::tcp(2U, 0x1002U, 1U), tcp_cli), castle::status::ok);
    const sd_option tcp_opt = sd_option::make_endpoint(endpoint::loopback_ipv4(40951U), transport_protocol::tcp);
    deliver_sd(client, provider, client.sd_local_endpoint(),
               single_entry_message(sd_entry::make_offer_service(0x1002U, 1U, 1U, 0U), &tcp_opt), now);
    EXPECT_TRUE(client.is_service_available(tcp_cli));

    // The provider offers no TCP endpoint for 0x1001, so a TCP subscription cannot be sent.
    EXPECT_EQ(client.subscribe_event_group(cli, 0x0001U, transport_protocol::tcp), castle::status::unavailable);
}

TEST(SomeipRuntime, OpenSdHandlesMismatchedMulticastInterfaceFamilies)
{
    // An IPv4 group with an IPv6 interface: the interface is ignored and the wildcard interface joins.
    {
        node_t node;
        sd_config cfg{};
        cfg.local_endpoint = endpoint::loopback_ipv4(0U);
        cfg.multicast_endpoint = endpoint::ipv4(239U, 255U, 255U, 252U, 39493U);
        cfg.multicast_interface = endpoint::loopback_ipv6(0U);
        castle::status st = node.open_sd(cfg);
        EXPECT_EQ(node.is_sd_open(), castle::succeeded(st));
    }
    // An IPv6 group on the IPv6 loopback with an IPv4 interface: the IPv6 wildcard interface joins.
    {
        node_t node;
        sd_config cfg{};
        cfg.local_endpoint = endpoint::loopback_ipv6(0U);
        cfg.multicast_endpoint = endpoint::ipv6(ipv6_multicast_group, 39494U);
        cfg.multicast_interface = endpoint::loopback_ipv4(0U);
        castle::status st = node.open_sd(cfg);
        EXPECT_EQ(node.is_sd_open(), castle::succeeded(st));
    }
    // An IPv6 group with a matching IPv6 interface.
    {
        node_t node;
        sd_config cfg{};
        cfg.local_endpoint = endpoint::loopback_ipv6(0U);
        cfg.multicast_endpoint = endpoint::ipv6(ipv6_multicast_group, 39495U);
        cfg.multicast_interface = endpoint::loopback_ipv6(0U);
        castle::status st = node.open_sd(cfg);
        EXPECT_EQ(node.is_sd_open(), castle::succeeded(st));
    }
}

#endif // CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

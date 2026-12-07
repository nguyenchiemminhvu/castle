// Online SOME/IP + SOME/IP-SD client sample over localhost (127.0.0.1).
//
// Steps to run the online client/server demo:
//   1. Build the samples:
//        cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCASTLE_BUILD_SAMPLES=ON
//        cmake --build build --target castle_ext_protocols_someip_someip_server_online -j$(nproc)
//        cmake --build build --target castle_ext_protocols_someip_someip_client_online -j$(nproc)
//   2. In terminal 1, start the SOME/IP server on 127.0.0.1:30490 first:
//        ./build/samples/castle_ext_protocols_someip_someip_server_online
//   3. In terminal 2, run this SOME/IP client:
//        ./build/samples/castle_ext_protocols_someip_someip_client_online
//
// Optional port argument: pass [sd_port] (default 30490) matching the server's SD port.
//
// Client flow over 127.0.0.1:
//   1. Discovers Service 0x1001 / Instance 0x0001 via SOME/IP-SD (FindService -> OfferService).
//   2. Subscribes to EventGroup 0x0001 (SubscribeEventgroup -> SubscribeEventgroupAck).
//   3. Calls UDP RPC Method 0x0001 (set target speed) -> receives RESPONSE + immediate Event 0x8001.
//   4. Calls TCP RPC Method 0x0002 (get telemetry snapshot) over stream-framed TCP.
//   5. Sends UDP fire-and-forget Method 0x0003 (reset trip counter).
//   6. Waits for a periodic Event 0x8001 notification, unsubscribes cleanly, and exits 0.
#include "sample_support.hpp"
#include "castle/chrono/chrono.hpp"
#include "castle_ext/protocols/someip/runtime.hpp"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

namespace
{

static CASTLE_CONSTEXPR uint16_t kServiceId = 0x1001U;
static CASTLE_CONSTEXPR uint16_t kInstanceId = 0x0001U;
static CASTLE_CONSTEXPR uint16_t kClientId = 0x0101U;
static CASTLE_CONSTEXPR uint8_t kMajorVersion = 0x01U;

static CASTLE_CONSTEXPR uint16_t kMethodSetTargetSpeed = 0x0001U;
static CASTLE_CONSTEXPR uint16_t kMethodGetSnapshot = 0x0002U;
static CASTLE_CONSTEXPR uint16_t kMethodResetTrip = 0x0003U;

static CASTLE_CONSTEXPR uint16_t kEventGroupTelemetry = 0x0001U;
static CASTLE_CONSTEXPR uint16_t kEventTelemetry = 0x8001U;
static CASTLE_CONSTEXPR uint32_t kSubscriptionTtlSec = 30U;

enum class drive_mode : uint8_t
{
    park = 0U,
    eco = 1U,
    sport = 2U
};

const char* mode_name(drive_mode mode) CASTLE_NOEXCEPT
{
    switch (mode)
    {
    case drive_mode::park:
        return "PARK";
    case drive_mode::eco:
        return "ECO";
    case drive_mode::sport:
        return "SPORT";
    default:
        return "UNKNOWN";
    }
}

struct speed_command
{
    drive_mode mode = drive_mode::park;
    float target_kmh = 0.0F;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(mode, target_kmh);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(mode, target_kmh);
    }
};

struct speed_ack
{
    bool accepted = false;
    float applied_kmh = 0.0F;
    uint32_t sequence = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(accepted, applied_kmh, sequence);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(accepted, applied_kmh, sequence);
    }
};

struct snapshot_query
{
    castle::dsa::string<16U> requester{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(requester);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(requester);
    }
};

struct telemetry_snapshot
{
    drive_mode mode = drive_mode::park;
    float speed_kmh = 0.0F;
    uint32_t sequence = 0U;
    uint32_t trip_resets = 0U;
    castle::dsa::string<16U> ecu_name{};
    castle::dsa::vector<int16_t, 4U> zone_temps_c{};

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(mode, speed_kmh, sequence, trip_resets, ecu_name, zone_temps_c);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(mode, speed_kmh, sequence, trip_resets, ecu_name, zone_temps_c);
    }
};

struct trip_reset
{
    uint16_t reason_code = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(reason_code);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(reason_code);
    }
};

struct telemetry_event
{
    drive_mode mode = drive_mode::park;
    float speed_kmh = 0.0F;
    uint32_t sequence = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(mode, speed_kmh, sequence);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(mode, speed_kmh, sequence);
    }
};

static castle::protocols::someip::runtime client_node;

uint32_t elapsed_ms(castle::chrono::steady_clock::time_point start)
{
    return static_cast<uint32_t>(castle::chrono::duration_cast<castle::chrono::milliseconds>(
        castle::chrono::steady_clock::now() - start).count());
}

bool parse_port(const char* text, uint16_t& port_out)
{
    char* end = nullptr;
    const unsigned long parsed = strtoul(text, &end, 10);
    if (end == text || *end != '\0' || parsed == 0UL || parsed > 65535UL)
    {
        return false;
    }
    port_out = static_cast<uint16_t>(parsed);
    return true;
}

template <typename Predicate>
bool poll_until(
    castle::chrono::steady_clock::time_point start,
    uint32_t timeout_ms,
    Predicate done)
{
    const uint32_t deadline = elapsed_ms(start) + timeout_ms;
    while (!done())
    {
        const uint32_t now = elapsed_ms(start);
        if (static_cast<int32_t>(now - deadline) >= 0)
        {
            return false;
        }
        (void)client_node.poll(now, 10);
    }
    return true;
}

} // namespace

#endif // CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

int main(int argc, char* argv[])
{
#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL
    using namespace castle::protocols::someip;
    using castle::net::endpoint;

    uint16_t sd_port = sd_default_port;
    if (argc > 1 && !parse_port(argv[1], sd_port))
    {
        fprintf(stderr, "Usage: %s [sd_port]\n", argv[0]);
        return 1;
    }

    sd_config sd_cfg{};
    sd_cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    sd_cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    sd_cfg.find_retry_ms = 250U;
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.open_sd(sd_cfg)));
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.add_sd_peer(endpoint::loopback_ipv4(sd_port))));

    client_handle cli{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.create_client(
        client_config::dual(kClientId, kServiceId, kInstanceId, endpoint::loopback_ipv4(0U), kMajorVersion),
        cli)));

    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.on_availability(
        cli,
        [](service_instance_info const& info, bool available)
        {
            if (available)
            {
                printf("[SD] Discovered Service 0x%04X / Instance 0x%04X -> UDP 127.0.0.1:%u, TCP 127.0.0.1:%u\n",
                    static_cast<unsigned>(info.service_id),
                    static_cast<unsigned>(info.instance_id),
                    static_cast<unsigned>(info.udp_endpoint.port()),
                    static_cast<unsigned>(info.tcp_endpoint.port()));
            }
            else
            {
                printf("[SD] Service 0x%04X / Instance 0x%04X went offline\n",
                    static_cast<unsigned>(info.service_id),
                    static_cast<unsigned>(info.instance_id));
            }
            fflush(stdout);
        })));

    castle::size_type notifications_received = 0U;
    telemetry_event last_event{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.register_typed_event_handler<telemetry_event>(
        cli,
        kEventTelemetry,
        [&notifications_received, &last_event](message_view const& view, telemetry_event const& ev)
        {
            ++notifications_received;
            last_event = ev;
            printf("[EVENT #%u] Event 0x%04X (session %u): mode=%s, speed=%.1f km/h, seq=%u\n",
                static_cast<unsigned>(notifications_received),
                static_cast<unsigned>(view.hdr.method_id),
                static_cast<unsigned>(view.hdr.session_id),
                mode_name(ev.mode),
                static_cast<double>(ev.speed_kmh),
                static_cast<unsigned>(ev.sequence));
            fflush(stdout);
        })));

    subscription_state sub_state = subscription_state::unsubscribed;
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.subscribe_event_group(
        cli,
        kEventGroupTelemetry,
        transport_protocol::udp,
        kSubscriptionTtlSec,
        [&sub_state](uint16_t eventgroup_id, subscription_state state)
        {
            sub_state = state;
            printf("[SD] EventGroup 0x%04X subscription state -> %s\n",
                static_cast<unsigned>(eventgroup_id),
                state == subscription_state::subscribed ? "SUBSCRIBED" : "NOT_SUBSCRIBED");
            fflush(stdout);
        })));

    const castle::chrono::steady_clock::time_point start = castle::chrono::steady_clock::now();

    // 1. Discover service via SOME/IP-SD over 127.0.0.1.
    if (!poll_until(start, 3000U, [cli]() { return client_node.is_service_available(cli); }))
    {
        fprintf(stderr,
            "No OfferService received from 127.0.0.1:%u. Start someip_server_online first.\n",
            static_cast<unsigned>(sd_port));
        (void)client_node.close();
        return 1;
    }

    // 2. Wait for SubscribeEventgroupAck before invoking state-changing RPCs.
    if (!poll_until(start, 2000U, [&sub_state]() { return sub_state == subscription_state::subscribed; }))
    {
        fprintf(stderr, "Timed out waiting for SubscribeEventgroupAck on EventGroup 0x%04X.\n",
            static_cast<unsigned>(kEventGroupTelemetry));
        (void)client_node.close();
        return 1;
    }

    // 3. Invoke UDP RPC Method 0x0001 (set target speed -> triggers immediate Event 0x8001).
    bool speed_done = false;
    bool speed_ok = false;
    const speed_command cmd{drive_mode::sport, 96.5F};
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.request_typed<speed_command, speed_ack>(
        cli,
        kMethodSetTargetSpeed,
        cmd,
        [&speed_done, &speed_ok](message_view const&, castle::status st, speed_ack const* res)
        {
            speed_done = true;
            if (castle::succeeded(st) && res != nullptr && res->accepted)
            {
                speed_ok = true;
                printf("[RPC UDP] Method 0x0001 RESPONSE: accepted=true, applied=%.1f km/h, seq=%u\n",
                    static_cast<double>(res->applied_kmh),
                    static_cast<unsigned>(res->sequence));
                fflush(stdout);
            }
        },
        transport_protocol::udp,
        1500U,
        elapsed_ms(start))));

    if (!poll_until(start, 2000U, [&speed_done, &notifications_received]()
        {
            return speed_done && notifications_received >= 1U;
        }) || !speed_ok)
    {
        fprintf(stderr, "UDP RPC Method 0x0001 or immediate Event 0x8001 failed.\n");
        (void)client_node.close();
        return 1;
    }

    // 4. Invoke TCP RPC Method 0x0002 (read full telemetry snapshot over stream-framed TCP).
    bool snapshot_done = false;
    bool snapshot_ok = false;
    snapshot_query query{};
    query.requester = "HMI-DASHBOARD";
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.request_typed<snapshot_query, telemetry_snapshot>(
        cli,
        kMethodGetSnapshot,
        query,
        [&snapshot_done, &snapshot_ok](message_view const&, castle::status st, telemetry_snapshot const* snap)
        {
            snapshot_done = true;
            if (castle::succeeded(st) && snap != nullptr &&
                snap->mode == drive_mode::sport &&
                snap->ecu_name == castle::dsa::string_view("CASTLE-CHASSIS") &&
                snap->zone_temps_c.size() == 3U)
            {
                snapshot_ok = true;
                printf("[RPC TCP] Method 0x0002 RESPONSE: ecu=\"%.*s\", mode=%s, speed=%.1f km/h, "
                       "seq=%u, temps=[%d, %d, %d] C\n",
                    static_cast<int>(snap->ecu_name.size()),
                    snap->ecu_name.data(),
                    mode_name(snap->mode),
                    static_cast<double>(snap->speed_kmh),
                    static_cast<unsigned>(snap->sequence),
                    static_cast<int>(snap->zone_temps_c[0]),
                    static_cast<int>(snap->zone_temps_c[1]),
                    static_cast<int>(snap->zone_temps_c[2]));
                fflush(stdout);
            }
        },
        transport_protocol::tcp,
        1500U,
        elapsed_ms(start))));

    if (!poll_until(start, 2000U, [&snapshot_done]() { return snapshot_done; }) || !snapshot_ok)
    {
        fprintf(stderr, "TCP RPC Method 0x0002 snapshot verification failed.\n");
        (void)client_node.close();
        return 1;
    }

    // 5. Send UDP fire-and-forget Method 0x0003 (reset trip counter).
    const trip_reset reset_cmd{0x00A1U};
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.fire_and_forget_typed(
        cli, kMethodResetTrip, reset_cmd, transport_protocol::udp)));
    printf("[F&F UDP] Sent Method 0x0003 (reason=0x%04X)\n",
        static_cast<unsigned>(reset_cmd.reason_code));
    fflush(stdout);

    // 6. Receive at least one periodic Event 0x8001 notification, then unsubscribe cleanly.
    const castle::size_type target_notifications = notifications_received + 1U;
    if (!poll_until(start, 2000U, [&notifications_received, target_notifications]()
        {
            return notifications_received >= target_notifications;
        }))
    {
        fprintf(stderr, "Timed out waiting for periodic Event 0x8001 notification.\n");
        (void)client_node.close();
        return 1;
    }

    (void)last_event;
    CASTLE_SAMPLE_CHECK(castle::succeeded(client_node.unsubscribe_event_group(cli, kEventGroupTelemetry)));
    (void)client_node.poll(elapsed_ms(start), 10);
    (void)client_node.close();

    printf("Online SOME/IP client sample succeeded.\n");
#else
    (void)argc;
    (void)argv;
#endif
    return 0;
}

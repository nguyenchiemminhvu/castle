// Online SOME/IP + SOME/IP-SD server sample over localhost (127.0.0.1).
//
// Steps to run the online client/server demo:
//   1. Build the samples:
//        cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DCASTLE_BUILD_SAMPLES=ON
//        cmake --build build --target castle_ext_protocols_someip_someip_server_online -j$(nproc)
//        cmake --build build --target castle_ext_protocols_someip_someip_client_online -j$(nproc)
//   2. In terminal 1, start this SOME/IP server on 127.0.0.1 and keep it running (Ctrl-C to stop):
//        ./build/samples/castle_ext_protocols_someip_someip_server_online
//   3. In terminal 2, run the SOME/IP client against 127.0.0.1:
//        ./build/samples/castle_ext_protocols_someip_someip_client_online
//
// Optional port argument: pass [sd_port] (default 30490) to both executables to use a custom
// localhost UDP Service Discovery port.
//
// Exposed catalog on 127.0.0.1 (Service 0x1001, Instance 0x0001, dual UDP + TCP):
//   - SD endpoint : 127.0.0.1:30490 (unicast SOME/IP-SD Find/Offer/Subscribe/SubscribeAck)
//   - Method 0x0001 (UDP REQUEST/RESPONSE)    : set target speed and publish Event 0x8001
//   - Method 0x0002 (TCP REQUEST/RESPONSE)    : query full vehicle telemetry snapshot
//   - Method 0x0003 (UDP REQUEST_NO_RETURN)   : fire-and-forget trip reset command
//   - Event  0x8001 (UDP NOTIFICATION, grp 1) : live telemetry pushed on change and every 500 ms
#include "sample_support.hpp"
#include "castle/chrono/chrono.hpp"
#include "castle_ext/protocols/someip/runtime.hpp"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

namespace
{

static CASTLE_CONSTEXPR uint16_t kServiceId = 0x1001U;
static CASTLE_CONSTEXPR uint16_t kInstanceId = 0x0001U;
static CASTLE_CONSTEXPR uint8_t kMajorVersion = 0x01U;
static CASTLE_CONSTEXPR uint32_t kMinorVersion = 0U;
static CASTLE_CONSTEXPR uint16_t kDefaultServicePort = 30509U;

static CASTLE_CONSTEXPR uint16_t kMethodSetTargetSpeed = 0x0001U;
static CASTLE_CONSTEXPR uint16_t kMethodGetSnapshot = 0x0002U;
static CASTLE_CONSTEXPR uint16_t kMethodResetTrip = 0x0003U;

static CASTLE_CONSTEXPR uint16_t kEventGroupTelemetry = 0x0001U;
static CASTLE_CONSTEXPR uint16_t kEventTelemetry = 0x8001U;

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

static_assert(
    castle::protocols::someip::max_wire_size_v<telemetry_snapshot> <=
        castle::protocols::someip::max_udp_payload_size,
    "Catalog snapshot fits within a single SOME/IP PDU");

struct ecu_state
{
    drive_mode mode = drive_mode::park;
    float speed_kmh = 0.0F;
    uint32_t sequence = 0U;
    uint32_t trip_resets = 0U;
    castle::size_type active_subscribers = 0U;
};

static castle::protocols::someip::runtime server_node;
static volatile sig_atomic_t stop_requested = 0;

void on_interrupt(int)
{
    stop_requested = 1;
}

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

    signal(SIGINT, on_interrupt);
    signal(SIGTERM, on_interrupt);

    sd_config sd_cfg{};
    sd_cfg.local_endpoint = endpoint::loopback_ipv4(sd_port);
    sd_cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    sd_cfg.cyclic_offer_ms = 2000U;
    if (!castle::succeeded(server_node.open_sd(sd_cfg)))
    {
        fprintf(stderr, "Failed to bind SOME/IP-SD socket on 127.0.0.1:%u\n",
            static_cast<unsigned>(sd_port));
        return 1;
    }

    const uint16_t requested_svc_port = (sd_port == sd_default_port) ? kDefaultServicePort : 0U;
    service_handle svc{};
    if (!castle::succeeded(server_node.create_service(
            service_config::dual(
                kServiceId,
                kInstanceId,
                endpoint::loopback_ipv4(requested_svc_port),
                endpoint::loopback_ipv4(requested_svc_port),
                kMajorVersion,
                kMinorVersion),
            svc)))
    {
        fprintf(stderr, "Failed to bind SOME/IP service endpoints on 127.0.0.1:%u\n",
            static_cast<unsigned>(requested_svc_port));
        (void)server_node.close();
        return 1;
    }

    ecu_state state{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.register_event(svc, kEventTelemetry, kEventGroupTelemetry)));

    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.on_subscription_changed(
        svc,
        [&state](uint16_t eventgroup_id, transport_endpoint const& subscriber, bool subscribed)
        {
            if (subscribed)
            {
                ++state.active_subscribers;
            }
            else if (state.active_subscribers > 0U)
            {
                --state.active_subscribers;
            }
            printf("[SD] Subscriber 127.0.0.1:%u (%s) %s EventGroup 0x%04X (active=%u)\n",
                static_cast<unsigned>(subscriber.endpoint.port()),
                subscriber.protocol == transport_protocol::tcp ? "TCP" : "UDP",
                subscribed ? "subscribed to" : "unsubscribed from",
                static_cast<unsigned>(eventgroup_id),
                static_cast<unsigned>(state.active_subscribers));
            fflush(stdout);
        })));

    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.register_typed_method<speed_command, speed_ack>(
        svc,
        kMethodSetTargetSpeed,
        [&state, svc](message_view const& view, speed_command const& req, speed_ack& res)
        {
            if (req.target_kmh < 0.0F || req.target_kmh > 250.0F)
            {
                res.accepted = false;
                res.applied_kmh = state.speed_kmh;
                res.sequence = state.sequence;
                return return_code::ok;
            }

            state.mode = req.mode;
            state.speed_kmh = (req.mode == drive_mode::park) ? 0.0F : req.target_kmh;
            ++state.sequence;

            res.accepted = true;
            res.applied_kmh = state.speed_kmh;
            res.sequence = state.sequence;

            printf("[RPC UDP] Method 0x%04X from client 0x%04X (session %u): mode=%s, speed=%.1f km/h -> seq=%u\n",
                static_cast<unsigned>(view.hdr.method_id),
                static_cast<unsigned>(view.hdr.client_id),
                static_cast<unsigned>(view.hdr.session_id),
                mode_name(state.mode),
                static_cast<double>(state.speed_kmh),
                static_cast<unsigned>(state.sequence));
            fflush(stdout);

            const telemetry_event ev{state.mode, state.speed_kmh, state.sequence};
            (void)server_node.notify_typed_event(svc, kEventTelemetry, ev);
            return return_code::ok;
        })));

    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.register_typed_method<snapshot_query, telemetry_snapshot>(
        svc,
        kMethodGetSnapshot,
        [&state](message_view const& view, snapshot_query const& req, telemetry_snapshot& res)
        {
            res.mode = state.mode;
            res.speed_kmh = state.speed_kmh;
            res.sequence = state.sequence;
            res.trip_resets = state.trip_resets;
            res.ecu_name = "CASTLE-CHASSIS";
            (void)res.zone_temps_c.push_back(29);
            (void)res.zone_temps_c.push_back(32);
            (void)res.zone_temps_c.push_back(34);

            printf("[RPC TCP] Method 0x%04X from \"%.*s\" (client 0x%04X, session %u) -> snapshot seq=%u\n",
                static_cast<unsigned>(view.hdr.method_id),
                static_cast<int>(req.requester.size()),
                req.requester.data(),
                static_cast<unsigned>(view.hdr.client_id),
                static_cast<unsigned>(view.hdr.session_id),
                static_cast<unsigned>(state.sequence));
            fflush(stdout);
            return return_code::ok;
        })));

    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.register_typed_fire_and_forget<trip_reset>(
        svc,
        kMethodResetTrip,
        [&state](message_view const& view, trip_reset const& cmd)
        {
            ++state.trip_resets;
            printf("[F&F UDP] Method 0x%04X from client 0x%04X: reason=0x%04X (trip_resets=%u)\n",
                static_cast<unsigned>(view.hdr.method_id),
                static_cast<unsigned>(view.hdr.client_id),
                static_cast<unsigned>(cmd.reason_code),
                static_cast<unsigned>(state.trip_resets));
            fflush(stdout);
        })));

    const castle::chrono::steady_clock::time_point start = castle::chrono::steady_clock::now();
    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.offer_service(svc, 0U)));

    service_instance_info bound_info{};
    CASTLE_SAMPLE_CHECK(castle::succeeded(server_node.service_info(svc, bound_info)));
    printf("SOME/IP server offering Service 0x%04X / Instance 0x%04X on 127.0.0.1\n",
        static_cast<unsigned>(bound_info.service_id),
        static_cast<unsigned>(bound_info.instance_id));
    printf("  SD  UDP : 127.0.0.1:%u\n", static_cast<unsigned>(server_node.sd_local_endpoint().port()));
    printf("  RPC UDP : 127.0.0.1:%u\n", static_cast<unsigned>(bound_info.udp_endpoint.port()));
    printf("  RPC TCP : 127.0.0.1:%u\n", static_cast<unsigned>(bound_info.tcp_endpoint.port()));
    printf("Press Ctrl-C to stop.\n");
    fflush(stdout);

    uint32_t last_periodic_ms = 0U;
    while (stop_requested == 0)
    {
        const uint32_t now = elapsed_ms(start);
        (void)server_node.poll(now, 10);

        if (state.active_subscribers > 0U && static_cast<int32_t>(now - (last_periodic_ms + 500U)) >= 0)
        {
            last_periodic_ms = now;
            ++state.sequence;
            const telemetry_event ev{state.mode, state.speed_kmh, state.sequence};
            (void)server_node.notify_typed_event(svc, kEventTelemetry, ev);
        }
    }

    (void)server_node.stop_offer_service(svc);
    (void)server_node.close();
    printf("SOME/IP server stopped.\n");
#else
    (void)argc;
    (void)argv;
#endif
    return 0;
}

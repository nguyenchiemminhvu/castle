#if defined(__has_include)
    #if __has_include(<vsomeip/vsomeip.hpp>)
        #define ENABLE_VSOMEIP_TEST 1
    #else
        #define ENABLE_VSOMEIP_TEST 0
    #endif
#endif

#if ENABLE_VSOMEIP_TEST
#include <vsomeip/vsomeip.hpp>
#include "castle_ext/protocols/someip/runtime.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <unistd.h>
#include <thread>

namespace wire_test
{

constexpr std::uint16_t kServiceId = 0x1001U;
constexpr std::uint16_t kInstanceId = 0x0001U;
constexpr std::uint16_t kClientId = 0x0101U;
constexpr std::uint16_t kEventGroupId = 0x0001U;
constexpr std::uint16_t kEventId = 0x8001U;
constexpr std::uint8_t kMajorVersion = 0x01U;
constexpr std::uint32_t kMinorVersion = 0U;
constexpr std::uint16_t kSdPort = 30490U;
constexpr std::uint16_t kServiceUdpPort = 30509U;
constexpr std::uint32_t kSubscriptionTtlSeconds = 30U;

using castle::net::endpoint;

// Server IPv4 = source address the kernel picks for the SD multicast group, unless the
// caller passes one explicitly. vsomeip needs a real interface address: on a loopback
// unicast address it never reports a multicast route, so SD never starts.
bool resolve_server_ip(const char* explicit_ip, endpoint& out)
{
    if (explicit_ip != nullptr)
    {
        unsigned a = 0U, b = 0U, c = 0U, d = 0U;
        char tail = '\0';
        if (std::sscanf(explicit_ip, "%u.%u.%u.%u%c", &a, &b, &c, &d, &tail) != 4 ||
            a > 255U || b > 255U || c > 255U || d > 255U)
        {
            std::fprintf(stderr, "invalid --server-ip '%s'\n", explicit_ip);
            return false;
        }
        out = endpoint::ipv4(static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b),
                             static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(d), 0U);
    }
    else
    {
        castle::net::udp_socket probe{};
        endpoint local{};
        if (!castle::succeeded(probe.open(castle::net::address_family::ipv4, false)) ||
            !castle::succeeded(probe.connect(endpoint::ipv4(239U, 192U, 255U, 251U, kSdPort))) ||
            !castle::succeeded(probe.local_endpoint(local)))
        {
            std::fprintf(stderr, "no route to the SD multicast group; pass --server-ip <ipv4>\n");
            return false;
        }
        const std::uint8_t* p = local.address_bytes();
        out = endpoint::ipv4(p[0], p[1], p[2], p[3], 0U);
    }
    if (out.address_bytes()[0] == 127U)
    {
        std::fprintf(stderr, "server IP must not be a loopback address; pass --server-ip <ipv4>\n");
        return false;
    }
    return true;
}

void format_ipv4(const endpoint& ep, char* buf, std::size_t size)
{
    const std::uint8_t* p = ep.address_bytes();
    (void)std::snprintf(buf, size, "%u.%u.%u.%u", static_cast<unsigned>(p[0]),
        static_cast<unsigned>(p[1]), static_cast<unsigned>(p[2]), static_cast<unsigned>(p[3]));
}

} // namespace wire_test

namespace someip_client
{
namespace
{

using namespace castle::protocols::someip;
using castle::net::endpoint;
using namespace wire_test;

runtime g_runtime;
std::uint32_t g_notifications = 0U;
bool g_available = false;
bool g_subscribed = false;

std::uint32_t elapsed_ms(std::chrono::steady_clock::time_point start)
{
    return static_cast<std::uint32_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
}

template <typename Done>
bool poll_until(std::chrono::steady_clock::time_point start, std::uint32_t timeout_ms, Done done)
{
    const std::uint32_t deadline = elapsed_ms(start) + timeout_ms;
    while (!done())
    {
        const std::uint32_t now = elapsed_ms(start);
        if (now >= deadline)
        {
            return false;
        }
        (void)g_runtime.poll(now, 10);
    }
    return true;
}

} // namespace

int run(const char* explicit_server_ip)
{
#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL
    endpoint server_ip{};
    if (!resolve_server_ip(explicit_server_ip, server_ip))
    {
        return 1;
    }
    const std::uint8_t* s = server_ip.address_bytes();
    const endpoint server_sd = endpoint::ipv4(s[0], s[1], s[2], s[3], kSdPort);

    // vsomeip only accepts SD frames whose UDP source port is the SD port (30490) and whose
    // source IP differs from its own unicast IP. Hence the client SD socket sits on
    // 127.0.0.1:30490 and the server IP is added as a unicast SD peer.
    sd_config sd{};
    sd.local_endpoint = endpoint::ipv4(127U, 0U, 0U, 1U, kSdPort);
    sd.multicast_endpoint = endpoint::ipv4(239U, 192U, 255U, 251U, kSdPort);
    sd.find_retry_ms = 500U;

    if (!castle::succeeded(g_runtime.open_sd(sd)))
    {
        std::fprintf(stderr, "Castle: open_sd failed\n");
        return 1;
    }
    if (!castle::succeeded(g_runtime.add_sd_peer(server_sd)))
    {
        std::fprintf(stderr, "Castle: add_sd_peer failed\n");
        return 1;
    }

    client_handle client{};
    const client_config client_cfg = client_config::udp(
        kClientId,
        kServiceId,
        kInstanceId,
        endpoint::loopback_ipv4(0U),
        kMajorVersion);
    if (!castle::succeeded(g_runtime.create_client(client_cfg, client)))
    {
        std::fprintf(stderr, "Castle: create_client failed\n");
        return 1;
    }

    if (!castle::succeeded(g_runtime.on_availability(
            client,
            [](service_instance_info const& info, bool available)
            {
                g_available = available;
                std::printf("[Castle SD] service %04X.%04X %s; UDP=%u TCP=%u\n",
                    static_cast<unsigned>(info.service_id),
                    static_cast<unsigned>(info.instance_id),
                    available ? "AVAILABLE" : "UNAVAILABLE",
                    static_cast<unsigned>(info.udp_endpoint.port()),
                    static_cast<unsigned>(info.tcp_endpoint.port()));
                std::fflush(stdout);
            })))
    {
        return 1;
    }

    if (!castle::succeeded(g_runtime.register_event_handler(
            client,
            kEventId,
            [](message_view const& message)
            {
                ++g_notifications;
                std::printf("[Castle EVENT #%u] service=%04X event=%04X src=%u proto=%s payload=",
                    static_cast<unsigned>(g_notifications),
                    static_cast<unsigned>(message.hdr.service_id),
                    static_cast<unsigned>(message.hdr.method_id),
                    static_cast<unsigned>(message.sender.port()),
                    message.protocol == transport_protocol::udp ? "UDP" : "TCP");
                for (castle::size_type i = 0U; i < message.payload.size(); ++i)
                {
                    std::printf("%02X", static_cast<unsigned>(message.payload[i]));
                }
                std::printf("\n");
                std::fflush(stdout);
            })))
    {
        return 1;
    }

    // Castle registers the event handler first, then requests the EventGroup.
    // The provider config is intentionally UDP + unicast-only.
    if (!castle::succeeded(g_runtime.subscribe_event_group(
            client,
            kEventGroupId,
            transport_protocol::udp,
            kSubscriptionTtlSeconds,
            [](std::uint16_t group, subscription_state state)
            {
                g_subscribed = (state == subscription_state::subscribed);
                std::printf("[Castle SD] EventGroup %04X state=%s\n",
                    static_cast<unsigned>(group),
                    g_subscribed ? "SUBSCRIBED" :
                        (state == subscription_state::rejected ? "REJECTED" : "NOT_SUBSCRIBED"));
                std::fflush(stdout);
            })))
    {
        return 1;
    }

    char server_text[32]{};
    format_ipv4(server_ip, server_text, sizeof(server_text));
    std::printf("[Castle SD] local=127.0.0.1:%u peer=%s:%u\n",
        static_cast<unsigned>(kSdPort), server_text, static_cast<unsigned>(kSdPort));
    std::fflush(stdout);

    const auto start = std::chrono::steady_clock::now();
    const bool discovered = poll_until(start, 5000U, []() { return g_available; });
    if (!discovered)
    {
        std::printf("[Castle SD] no OfferService from %s:%u within 5000 ms\n",
            server_text, static_cast<unsigned>(kSdPort));
        std::fflush(stdout);
    }
    const bool subscribed = discovered && poll_until(start, 5000U, []() { return g_subscribed; });
    if (discovered && !subscribed)
    {
        std::printf("[Castle SD] EventGroup 0001 not SUBSCRIBED within 5000 ms\n");
        std::fflush(stdout);
    }
    const bool passed = subscribed && poll_until(start, 10000U, []() { return g_notifications >= 4U; });

    (void)g_runtime.unsubscribe_event_group(client, kEventGroupId);
    (void)g_runtime.poll(elapsed_ms(start), 10);
    (void)g_runtime.close();

    std::printf("Castle/vsomeip wire test: %s (events=%u)\n",
        passed ? "PASS" : "FAIL",
        static_cast<unsigned>(g_notifications));
    return passed ? 0 : 2;
#else
    (void)explicit_server_ip;
    std::fprintf(stderr, "Castle BSD-socket SOME/IP runtime is disabled at compile time\n");
    return 3;
#endif
}

} // namespace someip_client

namespace someip_server
{
namespace
{

using namespace wire_test;

char g_config_path[] = "/tmp/vsomeip_castle_XXXXXX";
bool g_config_generated = false;

std::shared_ptr<vsomeip::application> g_app;
std::atomic<bool> g_running{true};
std::atomic<bool> g_offered{false};

void on_signal(int)
{
    g_running.store(false);
}

// The application hosts routing itself (no routingmanagerd needed). netmask 0.0.0.0 lets
// vsomeip accept subscribers on a different subnet, e.g. the 127.0.0.1 Castle client.
bool write_config(const char* unicast_ip)
{
    const int fd = ::mkstemp(g_config_path);
    std::FILE* fp = (fd >= 0) ? ::fdopen(fd, "w") : nullptr;
    if (fp == nullptr)
    {
        if (fd >= 0)
        {
            (void)::close(fd);
        }
        return false;
    }
    const int rc = std::fprintf(fp,
        "{\n"
        "  \"unicast\": \"%s\",\n"
        "  \"netmask\": \"0.0.0.0\",\n"
        "  \"network\": \"castle_interop\",\n"
        "  \"logging\": { \"level\": \"info\", \"console\": \"true\", \"dlt\": \"false\" },\n"
        "  \"applications\": [ { \"name\": \"CastleInteropProvider\", \"id\": \"0x1277\" } ],\n"
        "  \"services\": [ {\n"
        "    \"service\": \"0x%04X\", \"instance\": \"0x%04X\", \"unreliable\": \"%u\",\n"
        "    \"events\": [ { \"event\": \"0x%04X\", \"is_field\": \"false\", \"is_reliable\": \"false\" } ],\n"
        "    \"eventgroups\": [ { \"eventgroup\": \"0x%04X\", \"threshold\": \"0\", \"events\": [ \"0x%04X\" ] } ]\n"
        "  } ],\n"
        "  \"routing\": \"CastleInteropProvider\",\n"
        "  \"service-discovery\": {\n"
        "    \"enable\": \"true\", \"multicast\": \"239.192.255.251\", \"port\": \"%u\", \"protocol\": \"udp\",\n"
        "    \"initial_delay_min\": \"10\", \"initial_delay_max\": \"100\",\n"
        "    \"repetitions_base_delay\": \"200\", \"repetitions_max\": \"3\",\n"
        "    \"ttl\": \"3\", \"cyclic_offer_delay\": \"1000\"\n"
        "  }\n"
        "}\n",
        unicast_ip,
        static_cast<unsigned>(kServiceId), static_cast<unsigned>(kInstanceId),
        static_cast<unsigned>(kServiceUdpPort), static_cast<unsigned>(kEventId),
        static_cast<unsigned>(kEventGroupId), static_cast<unsigned>(kEventId),
        static_cast<unsigned>(kSdPort));
    return (std::fclose(fp) == 0) && rc > 0;
}

} // namespace

int run(const char* explicit_server_ip)
{
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);

    // An existing VSOMEIP_CONFIGURATION wins, so a board-specific config can still be used.
    if (std::getenv("VSOMEIP_CONFIGURATION") == nullptr)
    {
        castle::net::endpoint server_ip{};
        if (!resolve_server_ip(explicit_server_ip, server_ip))
        {
            return 1;
        }
        char text[32]{};
        format_ipv4(server_ip, text, sizeof(text));
        if (!write_config(text) || ::setenv("VSOMEIP_CONFIGURATION", g_config_path, 1) != 0)
        {
            std::fprintf(stderr, "vsomeip: cannot create a temporary config in /tmp\n");
            return 1;
        }
        g_config_generated = true;
    }

    g_app = vsomeip::runtime::get()->create_application("CastleInteropProvider");
    if (!g_app)
    {
        std::fprintf(stderr, "vsomeip: create_application failed\n");
        return 1;
    }
    const bool initialized = g_app->init();
    // vsomeip has parsed the config by now; do not leave the temporary file behind.
    if (g_config_generated)
    {
        (void)::unlink(g_config_path);
    }
    if (!initialized)
    {
        std::fprintf(stderr, "vsomeip: init failed\n");
        return 1;
    }

    // Offers are issued only after routing registers the application.
    g_app->register_state_handler([](vsomeip::state_type_e state)
    {
        if (state != vsomeip::state_type_e::ST_REGISTERED)
        {
            g_offered.store(false);
            return;
        }

        // The JSON config marks the event as unreliable (UDP) and the eventgroup as
        // unicast-only (threshold 0). Castle subscribes with UDP accordingly.
        const std::set<vsomeip::eventgroup_t> eventgroups{kEventGroupId};
        g_app->offer_event(kServiceId, kInstanceId, kEventId, eventgroups);
        // The major version is part of the OfferService entry; Castle only accepts its
        // configured one (kMajorVersion), vsomeip defaults to 0.
        g_app->offer_service(kServiceId, kInstanceId, kMajorVersion, kMinorVersion);
        g_offered.store(true);
        std::printf("vsomeip: offered service 0x%04X instance 0x%04X version %u.%u\n",
            static_cast<unsigned>(kServiceId), static_cast<unsigned>(kInstanceId),
            static_cast<unsigned>(kMajorVersion), static_cast<unsigned>(kMinorVersion));
        std::fflush(stdout);
    });

    std::thread publisher([]()
    {
        std::uint8_t sequence = 0;
        while (g_running.load())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            if (!g_running.load())
            {
                break;
            }
            if (!g_offered.load())
            {
                continue;
            }

            ++sequence;
            const vsomeip::byte_t data[] = {static_cast<vsomeip::byte_t>(sequence)};
            auto payload = vsomeip::runtime::get()->create_payload();
            payload->set_data(data, sizeof(data));
            g_app->notify(kServiceId, kInstanceId, kEventId, payload);
        }
        g_app->stop();
    });

    g_app->start();
    g_running.store(false);
    if (publisher.joinable())
    {
        publisher.join();
    }
    return 0;
}

} // namespace someip_server

int main(int argc, char* argv[])
{
    const char* mode = nullptr;
    const char* server_ip = nullptr;
    bool valid = true;
    for (int i = 1; i < argc && valid; ++i)
    {
        if (std::strcmp(argv[i], "--mode") == 0 && i + 1 < argc)
        {
            mode = argv[++i];
        }
        else if (std::strcmp(argv[i], "--server-ip") == 0 && i + 1 < argc)
        {
            server_ip = argv[++i];
        }
        else
        {
            valid = false;
        }
    }
    if (valid && mode != nullptr)
    {
        if (std::strcmp(mode, "client") == 0)
        {
            return someip_client::run(server_ip);
        }
        if (std::strcmp(mode, "server") == 0)
        {
            return someip_server::run(server_ip);
        }
    }
    std::fprintf(stderr, "usage: %s --mode client|server [--server-ip <ipv4>]\n", argv[0]);
    return 1;
}
#else
int main()
{
    return 0;
}
#endif // ENABLE_VSOMEIP_TEST
#include "sample_support.hpp"
#include "castle_ext/protocols/someip/runtime.hpp"

#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL

namespace
{

struct radar_request
{
    uint16_t zone = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(zone);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(zone);
    }
};

struct radar_response
{
    uint16_t object_count = 0U;

    auto someip_tie() CASTLE_NOEXCEPT
    {
        return castle::tie(object_count);
    }

    auto someip_tie() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return castle::tie(object_count);
    }
};

} // namespace

#endif

int main()
{
#if CASTLE_USING_BSD_SOCKET_BASED_SOMEIP_PROTOCOL
    using namespace castle::protocols::someip;
    using castle::net::endpoint;

    runtime provider;
    runtime consumer;

    sd_config sd_cfg{};
    sd_cfg.local_endpoint = endpoint::loopback_ipv4(0U);
    sd_cfg.multicast_endpoint = endpoint::any_ipv4(0U);
    CASTLE_SAMPLE_CHECK(castle::succeeded(provider.open_sd(sd_cfg)));
    CASTLE_SAMPLE_CHECK(castle::succeeded(consumer.open_sd(sd_cfg)));
    CASTLE_SAMPLE_CHECK(castle::succeeded(provider.add_sd_peer(consumer.sd_local_endpoint())));
    CASTLE_SAMPLE_CHECK(castle::succeeded(consumer.add_sd_peer(provider.sd_local_endpoint())));

    service_handle svc{};
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(provider.create_service(
            service_config::udp(0x1001U, 1U, endpoint::loopback_ipv4(0U)), svc)));

    const uint16_t groups[2] = {0x0001U, 0x0002U};
    CASTLE_SAMPLE_CHECK(castle::succeeded(provider.register_event(svc, 0x8001U, groups)));
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(provider.register_typed_method<radar_request, radar_response>(
            svc, 0x0001U,
            [](message_view const&, radar_request const& req, radar_response& res)
            {
                res.object_count = static_cast<uint16_t>(req.zone * 4U);
                return return_code::ok;
            })));

    client_handle cli{};
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(consumer.create_client(client_config::udp(0x0101U, 0x1001U, 1U), cli)));

    uint32_t event_val = 0U;
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(consumer.register_typed_event_handler<uint32_t>(
            cli, 0x8001U,
            [&event_val](message_view const&, uint32_t val) { event_val = val; })));
    CASTLE_SAMPLE_CHECK(castle::succeeded(consumer.subscribe_event_group(cli, 0x0001U)));

    uint32_t now_ms = 10U;
    CASTLE_SAMPLE_CHECK(castle::succeeded(provider.offer_service(svc, now_ms)));
    for (castle::size_type i = 0U; i < 8U; ++i)
    {
        now_ms += 5U;
        (void)provider.poll(now_ms, 2);
        (void)consumer.poll(now_ms, 2);
    }
    CASTLE_SAMPLE_CHECK(consumer.is_service_available(cli));

    uint16_t count_out = 0U;
    radar_request req{3U};
    CASTLE_SAMPLE_CHECK(
        castle::succeeded(consumer.request_typed<radar_request, radar_response>(
            cli, 0x0001U, req,
            [&count_out](message_view const&, castle::status st, radar_response const* res)
            {
                if (castle::succeeded(st) && res != nullptr)
                {
                    count_out = res->object_count;
                }
            })));

    CASTLE_SAMPLE_CHECK(
        castle::succeeded(provider.notify_typed_event(svc, 0x8001U, static_cast<uint32_t>(900U))));

    for (castle::size_type i = 0U; i < 8U; ++i)
    {
        now_ms += 5U;
        (void)provider.poll(now_ms, 2);
        (void)consumer.poll(now_ms, 2);
    }
    CASTLE_SAMPLE_CHECK(count_out == 12U);
    CASTLE_SAMPLE_CHECK(event_val == 900U);
#endif
    return 0;
}

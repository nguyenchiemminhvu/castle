#include "gnss/components/location_service.hpp"

#include "gnss/common/log.hpp"

namespace gnss
{
namespace components
{

namespace
{

constexpr const char* tag = "service";

} // namespace

location_service::location_service() noexcept
{
    // Every graph thread now exists and inherited the blocked mask; give the host its mask back.
    signal_block_.restore();
}

location_service::~location_service()
{
    static_cast<void>(shutdown());
}

castle::status location_service::start() noexcept
{
    if (lifecycle_.state() != core::power_state::created)
    {
        return castle::status::invalid_state;
    }
    log::info(tag, "starting (", static_cast<uint32_t>(service_graph::object_count), " graph objects)");
    graph_.get<platform::tick_source>().set_callback([this](const core::tick_context& context) noexcept
    {
        on_tick(context);
    });
    const castle::status result = graph_.init();
    if (result != castle::status::ok)
    {
        log::error(tag, "start failed: ", log::to_string(result));
        return result;
    }
    static_cast<void>(lifecycle_.activate());
    log::info(tag, "running");
    return castle::status::ok;
}

castle::status location_service::suspend() noexcept
{
    graph_.get<data::store>().record_request(data::resource_id::service_suspend);
    if (!lifecycle_.suspend())
    {
        return castle::status::invalid_state;
    }
    const castle::status result = walk(core::power_event::suspend);
    log::info(tag, "suspended (", log::to_string(result), ")");
    return result;
}

castle::status location_service::resume() noexcept
{
    graph_.get<data::store>().record_request(data::resource_id::service_resume);
    if (!lifecycle_.resume())
    {
        return castle::status::invalid_state;
    }
    const castle::status result = walk(core::power_event::resume);
    log::info(tag, "resumed (", log::to_string(result), ")");
    return result;
}

castle::status location_service::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    log::info(tag, "shutting down");
    castle::status result = walk(core::power_event::shutdown);
    if (graph_.is_initialized())
    {
        const castle::status released = graph_.deinit();
        result = (result == castle::status::ok) ? released : result;
    }
    log::info(tag, "stopped (", log::to_string(result), ")");
    return result;
}

core::power_state location_service::state() const noexcept
{
    return lifecycle_.state();
}

castle::status location_service::walk(core::power_event event) noexcept
{
    const core::power_visitor visitor{event};
    if (event == core::power_event::resume)
    {
        // Producers first: transport, receivers and HAL are back before the features and the tick.
        return graph_.objects().for_each_child(visitor);
    }
    // Consumers first: the tick stops, features flush, then the HAL and the ports go quiet.
    return graph_.objects().for_each_child(dp::reverse_order, visitor);
}

void location_service::on_tick(const core::tick_context& context) noexcept
{
    const core::update_visitor visitor{context};
    graph_.objects().for_each_child(visitor);
}

} // namespace components
} // namespace gnss

#include "gnss/platform/worker_pool.hpp"

#include "gnss/common/log.hpp"

namespace gnss
{
namespace platform
{

namespace
{

constexpr const char* tag = "workers";

} // namespace

castle::status worker_pool::init() noexcept
{
    if (!pool_.running())
    {
        log::error(tag, "thread pool failed to start");
        return castle::status::system_call_error;
    }
    pool_.set_thread_names("gnss_work");
    accepting_.store(true, castle::memory_order_release);
    static_cast<void>(lifecycle_.activate());
    log::info(tag, thread_count, " threads, ", task_capacity, " task slots");
    return castle::status::ok;
}

castle::status worker_pool::suspend() noexcept
{
    if (lifecycle_.suspend())
    {
        // Jobs already queued still run; new ones are refused until resume().
        accepting_.store(false, castle::memory_order_release);
    }
    return castle::status::ok;
}

castle::status worker_pool::resume() noexcept
{
    if (lifecycle_.resume())
    {
        accepting_.store(true, castle::memory_order_release);
    }
    return castle::status::ok;
}

castle::status worker_pool::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    accepting_.store(false, castle::memory_order_release);
    return pool_.stop() ? castle::status::ok : castle::status::system_call_error;
}

} // namespace platform
} // namespace gnss

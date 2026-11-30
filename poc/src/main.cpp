/**
 * @file main.cpp
 * @brief Embedded Linux and Zephyr RTOS host entry point for `location_service`.
 *
 * Configuration is baked into `gnss::config::*` graph nodes at compile time from build-recipe
 * macros (`GNSS_CFG_*` via CMake / Yocto BitBake / Zephyr Kconfig `prj.conf`), so `main(void)`
 * requires no command-line arguments on either OS. `g_service_storage` places the 24-node object
 * graph in `.bss` rather than on the caller stack (safe for small RTOS main stacks) and constructs
 * it explicitly inside `main()`.
 */
#include "gnss/common/log.hpp"
#include "gnss/components/location_service.hpp"

#include "castle/core/config.hpp"
#include "castle/memory/construct.hpp"
#include "castle/memory/destroy.hpp"
#include "castle/memory/static_storage.hpp"
#include "castle/sync/atomic.hpp"
#if CASTLE_USING_ZEPHYR
    #include "gnss/common/sync.hpp"
#endif

#if !CASTLE_USING_ZEPHYR
    #include "castle/events/signal_ipc_event.hpp"

    #include <pthread.h>
    #include <signal.h>
#endif

namespace
{
#if !CASTLE_USING_ZEPHYR
constexpr const char* tag = "main";
#endif

castle::memory::static_storage<gnss::components::location_service, 1U> g_service_storage{};

struct scoped_service
{
    gnss::components::location_service* instance;

    scoped_service() noexcept
        : instance(castle::memory::construct_at<gnss::components::location_service>(
              g_service_storage.address(0U)))
    {
    }

    ~scoped_service()
    {
        if (instance != nullptr)
        {
            castle::memory::destroy_at(instance);
            instance = nullptr;
        }
    }

    scoped_service(const scoped_service&) = delete;
    scoped_service& operator=(const scoped_service&) = delete;

    gnss::components::location_service& get() const noexcept
    {
        return *instance;
    }
};

#if !CASTLE_USING_ZEPHYR
using termination_signals = castle::events::signal_ipc_event<
    castle::events::signal_ipc_config<castle::events::signal::sigint, 1U>,
    castle::events::signal_ipc_config<castle::events::signal::sigterm, 1U>>;

castle::atomic<bool> g_terminate{false};
#endif

} // namespace

int main(void)
{
#if CASTLE_USING_ZEPHYR
    scoped_service holder{};
    gnss::components::location_service& service = holder.get();

    if (service.start() != castle::status::ok)
    {
        static_cast<void>(service.shutdown());
        return 1;
    }

    while (service.state() != gnss::core::power_state::stopped)
    {
        gnss::sync::sleep_for(gnss::milliseconds(1000));
    }
    return 0;
#else
    // Block the termination signals in this thread; sigsuspend() below re-enables them atomically.
    sigset_t termination_set;
    sigset_t wait_mask;
    static_cast<void>(::sigemptyset(&termination_set));
    static_cast<void>(::sigaddset(&termination_set, SIGINT));
    static_cast<void>(::sigaddset(&termination_set, SIGTERM));
    static_cast<void>(::pthread_sigmask(SIG_BLOCK, &termination_set, &wait_mask));
    static_cast<void>(::sigdelset(&wait_mask, SIGINT));
    static_cast<void>(::sigdelset(&wait_mask, SIGTERM));

    scoped_service holder{};
    gnss::components::location_service& service = holder.get();

    auto on_terminate = []() noexcept
    {
        g_terminate.store(true, castle::memory_order_release);
    };
    castle::status interrupt_registered = castle::status::ok;
    castle::status terminate_registered = castle::status::ok;
    auto interrupt_subscription = termination_signals::register_callback<castle::events::signal::sigint>(
        on_terminate, &interrupt_registered);
    auto terminate_subscription = termination_signals::register_callback<castle::events::signal::sigterm>(
        on_terminate, &terminate_registered);
    if ((interrupt_registered != castle::status::ok) || (terminate_registered != castle::status::ok)
        || (termination_signals::install() != castle::status::ok))
    {
        gnss::log::error(tag, "cannot install signal handlers");
        return 1;
    }

    if (service.start() != castle::status::ok)
    {
        static_cast<void>(service.shutdown());
        termination_signals::uninstall();
        return 1;
    }

    while (!g_terminate.load(castle::memory_order_acquire))
    {
        static_cast<void>(::sigsuspend(&wait_mask));
    }

    gnss::log::info(tag, "termination requested");
    const castle::status stopped = service.shutdown();
    termination_signals::uninstall();
    static_cast<void>(interrupt_subscription.unsubscribe());
    static_cast<void>(terminate_subscription.unsubscribe());
    return (stopped == castle::status::ok) ? 0 : 1;
#endif
}

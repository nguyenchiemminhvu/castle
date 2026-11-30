#include "gnss/ubx_hal/reset_line.hpp"

#include "gnss/common/log.hpp"
#if CASTLE_USING_ZEPHYR
    #include <zephyr/devicetree.h>
#endif

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "reset";

} // namespace

reset_line::reset_line(const config::recovery_config& config) noexcept
    : config_(config)
{
}

castle::status reset_line::init() noexcept
{
#if CASTLE_USING_ZEPHYR
    ready_ = false;
    #if defined(CONFIG_GPIO) && DT_HAS_CHOSEN(zephyr_gnss_reset) \
        && DT_NODE_HAS_PROP(DT_CHOSEN(zephyr_gnss_reset), gpios)
    if (!config_.reset_gpio.empty())
    {
        const gpio_dt_spec spec = GPIO_DT_SPEC_GET(DT_CHOSEN(zephyr_gnss_reset), gpios);
        pin_.reset(spec);
        castle::io::gpio::pin_config out_cfg{};
        out_cfg.dir = castle::io::gpio::direction::output;
        out_cfg.initial_valid = true;
        out_cfg.initial = castle::io::gpio::invert(asserted_level());
        ready_ = (pin_.configure(out_cfg) == castle::status::ok);
    }
    #endif
#else
    // The handle borrows the path; recovery_config outlives this component.
    pin_.reset(castle::io::gpio::linux_file::pin_handle(config_.reset_gpio.c_str(), false));
    ready_ = !config_.reset_gpio.empty();
#endif
    if (available())
    {
        log::info(tag, "RESET_N ", config_.reset_gpio, " (pulse ", config_.reset_assert_high ? "1->0" : "0->1",
                  ", ", config_.reset_pulse.count(), " ms)");
    }
    else
    {
        log::warning(tag, "no RESET_N GPIO configured: recovery level 3 unavailable");
    }
    static_cast<void>(lifecycle_.activate());
    return castle::status::ok;
}

castle::status reset_line::suspend() noexcept
{
    static_cast<void>(lifecycle_.suspend());
    return castle::status::ok;
}

castle::status reset_line::resume() noexcept
{
    static_cast<void>(lifecycle_.resume());
    return castle::status::ok;
}

castle::status reset_line::shutdown() noexcept
{
    static_cast<void>(lifecycle_.stop());
    return castle::status::ok;
}

bool reset_line::available() const noexcept
{
    return ready_;
}

castle::status reset_line::assert_reset() noexcept
{
    if (!available())
    {
        return castle::status::not_configured;
    }
#if CASTLE_USING_ZEPHYR && defined(CONFIG_GPIO)
    const castle::status result = pin_.write_raw(asserted_level());
#elif !CASTLE_USING_ZEPHYR
    const castle::status result = pin_.write(asserted_level());
#else
    const castle::status result = castle::status::not_configured;
#endif
    if (result == castle::status::ok)
    {
        log::info(tag, "RESET_N asserted");
    }
    else
    {
        log::error(tag, "RESET_N assert failed: ", log::to_string(result));
    }
    return result;
}

castle::status reset_line::release_reset() noexcept
{
    if (!available())
    {
        return castle::status::not_configured;
    }
#if CASTLE_USING_ZEPHYR && defined(CONFIG_GPIO)
    const castle::status result = pin_.write_raw(castle::io::gpio::invert(asserted_level()));
#elif !CASTLE_USING_ZEPHYR
    const castle::status result = pin_.write(castle::io::gpio::invert(asserted_level()));
#else
    const castle::status result = castle::status::not_configured;
#endif
    if (result == castle::status::ok)
    {
        log::info(tag, "RESET_N released");
    }
    else
    {
        log::error(tag, "RESET_N release failed: ", log::to_string(result));
    }
    return result;
}

castle::io::gpio::level reset_line::asserted_level() const noexcept
{
    return config_.reset_assert_high ? castle::io::gpio::level::high : castle::io::gpio::level::low;
}

} // namespace hal
} // namespace gnss

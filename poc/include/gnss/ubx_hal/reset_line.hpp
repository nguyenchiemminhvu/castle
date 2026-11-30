/**
 * @file reset_line.hpp
 * @brief RESET_N line of the receiver, driven through castle::io::gpio (sysfs value file).
 *
 * The line is never touched at start-up: only recovery level 3 drives it. The pulse polarity is
 * configurable (`recovery_config::reset_assert_high`, default: write 1, then 0).
 */
#ifndef GNSS_HAL_RESET_LINE_HPP
#define GNSS_HAL_RESET_LINE_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"

#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#if CASTLE_USING_ZEPHYR && defined(CONFIG_GPIO)
    #if !defined(CASTLE_EXT_ENABLE_GPIO_ZEPHYR)
        #define CASTLE_EXT_ENABLE_GPIO_ZEPHYR 1
    #endif
    #include "castle_ext/io/gpio/backends/zephyr.hpp"
#elif !CASTLE_USING_ZEPHYR
    #include "castle_ext/io/gpio/backends/linux_file.hpp"
#endif
#include "castle_ext/io/gpio/gpio.hpp"

namespace gnss
{
namespace hal
{

class reset_line final : public core::component<reset_line>
{
public:
    explicit reset_line(const config::recovery_config& config) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    bool available() const noexcept;
    castle::status assert_reset() noexcept;
    castle::status release_reset() noexcept;

private:
#if CASTLE_USING_ZEPHYR && defined(CONFIG_GPIO)
    using pin_type = castle::io::gpio::pin<castle::io::gpio::zephyr::backend>;
#elif !CASTLE_USING_ZEPHYR
    using pin_type = castle::io::gpio::pin<castle::io::gpio::linux_file::backend>;
#endif

    castle::io::gpio::level asserted_level() const noexcept;

    const config::recovery_config& config_;
#if (CASTLE_USING_ZEPHYR && defined(CONFIG_GPIO)) || !CASTLE_USING_ZEPHYR
    pin_type pin_{};
#endif
    bool ready_ = false;
};
} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_RESET_LINE_HPP

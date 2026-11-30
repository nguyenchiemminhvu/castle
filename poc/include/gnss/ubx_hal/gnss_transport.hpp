/**
 * @file gnss_transport.hpp
 * @brief Owns the receiver UARTs (castle::io::uart) and provides per-port read/write.
 *
 * Threading contract:
 * - open()/close()/read() for a port are called by that port's receiver thread only (and by
 *   shutdown() after the receivers stopped), so the descriptor never changes under a reader.
 * - write() may be called from any thread; it is serialized with open()/close() by a per-port
 *   lock and bounded by `transport_config::write_timeout`.
 */
#ifndef GNSS_HAL_GNSS_TRANSPORT_HPP
#define GNSS_HAL_GNSS_TRANSPORT_HPP

#include "gnss/common/sync.hpp"
#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"

#include "castle/core/config.hpp"
#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/io/uart/uart.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

enum class wait_result : uint8_t
{
    ready = 0U,
    timeout = 1U,
    interrupted = 2U,
    error = 3U
};

struct replay_params
{
    config::path_string prefix{};
    uint32_t bytes_per_second = 0U;   /**< 0 = max_bandwidth. */
    bool loop = false;
};

class gnss_transport final : public core::component<gnss_transport>
{
public:
    explicit gnss_transport(const config::transport_config& config) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief A port is enabled when it has a device path (replay: when its recording exists). */
    bool enabled(port_index port) const noexcept;
    /** @brief Replay mode: the receivers read recordings and nothing is ever written to a receiver. */
    bool replaying() const noexcept;
    replay_params active_replay() const noexcept;
    const config::port_config& settings(port_index port) const noexcept;
    const config::transport_config& configuration() const noexcept;

    /** @brief Switches transport metadata into replay mode after ports are closed. */
    castle::status enter_replay(const config::path_string& prefix, uint32_t bytes_per_second, bool loop) noexcept;
    /** @brief Exits replay mode and validates configured hardware UART ports. */
    castle::status exit_replay() noexcept;

    /** @brief Opens the port at its active baud rate (the configured one until change_baud()). */
    castle::status open(port_index port, int* system_error = nullptr) noexcept;
    /** @brief Re-applies the line settings at another baud rate (baud-rate detection). */
    castle::status change_baud(port_index port, uint32_t baud_rate) noexcept;
    uint32_t active_baud(port_index port) const noexcept;
    castle::status close(port_index port) noexcept;
    bool is_open(port_index port) const noexcept;
    int native_handle(port_index port) const noexcept;
    wait_result wait_readable(port_index port, milliseconds timeout) noexcept;
    void wake(port_index port) noexcept;
    castle::status read(port_index port, uint8_t* buffer, castle::size_type capacity,
                        castle::size_type& received, int* system_error = nullptr) noexcept;
    castle::status write(port_index port, const uint8_t* data, castle::size_type size) noexcept;

private:
#if CASTLE_USING_ZEPHYR
    using uart_driver = castle::io::uart::zephyr_uart<static_cast<castle::size_type>(GNSS_CFG_UART_RING_SIZE),
                                                      static_cast<castle::size_type>(GNSS_CFG_UART_DMA_BUF_SIZE)>;
#else
    using uart_driver = castle::io::uart::uart;
#endif

    struct port_slot
    {
        uart_driver uart{};
        sync::mutex lock{};
        castle::atomic<bool> open{false};
        castle::atomic<uint32_t> baud{0U};
    };

    castle::io::uart::uart_config line_settings(port_index port, uint32_t baud_rate) const noexcept;
#if !CASTLE_USING_ZEPHYR
    /**
     * @brief Reads back the termios the driver kept for `port` and compares the speed.
     * @return ok; unsupported when the driver replaced `baud_rate`; system_call_error when the
     *         readback fails (errno in `system_error` when not null).
     */
    castle::status verify_effective_speed(port_index port, uint32_t baud_rate, int* system_error) const noexcept;
#endif
    castle::status validate_uart_ports() noexcept;

    const config::transport_config& config_;
    castle::dsa::array<port_slot, max_ports> ports_{};
    mutable sync::mutex replay_lock_{};
    replay_params replay_params_{};
    castle::dsa::array<castle::atomic<bool>, max_ports> replay_available_{};
    castle::atomic<bool> replaying_{false};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_GNSS_TRANSPORT_HPP

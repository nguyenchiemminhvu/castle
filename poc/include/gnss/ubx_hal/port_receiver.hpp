/**
 * @file port_receiver.hpp
 * @brief Receive thread of one UART port (the "ubx_receiver"): open, poll, read, feed parsers.
 *
 * Each enabled port runs one isolated loop on its own Castle event_handler thread with its own
 * UBX and NMEA parser instances, so ports never contend. The loop blocks in poll() and drains up
 * to 4 KiB per read, which keeps up with 2 Mbaud (200 kB/s) without overrunning the driver.
 * The loop is the only code that opens/closes its port: recovery (reopen) and suspend are
 * requests the loop executes on its next wake-up (bounded by transport_config::poll_timeout).
 */
#ifndef GNSS_HAL_PORT_RECEIVER_HPP
#define GNSS_HAL_PORT_RECEIVER_HPP

#include "gnss/core/component.hpp"
#include "gnss/data/types.hpp"
#include "gnss/ubx_hal/gnss_transport.hpp"
#include "gnss/ubx_hal/nmea_stream.hpp"
#include "gnss/ubx_hal/recorder.hpp"
#include "gnss/ubx_hal/ubx_stream.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/sync/atomic.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

template <port_index Port>
class port_receiver final : public core::component<port_receiver<Port>>,
                            private castle::events::event_handler<2U>
{
    using handler_type = castle::events::event_handler<2U>;

public:
    static constexpr castle::size_type read_chunk = static_cast<castle::size_type>(GNSS_CFG_READ_CHUNK);

    port_receiver(gnss_transport& transport, recorder& record, ubx_stream<Port>& ubx, nmea_stream<Port>& nmea) noexcept;

    castle::status init() noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Gracefully stops the current receive/replay session without terminating the worker thread. */
    castle::status stop_session() noexcept;

    /** @brief Starts a new receive or replay session according to `gnss_transport::replaying()`. */
    castle::status start_session() noexcept;

    /** @brief True when a non-looping replay session reached end of file. */
    bool replay_finished() const noexcept;

    /** @brief Recovery level 1: close and reopen the port on the next loop iteration. */
    void request_reopen() noexcept;

    /** @brief Thread-safe link statistics. */
    data::port_status status() const noexcept;
    void run() noexcept;
    void run_uart() noexcept;
    void run_replay() noexcept;
    bool session_stopped() const noexcept;
    bool replay_wait(gnss::milliseconds& origin, gnss::milliseconds offset) noexcept;
    bool ensure_open(gnss::milliseconds now) noexcept;
    void drain() noexcept;
    void consume(castle::size_type received) noexcept;
    void close_port(const char* reason, bool backoff) noexcept;
    void start_window(gnss::milliseconds now) noexcept;
    void evaluate_link(gnss::milliseconds now) noexcept;
    void log_preview(castle::size_type received) noexcept;
    uint32_t valid_frames() const noexcept;
    uint32_t candidate_baud(castle::size_type index) const noexcept;
    /** @brief Next auto-baud candidate index (the configured rate first after a verified period). */
    castle::size_type next_candidate() const noexcept;

    gnss_transport& transport_;
    recorder& recorder_;
    ubx_stream<Port>& ubx_;
    nmea_stream<Port>& nmea_;

    // Receiver-thread state.
    castle::dsa::array<uint8_t, read_chunk> buffer_{};
    gnss::milliseconds next_open_attempt_{0};
    uint32_t failure_streak_ = 0U;
    bool first_data_logged_ = false;

    // Baud-rate detection (receiver thread): index 0 is the configured rate.
    castle::size_type baud_index_ = 0U;
    gnss::milliseconds window_end_{0};
    uint32_t window_valid_start_ = 0U;
    uint64_t window_bytes_start_ = 0U;
    bool link_valid_ = false;
    bool mismatch_reported_ = false;   // auto-baud off: line-speed warning given for this bad period

    // Cross-thread state.
    castle::atomic<bool> stop_{false};
    castle::atomic<bool> session_stop_{false};
    castle::atomic<bool> suspend_requested_{false};
    castle::atomic<bool> idle_{false};
    castle::atomic<bool> loop_running_{false};
    castle::atomic<bool> reopen_requested_{false};
    castle::atomic<uint64_t> rx_bytes_{0U};
    castle::atomic<int64_t> last_rx_ms_{0};
    castle::atomic<uint32_t> open_count_{0U};
    castle::atomic<uint32_t> open_failures_{0U};
    castle::atomic<bool> replay_open_{false};
    castle::atomic<bool> replay_done_{false};
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_PORT_RECEIVER_HPP

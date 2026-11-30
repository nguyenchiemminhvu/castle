/**
 * @file recorder.hpp
 * @brief Record mode: writes the raw receiver buffers of every port to `<prefix>.port<N>.rec`.
 *
 * The receive threads only copy each buffer into a per-port castle::dsa::spsc_buffer_desc slot
 * (never blocking: a full ring drops the buffer and counts it). The recorder's own event_handler
 * thread drains the rings to the files, driven by the tick every `drain_period`, so slow storage
 * can never stall a 2 Mbaud receive loop. Recording starts at boot when
 * `transport_config::record_prefix` is set, and can be started/stopped at run time.
 */
#ifndef GNSS_HAL_RECORDER_HPP
#define GNSS_HAL_RECORDER_HPP

#include "gnss/common/sync.hpp"
#include "gnss/config/service_config.hpp"
#include "gnss/core/component.hpp"
#include "gnss/ubx_hal/record_format.hpp"

#include "castle/core/status.hpp"
#include "castle/dsa/array.hpp"
#include "castle/dsa/spsc_buffer_desc.hpp"
#include "castle/events/event_handler.hpp"
#include "castle/sync/atomic.hpp"
#include "castle_ext/io/file/file.hpp"

#include <stdint.h>

namespace gnss
{
namespace hal
{

class recorder final : public core::component<recorder>, private castle::events::event_handler<8U>
{
    using handler_type = castle::events::event_handler<8U>;

public:
    static constexpr castle::size_type slot_size = record_format::max_chunk;
    static constexpr castle::size_type slot_count = static_cast<castle::size_type>(GNSS_CFG_RECORDER_SLOTS);
    static constexpr gnss::milliseconds drain_period{50};

    explicit recorder(const config::transport_config& config) noexcept;

    castle::status init() noexcept;
    void update(gnss::milliseconds delta) noexcept;
    castle::status suspend() noexcept;
    castle::status resume() noexcept;
    castle::status shutdown() noexcept;

    /** @brief Starts recording every enabled port under the configured default prefix. */
    castle::status start() noexcept;

    /** @brief Starts recording every enabled port under `prefix` (any thread). */
    castle::status start(const config::path_string& prefix) noexcept;

    /** @brief Stops recording asynchronously, flushing and closing the files (any thread). */
    castle::status stop() noexcept;

    /** @brief Stops recording and waits up to `timeout` for files to flush and close. */
    castle::status stop_and_wait(gnss::milliseconds timeout = gnss::milliseconds(2000)) noexcept;

    bool recording() const noexcept;

    /** @brief Receive thread of `port`: queues one raw buffer (split into chunks) for the file. */
    void capture(port_index port, const uint8_t* data, castle::size_type size) noexcept;

private:
    using ring_type = castle::dsa::spsc_buffer_desc<uint8_t, slot_size, slot_count>;

    struct channel
    {
        castle::dsa::array<uint8_t, slot_size * slot_count> storage{};
        ring_type ring{storage.data()};
        castle::io::file::basic_file file{};
        castle::atomic<bool> active{false};
        castle::atomic<uint64_t> bytes{0U};
        castle::atomic<uint32_t> dropped{0U};
    };

    void begin(const config::path_string& prefix) noexcept;
    void finish() noexcept;
    void drain() noexcept;
    void discard_pending() noexcept;

    const config::transport_config& config_;
    castle::dsa::array<channel, max_ports> channels_{};
    config::path_string pending_prefix_{};   // handed to the recorder thread by start()
    sync::mutex pending_lock_{};
    castle::atomic<bool> recording_{false};
    castle::atomic<bool> drain_posted_{false};
    castle::atomic<uint32_t> stop_ticket_req_{0U};
    castle::atomic<uint32_t> stop_ticket_done_{0U};
    gnss::milliseconds since_drain_{0};      // tick thread
};

} // namespace hal
} // namespace gnss

#endif // GNSS_HAL_RECORDER_HPP

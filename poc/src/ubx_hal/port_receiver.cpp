#include "gnss/ubx_hal/port_receiver.hpp"

#include "gnss/common/log.hpp"
#include "gnss/common/sync.hpp"

#include "castle/dsa/string_view.hpp"
#include "castle_ext/codecs/hex.hpp"
#include <errno.h>

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "receiver";

/** @brief Bound on consecutive reads per poll wake-up, so stop/suspend requests stay responsive. */
constexpr castle::size_type max_reads_per_wakeup = 16U;

/** @brief Log the first open failure and then every Nth, to keep a missing device from flooding logs. */
constexpr uint32_t failure_log_interval = 30U;

/** @brief Bytes shown in the hex preview logged after every (re)open or rate change. */
constexpr castle::size_type preview_bytes = 24U;

/** @brief Rates tried after the configured one: u-blox factory defaults first, then the rest. */
constexpr castle::size_type fallback_count = 8U;
const castle::dsa::array<uint32_t, fallback_count> fallback_bauds{
    38400U, 115200U, 9600U, 921600U, 460800U, 230400U, 57600U, 19200U};

/** @brief A rate is only judged once this many bytes arrived (a boot glitch is not a verdict). */
constexpr uint64_t min_judged_bytes = 64U;

} // namespace

template <port_index Port>
port_receiver<Port>::port_receiver(gnss_transport& transport, recorder& record, ubx_stream<Port>& ubx,
                                   nmea_stream<Port>& nmea) noexcept
    : transport_(transport)
    , recorder_(record)
    , ubx_(ubx)
    , nmea_(nmea)
{
}

template <port_index Port>
castle::status port_receiver<Port>::init() noexcept
{
    static_cast<void>(this->lifecycle_.activate());
    if (!handler_type::initialized())
    {
        log::error(tag, "port ", Port, ": thread failed to start");
        return castle::status::system_call_error;
    }
    handler_type::set_thread_name((Port == 0U) ? "gnss_rx0" : "gnss_rx1");
    return start_session();
}

template <port_index Port>
castle::status port_receiver<Port>::suspend() noexcept
{
    if (!this->lifecycle_.suspend())
    {
        return castle::status::ok;
    }
    suspend_requested_.store(true, castle::memory_order_release);
    transport_.wake(Port);
    const gnss::milliseconds timeout = transport_.configuration().poll_timeout * 3;
    const bool quiet = sync::wait_until([this]() noexcept
    {
        return idle_.load(castle::memory_order_acquire) || !loop_running_.load(castle::memory_order_acquire);
    }, timeout);
    if (!quiet)
    {
        log::warning(tag, "port ", Port, ": suspend not acknowledged within ", timeout.count(), " ms");
        return castle::status::time_out;
    }
    return castle::status::ok;
}

template <port_index Port>
castle::status port_receiver<Port>::resume() noexcept
{
    if (!this->lifecycle_.resume())
    {
        return castle::status::ok;
    }
    // The loop closed the port without back-off on suspend, so it reopens immediately.
    suspend_requested_.store(false, castle::memory_order_release);
    return castle::status::ok;
}

template <port_index Port>
castle::status port_receiver<Port>::shutdown() noexcept
{
    if (!this->lifecycle_.stop())
    {
        return castle::status::ok;
    }
    stop_.store(true, castle::memory_order_release);
    session_stop_.store(true, castle::memory_order_release);
    transport_.wake(Port);
    // The loop observes stop_ within one poll timeout; shutdown() joins the handler thread.
    return handler_type::shutdown();
}

template <port_index Port>
castle::status port_receiver<Port>::stop_session() noexcept
{
    session_stop_.store(true, castle::memory_order_release);
    transport_.wake(Port);
    const gnss::milliseconds timeout = (transport_.configuration().poll_timeout * 5) + gnss::milliseconds(500);
    const bool stopped = sync::wait_until([this]() noexcept
    {
        return !loop_running_.load(castle::memory_order_acquire);
    }, timeout);
    if (!stopped)
    {
        log::error(tag, "port ", Port, ": receive session did not stop within ", timeout.count(), " ms");
        return castle::status::time_out;
    }
    replay_open_.store(false, castle::memory_order_release);
    replay_done_.store(false, castle::memory_order_release);
    return castle::status::ok;
}

template <port_index Port>
castle::status port_receiver<Port>::start_session() noexcept
{
    if (!this->lifecycle_.is_active() && (this->lifecycle_.state() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (loop_running_.load(castle::memory_order_acquire))
    {
        return castle::status::invalid_state;
    }
    replay_done_.store(false, castle::memory_order_release);
    replay_open_.store(false, castle::memory_order_release);
    reopen_requested_.store(false, castle::memory_order_release);
    session_stop_.store(false, castle::memory_order_release);
    if (!transport_.enabled(Port))
    {
        idle_.store(true, castle::memory_order_release);
        return castle::status::ok;
    }
    idle_.store(false, castle::memory_order_release);
    loop_running_.store(true, castle::memory_order_release);
    const castle::status posted = handler_type::post_event([this]() noexcept { run(); });
    if (posted != castle::status::ok)
    {
        loop_running_.store(false, castle::memory_order_release);
        log::error(tag, "port ", Port, ": cannot start the receive loop: ", log::to_string(posted));
    }
    return posted;
}

template <port_index Port>
bool port_receiver<Port>::replay_finished() const noexcept
{
    return replay_done_.load(castle::memory_order_acquire);
}

template <port_index Port>
void port_receiver<Port>::request_reopen() noexcept
{
    reopen_requested_.store(true, castle::memory_order_release);
    transport_.wake(Port);
}

template <port_index Port>
data::port_status port_receiver<Port>::status() const noexcept
{
    data::port_status result{};
    result.enabled = transport_.enabled(Port);
    result.open = transport_.is_open(Port) || replay_open_.load(castle::memory_order_acquire);
    result.rx_bytes = rx_bytes_.load(castle::memory_order_relaxed);
    result.last_rx = gnss::milliseconds(last_rx_ms_.load(castle::memory_order_relaxed));
    result.ubx_frames = ubx_.frames();
    result.ubx_errors = ubx_.errors();
    result.nmea_sentences = nmea_.sentences();
    result.nmea_errors = nmea_.errors();
    result.open_count = open_count_.load(castle::memory_order_relaxed);
    result.open_failures = open_failures_.load(castle::memory_order_relaxed);
    result.baud_rate = transport_.active_baud(Port);
    return result;
}

template <port_index Port>
void port_receiver<Port>::run() noexcept
{
    next_open_attempt_ = gnss::milliseconds(0);
    failure_streak_ = 0U;
    first_data_logged_ = false;
    baud_index_ = 0U;
    link_valid_ = false;
    mismatch_reported_ = false;

    log::info(tag, "port ", Port, transport_.replaying() ? ": replay loop started" : ": receive loop started");
    if (transport_.replaying())
    {
        run_replay();
    }
    else
    {
        run_uart();
    }
    log::info(tag, "port ", Port, ": receive loop stopped");
    loop_running_.store(false, castle::memory_order_release);
}

template <port_index Port>
bool port_receiver<Port>::session_stopped() const noexcept
{
    return stop_.load(castle::memory_order_acquire) || session_stop_.load(castle::memory_order_acquire);
}

template <port_index Port>
void port_receiver<Port>::run_uart() noexcept
{
    const gnss::milliseconds poll_timeout = transport_.configuration().poll_timeout;
    while (!session_stopped())
    {
        if (suspend_requested_.load(castle::memory_order_acquire))
        {
            if (transport_.is_open(Port))
            {
                close_port("suspended", false);
            }
            idle_.store(true, castle::memory_order_release);
            sync::sleep_for(poll_timeout);
            continue;
        }
        idle_.store(false, castle::memory_order_release);

        if (reopen_requested_.exchange(false, castle::memory_order_acq_rel))
        {
            close_port("reopen requested", false);
        }

        if (!ensure_open(monotonic_now()))
        {
            continue;
        }

        const wait_result waited = transport_.wait_readable(Port, poll_timeout);
        if (session_stopped())
        {
            break;
        }
        if ((waited == wait_result::timeout) || (waited == wait_result::interrupted))
        {
            evaluate_link(monotonic_now());
            continue;
        }
        if (waited == wait_result::error)
        {
            close_port("hang-up or error on transport", true);
            continue;
        }
        drain();
        evaluate_link(monotonic_now());
    }
    if (transport_.is_open(Port))
    {
        close_port("stopped", false);
    }
}

template <port_index Port>
void port_receiver<Port>::run_replay() noexcept
{
    const gnss::milliseconds poll_timeout = transport_.configuration().poll_timeout;
    const replay_params params = transport_.active_replay();
    const uint32_t bps = params.bytes_per_second;
    castle::size_type chunk_limit = buffer_.size();
    if (bps != 0U)
    {
        // Aim for ~20 ms bursts when throttled, clamped to [1, read_chunk].
        const uint32_t target = bps / 50U;
        if (target == 0U)
        {
            chunk_limit = 1U;
        }
        else if (target < chunk_limit)
        {
            chunk_limit = target;
        }
    }

    record_format::path_type path{};
    castle::io::file::basic_file file;
    int error = 0;
    if ((record_format::resolve_replay_path(params.prefix, Port, path) != castle::status::ok)
        || (file.open(castle::io::file::file_config(path.c_str(), true), &error) != castle::status::ok))
    {
        log::error(tag, "port ", Port, ": cannot open replay file ", path, " (errno ", error, ")");
        return;
    }
    if (bps == 0U)
    {
        log::info(tag, "port ", Port, ": replaying ", path, " (max_bandwidth)");
    }
    else
    {
        log::info(tag, "port ", Port, ": replaying ", path, " (", bps, " B/s)");
    }
    open_count_.fetch_add(1U, castle::memory_order_relaxed);
    replay_open_.store(true, castle::memory_order_release);
    replay_done_.store(false, castle::memory_order_release);
    ubx_.restart();
    nmea_.restart();
    gnss::milliseconds origin = monotonic_now();
    uint64_t paced_bytes = 0U;
    bool finished = false;
    while (!session_stopped())
    {
        if (finished)
        {
            idle_.store(suspend_requested_.load(castle::memory_order_acquire), castle::memory_order_release);
            sync::sleep_for(poll_timeout);
            continue;
        }
        castle::size_type got = 0U;
        const castle::status result = file.read_some(buffer_.data(), chunk_limit, got, &error);
        if ((result == castle::status::ok) && (got != 0U))
        {
            const gnss::milliseconds due =
                (bps == 0U) ? gnss::milliseconds(0)
                            : gnss::milliseconds(static_cast<int64_t>((paced_bytes * 1000ULL) / bps));
            if (!replay_wait(origin, due))
            {
                break;
            }
            paced_bytes += got;
            consume(got);
            continue;
        }
#if defined(EINTR)
        if ((result == castle::status::system_call_error) && (error == EINTR))
        {
            continue;
        }
#endif
        if (result != castle::status::empty)
        {
            log::error(tag, "port ", Port, ": replay read failed on ", path, ": ", log::to_string(result),
                       " (errno ", error, ")");
            break;
        }
        int64_t position = 0;
        if (params.loop
            && (file.seek(0, castle::io::file::seek_origin::begin, position) == castle::status::ok))
        {
            log::info(tag, "port ", Port, ": end of recording, replay restarted");
            origin = monotonic_now();
            paced_bytes = 0U;
            ubx_.restart();
            nmea_.restart();
            continue;
        }
        log::info(tag, "port ", Port, ": end of recording, replay finished (",
                  rx_bytes_.load(castle::memory_order_relaxed), " bytes, ", ubx_.frames(), " UBX frames)");
        replay_open_.store(false, castle::memory_order_release);
        replay_done_.store(true, castle::memory_order_release);
        finished = true;
    }
    static_cast<void>(file.close());
    replay_open_.store(false, castle::memory_order_release);
}

template <port_index Port>
bool port_receiver<Port>::replay_wait(gnss::milliseconds& origin, gnss::milliseconds offset) noexcept
{
    const gnss::milliseconds poll_timeout = transport_.configuration().poll_timeout;
    while (!session_stopped())
    {
        if (suspend_requested_.load(castle::memory_order_acquire))
        {
            // Pause the pacing timeline while suspended.
            const gnss::milliseconds paused_at = monotonic_now();
            idle_.store(true, castle::memory_order_release);
            while (suspend_requested_.load(castle::memory_order_acquire) && !session_stopped())
            {
                sync::sleep_for(poll_timeout);
            }
            idle_.store(false, castle::memory_order_release);
            origin += monotonic_now() - paused_at;
            continue;
        }
        if (offset.count() <= 0)
        {
            return true;
        }
        const gnss::milliseconds now = monotonic_now();
        const gnss::milliseconds due = origin + offset;
        if (now >= due)
        {
            return true;
        }
        const gnss::milliseconds remaining = due - now;
        sync::sleep_for((remaining < poll_timeout) ? remaining : poll_timeout);
    }
    return false;
}

template <port_index Port>
bool port_receiver<Port>::ensure_open(gnss::milliseconds now) noexcept
{
    if (transport_.is_open(Port))
    {
        return true;
    }
    if (now < next_open_attempt_)
    {
        const gnss::milliseconds remaining = next_open_attempt_ - now;
        const gnss::milliseconds poll_timeout = transport_.configuration().poll_timeout;
        sync::sleep_for((remaining < poll_timeout) ? remaining : poll_timeout);
        return false;
    }
    int error = 0;
    const castle::status opened = transport_.open(Port, &error);
    if (opened != castle::status::ok)
    {
        open_failures_.fetch_add(1U, castle::memory_order_relaxed);
        if ((failure_streak_ % failure_log_interval) == 0U)
        {
            log::warning(tag, "port ", Port, ": open ", transport_.settings(Port).device, " failed: ",
                         log::to_string(opened), " (errno ", error, "), attempt ", failure_streak_ + 1U);
        }
        ++failure_streak_;
        next_open_attempt_ = now + transport_.configuration().reopen_backoff;
        if ((opened == castle::status::unsupported) && transport_.configuration().auto_baud)
        {
            // The driver refused this rate: the next attempt opens at the next candidate.
            const castle::size_type next = next_candidate();
            if (transport_.change_baud(Port, candidate_baud(next)) == castle::status::ok)
            {
                baud_index_ = next;
            }
        }
        return false;
    }
    failure_streak_ = 0U;
    first_data_logged_ = false;
    open_count_.fetch_add(1U, castle::memory_order_relaxed);
    // Partial frames from before the (re)open are garbage.
    ubx_.restart();
    nmea_.restart();
    log::info(tag, "port ", Port, ": opened ", transport_.settings(Port).device, " @ ",
              transport_.active_baud(Port), " baud");
    start_window(now);
    return true;
}

template <port_index Port>
void port_receiver<Port>::drain() noexcept
{
    for (castle::size_type read_count = 0U; read_count < max_reads_per_wakeup; ++read_count)
    {
        castle::size_type received = 0U;
        int error = 0;
        const castle::status result = transport_.read(Port, buffer_.data(), buffer_.size(), received, &error);
        if ((result == castle::status::ok) && (received != 0U))
        {
            consume(received);
            if (received < buffer_.size())
            {
                return;   // driver queue drained
            }
            continue;
        }
        if (result == castle::status::empty)
        {
            if (read_count == 0U)
            {
                // Readable but nothing to read: end-of-file semantics. Avoid a hot loop.
                sync::sleep_for(gnss::milliseconds(10));
            }
            return;
        }
        log::warning(tag, "port ", Port, ": read failed: ", log::to_string(result), " (errno ", error, ")");
        close_port("read error", true);
        return;
    }
}

template <port_index Port>
void port_receiver<Port>::consume(castle::size_type received) noexcept
{
    rx_bytes_.fetch_add(received, castle::memory_order_relaxed);
    last_rx_ms_.store(monotonic_now().count(), castle::memory_order_relaxed);
    if (!first_data_logged_)
    {
        first_data_logged_ = true;
        log_preview(received);
    }
    recorder_.capture(Port, buffer_.data(), received);
    ubx_.feed(buffer_.data(), received);
    nmea_.feed(buffer_.data(), received);
}

template <port_index Port>
void port_receiver<Port>::close_port(const char* reason, bool backoff) noexcept
{
    const bool was_open = transport_.is_open(Port);
    static_cast<void>(transport_.close(Port));
    if (was_open)
    {
        log::info(tag, "port ", Port, ": closed (", reason, ")");
    }
    next_open_attempt_ = backoff ? (monotonic_now() + transport_.configuration().reopen_backoff)
                                 : gnss::milliseconds(0);
}

template <port_index Port>
void port_receiver<Port>::start_window(gnss::milliseconds now) noexcept
{
    window_end_ = now + transport_.configuration().baud_detect_window;
    window_valid_start_ = valid_frames();
    window_bytes_start_ = rx_bytes_.load(castle::memory_order_relaxed);
}

template <port_index Port>
void port_receiver<Port>::evaluate_link(gnss::milliseconds now) noexcept
{
    if (!transport_.is_open(Port) || (now < window_end_))
    {
        return;
    }
    const uint32_t valid = valid_frames() - window_valid_start_;
    const uint64_t bytes = rx_bytes_.load(castle::memory_order_relaxed) - window_bytes_start_;
    const uint32_t baud = transport_.active_baud(Port);
    if (valid != 0U)
    {
        mismatch_reported_ = false;
        if (!link_valid_)
        {
            link_valid_ = true;
            log::info(tag, "port ", Port, ": receiver frames verified at ", baud, " baud");
            if (baud != transport_.settings(Port).baud_rate)
            {
                log::warning(tag, "port ", Port, ": receiver UART runs at ", baud, " baud, configured ",
                             transport_.settings(Port).baud_rate, " (CFG-UART baud key in the config file fixes it)");
            }
        }
    }
    else if (bytes < min_judged_bytes)
    {
        return;   // keep the window open until there is enough to judge the rate
    }
    else if (transport_.configuration().auto_baud)
    {
        // Bytes but not one checksum-valid frame: the line speed does not match the receiver.
        const castle::size_type next = next_candidate();
        log::warning(tag, "port ", Port, ": ", bytes, " bytes but no valid UBX/NMEA frame in ",
                     transport_.configuration().baud_detect_window.count(), " ms at ", baud, " baud, trying ",
                     candidate_baud(next));
        const castle::status changed = transport_.change_baud(Port, candidate_baud(next));
        // A rate the driver refuses is skipped too; the transport stays on the previous one.
        baud_index_ = next;
        if (changed == castle::status::ok)
        {
            link_valid_ = false;
            first_data_logged_ = false;
            ubx_.restart();
            nmea_.restart();
        }
        else
        {
            log::error(tag, "port ", Port, ": cannot switch to ", candidate_baud(next), " baud: ",
                       log::to_string(changed), ", staying at ", transport_.active_baud(Port));
        }
    }
    else if (!mismatch_reported_)
    {
        // Fixed rate: report once per bad period, then keep listening (recovery escalates).
        mismatch_reported_ = true;
        link_valid_ = false;
        log::warning(tag, "port ", Port, ": ", bytes, " bytes but no valid UBX/NMEA frame in ",
                     transport_.configuration().baud_detect_window.count(), " ms at ", baud,
                     " baud: the receiver UART runs at another rate (auto-baud disabled)");
    }
    start_window(now);
}

template <port_index Port>
void port_receiver<Port>::log_preview(castle::size_type received) noexcept
{
    const castle::size_type count = (received < preview_bytes) ? received : preview_bytes;
    char text[2U * preview_bytes] = {};
    castle::size_type written = 0U;
    static_cast<void>(castle::codecs::hex_encode(buffer_.data(), count, text, sizeof(text), written));
    if (transport_.replaying())
    {
        log::info(tag, "port ", Port, ": replaying data, first bytes ", castle::dsa::string_view(text, written));
        return;
    }
    log::info(tag, "port ", Port, ": receiving data @ ", transport_.active_baud(Port), " baud, first bytes ",
              castle::dsa::string_view(text, written));
}

template <port_index Port>
uint32_t port_receiver<Port>::valid_frames() const noexcept
{
    return ubx_.frames() + nmea_.verified();
}

template <port_index Port>
uint32_t port_receiver<Port>::candidate_baud(castle::size_type index) const noexcept
{
    return (index == 0U) ? transport_.settings(Port).baud_rate : fallback_bauds[index - 1U];
}

template <port_index Port>
castle::size_type port_receiver<Port>::next_candidate() const noexcept
{
    castle::size_type next = (link_valid_ && (baud_index_ != 0U)) ? 0U : (baud_index_ + 1U);
    while ((next != 0U) && ((next > fallback_count) || (candidate_baud(next) == candidate_baud(0U))))
    {
        next = (next > fallback_count) ? 0U : (next + 1U);
    }
    return next;
}

template class port_receiver<0U>;
template class port_receiver<1U>;

} // namespace hal
} // namespace gnss

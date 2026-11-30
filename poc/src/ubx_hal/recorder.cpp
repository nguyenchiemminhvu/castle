#include "gnss/ubx_hal/recorder.hpp"

#include "gnss/common/log.hpp"

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "recorder";
constexpr gnss::milliseconds finish_timeout{2000};

} // namespace

recorder::recorder(const config::transport_config& config) noexcept
    : config_(config)
{
}

castle::status recorder::init() noexcept
{
    if (!handler_type::initialized())
    {
        log::error(tag, "recorder thread failed to start");
        return castle::status::system_call_error;
    }
    handler_type::set_thread_name("gnss_rec");
    static_cast<void>(lifecycle_.activate());
    const bool boot_replay = config_.replay_on_boot && !config_.replay_prefix.empty();
    if (config_.record_on_boot && !boot_replay && !config_.record_prefix.empty())
    {
        return start(config_.record_prefix);
    }
    return castle::status::ok;
}

void recorder::update(gnss::milliseconds delta) noexcept
{
    if (!recording_.load(castle::memory_order_acquire))
    {
        since_drain_ = gnss::milliseconds(0);
        return;
    }
    since_drain_ += delta;
    if (since_drain_ < drain_period)
    {
        return;
    }
    since_drain_ = gnss::milliseconds(0);
    if (!drain_posted_.exchange(true, castle::memory_order_acq_rel)
        && (handler_type::post_event([this]() noexcept { drain(); }) != castle::status::ok))
    {
        drain_posted_.store(false, castle::memory_order_release);
    }
}

castle::status recorder::suspend() noexcept
{
    if (lifecycle_.suspend() && recording_.load(castle::memory_order_acquire))
    {
        // Flush what is queued; recording continues after resume.
        static_cast<void>(handler_type::post_event([this]() noexcept { drain(); }));
    }
    return castle::status::ok;
}

castle::status recorder::resume() noexcept
{
    static_cast<void>(lifecycle_.resume());
    return castle::status::ok;
}

castle::status recorder::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    if (recording_.load(castle::memory_order_acquire))
    {
        // event_handler::shutdown() discards queued events, so wait for the flush explicitly.
        static_cast<void>(stop_and_wait(finish_timeout));
    }
    return handler_type::shutdown();
}

castle::status recorder::start() noexcept
{
    return start(config_.record_prefix);
}

castle::status recorder::start(const config::path_string& prefix) noexcept
{
    if (prefix.empty())
    {
        return castle::status::invalid_argument;
    }
    {
        sync::scoped_lock guard(pending_lock_);
        pending_prefix_ = prefix;
    }
    return handler_type::post_event([this]() noexcept
    {
        config::path_string target{};
        {
            sync::scoped_lock guard(pending_lock_);
            target = pending_prefix_;
        }
        begin(target);
    });
}

castle::status recorder::stop() noexcept
{
    return handler_type::post_event([this]() noexcept { finish(); });
}

castle::status recorder::stop_and_wait(gnss::milliseconds timeout) noexcept
{
    const uint32_t ticket = stop_ticket_req_.fetch_add(1U, castle::memory_order_acq_rel) + 1U;
    const castle::status posted = handler_type::post_event([this, ticket]() noexcept
    {
        finish();
        stop_ticket_done_.store(ticket, castle::memory_order_release);
    });
    if (posted != castle::status::ok)
    {
        return posted;
    }
    const bool done = sync::wait_until([this, ticket]() noexcept
    {
        return stop_ticket_done_.load(castle::memory_order_acquire) >= ticket;
    }, timeout);
    return done ? castle::status::ok : castle::status::time_out;
}

bool recorder::recording() const noexcept
{
    return recording_.load(castle::memory_order_acquire);
}

void recorder::capture(port_index port, const uint8_t* data, castle::size_type size) noexcept
{
    channel& target = channels_[port];
    if (!target.active.load(castle::memory_order_acquire))
    {
        return;
    }
    while (size != 0U)
    {
        const castle::size_type chunk = (size < record_format::max_chunk) ? size : record_format::max_chunk;
        ring_type::buffer_handle slot{};
        if (target.ring.acquire_write(slot) != castle::status::ok)
        {
            // Storage cannot keep up: drop rather than stall the receive loop.
            target.dropped.fetch_add(1U, castle::memory_order_relaxed);
            return;
        }
        uint8_t* out = slot.write_view().data();
        for (castle::size_type i = 0U; i < chunk; ++i)
        {
            out[i] = data[i];
        }
        static_cast<void>(slot.commit(chunk));
        target.bytes.fetch_add(chunk, castle::memory_order_relaxed);
        data += chunk;
        size -= chunk;
    }
}

void recorder::begin(const config::path_string& prefix) noexcept
{
    finish();
    discard_pending();
    bool any = false;
    for (port_index port = 0U; port < max_ports; ++port)
    {
        channel& target = channels_[port];
        if (config_.ports[port].device.empty())
        {
            continue;
        }
        record_format::path_type path{};
        int error = 0;
        if ((record_format::make_path(prefix, port, path) != castle::status::ok)
            || (target.file.open(castle::io::file::file_config(path.c_str(), false, true, true, true), &error)
                != castle::status::ok))
        {
            log::error(tag, "cannot create ", path, " (errno ", error, ")");
            continue;
        }
        target.bytes.store(0U, castle::memory_order_relaxed);
        target.dropped.store(0U, castle::memory_order_relaxed);
        target.active.store(true, castle::memory_order_release);
        any = true;
        log::info(tag, "recording port ", port, " to ", path);
    }
    recording_.store(any, castle::memory_order_release);
}

void recorder::finish() noexcept
{
    if (!recording_.load(castle::memory_order_acquire))
    {
        return;
    }
    for (channel& target : channels_)
    {
        target.active.store(false, castle::memory_order_release);
    }
    drain();
    for (port_index port = 0U; port < max_ports; ++port)
    {
        channel& target = channels_[port];
        if (!target.file.is_open())
        {
            continue;
        }
        static_cast<void>(target.file.sync());
        static_cast<void>(target.file.close());
        log::info(tag, "port ", port, " recording closed: ", target.bytes.load(castle::memory_order_relaxed),
                  " bytes, ", target.dropped.load(castle::memory_order_relaxed), " buffers dropped");
    }
    recording_.store(false, castle::memory_order_release);
}

void recorder::drain() noexcept
{
    drain_posted_.store(false, castle::memory_order_release);
    for (port_index port = 0U; port < max_ports; ++port)
    {
        channel& target = channels_[port];
        ring_type::buffer_handle slot{};
        while (target.ring.acquire_read(slot) == castle::status::ok)
        {
            const ring_type::const_buffer_view view = slot.read_view();
            if (target.file.is_open())
            {
                castle::size_type written = 0U;
                if (target.file.write_all(view.data(), view.size(), written) != castle::status::ok)
                {
                    target.dropped.fetch_add(1U, castle::memory_order_relaxed);
                }
            }
            static_cast<void>(slot.release());
        }
    }
}

void recorder::discard_pending() noexcept
{
    for (channel& target : channels_)
    {
        ring_type::buffer_handle slot{};
        while (target.ring.acquire_read(slot) == castle::status::ok)
        {
            static_cast<void>(slot.release());
        }
    }
}

} // namespace hal
} // namespace gnss

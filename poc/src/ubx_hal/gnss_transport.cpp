#include "gnss/ubx_hal/gnss_transport.hpp"

#include "gnss/common/log.hpp"
#include "gnss/ubx_hal/record_format.hpp"

#include "castle/dsa/string_view.hpp"

#if CASTLE_USING_ZEPHYR
    #include <zephyr/device.h>
    #include <zephyr/devicetree.h>
#else
    #include "castle_ext/io/fd/poll.hpp"

    #include <errno.h>
    #include <termios.h>
    #include <unistd.h>
#endif

namespace gnss
{
namespace hal
{

namespace
{

constexpr const char* tag = "transport";

#if CASTLE_USING_ZEPHYR
const struct device* resolve_zephyr_uart(port_index port, const config::path_string& spec) noexcept
{
    if (spec.empty())
    {
        return nullptr;
    }
    const castle::dsa::string_view name = spec.view();
    #if DT_HAS_CHOSEN(zephyr_gnss_uart)
    if ((name == castle::dsa::string_view("zephyr,gnss-uart"))
        || ((port == 0U) && (name == castle::dsa::string_view("default"))))
    {
        return DEVICE_DT_GET(DT_CHOSEN(zephyr_gnss_uart));
    }
    #endif
    #if DT_HAS_CHOSEN(zephyr_gnss_uart_aux)
    if ((name == castle::dsa::string_view("zephyr,gnss-uart-aux"))
        || ((port == 1U) && (name == castle::dsa::string_view("default"))))
    {
        return DEVICE_DT_GET(DT_CHOSEN(zephyr_gnss_uart_aux));
    }
    #endif
    return device_get_binding(spec.c_str());
}
#endif

} // namespace

gnss_transport::gnss_transport(const config::transport_config& config) noexcept
    : config_(config)
{
    for (castle::atomic<bool>& flag : replay_available_)
    {
        flag.store(false, castle::memory_order_relaxed);
    }
}

castle::status gnss_transport::init() noexcept
{
    for (port_index port = 0U; port < max_ports; ++port)
    {
        ports_[port].baud.store(config_.ports[port].baud_rate, castle::memory_order_release);
    }
    if (config_.replay_on_boot && !config_.replay_prefix.empty())
    {
        const castle::status entered =
            enter_replay(config_.replay_prefix, config_.replay_bytes_per_second, config_.replay_loop);
        if (entered != castle::status::ok)
        {
            return entered;
        }
        static_cast<void>(lifecycle_.activate());
        return castle::status::ok;
    }
    const castle::status valid = validate_uart_ports();
    if (valid != castle::status::ok)
    {
        return valid;
    }
    static_cast<void>(lifecycle_.activate());
    return castle::status::ok;
}

castle::status gnss_transport::validate_uart_ports() noexcept
{
    if (config_.ports[control_port].device.empty())
    {
        log::error(tag, "control port 0 has no device path");
        return castle::status::invalid_config;
    }
    for (port_index port = 0U; port < max_ports; ++port)
    {
        if (config_.ports[port].device.empty())
        {
            log::info(tag, "port ", port, " disabled");
            continue;
        }
#if CASTLE_USING_ZEPHYR
        if (config_.ports[port].baud_rate == 0U)
        {
            log::error(tag, "port ", port, " ", config_.ports[port].device, " invalid baud rate 0");
            return castle::status::invalid_config;
        }
        if (resolve_zephyr_uart(port, config_.ports[port].device) == nullptr)
        {
            log::error(tag, "port ", port, " Zephyr UART device '", config_.ports[port].device, "' not found");
            return castle::status::not_configured;
        }
#else
        const castle::io::uart::uart_config probe(config_.ports[port].device.c_str(), config_.ports[port].baud_rate);
        const castle::status valid = castle::io::uart::validate_config(probe);
        if (valid != castle::status::ok)
        {
            log::error(tag, "port ", port, " ", config_.ports[port].device, " invalid settings (baud ",
                       config_.ports[port].baud_rate, "): ", log::to_string(valid));
            return valid;
        }
#endif
        log::info(tag, "port ", port, (port == control_port) ? " (control) " : " (data) ",
                  config_.ports[port].device, " @ ", config_.ports[port].baud_rate, " baud");
        ports_[port].baud.store(config_.ports[port].baud_rate, castle::memory_order_release);
    }
    return castle::status::ok;
}

castle::status gnss_transport::suspend() noexcept
{
    // Ports are closed by their receiver threads; nothing else holds the hardware.
    static_cast<void>(lifecycle_.suspend());
    return castle::status::ok;
}

castle::status gnss_transport::resume() noexcept
{
    static_cast<void>(lifecycle_.resume());
    return castle::status::ok;
}

castle::status gnss_transport::shutdown() noexcept
{
    if (!lifecycle_.stop())
    {
        return castle::status::ok;
    }
    for (port_index port = 0U; port < max_ports; ++port)
    {
        static_cast<void>(close(port));
    }
    return castle::status::ok;
}

bool gnss_transport::enabled(port_index port) const noexcept
{
    if (port >= max_ports)
    {
        return false;
    }
    if (replaying())
    {
        return replay_available_[port].load(castle::memory_order_acquire);
    }
    return !config_.ports[port].device.empty();
}

bool gnss_transport::replaying() const noexcept
{
    return replaying_.load(castle::memory_order_acquire);
}

replay_params gnss_transport::active_replay() const noexcept
{
    sync::scoped_lock guard(replay_lock_);
    return replay_params_;
}

castle::status gnss_transport::enter_replay(const config::path_string& prefix, uint32_t bytes_per_second,
                                            bool loop) noexcept
{
    if (prefix.empty())
    {
        return castle::status::invalid_argument;
    }
    castle::dsa::array<bool, max_ports> available{};
    for (port_index port = 0U; port < max_ports; ++port)
    {
        record_format::path_type path{};
        available[port] = (record_format::resolve_replay_path(prefix, port, path) == castle::status::ok);
    }
    if (!available[control_port])
    {
        log::error(tag, "no readable replay file for port 0 (", prefix, ".port0.rec)");
        return castle::status::not_found;
    }
    for (port_index port = 0U; port < max_ports; ++port)
    {
        static_cast<void>(close(port));
    }
    {
        sync::scoped_lock guard(replay_lock_);
        replay_params_.prefix = prefix;
        replay_params_.bytes_per_second = bytes_per_second;
        replay_params_.loop = loop;
    }
    for (port_index port = 0U; port < max_ports; ++port)
    {
        replay_available_[port].store(available[port], castle::memory_order_release);
        if (available[port])
        {
            record_format::path_type path{};
            static_cast<void>(record_format::resolve_replay_path(prefix, port, path));
            if (bytes_per_second == 0U)
            {
                log::info(tag, "port ", port, " replays ", path, " at max_bandwidth", loop ? ", looping" : "");
            }
            else
            {
                log::info(tag, "port ", port, " replays ", path, " at ", bytes_per_second, " B/s",
                          loop ? ", looping" : "");
            }
        }
    }
    replaying_.store(true, castle::memory_order_release);
    return castle::status::ok;
}

castle::status gnss_transport::exit_replay() noexcept
{
    replaying_.store(false, castle::memory_order_release);
    for (port_index port = 0U; port < max_ports; ++port)
    {
        replay_available_[port].store(false, castle::memory_order_release);
    }
    return validate_uart_ports();
}

const config::port_config& gnss_transport::settings(port_index port) const noexcept
{
    return config_.ports[port];
}

const config::transport_config& gnss_transport::configuration() const noexcept
{
    return config_;
}

castle::status gnss_transport::open(port_index port, int* system_error) noexcept
{
    if (!enabled(port) || replaying())
    {
        return castle::status::not_configured;
    }
    port_slot& slot = ports_[port];
    sync::scoped_lock guard(slot.lock);
    if (slot.uart.is_open())
    {
        return castle::status::ok;
    }
    const uint32_t baud_rate = slot.baud.load(castle::memory_order_acquire);
#if CASTLE_USING_ZEPHYR
    const struct device* dev = resolve_zephyr_uart(port, config_.ports[port].device);
    if (dev == nullptr)
    {
        return castle::status::not_configured;
    }
    log::info(tag, "port ", port, ": opening ", config_.ports[port].device, " @ ", baud_rate, " baud");
    const castle::status result = slot.uart.open(dev, line_settings(port, baud_rate), system_error);
    if (result != castle::status::ok)
    {
        return result;
    }
#else
    const castle::status result = slot.uart.open(line_settings(port, baud_rate), system_error);
    if (result != castle::status::ok)
    {
        return result;
    }
    // Drop bytes buffered by the driver before we were listening (possibly at another baud).
    static_cast<void>(slot.uart.flush_input());
    const castle::status verified = verify_effective_speed(port, baud_rate, system_error);
    if (verified != castle::status::ok)
    {
        // A port silently running at the driver's fallback rate would only deliver noise.
        static_cast<void>(slot.uart.close());
        return verified;
    }
#endif
    slot.open.store(true, castle::memory_order_release);
    return castle::status::ok;
}

castle::status gnss_transport::change_baud(port_index port, uint32_t baud_rate) noexcept
{
    if (!enabled(port) || replaying())
    {
        return castle::status::not_configured;
    }
    const castle::io::uart::uart_config settings = line_settings(port, baud_rate);
#if !CASTLE_USING_ZEPHYR
    const castle::status valid = castle::io::uart::validate_config(settings);
    if (valid != castle::status::ok)
    {
        return valid;
    }
#else
    if (baud_rate == 0U)
    {
        return castle::status::invalid_config;
    }
#endif
    port_slot& slot = ports_[port];
    sync::scoped_lock guard(slot.lock);
    const uint32_t previous = slot.baud.load(castle::memory_order_acquire);
    slot.baud.store(baud_rate, castle::memory_order_release);
    if (!slot.uart.is_open())
    {
        return castle::status::ok;   // applied by the next open()
    }
    castle::status result = slot.uart.configure(settings);
#if !CASTLE_USING_ZEPHYR
    if (result == castle::status::ok)
    {
        result = verify_effective_speed(port, baud_rate, nullptr);
    }
#endif
    if (result != castle::status::ok)
    {
        // Back to the last rate the driver accepted, so the port stays usable.
        slot.baud.store(previous, castle::memory_order_release);
        static_cast<void>(slot.uart.configure(line_settings(port, previous)));
        return result;
    }
    static_cast<void>(slot.uart.flush_input());
    return castle::status::ok;
}

uint32_t gnss_transport::active_baud(port_index port) const noexcept
{
    return (port < max_ports) ? ports_[port].baud.load(castle::memory_order_acquire) : 0U;
}

castle::io::uart::uart_config gnss_transport::line_settings(port_index port, uint32_t baud_rate) const noexcept
{
    // Raw 8N1, no flow control, non-blocking (the receiver thread waits in poll() / rx_sem).
    return castle::io::uart::uart_config(config_.ports[port].device.c_str(),
                                         baud_rate,
                                         castle::io::uart::data_bits::eight,
                                         castle::io::uart::parity::none,
                                         castle::io::uart::stop_bits::one,
                                         castle::io::uart::flow_control::none,
                                         0U,
                                         0U,
                                         true,
                                         true,
                                         1000U);
}

#if !CASTLE_USING_ZEPHYR
castle::status gnss_transport::verify_effective_speed(port_index port, uint32_t baud_rate,
                                                      int* system_error) const noexcept
{
    // tcsetattr() reports success when any requested change took effect, and the serial core
    // silently replaces a rate it cannot produce: read back what the driver kept.
    if (system_error != nullptr)
    {
        *system_error = 0;
    }
    struct termios applied{};
    if (::tcgetattr(ports_[port].uart.native_handle(), &applied) != 0)
    {
        const int error = errno;
        if (system_error != nullptr)
        {
            *system_error = error;
        }
        log::warning(tag, "port ", port, ": cannot read back termios (errno ", error, ")");
        return castle::status::system_call_error;
    }
    speed_t expected = 0;
    if (!castle::io::uart::detail::baud_to_native(baud_rate, expected))
    {
        return castle::status::unsupported;
    }
    // Compare with `stty -F <tty> -a` under another program (gnss-manager: cflag 0x18bb, iflag 0x4).
    log::info(tag, "port ", port, ": termios cflag ", log::hex(static_cast<uint32_t>(applied.c_cflag), 4U), " iflag ",
              log::hex(static_cast<uint32_t>(applied.c_iflag), 4U), " oflag ",
              log::hex(static_cast<uint32_t>(applied.c_oflag), 4U), " lflag ",
              log::hex(static_cast<uint32_t>(applied.c_lflag), 4U), " VMIN ",
              static_cast<uint32_t>(applied.c_cc[VMIN]), " VTIME ", static_cast<uint32_t>(applied.c_cc[VTIME]));
    if ((::cfgetospeed(&applied) != expected) || (::cfgetispeed(&applied) != expected))
    {
        log::warning(tag, "port ", port, ": driver did not keep ", baud_rate, " baud (ospeed code ",
                     static_cast<uint32_t>(::cfgetospeed(&applied)), ", expected ", static_cast<uint32_t>(expected),
                     ")");
        return castle::status::unsupported;
    }
    return castle::status::ok;
}
#endif

castle::status gnss_transport::close(port_index port) noexcept
{
    if (port >= max_ports)
    {
        return castle::status::invalid_argument;
    }
    port_slot& slot = ports_[port];
    sync::scoped_lock guard(slot.lock);
    slot.open.store(false, castle::memory_order_release);
    if (!slot.uart.is_open())
    {
        return castle::status::ok;
    }
    return slot.uart.close();
}

bool gnss_transport::is_open(port_index port) const noexcept
{
    return (port < max_ports) && ports_[port].open.load(castle::memory_order_acquire);
}

int gnss_transport::native_handle(port_index port) const noexcept
{
#if CASTLE_USING_ZEPHYR
    return is_open(port) ? static_cast<int>(port) : -1;
#else
    return (port < max_ports) ? ports_[port].uart.native_handle() : -1;
#endif
}

wait_result gnss_transport::wait_readable(port_index port, milliseconds timeout) noexcept
{
    if ((port >= max_ports) || !is_open(port))
    {
        return wait_result::error;
    }
#if CASTLE_USING_ZEPHYR
    const castle::status waited = ports_[port].uart.wait_readable(static_cast<int32_t>(timeout.count()));
    if (waited == castle::status::ok)
    {
        return wait_result::ready;
    }
    if (waited == castle::status::time_out)
    {
        return wait_result::timeout;
    }
    return wait_result::error;
#else
    short revents = 0;
    const castle::status waited = castle::io::fd::wait_fd(ports_[port].uart.native_handle(), castle::io::fd::poll_read,
                                                          static_cast<int>(timeout.count()), revents);
    if (waited == castle::status::time_out)
    {
        return wait_result::timeout;
    }
    if (waited != castle::status::ok)
    {
        return wait_result::interrupted;
    }
    if ((revents & (castle::io::fd::poll_error | castle::io::fd::poll_hangup | castle::io::fd::poll_invalid)) != 0)
    {
        return wait_result::error;
    }
    return ((revents & castle::io::fd::poll_read) != 0) ? wait_result::ready : wait_result::timeout;
#endif
}

void gnss_transport::wake(port_index port) noexcept
{
#if CASTLE_USING_ZEPHYR
    if (port < max_ports)
    {
        ports_[port].uart.wake_reader();
    }
#else
    static_cast<void>(port);
#endif
}

castle::status gnss_transport::read(port_index port, uint8_t* buffer, castle::size_type capacity,
                                    castle::size_type& received, int* system_error) noexcept
{
    received = 0U;
    if (port >= max_ports)
    {
        return castle::status::invalid_argument;
    }
    return ports_[port].uart.read_some(buffer, capacity, received, system_error);
}

castle::status gnss_transport::write(port_index port, const uint8_t* data, castle::size_type size) noexcept
{
    if (port >= max_ports)
    {
        return castle::status::invalid_argument;
    }
    if (replaying())
    {
        return castle::status::unsupported;   // a recording cannot be commanded
    }
    port_slot& slot = ports_[port];
    sync::scoped_lock guard(slot.lock);
    if (!slot.uart.is_open())
    {
        return castle::status::not_configured;
    }
#if CASTLE_USING_ZEPHYR
    castle::size_type sent = 0U;
    return slot.uart.write_all(data, size, static_cast<int32_t>(config_.write_timeout.count()), sent);
#else
    const milliseconds deadline = monotonic_now() + config_.write_timeout;
    castle::size_type sent = 0U;
    while (sent < size)
    {
        castle::size_type count = 0U;
        const castle::status result = slot.uart.write_some(data + sent, size - sent, count);
        sent += count;
        if (result == castle::status::ok)
        {
            continue;
        }
        if (result != castle::status::full)
        {
            return result;
        }
        // Transmit queue full on the non-blocking descriptor: wait for room, bounded.
        const milliseconds remaining = deadline - monotonic_now();
        if (remaining.count() <= 0)
        {
            return castle::status::time_out;
        }
        short revents = 0;
        const castle::status waited = castle::io::fd::wait_fd(slot.uart.native_handle(), castle::io::fd::poll_write,
                                                              static_cast<int>(remaining.count()), revents);
        if ((waited != castle::status::ok) && (waited != castle::status::system_call_error))
        {
            return waited;
        }
    }
    return castle::status::ok;
#endif
}
} // namespace hal
} // namespace gnss

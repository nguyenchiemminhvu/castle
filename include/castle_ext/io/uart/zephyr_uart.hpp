// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file zephyr_uart.hpp
 * @brief Allocation-free Zephyr UART transport backed by DMA / IRQ reception, a dedicated DMA
 *        feeder thread, and a Zephyr kernel ring buffer (`struct ring_buf`).
 *
 * Architecture:
 *   UART HW (DMA async API, or IRQ fallback)
 *     -> ISR callback pushes raw chunks into lock-free ISR staging buffer + signals `dma_sem_`
 *     -> dedicated high-priority `dma_feeder` thread drains staging into `struct ring_buf`
 *        and signals `rx_sem_` (also restarts DMA RX if `UART_RX_STOPPED` occurred)
 *     -> consumer (`port_receiver`) waits on `wait_readable()` (`rx_sem_`) and drains `ring_buf`
 *        via `read_some()`.
 *
 * Transmission (`write_all`) uses `uart_tx()` with `UART_TX_DONE` completion synchronization when
 * `CONFIG_UART_ASYNC_API` is supported by the device, falling back to `uart_poll_out()` otherwise.
 */
#ifndef CASTLE_EXT_IO_UART_ZEPHYR_UART_HPP
#define CASTLE_EXT_IO_UART_ZEPHYR_UART_HPP

#include "castle/core/config.hpp"
#include "castle_ext/io/uart/types.hpp"

#if CASTLE_USING_ZEPHYR
    #include "castle/core/compiler.hpp"
    #include "castle/core/status.hpp"
    #include "castle/core/types.hpp"
    #include "castle/sync/atomic.hpp"

    #include <errno.h>
    #include <stdint.h>
    #include <string.h>
    #include <zephyr/device.h>
    #include <zephyr/drivers/uart.h>
    #include <zephyr/kernel.h>
    #include <zephyr/sys/ring_buffer.h>
#endif

#if !defined(CASTLE_ZEPHYR_UART_DMA_PRIORITY)
    #define CASTLE_ZEPHYR_UART_DMA_PRIORITY 5
#endif

namespace castle
{
namespace io
{
namespace uart
{

/** @brief True when this build targets Zephyr RTOS UART APIs. */
static CASTLE_CONSTEXPR bool zephyr_uart_available = (CASTLE_USING_ZEPHYR != 0);

#if CASTLE_USING_ZEPHYR

template <size_type RingBytes = 4096U,
          size_type DmaBufferBytes = 256U,
          size_type TxChunkBytes = 256U,
          size_type DmaThreadStackBytes = 1536U>
class zephyr_uart
{
    static_assert(RingBytes >= 64U, "zephyr_uart RingBytes must be at least 64");
    static_assert(DmaBufferBytes >= 16U, "zephyr_uart DmaBufferBytes must be at least 16");
    static_assert(TxChunkBytes >= 16U, "zephyr_uart TxChunkBytes must be at least 16");
    static_assert(DmaThreadStackBytes >= 512U, "zephyr_uart DmaThreadStackBytes must be at least 512");

public:
    using size_type = castle::size_type;

    static CASTLE_CONSTEXPR int32_t default_rx_timeout_us = 10000;

    zephyr_uart() CASTLE_NOEXCEPT
    {
        ring_buf_init(&isr_ring_, static_cast<uint32_t>(sizeof(isr_storage_)), isr_storage_);
        ring_buf_init(&rx_ring_, static_cast<uint32_t>(sizeof(rx_storage_)), rx_storage_);
        static_cast<void>(k_sem_init(&dma_sem_, 0U, 1U));
        static_cast<void>(k_sem_init(&rx_sem_, 0U, 1U));
        static_cast<void>(k_sem_init(&tx_sem_, 0U, 1U));
        static_cast<void>(k_mutex_init(&ring_mutex_));
    }

    zephyr_uart(zephyr_uart CASTLE_CONST&) CASTLE_DELETE;
    zephyr_uart& operator=(zephyr_uart CASTLE_CONST&) CASTLE_DELETE;
    zephyr_uart(zephyr_uart&&) CASTLE_DELETE;
    zephyr_uart& operator=(zephyr_uart&&) CASTLE_DELETE;

    ~zephyr_uart()
    {
        static_cast<void>(close());
    }

    castle::status open(CASTLE_CONST struct device* dev,
                        uart_config CASTLE_CONST& config,
                        int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        clear_error(system_error);
        if ((dev == nullptr) || (config.baud_rate == 0U))
        {
            return castle::status::invalid_config;
        }
        if (open_.load(castle::memory_order_acquire))
        {
            return castle::status::invalid_state;
        }
        if (!device_is_ready(dev))
        {
            set_error(system_error, ENODEV);
            return castle::status::not_configured;
        }

        dev_ = dev;
        const castle::status configured = apply_line_config(config, system_error);
        if ((configured != castle::status::ok) && (configured != castle::status::unsupported))
        {
            dev_ = nullptr;
            return configured;
        }

        reset_queues();
        dma_stop_.store(false, castle::memory_order_release);
        rx_restart_needed_.store(false, castle::memory_order_release);
        next_buf_b_ = true;

        const castle::status rx_started = start_rx_backend(system_error);
        if (rx_started != castle::status::ok)
        {
            dev_ = nullptr;
            return rx_started;
        }

        if (!using_irq_.load(castle::memory_order_acquire))
        {
            dma_tid_ = k_thread_create(&dma_thread_,
                                       dma_stack_,
                                       DmaThreadStackBytes,
                                       &zephyr_uart::dma_thread_entry,
                                       this,
                                       nullptr,
                                       nullptr,
                                       CASTLE_ZEPHYR_UART_DMA_PRIORITY,
                                       0U,
                                       K_NO_WAIT);
            if (dma_tid_ == nullptr)
            {
                stop_rx_backend();
                dev_ = nullptr;
                return castle::status::system_call_error;
            }
#if defined(CONFIG_THREAD_NAME)
            static_cast<void>(k_thread_name_set(dma_tid_, "gnss_dma"));
#endif
        }

        config_ = config;
        open_.store(true, castle::memory_order_release);
        return castle::status::ok;
    }

    castle::status configure(uart_config CASTLE_CONST& config,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        clear_error(system_error);
        if (!open_.load(castle::memory_order_acquire) || (dev_ == nullptr))
        {
            return castle::status::not_configured;
        }
        if (config.baud_rate == 0U)
        {
            return castle::status::invalid_config;
        }

        stop_rx_backend();
        const castle::status applied = apply_line_config(config, system_error);
        if (applied != castle::status::ok)
        {
            static_cast<void>(start_rx_backend(nullptr));
            return applied;
        }
        reset_queues();
        const castle::status restarted = start_rx_backend(system_error);
        if (restarted == castle::status::ok)
        {
            config_ = config;
        }
        return restarted;
    }

    castle::status close(int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        clear_error(system_error);
        if (!open_.exchange(false, castle::memory_order_acq_rel))
        {
            return castle::status::ok;
        }
        stop_rx_backend();
        stop_dma_thread();
        k_sem_give(&rx_sem_);
        dev_ = nullptr;
        return castle::status::ok;
    }

    CASTLE_NODISCARD bool is_open() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return open_.load(castle::memory_order_acquire);
    }

    CASTLE_NODISCARD CASTLE_CONST struct device* native_device() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return dev_;
    }

    CASTLE_NODISCARD uart_config CASTLE_CONST& configuration() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return config_;
    }

    castle::status wait_readable(int32_t timeout_ms) CASTLE_NOEXCEPT
    {
        if (!is_open())
        {
            return castle::status::not_configured;
        }
        if (!ring_empty())
        {
            return castle::status::ok;
        }
        const k_timeout_t timeout = (timeout_ms < 0) ? K_FOREVER : K_MSEC(timeout_ms);
        const int rc = k_sem_take(&rx_sem_, timeout);
        if (!is_open())
        {
            return castle::status::not_configured;
        }
        if ((rc == 0) || !ring_empty())
        {
            return castle::status::ok;
        }
        return castle::status::time_out;
    }

    void wake_reader() CASTLE_NOEXCEPT
    {
        k_sem_give(&rx_sem_);
    }

    castle::status read_some(void* buffer,
                             size_type capacity,
                             size_type& bytes_read,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        clear_error(system_error);
        bytes_read = 0U;
        if (!is_open())
        {
            return castle::status::not_configured;
        }
        if ((buffer == nullptr) && (capacity != 0U))
        {
            return castle::status::invalid_argument;
        }
        if (capacity == 0U)
        {
            return castle::status::ok;
        }
        const unsigned int key = irq_lock();
        const uint32_t got = ring_buf_get(&rx_ring_, static_cast<uint8_t*>(buffer), static_cast<uint32_t>(capacity));
        irq_unlock(key);
        bytes_read = static_cast<size_type>(got);
        return (got == 0U) ? castle::status::empty : castle::status::ok;
    }

    castle::status write_all(CASTLE_CONST void* buffer,
                             size_type size,
                             int32_t timeout_ms,
                             size_type& bytes_written,
                             int* system_error = nullptr) CASTLE_NOEXCEPT
    {
        clear_error(system_error);
        bytes_written = 0U;
        if (!is_open() || (dev_ == nullptr))
        {
            return castle::status::not_configured;
        }
        if ((buffer == nullptr) && (size != 0U))
        {
            return castle::status::invalid_argument;
        }
        if (size == 0U)
        {
            return castle::status::ok;
        }

        CASTLE_CONST uint8_t* cursor = static_cast<CASTLE_CONST uint8_t*>(buffer);
#if defined(CONFIG_UART_ASYNC_API)
        if (using_async_.load(castle::memory_order_acquire))
        {
            const int64_t deadline_ms = k_uptime_get() + ((timeout_ms > 0) ? timeout_ms : 200);
            while (bytes_written < size)
            {
                const size_type remaining = size - bytes_written;
                const size_type chunk = (remaining < TxChunkBytes) ? remaining : TxChunkBytes;
                memcpy(tx_buffer_, cursor + bytes_written, chunk);
                k_sem_reset(&tx_sem_);
                tx_aborted_.store(false, castle::memory_order_release);

                const int64_t left_ms = deadline_ms - k_uptime_get();
                if (left_ms <= 0)
                {
                    return castle::status::time_out;
                }
                const int rc = uart_tx(dev_, tx_buffer_, chunk, static_cast<int32_t>(left_ms * 1000));
                if ((rc == -ENOSYS) || (rc == -ENOTSUP))
                {
                    break;
                }
                if (rc != 0)
                {
                    set_error(system_error, -rc);
                    return (rc == -EBUSY) ? castle::status::full : castle::status::system_call_error;
                }
                if (k_sem_take(&tx_sem_, K_MSEC(left_ms + 20)) != 0)
                {
                    static_cast<void>(uart_tx_abort(dev_));
                    return castle::status::time_out;
                }
                if (tx_aborted_.load(castle::memory_order_acquire))
                {
                    return castle::status::time_out;
                }
                bytes_written += chunk;
            }
            if (bytes_written == size)
            {
                return castle::status::ok;
            }
        }
#else
        static_cast<void>(timeout_ms);
#endif
        while (bytes_written < size)
        {
            uart_poll_out(dev_, cursor[bytes_written]);
            ++bytes_written;
        }
        return castle::status::ok;
    }

    castle::status flush_input() CASTLE_NOEXCEPT
    {
        reset_queues();
        return castle::status::ok;
    }

    uint32_t dropped_bytes() CASTLE_CONST CASTLE_NOEXCEPT
    {
        return dropped_.load(castle::memory_order_relaxed);
    }

private:
    static void clear_error(int* system_error) CASTLE_NOEXCEPT
    {
        if (system_error != nullptr)
        {
            *system_error = 0;
        }
    }

    static void set_error(int* system_error, int code) CASTLE_NOEXCEPT
    {
        if (system_error != nullptr)
        {
            *system_error = code;
        }
    }

    bool ring_empty() CASTLE_NOEXCEPT
    {
        const unsigned int key = irq_lock();
        const bool empty = ring_buf_is_empty(&rx_ring_);
        irq_unlock(key);
        return empty;
    }

    void reset_queues() CASTLE_NOEXCEPT
    {
        const unsigned int key = irq_lock();
        ring_buf_reset(&isr_ring_);
        ring_buf_reset(&rx_ring_);
        irq_unlock(key);
        k_sem_reset(&rx_sem_);
    }

    castle::status apply_line_config(uart_config CASTLE_CONST& config, int* system_error) CASTLE_NOEXCEPT
    {
#if defined(CONFIG_UART_USE_RUNTIME_CONFIGURE)
        struct ::uart_config native{};
        native.baudrate = config.baud_rate;
        native.parity = UART_CFG_PARITY_NONE;
        switch (config.parity_mode)
        {
            case parity::none: { native.parity = UART_CFG_PARITY_NONE; break; }
            case parity::odd: { native.parity = UART_CFG_PARITY_ODD; break; }
            case parity::even: { native.parity = UART_CFG_PARITY_EVEN; break; }
            case parity::mark: { native.parity = UART_CFG_PARITY_MARK; break; }
            case parity::space: { native.parity = UART_CFG_PARITY_SPACE; break; }
        }
        native.stop_bits = (config.stop == stop_bits::two) ? UART_CFG_STOP_BITS_2 : UART_CFG_STOP_BITS_1;
        switch (config.data)
        {
            case data_bits::five: { native.data_bits = UART_CFG_DATA_BITS_5; break; }
            case data_bits::six: { native.data_bits = UART_CFG_DATA_BITS_6; break; }
            case data_bits::seven: { native.data_bits = UART_CFG_DATA_BITS_7; break; }
            case data_bits::eight: { native.data_bits = UART_CFG_DATA_BITS_8; break; }
        }
        native.flow_ctrl = (config.flow == flow_control::hardware) ? UART_CFG_FLOW_CTRL_RTS_CTS
                                                                   : UART_CFG_FLOW_CTRL_NONE;

        struct ::uart_config current{};
        if ((uart_config_get(dev_, &current) == 0)
            && (current.baudrate == native.baudrate)
            && (current.parity == native.parity)
            && (current.stop_bits == native.stop_bits)
            && (current.data_bits == native.data_bits)
            && (current.flow_ctrl == native.flow_ctrl))
        {
            return castle::status::ok;
        }

        const int rc = uart_configure(dev_, &native);
        if ((rc == -ENOSYS) || (rc == -ENOTSUP))
        {
            set_error(system_error, -rc);
            return castle::status::unsupported;
        }
        if (rc != 0)
        {
            set_error(system_error, -rc);
            return castle::status::system_call_error;
        }

        struct ::uart_config readback{};
        if ((uart_config_get(dev_, &readback) == 0) && (readback.baudrate != config.baud_rate))
        {
            return castle::status::unsupported;
        }
        return castle::status::ok;
#else
        static_cast<void>(config);
        static_cast<void>(system_error);
        return castle::status::unsupported;
#endif
    }

    castle::status start_rx_backend(int* system_error) CASTLE_NOEXCEPT
    {
        using_async_.store(false, castle::memory_order_release);
        using_irq_.store(false, castle::memory_order_release);
        next_buf_b_ = true;

#if defined(CONFIG_UART_ASYNC_API)
        const int cb_rc = uart_callback_set(dev_, &zephyr_uart::async_callback, this);
        if (cb_rc == 0)
        {
            const int rx_rc = uart_rx_enable(dev_, dma_buf_a_, DmaBufferBytes, default_rx_timeout_us);
            if (rx_rc == 0)
            {
                using_async_.store(true, castle::memory_order_release);
                return castle::status::ok;
            }
            if ((rx_rc != -ENOSYS) && (rx_rc != -ENOTSUP))
            {
                set_error(system_error, -rx_rc);
                return castle::status::system_call_error;
            }
        }
        else if ((cb_rc != -ENOSYS) && (cb_rc != -ENOTSUP))
        {
            set_error(system_error, -cb_rc);
            return castle::status::system_call_error;
        }
#endif

#if defined(CONFIG_UART_INTERRUPT_DRIVEN)
        uart_irq_rx_disable(dev_);
        const int irq_rc = uart_irq_callback_user_data_set(dev_, &zephyr_uart::irq_callback, this);
        if (irq_rc == 0)
        {
            static_cast<void>(uart_err_check(dev_));
            uint8_t discard = 0U;
            for (uint32_t flushed = 0U; (flushed < 64U) && (uart_fifo_read(dev_, &discard, 1) > 0); ++flushed)
            {
            }
            using_irq_.store(true, castle::memory_order_release);
            uart_irq_rx_enable(dev_);
            return castle::status::ok;
        }
        if ((irq_rc != -ENOSYS) && (irq_rc != -ENOTSUP))
        {
            set_error(system_error, -irq_rc);
            return castle::status::system_call_error;
        }
#endif
        static_cast<void>(system_error);
        return castle::status::ok;
    }

    void stop_rx_backend() CASTLE_NOEXCEPT
    {
        if (dev_ == nullptr)
        {
            return;
        }
#if defined(CONFIG_UART_ASYNC_API)
        if (using_async_.exchange(false, castle::memory_order_acq_rel))
        {
            static_cast<void>(uart_rx_disable(dev_));
        }
#endif
#if defined(CONFIG_UART_INTERRUPT_DRIVEN)
        if (using_irq_.exchange(false, castle::memory_order_acq_rel))
        {
            uart_irq_rx_disable(dev_);
        }
#endif
    }

    void stop_dma_thread() CASTLE_NOEXCEPT
    {
        if (dma_tid_ == nullptr)
        {
            return;
        }
        dma_stop_.store(true, castle::memory_order_release);
        k_sem_give(&dma_sem_);
        static_cast<void>(k_thread_join(&dma_thread_, K_FOREVER));
        dma_tid_ = nullptr;
    }

    void stage_from_isr(CASTLE_CONST uint8_t* data, uint32_t len) CASTLE_NOEXCEPT
    {
        if (len == 0U)
        {
            return;
        }
        const unsigned int key = irq_lock();
        const uint32_t written = ring_buf_put(&isr_ring_, data, len);
        irq_unlock(key);
        if (written < len)
        {
            dropped_.fetch_add(len - written, castle::memory_order_relaxed);
        }
        if (written != 0U)
        {
            k_sem_give(&dma_sem_);
        }
    }

#if defined(CONFIG_UART_ASYNC_API)
    static void async_callback(CASTLE_CONST struct device* dev,
                               struct uart_event* evt,
                               void* user_data) CASTLE_NOEXCEPT
    {
        zephyr_uart* self = static_cast<zephyr_uart*>(user_data);
        if ((self == nullptr) || (evt == nullptr))
        {
            return;
        }
        switch (evt->type)
        {
            case UART_RX_RDY:
            {
                if (evt->data.rx.len > 0U)
                {
                    self->stage_from_isr(&evt->data.rx.buf[evt->data.rx.offset],
                                         static_cast<uint32_t>(evt->data.rx.len));
                }
                break;
            }
            case UART_RX_BUF_REQUEST:
            {
                uint8_t* next = self->next_buf_b_ ? self->dma_buf_b_ : self->dma_buf_a_;
                self->next_buf_b_ = !self->next_buf_b_;
                static_cast<void>(uart_rx_buf_rsp(dev, next, DmaBufferBytes));
                break;
            }
            case UART_RX_BUF_RELEASED:
            {
                break;
            }
            case UART_RX_STOPPED:
            case UART_RX_DISABLED:
            {
                if (!self->dma_stop_.load(castle::memory_order_acquire)
                    && self->using_async_.load(castle::memory_order_acquire))
                {
                    self->rx_restart_needed_.store(true, castle::memory_order_release);
                    k_sem_give(&self->dma_sem_);
                }
                break;
            }
            case UART_TX_DONE:
            {
                k_sem_give(&self->tx_sem_);
                break;
            }
            case UART_TX_ABORTED:
            {
                self->tx_aborted_.store(true, castle::memory_order_release);
                k_sem_give(&self->tx_sem_);
                break;
            }
            default:
            {
                break;
            }
        }
    }
#endif

#if defined(CONFIG_UART_INTERRUPT_DRIVEN)
    static void irq_callback(CASTLE_CONST struct device* dev, void* user_data) CASTLE_NOEXCEPT
    {
        zephyr_uart* self = static_cast<zephyr_uart*>(user_data);
        if (self == nullptr)
        {
            return;
        }
        uint8_t chunk[64U];
        uart_irq_update(dev);
        while (uart_irq_rx_ready(dev))
        {
            const int got = uart_fifo_read(dev, chunk, static_cast<int>(sizeof(chunk)));
            if (got <= 0)
            {
                break;
            }
            self->push_to_rx_ring(chunk, static_cast<uint32_t>(got));
        }
    }
#endif

    static void dma_thread_entry(void* arg1, void* arg2, void* arg3) CASTLE_NOEXCEPT
    {
        static_cast<void>(arg2);
        static_cast<void>(arg3);
        zephyr_uart* self = static_cast<zephyr_uart*>(arg1);
        self->dma_feeder_loop();
    }

    void dma_feeder_loop() CASTLE_NOEXCEPT
    {
        uint8_t transfer[DmaBufferBytes];
        while (!dma_stop_.load(castle::memory_order_acquire))
        {
            const bool poll_mode = !using_async_.load(castle::memory_order_acquire)
                                && !using_irq_.load(castle::memory_order_acquire);
            static_cast<void>(k_sem_take(&dma_sem_, poll_mode ? K_MSEC(5) : K_MSEC(50)));
            if (dma_stop_.load(castle::memory_order_acquire))
            {
                break;
            }

            if (poll_mode && (dev_ != nullptr)
                && !using_async_.load(castle::memory_order_acquire)
                && !using_irq_.load(castle::memory_order_acquire))
            {
                uint32_t count = 0U;
                unsigned char ch = 0U;
                while ((count < sizeof(transfer)) && (uart_poll_in(dev_, &ch) == 0))
                {
                    transfer[count] = ch;
                    ++count;
                }
                if (count != 0U)
                {
                    push_to_rx_ring(transfer, count);
                }
            }

            while (true)
            {
                const unsigned int key = irq_lock();
                const uint32_t staged = ring_buf_get(&isr_ring_, transfer, static_cast<uint32_t>(sizeof(transfer)));
                irq_unlock(key);
                if (staged == 0U)
                {
                    break;
                }
                push_to_rx_ring(transfer, staged);
            }

#if defined(CONFIG_UART_ASYNC_API)
            if (rx_restart_needed_.exchange(false, castle::memory_order_acq_rel)
                && using_async_.load(castle::memory_order_acquire)
                && (dev_ != nullptr) && !dma_stop_.load(castle::memory_order_acquire))
            {
                next_buf_b_ = true;
                if (uart_rx_enable(dev_, dma_buf_a_, DmaBufferBytes, default_rx_timeout_us) != 0)
                {
                    rx_restart_needed_.store(true, castle::memory_order_release);
                }
            }
#endif
        }
    }

    void push_to_rx_ring(CASTLE_CONST uint8_t* data, uint32_t count) CASTLE_NOEXCEPT
    {
        const unsigned int key = irq_lock();
        const uint32_t written = ring_buf_put(&rx_ring_, data, count);
        irq_unlock(key);
        if (written < count)
        {
            dropped_.fetch_add(count - written, castle::memory_order_relaxed);
        }
        if (written != 0U)
        {
            k_sem_give(&rx_sem_);
        }
    }

    CASTLE_CONST struct device* dev_ = nullptr;
    uart_config config_{};

    alignas(4) uint8_t dma_buf_a_[DmaBufferBytes]{};
    alignas(4) uint8_t dma_buf_b_[DmaBufferBytes]{};
    alignas(4) uint8_t tx_buffer_[TxChunkBytes]{};
    uint8_t isr_storage_[RingBytes]{};
    uint8_t rx_storage_[RingBytes]{};
    struct ring_buf isr_ring_{};
    struct ring_buf rx_ring_{};
    struct k_mutex ring_mutex_{};
    struct k_sem dma_sem_{};
    struct k_sem rx_sem_{};
    struct k_sem tx_sem_{};

    struct k_thread dma_thread_{};
    k_tid_t dma_tid_ = nullptr;
    alignas(Z_KERNEL_STACK_OBJ_ALIGN)
        struct z_thread_stack_element dma_stack_[K_KERNEL_STACK_LEN(DmaThreadStackBytes)]{};

    bool next_buf_b_ = true;
    castle::atomic<bool> using_async_{false};
    castle::atomic<bool> using_irq_{false};
    castle::atomic<bool> open_{false};
    castle::atomic<bool> dma_stop_{false};
    castle::atomic<bool> rx_restart_needed_{false};
    castle::atomic<bool> tx_aborted_{false};
    castle::atomic<uint32_t> dropped_{0U};
};

#endif // CASTLE_USING_ZEPHYR

} // namespace uart
} // namespace io
} // namespace castle

#endif // CASTLE_EXT_IO_UART_ZEPHYR_UART_HPP

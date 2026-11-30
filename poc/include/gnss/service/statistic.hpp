/**
 * @file statistic.hpp
 * @brief Runtime service-layer telemetry: CPU load, stack/heap memory, PVT jitter, and resource top-k.
 *
 * Can be enabled or disabled dynamically at run time (`enable()` / `disable()`), mirroring raw
 * recording under `gnss_hal`. Runs on two isolated background threads so neither `main()` nor any
 * receiver / tick / consumer thread is impacted:
 *   1. `feature<statistic, 16U>` thread: consumes per-port `location` (`received_at` arrival jitter
 *      via one `castle::dsa::t_digest<float, 64U>` per UART port) and `hal_status`, folds atomic
 *      request deltas into `castle::dsa::top_k<data::resource_id, 8U>`, and formats periodic reports.
 *   2. Dedicated `perf_monitor_` (`castle::perf::basic_perf_monitor`) thread (`gnss_perf_mon`):
 *      samples per-core and per-thread CPU utilisation plus per-thread stack high-water mark and
 *      heap usage on Embedded Linux and Zephyr RTOS, publishing results through lock-free
 *      `data_slot`s.
 */
#ifndef GNSS_SERVICE_STATISTIC_HPP
#define GNSS_SERVICE_STATISTIC_HPP

#include "gnss/config/service_config.hpp"
#include "gnss/service/feature.hpp"

#include "castle/dsa/array.hpp"
#include "castle/dsa/t_digest.hpp"
#include "castle/dsa/top_k.hpp"
#include "castle/dsa/vector.hpp"
#include "castle/sync/atomic.hpp"
#include "castle/utility/string_builder.hpp"
#include "castle_ext/data/data_slot.hpp"
#include "castle_ext/perf/perf.hpp"

#include <stdint.h>

namespace gnss
{
namespace service
{

namespace statistic_types
{

static constexpr castle::size_type max_threads = castle::perf::default_max_threads;
static constexpr castle::size_type max_cores = castle::perf::default_max_cores;
static constexpr castle::size_type jitter_capacity = 64U;
static constexpr castle::size_type top_k_capacity = 8U;
static constexpr castle::size_type top_reported = 3U;

using thread_cpu_stat = castle::perf::basic_thread_cpu_stat<>;
using cpu_summary = castle::perf::basic_cpu_summary<max_threads, max_cores>;
using thread_stack_stat = castle::perf::basic_thread_stack_stat<>;
using heap_stat = castle::perf::heap_stat;
using memory_summary = castle::perf::basic_memory_summary<max_threads>;

struct pvt_jitter_stat
{
    port_index port = control_port;
    uint32_t samples = 0U;
    gnss::milliseconds expected_period{0};
    float min_ms = 0.0F;
    float max_ms = 0.0F;
    float mean_ms = 0.0F;
    float cep50_ms = 0.0F;
    float cep68_ms = 0.0F;
    float cep95_ms = 0.0F;
    float cep99_ms = 0.0F;
    float within_10ms = 0.0F;   /**< Fraction [0..1] of PVT intervals within +/- 10 ms. */
    float within_25ms = 0.0F;   /**< Fraction [0..1] of PVT intervals within +/- 25 ms (u-blox 95% KPI). */
    float within_35ms = 0.0F;   /**< Fraction [0..1] of PVT intervals within +/- 35 ms. */
};

struct resource_usage
{
    data::resource_id id = data::resource_id::store_location;
    uint32_t count = 0U;
    uint32_t guaranteed = 0U;
};

struct report
{
    gnss::milliseconds stamp{0};
    bool enabled = false;
    cpu_summary cpu{};
    memory_summary memory{};
    pvt_jitter_stat jitter{};                                     /**< Control-port (port 0) summary. */
    castle::dsa::array<pvt_jitter_stat, max_ports> port_jitter{}; /**< Per-UART-port jitter summaries. */
    uint64_t total_requests = 0U;
    castle::dsa::vector<resource_usage, top_reported> top_resources{};
};

} // namespace statistic_types

class statistic final : public feature<statistic, 16U>
{
    friend class feature<statistic, 16U>;

public:
    static constexpr castle::size_type max_threads = statistic_types::max_threads;
    static constexpr castle::size_type max_cores = statistic_types::max_cores;
    static constexpr castle::size_type jitter_capacity = statistic_types::jitter_capacity;
    static constexpr castle::size_type top_k_capacity = statistic_types::top_k_capacity;
    static constexpr castle::size_type top_reported = statistic_types::top_reported;

    using thread_cpu_stat = statistic_types::thread_cpu_stat;
    using cpu_summary = statistic_types::cpu_summary;
    using thread_stack_stat = statistic_types::thread_stack_stat;
    using heap_stat = statistic_types::heap_stat;
    using memory_summary = statistic_types::memory_summary;
    using pvt_jitter_stat = statistic_types::pvt_jitter_stat;
    using resource_usage = statistic_types::resource_usage;
    using report = statistic_types::report;

    statistic(const config::statistic_config& config, data::store& store) noexcept;

    castle::status init() noexcept;
    void update(gnss::milliseconds delta) noexcept;

    /** @brief Dynamically enables telemetry collection and periodic reporting (any thread). */
    castle::status enable() noexcept;

    /** @brief Dynamically disables telemetry collection and periodic reporting (any thread). */
    castle::status disable() noexcept;

    /** @brief Clears accumulated jitter digest, top-k counters, and CPU baselines (any thread). */
    castle::status reset() noexcept;

    bool enabled() const noexcept;

    /** @brief Wait-free zero-copy snapshot of the most recent telemetry report. */
    castle_ext::data::snapshot<report> latest_report() const noexcept;

private:
    using perf_monitor_type = castle::perf::basic_perf_monitor<max_threads, max_cores>;
    using digest_type = castle::dsa::t_digest<float, jitter_capacity>;
    using top_k_type = castle::dsa::top_k<data::resource_id, top_k_capacity>;

    struct port_jitter_state
    {
        digest_type digest{};
        uint32_t last_generation = 0U;
        uint32_t last_open_count = 0U;
        gnss::milliseconds prev_rx{0};
        data::tow_milliseconds prev_itow{0U};
        gnss::milliseconds auto_period{100};
        bool has_prev = false;
    };

    void on_updates(const update_set& changes) noexcept;
    void on_suspend() noexcept;
    void on_resume() noexcept;
    void on_shutdown() noexcept;

    void handle_enable() noexcept;
    void handle_disable() noexcept;
    void handle_reset() noexcept;
    void record_pvt_sample(port_index port_idx) noexcept;
    pvt_jitter_stat summarize_port_jitter(port_index port_idx) noexcept;
    void harvest_resource_requests() noexcept;
    void emit_report() noexcept;
    void reset_feature_session() noexcept;
    void clear_prev_pvt() noexcept;

    const config::statistic_config& config_;

    // Dedicated CPU/memory sampling monitor (`gnss_perf_mon`) + lock-free report slot.
    perf_monitor_type perf_monitor_{};
    castle_ext::data::data_slot<report, 2U> report_slot_{};

    // Feature-thread state (kept off the feature stack for small RTOS stacks).
    castle::dsa::array<port_jitter_state, max_ports> pvt_ports_{};
    top_k_type resources_{};
    castle::dsa::array<uint32_t, data::resource_count> last_request_counts_{};
    report report_scratch_{};
    castle::string_builder<480U> report_line_{};
    uint32_t last_mode_generation_ = 0U;

    // Cross-thread / tick-thread state.
    castle::atomic<bool> enabled_{false};
    castle::atomic<bool> report_posted_{false};
    gnss::milliseconds cpu_elapsed_{0};
    gnss::milliseconds report_elapsed_{0};
};

} // namespace service
} // namespace gnss

#endif // GNSS_SERVICE_STATISTIC_HPP

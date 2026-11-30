#include "gnss/service/statistic.hpp"

#include "gnss/common/log.hpp"

#include "castle/dsa/array_view.hpp"
#include "castle/math/abs.hpp"
#include "castle/utility/string_builder.hpp"

namespace gnss
{
namespace service
{

namespace
{

constexpr const char* tag = "statistic";

} // namespace

statistic::statistic(const config::statistic_config& config, data::store& store) noexcept
    : feature(store, tag)
    , config_(config)
{
}

castle::status statistic::init() noexcept
{
    if (!perf_monitor_.initialized())
    {
        log::error(tag, "CPU/memory monitor thread failed to start");
        return castle::status::system_call_error;
    }
    perf_monitor_.set_thread_name("gnss_perf_mon");

    if (config_.expected_pvt_period.count() > 0)
    {
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            pvt_ports_[idx].auto_period = config_.expected_pvt_period;
        }
    }
    subscribe_all_ports<data::location>();
    subscribe_global<data::hal_status>();
    const castle::status attached = attach();
    if (attached != castle::status::ok)
    {
        return attached;
    }
    handler_type::set_thread_name("gnss_stat");

    if (config_.enabled_on_boot)
    {
        return enable();
    }
    log::info(tag, "ready (disabled; call statistic::enable() at runtime)");
    return castle::status::ok;
}

void statistic::update(gnss::milliseconds delta) noexcept
{
    if (!active() || !enabled_.load(castle::memory_order_acquire))
    {
        cpu_elapsed_ = gnss::milliseconds(0);
        report_elapsed_ = gnss::milliseconds(0);
        return;
    }

    if (config_.cpu_sample_period.count() > 0)
    {
        cpu_elapsed_ += delta;
        if (cpu_elapsed_ >= config_.cpu_sample_period)
        {
            cpu_elapsed_ = gnss::milliseconds(0);
            static_cast<void>(perf_monitor_.request_sample());
        }
    }

    if (config_.report_period.count() > 0)
    {
        report_elapsed_ += delta;
        if (report_elapsed_ >= config_.report_period)
        {
            report_elapsed_ = gnss::milliseconds(0);
            if (!report_posted_.exchange(true, castle::memory_order_acq_rel)
                && (post([this]() noexcept { emit_report(); }) != castle::status::ok))
            {
                report_posted_.store(false, castle::memory_order_release);
            }
        }
    }
}

castle::status statistic::enable() noexcept
{
    if (!active() && (this->power() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (enabled_.exchange(true, castle::memory_order_acq_rel))
    {
        return castle::status::ok;
    }
    static_cast<void>(perf_monitor_.request_reset_and_sample());
    return post([this]() noexcept { handle_enable(); });
}

castle::status statistic::disable() noexcept
{
    if (!active() && (this->power() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    if (!enabled_.exchange(false, castle::memory_order_acq_rel))
    {
        return castle::status::ok;
    }
    return post([this]() noexcept { handle_disable(); });
}

castle::status statistic::reset() noexcept
{
    if (!active() && (this->power() != core::power_state::suspended))
    {
        return castle::status::invalid_state;
    }
    static_cast<void>(perf_monitor_.request_reset());
    return post([this]() noexcept { handle_reset(); });
}

bool statistic::enabled() const noexcept
{
    return enabled_.load(castle::memory_order_acquire);
}

castle_ext::data::snapshot<statistic::report> statistic::latest_report() const noexcept
{
    store_.record_request(data::resource_id::statistic_query);
    return report_slot_.get_snapshot();
}

void statistic::on_updates(const update_set& changes) noexcept
{
    if (!enabled_.load(castle::memory_order_acquire))
    {
        return;
    }
    if (changes.contains<data::hal_status>())
    {
        const data::snapshot<data::hal_status> status = store_.get_snapshot_untracked<data::hal_status>();
        if (status->mode_generation != last_mode_generation_)
        {
            last_mode_generation_ = status->mode_generation;
            clear_prev_pvt();
        }
        for (port_index idx = 0U; idx < max_ports; ++idx)
        {
            const data::port_status& p = status->ports[idx];
            if (!p.open || (p.open_count != pvt_ports_[idx].last_open_count))
            {
                pvt_ports_[idx].last_open_count = p.open_count;
                pvt_ports_[idx].has_prev = false;
            }
        }
    }
    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        if (changes.contains<data::location>(idx))
        {
            record_pvt_sample(idx);
        }
    }
    harvest_resource_requests();
}

void statistic::on_suspend() noexcept
{
    clear_prev_pvt();
}

void statistic::on_resume() noexcept
{
    clear_prev_pvt();
    if (enabled_.load(castle::memory_order_acquire))
    {
        static_cast<void>(perf_monitor_.request_reset_and_sample());
    }
}

void statistic::on_shutdown() noexcept
{
    enabled_.store(false, castle::memory_order_release);
    static_cast<void>(perf_monitor_.shutdown());
}

void statistic::handle_enable() noexcept
{
    reset_feature_session();
    log::info(tag, "enabled (report ", config_.report_period.count(), " ms, cpu ",
              config_.cpu_sample_period.count(), " ms, expected PVT ", config_.expected_pvt_period.count(), " ms)");
}

void statistic::handle_disable() noexcept
{
    harvest_resource_requests();
    emit_report();
    log::info(tag, "disabled");
}

void statistic::handle_reset() noexcept
{
    reset_feature_session();
    log::info(tag, "counters and jitter digest reset");
}

void statistic::clear_prev_pvt() noexcept
{
    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        pvt_ports_[idx].has_prev = false;
    }
}

void statistic::reset_feature_session() noexcept
{
    resources_.clear();
    const data::snapshot<data::hal_status> hal = store_.get_snapshot_untracked<data::hal_status>();
    last_mode_generation_ = hal->mode_generation;
    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        port_jitter_state& state = pvt_ports_[idx];
        state.digest.clear();
        state.has_prev = false;
        state.last_open_count = hal->ports[idx].open_count;
        if (config_.expected_pvt_period.count() > 0)
        {
            state.auto_period = config_.expected_pvt_period;
        }
        const data::snapshot<data::location> pvt = store_.get_snapshot_untracked<data::location>(idx);
        state.last_generation = pvt.generation();
    }
    for (castle::size_type i = 0U; i < data::resource_count; ++i)
    {
        last_request_counts_[i] = store_.request_count(static_cast<data::resource_id>(i));
    }
}

void statistic::record_pvt_sample(port_index port_idx) noexcept
{
    if (port_idx >= max_ports)
    {
        return;
    }
    port_jitter_state& state = pvt_ports_[port_idx];
    const data::snapshot<data::location> pvt = store_.get_snapshot_untracked<data::location>(port_idx);
    const uint32_t gen = pvt.generation();
    if ((gen == 0U) || (gen == state.last_generation))
    {
        return;
    }
    const uint32_t gen_step = (state.last_generation == 0U) ? 1U : (gen - state.last_generation);
    state.last_generation = gen;

    const gnss::milliseconds rx = pvt->received_at;
    const data::tow_milliseconds itow = pvt->gps_time_of_week;
    if (!state.has_prev)
    {
        state.prev_rx = rx;
        state.prev_itow = itow;
        state.has_prev = true;
        return;
    }

    const int64_t interval_ms = (rx - state.prev_rx).count();
    state.prev_rx = rx;

    int64_t expected_ms = config_.expected_pvt_period.count();
    if (expected_ms <= 0)
    {
        if (itow.count() > state.prev_itow.count())
        {
            const uint32_t tow_span = itow.count() - state.prev_itow.count();
            const uint32_t single_epoch = (gen_step > 1U) ? (tow_span / gen_step) : tow_span;
            if ((single_epoch >= 20U) && (single_epoch <= 5000U))
            {
                state.auto_period = gnss::milliseconds(static_cast<int64_t>(single_epoch));
            }
        }
        expected_ms = state.auto_period.count();
    }
    state.prev_itow = itow;

    if (gen_step > 1U)
    {
        // Coalesced publications on this port between wake-ups span `gen_step` nominal epochs.
        expected_ms *= static_cast<int64_t>(gen_step);
    }

    if ((interval_ms < 0) || (expected_ms <= 0))
    {
        return;
    }
    const float jitter_ms = castle::math::abs(static_cast<float>(interval_ms - expected_ms));
    static_cast<void>(state.digest.add(jitter_ms));
}

statistic::pvt_jitter_stat statistic::summarize_port_jitter(port_index port_idx) noexcept
{
    pvt_jitter_stat out{};
    out.port = port_idx;
    if (port_idx >= max_ports)
    {
        return out;
    }
    port_jitter_state& state = pvt_ports_[port_idx];
    out.samples = state.digest.total();
    out.expected_period =
        (config_.expected_pvt_period.count() > 0) ? config_.expected_pvt_period : state.auto_period;
    if (!state.digest.empty())
    {
        out.min_ms = state.digest.min();
        out.max_ms = state.digest.max();
        out.mean_ms = state.digest.mean();
        out.cep50_ms = state.digest.quantile(0.50F);
        out.cep68_ms = state.digest.quantile(0.68F);
        out.cep95_ms = state.digest.quantile(0.95F);
        out.cep99_ms = state.digest.quantile(0.99F);
        out.within_10ms = state.digest.cdf(10.0F);
        out.within_25ms = state.digest.cdf(25.0F);
        out.within_35ms = state.digest.cdf(35.0F);
    }
    return out;
}

void statistic::harvest_resource_requests() noexcept
{
    for (castle::size_type i = 0U; i < data::resource_count; ++i)
    {
        const data::resource_id id = static_cast<data::resource_id>(i);
        const uint32_t current = store_.request_count(id);
        const uint32_t delta = current - last_request_counts_[i];
        last_request_counts_[i] = current;
        if (delta != 0U)
        {
            static_cast<void>(resources_.add(id, delta));
        }
    }
}

void statistic::emit_report() noexcept
{
    report_posted_.store(false, castle::memory_order_release);
    harvest_resource_requests();

    report& snap = report_scratch_;
    snap.stamp = monotonic_now();
    snap.enabled = enabled_.load(castle::memory_order_acquire);
    snap.cpu = *perf_monitor_.cpu_snapshot();
    snap.memory = *perf_monitor_.memory_snapshot();

    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        snap.port_jitter[idx] = summarize_port_jitter(idx);
    }
    snap.jitter = snap.port_jitter[control_port];

    snap.total_requests = resources_.total();
    snap.top_resources.clear();
    castle::dsa::array<top_k_type::entry_type, top_reported> heaviest{};
    const castle::size_type top_count =
        resources_.top(castle::dsa::array_view<top_k_type::entry_type>(heaviest.data(), top_reported));
    for (castle::size_type i = 0U; i < top_count; ++i)
    {
        resource_usage item{};
        item.id = heaviest[i].key;
        item.count = heaviest[i].count;
        item.guaranteed = heaviest[i].guaranteed();
        static_cast<void>(snap.top_resources.push_back(item));
    }

    static_cast<void>(report_slot_.publish(snap));

    // 1) CPU usage summary + active threads.
    castle::string_builder<480U>& line = report_line_;
    line.clear();
    line.append("cpu: cores=").append(snap.cpu.online_cores);
    line.append(" total=").append(static_cast<double>(snap.cpu.system_usage_percent), 2U).append('%');
    line.append(" threads=").append(snap.cpu.threads.size());
    for (castle::size_type i = 0U; (i < snap.cpu.threads.size()) && (i < 6U); ++i)
    {
        const thread_cpu_stat& thr = snap.cpu.threads[i];
        line.append(" | ").append(thr.name).append("(tid=").append(thr.thread_id);
        line.append(",prio=").append(static_cast<int32_t>(thr.priority));
        line.append(")=").append(static_cast<double>(thr.usage_percent), 2U).append('%');
    }
    log::info(tag, line);

    // 2) Memory usage summary: system heap + per-thread stack high-water marks.
    line.clear();
    line.append("mem: ");
    if (snap.memory.heap.available)
    {
        line.append("heap(alloc=");
        castle::perf::append_byte_size(line, snap.memory.heap.allocated_bytes);
        line.append(",free=");
        castle::perf::append_byte_size(line, snap.memory.heap.free_bytes);
        line.append(",max=");
        castle::perf::append_byte_size(line, snap.memory.heap.max_allocated_bytes);
        if (snap.memory.heap.rss_bytes != 0U)
        {
            line.append(",rss=");
            castle::perf::append_byte_size(line, snap.memory.heap.rss_bytes);
        }
        line.append(')');
    }
    else
    {
        line.append("heap(disabled)");
    }
    line.append(" stack_total=");
    castle::perf::append_byte_size(line, snap.memory.stack_used_bytes);
    line.append('/');
    castle::perf::append_byte_size(line, snap.memory.stack_total_bytes);
    for (castle::size_type i = 0U; (i < snap.memory.stacks.size()) && (i < 6U); ++i)
    {
        const thread_stack_stat& stk = snap.memory.stacks[i];
        line.append(" | ").append(stk.name).append('=');
        castle::perf::append_byte_size(line, stk.used_bytes);
        line.append('/');
        castle::perf::append_byte_size(line, stk.total_bytes);
        const uint32_t pct_precision = ((stk.usage_percent > 0.0F) && (stk.usage_percent < 1.0F)) ? 1U : 0U;
        line.append('(').append(static_cast<double>(stk.usage_percent), pct_precision).append("%)");
    }
    log::info(tag, line);

    // 3) Incoming PVT arrival jitter summary per UART port (t-digest quantiles + CDF thresholds).
    bool any_samples = false;
    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        if (snap.port_jitter[idx].samples != 0U)
        {
            any_samples = true;
            break;
        }
    }
    for (port_index idx = 0U; idx < max_ports; ++idx)
    {
        const pvt_jitter_stat& jstat = snap.port_jitter[idx];
        if ((jstat.samples == 0U) && (any_samples || (idx != control_port)))
        {
            continue;
        }
        line.clear();
        line.append("pvt_jitter: port=").append(jstat.port);
        line.append(" n=").append(jstat.samples);
        line.append(" period_ms=").append(jstat.expected_period.count());
        if (jstat.samples != 0U)
        {
            line.append(" cep50=").append(static_cast<double>(jstat.cep50_ms), 2U).append("ms");
            line.append(" cep68=").append(static_cast<double>(jstat.cep68_ms), 2U).append("ms");
            line.append(" cep95=").append(static_cast<double>(jstat.cep95_ms), 2U).append("ms");
            line.append(" cep99=").append(static_cast<double>(jstat.cep99_ms), 2U).append("ms");
            line.append(" max=").append(static_cast<double>(jstat.max_ms), 2U).append("ms");
            line.append(" cdf(<=10ms)=").append(static_cast<double>(jstat.within_10ms * 100.0F), 1U).append('%');
            line.append(" cdf(<=25ms)=").append(static_cast<double>(jstat.within_25ms * 100.0F), 1U).append('%');
            line.append(" cdf(<=35ms)=").append(static_cast<double>(jstat.within_35ms * 100.0F), 1U).append('%');
        }
        log::info(tag, line);
    }

    // 4) Top-3 most requested resources / APIs (Space-Saving top_k).
    line.clear();
    line.append("top_resources: total=").append(snap.total_requests);
    for (castle::size_type i = 0U; i < snap.top_resources.size(); ++i)
    {
        const resource_usage& res = snap.top_resources[i];
        line.append(" #").append(i + 1U).append('=').append(data::to_string(res.id));
        line.append('(').append(res.count).append(')');
    }
    log::info(tag, line);
}

} // namespace service
} // namespace gnss

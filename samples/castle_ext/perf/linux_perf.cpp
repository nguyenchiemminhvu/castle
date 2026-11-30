#include "sample_support.hpp"

#include "castle_ext/perf/linux_perf.hpp"

int main()
{
    using sampler_type = castle::perf::linux_sampler<16U, 8U>;
    sampler_type sampler;
    sampler_type::sample_type snap{};

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    CASTLE_SAMPLE_CHECK(castle::perf::linux_perf_available);
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());

    // First sample establishes CPU jiffy baselines and captures heap/stack metrics.
    CASTLE_SAMPLE_CHECK(sampler.sample(snap) == castle::status::ok);
    CASTLE_SAMPLE_CHECK(sampler.baseline_ready());
    CASTLE_SAMPLE_CHECK(snap.cpu.online_cores >= 1U);

    // Perform bounded work and sample CPU and memory independently.
    volatile uint64_t accumulator = 0U;
    for (uint32_t i = 0U; i < 50000U; ++i)
    {
        accumulator += i;
    }
    (void)accumulator;

    CASTLE_SAMPLE_CHECK(sampler.sample_cpu(snap.cpu) == castle::status::ok);
    CASTLE_SAMPLE_CHECK(snap.cpu.system_usage_percent >= 0.0F);
    CASTLE_SAMPLE_CHECK(snap.cpu.system_usage_percent <= 100.0F);

    CASTLE_SAMPLE_CHECK(sampler.sample_memory(snap.memory) == castle::status::ok);
    #if defined(__linux__)
    CASTLE_SAMPLE_CHECK(!snap.cpu.threads.empty());
    CASTLE_SAMPLE_CHECK(snap.memory.heap.rss_bytes > 0U);
    #endif

    sampler.reset();
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
#else
    CASTLE_SAMPLE_CHECK(!castle::perf::linux_perf_available);
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
    CASTLE_SAMPLE_CHECK(sampler.sample(snap) == castle::status::unsupported);
#endif

    return 0;
}

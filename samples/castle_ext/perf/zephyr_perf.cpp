#include "sample_support.hpp"

#include "castle_ext/perf/zephyr_perf.hpp"

int main()
{
    using sampler_type = castle::perf::zephyr_sampler<12U, 4U>;
    sampler_type sampler;
    sampler_type::sample_type snap{};

#if CASTLE_USING_ZEPHYR
    CASTLE_SAMPLE_CHECK(castle::perf::zephyr_perf_available);
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
    CASTLE_SAMPLE_CHECK(sampler.sample(snap) == castle::status::ok);
    CASTLE_SAMPLE_CHECK(sampler.baseline_ready());
    CASTLE_SAMPLE_CHECK(snap.cpu.online_cores >= 1U);
    CASTLE_SAMPLE_CHECK(sampler.sample_cpu(snap.cpu) == castle::status::ok);
    CASTLE_SAMPLE_CHECK(sampler.sample_memory(snap.memory) == castle::status::ok);
    sampler.reset();
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
#else
    CASTLE_SAMPLE_CHECK(!castle::perf::zephyr_perf_available);
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
    CASTLE_SAMPLE_CHECK(sampler.sample(snap) == castle::status::unsupported);
    CASTLE_SAMPLE_CHECK(sampler.sample_cpu(snap.cpu) == castle::status::unsupported);
    CASTLE_SAMPLE_CHECK(sampler.sample_memory(snap.memory) == castle::status::unsupported);
    sampler.reset();
    CASTLE_SAMPLE_CHECK(!sampler.baseline_ready());
#endif

    return 0;
}

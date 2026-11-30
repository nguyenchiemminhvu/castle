#include "sample_support.hpp"

#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/perf.hpp"

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <unistd.h>
#endif

int main()
{
    // Synchronous polling via the portable sampler alias.
    castle::perf::sampler sync_sampler;
    castle::perf::perf_sample snap{};

    if (castle::perf::perf_available)
    {
        CASTLE_SAMPLE_CHECK(sync_sampler.sample(snap) == castle::status::ok);
        CASTLE_SAMPLE_CHECK(sync_sampler.baseline_ready());
        CASTLE_SAMPLE_CHECK(snap.cpu.online_cores >= 1U);

        castle::string_builder<32U> rss_label;
        castle::perf::append_byte_size(rss_label, snap.memory.heap.rss_bytes);
        CASTLE_SAMPLE_CHECK(!rss_label.empty());
    }
    else
    {
        CASTLE_SAMPLE_CHECK(sync_sampler.sample(snap) == castle::status::unsupported);
    }

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
    // Asynchronous background monitoring with wait-free snapshots.
    castle::perf::perf_monitor monitor;
    CASTLE_SAMPLE_CHECK(monitor.initialized());
    monitor.set_thread_name("app_perf");
    CASTLE_SAMPLE_CHECK(monitor.request_sample() == castle::status::ok);

    for (uint32_t attempt = 0U; attempt < 500U; ++attempt)
    {
        if (monitor.memory_snapshot().generation() >= 1U)
        {
            break;
        }
    #if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        (void)::usleep(1000U);
    #endif
    }

    CASTLE_SAMPLE_CHECK(monitor.cpu_snapshot().generation() >= 1U);
    CASTLE_SAMPLE_CHECK(monitor.memory_snapshot().generation() >= 1U);
    CASTLE_SAMPLE_CHECK(monitor.shutdown() == castle::status::ok);
#endif

    return 0;
}

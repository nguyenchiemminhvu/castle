#include "sample_support.hpp"

#include "castle_ext/perf/perf_monitor.hpp"

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <unistd.h>
#endif

int main()
{
#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
    castle::perf::basic_perf_monitor<12U, 8U> monitor;
    CASTLE_SAMPLE_CHECK(monitor.initialized());
    monitor.set_thread_name("perf_mon");

    // Initial snapshots are immediately valid with generation 0 before any sample completes.
    {
        const auto initial_cpu = monitor.cpu_snapshot();
        const auto initial_mem = monitor.memory_snapshot();
        CASTLE_SAMPLE_CHECK(static_cast<bool>(initial_cpu));
        CASTLE_SAMPLE_CHECK(static_cast<bool>(initial_mem));
        CASTLE_SAMPLE_CHECK(initial_cpu.generation() == 0U);
        CASTLE_SAMPLE_CHECK(initial_mem.generation() == 0U);
    }

    // Coalesced asynchronous sample requests never block the caller.
    CASTLE_SAMPLE_CHECK(monitor.request_sample() == castle::status::ok);
    CASTLE_SAMPLE_CHECK(monitor.request_sample() == castle::status::ok);

    for (uint32_t attempt = 0U; attempt < 500U; ++attempt)
    {
        if ((monitor.cpu_snapshot().generation() >= 1U)
            && (monitor.memory_snapshot().generation() >= 1U))
        {
            break;
        }
    #if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        (void)::usleep(1000U);
    #endif
    }

    const uint32_t first_gen = monitor.cpu_snapshot().generation();
    CASTLE_SAMPLE_CHECK(first_gen >= 1U);
    CASTLE_SAMPLE_CHECK(monitor.cpu_snapshot()->online_cores >= 1U);

    CASTLE_SAMPLE_CHECK(monitor.request_reset_and_sample() == castle::status::ok);
    for (uint32_t attempt = 0U; attempt < 500U; ++attempt)
    {
        if (monitor.cpu_snapshot().generation() > first_gen)
        {
            break;
        }
    #if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        (void)::usleep(1000U);
    #endif
    }
    CASTLE_SAMPLE_CHECK(monitor.cpu_snapshot().generation() > first_gen);

    CASTLE_SAMPLE_CHECK(monitor.shutdown() == castle::status::ok);
    CASTLE_SAMPLE_CHECK(!monitor.initialized());
#endif

    return 0;
}

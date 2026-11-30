#if defined(__linux__) && !defined(__ZEPHYR__)
    #if !defined(_GNU_SOURCE)
        #define _GNU_SOURCE 1
    #endif
    #if defined(CASTLE_USING_PTHREAD)
        #undef CASTLE_USING_PTHREAD
    #endif
    #define CASTLE_USING_PTHREAD 1
#endif

#include <gtest/gtest.h>

#include "castle/core/traits.hpp"
#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/perf.hpp"

#if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
    #include <unistd.h>
#endif

namespace
{

using namespace castle::perf;

TEST(PerfUmbrella, SelectsPlatformSamplerAndMonitorTypes)
{
#if CASTLE_USING_ZEPHYR
    static_assert(castle::is_same<sampler, zephyr_sampler<> >::value,
                  "sampler must alias zephyr_sampler<> on Zephyr");
    static_assert(castle::is_same<basic_sampler<8U, 4U, 12U>, zephyr_sampler<8U, 4U, 12U> >::value,
                  "basic_sampler must alias zephyr_sampler on Zephyr");
    EXPECT_EQ(perf_available, zephyr_perf_available);
#else
    static_assert(castle::is_same<sampler, linux_sampler<> >::value,
                  "sampler must alias linux_sampler<> on non-Zephyr targets");
    static_assert(castle::is_same<basic_sampler<8U, 4U, 12U>, linux_sampler<8U, 4U, 12U> >::value,
                  "basic_sampler must alias linux_sampler on non-Zephyr targets");
    EXPECT_EQ(perf_available, linux_perf_available);
#endif

    sampler sync_sampler;
    perf_sample snap{};
    if (perf_available)
    {
        ASSERT_EQ(sync_sampler.sample(snap), castle::status::ok);
        EXPECT_TRUE(sync_sampler.baseline_ready());
        EXPECT_GE(snap.cpu.online_cores, 1U);
    }
    else
    {
        EXPECT_EQ(sync_sampler.sample(snap), castle::status::unsupported);
    }

    castle::string_builder<32U> text;
    append_byte_size(text, snap.memory.heap.rss_bytes);
    EXPECT_FALSE(text.empty());
}

#if CASTLE_USING_PTHREAD || CASTLE_USING_ZEPHYR
TEST(PerfUmbrella, ReExportsPerfMonitorForAsynchronousSampling)
{
    perf_monitor monitor;
    ASSERT_TRUE(monitor.initialized());
    ASSERT_EQ(monitor.request_sample(), castle::status::ok);

    for (uint32_t attempt = 0U; attempt < 1000U; ++attempt)
    {
        if (monitor.cpu_snapshot().generation() >= 1U
            && monitor.memory_snapshot().generation() >= 1U)
        {
            break;
        }
    #if CASTLE_USING_POSIX_APIS && !CASTLE_USING_ZEPHYR
        (void)::usleep(1000U);
    #endif
    }

    EXPECT_GE(monitor.cpu_snapshot().generation(), 1U);
    EXPECT_GE(monitor.memory_snapshot().generation(), 1U);
    EXPECT_EQ(monitor.shutdown(), castle::status::ok);
}
#endif

} // namespace

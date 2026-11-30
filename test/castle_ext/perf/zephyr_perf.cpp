#include <gtest/gtest.h>

#include "castle_ext/perf/zephyr_perf.hpp"

namespace
{

using namespace castle::perf;

#if !CASTLE_USING_ZEPHYR

TEST(ZephyrPerfSampler, HostBuildClearsOutputsAndReportsUnsupported)
{
    EXPECT_FALSE(zephyr_perf_available);

    zephyr_sampler<4U, 2U, 12U> sampler;
    EXPECT_FALSE(sampler.baseline_ready());

    sampler.reset();
    EXPECT_FALSE(sampler.baseline_ready());

    basic_cpu_summary<4U, 2U, 12U> cpu{};
    cpu.online_cores = 2U;
    cpu.system_usage_percent = 55.0F;
    cpu.total_execution_units = 999U;
    cpu.core_usage_percent[0U] = 40.0F;
    ASSERT_EQ(cpu.threads.push_back(basic_thread_cpu_stat<12U>{}), castle::status::ok);

    basic_memory_summary<4U, 12U> mem{};
    mem.heap.available = true;
    mem.heap.allocated_bytes = 2048U;
    mem.stack_used_bytes = 512U;
    mem.stack_total_bytes = 2048U;
    ASSERT_EQ(mem.stacks.push_back(basic_thread_stack_stat<12U>{}), castle::status::ok);

    EXPECT_EQ(sampler.sample(cpu, mem), castle::status::unsupported);
    EXPECT_GT(cpu.sampled_at.count(), 0);
    EXPECT_EQ(cpu.online_cores, 0U);
    EXPECT_FLOAT_EQ(cpu.system_usage_percent, 0.0F);
    EXPECT_EQ(cpu.total_execution_units, 0U);
    EXPECT_FLOAT_EQ(cpu.core_usage_percent[0U], 0.0F);
    EXPECT_TRUE(cpu.threads.empty());
    EXPECT_GT(mem.sampled_at.count(), 0);
    EXPECT_FALSE(mem.heap.available);
    EXPECT_EQ(mem.heap.allocated_bytes, 0U);
    EXPECT_EQ(mem.stack_used_bytes, 0U);
    EXPECT_EQ(mem.stack_total_bytes, 0U);
    EXPECT_TRUE(mem.stacks.empty());

    basic_perf_sample<4U, 2U, 12U> combined{};
    combined.cpu.online_cores = 4U;
    combined.memory.heap.available = true;
    EXPECT_EQ(sampler.sample(combined), castle::status::unsupported);
    EXPECT_EQ(combined.cpu.online_cores, 0U);
    EXPECT_FALSE(combined.memory.heap.available);

    cpu.online_cores = 3U;
    EXPECT_EQ(sampler.sample_cpu(cpu), castle::status::unsupported);
    EXPECT_EQ(cpu.online_cores, 0U);
    EXPECT_GT(cpu.sampled_at.count(), 0);

    mem.heap.available = true;
    EXPECT_EQ(sampler.sample_memory(mem), castle::status::unsupported);
    EXPECT_FALSE(mem.heap.available);
    EXPECT_GT(mem.sampled_at.count(), 0);
    EXPECT_FALSE(sampler.baseline_ready());
}

#endif

} // namespace

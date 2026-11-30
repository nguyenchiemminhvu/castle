#include <gtest/gtest.h>

#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/types.hpp"

namespace
{

using namespace castle::perf;

castle::dsa::string<32U> format_bytes(uint64_t bytes)
{
    castle::string_builder<32U> builder;
    append_byte_size(builder, bytes);
    castle::dsa::string<32U> out{};
    static_cast<void>(out.assign(builder.view()));
    return out;
}

TEST(PerfTypes, DefaultConstantsAndAggregateInitializers)
{
    EXPECT_EQ(default_max_threads, 24U);
    EXPECT_EQ(default_max_cores, 16U);
    EXPECT_EQ(default_thread_name_capacity, 20U);

    thread_cpu_stat thr{};
    EXPECT_EQ(thr.thread_id, 0U);
    EXPECT_EQ(thr.priority, 0);
    EXPECT_EQ(thr.cpu_core, -1);
    EXPECT_TRUE(thr.name.empty());
    EXPECT_EQ(thr.execution_units, 0U);
    EXPECT_EQ(thr.window_units, 0U);
    EXPECT_FLOAT_EQ(thr.usage_percent, 0.0F);

    thread_stack_stat stk{};
    EXPECT_EQ(stk.thread_id, 0U);
    EXPECT_TRUE(stk.name.empty());
    EXPECT_EQ(stk.used_bytes, 0U);
    EXPECT_EQ(stk.total_bytes, 0U);
    EXPECT_EQ(stk.free_bytes, 0U);
    EXPECT_FLOAT_EQ(stk.usage_percent, 0.0F);

    heap_stat heap{};
    EXPECT_FALSE(heap.available);
    EXPECT_EQ(heap.allocated_bytes, 0U);
    EXPECT_EQ(heap.free_bytes, 0U);
    EXPECT_EQ(heap.max_allocated_bytes, 0U);
    EXPECT_EQ(heap.rss_bytes, 0U);
    EXPECT_EQ(heap.rss_peak_bytes, 0U);

    perf_sample sample{};
    EXPECT_EQ(sample.cpu.sampled_at.count(), 0);
    EXPECT_EQ(sample.cpu.online_cores, 0U);
    EXPECT_FLOAT_EQ(sample.cpu.system_usage_percent, 0.0F);
    EXPECT_EQ(sample.cpu.total_execution_units, 0U);
    EXPECT_EQ(sample.cpu.core_usage_percent.size(), default_max_cores);
    EXPECT_TRUE(sample.cpu.threads.empty());
    EXPECT_EQ(sample.cpu.threads.capacity(), default_max_threads);

    EXPECT_EQ(sample.memory.sampled_at.count(), 0);
    EXPECT_FALSE(sample.memory.heap.available);
    EXPECT_EQ(sample.memory.stack_used_bytes, 0U);
    EXPECT_EQ(sample.memory.stack_total_bytes, 0U);
    EXPECT_TRUE(sample.memory.stacks.empty());
    EXPECT_EQ(sample.memory.stacks.capacity(), default_max_threads);

    basic_perf_sample<3U, 2U, 8U> compact{};
    EXPECT_EQ(compact.cpu.core_usage_percent.size(), 2U);
    EXPECT_EQ(compact.cpu.threads.capacity(), 3U);
    EXPECT_EQ(compact.memory.stacks.capacity(), 3U);
    EXPECT_EQ(decltype(compact.cpu.threads)::static_capacity, 3U);
}

TEST(PerfTypes, AppendByteSizeFormatsBytesKibAndMibBranches)
{
    EXPECT_EQ(format_bytes(0ULL).view(), castle::dsa::string_view("0B"));
    EXPECT_EQ(format_bytes(1ULL).view(), castle::dsa::string_view("1B"));
    EXPECT_EQ(format_bytes(512ULL).view(), castle::dsa::string_view("512B"));
    EXPECT_EQ(format_bytes(1023ULL).view(), castle::dsa::string_view("1023B"));

    EXPECT_EQ(format_bytes(1024ULL).view(), castle::dsa::string_view("1KiB"));
    EXPECT_EQ(format_bytes(4096ULL).view(), castle::dsa::string_view("4KiB"));
    EXPECT_EQ(format_bytes(1536ULL).view(), castle::dsa::string_view("1.5KiB"));
    EXPECT_EQ(format_bytes(1025ULL).view(), castle::dsa::string_view("1.0KiB"));

    constexpr uint64_t one_mib = 1024ULL * 1024ULL;
    EXPECT_EQ(format_bytes(one_mib).view(), castle::dsa::string_view("1MiB"));
    EXPECT_EQ(format_bytes(3ULL * one_mib).view(), castle::dsa::string_view("3MiB"));
    EXPECT_EQ(format_bytes(one_mib + (one_mib / 2ULL)).view(), castle::dsa::string_view("1.5MiB"));
    EXPECT_EQ(format_bytes(one_mib + 1ULL).view(), castle::dsa::string_view("1.0MiB"));
}

TEST(PerfTypes, LookupPrevThreadAndMonotonicTimestamp)
{
    castle::dsa::vector<detail::prev_thread_entry, 4U> table{};
    bool found = true;
    EXPECT_EQ(detail::lookup_prev_thread(table, 10U, found), 0U);
    EXPECT_FALSE(found);

    ASSERT_EQ(table.push_back(detail::prev_thread_entry{10U, 100U}), castle::status::ok);
    ASSERT_EQ(table.push_back(detail::prev_thread_entry{20U, 250U}), castle::status::ok);

    EXPECT_EQ(detail::lookup_prev_thread(table, 10U, found), 100U);
    EXPECT_TRUE(found);

    found = false;
    EXPECT_EQ(detail::lookup_prev_thread(table, 20U, found), 250U);
    EXPECT_TRUE(found);

    EXPECT_EQ(detail::lookup_prev_thread(table, 99U, found), 0U);
    EXPECT_FALSE(found);

    const castle::chrono::milliseconds t1 = detail::monotonic_now_ms();
    const castle::chrono::milliseconds t2 = detail::monotonic_now_ms();
    EXPECT_GT(t1.count(), 0);
    EXPECT_GE(t2.count(), t1.count());
}

TEST(PerfTypes, SortThreadsByUsageHandlesEmptySingleSortedReverseAndTies)
{
    castle::dsa::vector<basic_thread_cpu_stat<12U>, 6U> threads{};

    // Empty vector
    detail::sort_threads_by_usage(threads);
    EXPECT_TRUE(threads.empty());

    // Single item
    basic_thread_cpu_stat<12U> a{};
    a.thread_id = 1U;
    a.window_units = 10U;
    a.execution_units = 50U;
    ASSERT_EQ(threads.push_back(a), castle::status::ok);
    detail::sort_threads_by_usage(threads);
    EXPECT_EQ(threads.size(), 1U);
    EXPECT_EQ(threads[0U].thread_id, 1U);

    // Already sorted + reverse + equal window_units tie-breakers
    basic_thread_cpu_stat<12U> b{};
    b.thread_id = 2U;
    b.window_units = 5U;
    b.execution_units = 500U;

    basic_thread_cpu_stat<12U> c{};
    c.thread_id = 3U;
    c.window_units = 25U;
    c.execution_units = 30U;

    basic_thread_cpu_stat<12U> d{};
    d.thread_id = 4U;
    d.window_units = 10U;
    d.execution_units = 80U; // ties `a` on window_units, wins on execution_units

    basic_thread_cpu_stat<12U> e{};
    e.thread_id = 5U;
    e.window_units = 10U;
    e.execution_units = 50U; // exact tie with `a` (preserves relative order)

    ASSERT_EQ(threads.push_back(b), castle::status::ok);
    ASSERT_EQ(threads.push_back(c), castle::status::ok);
    ASSERT_EQ(threads.push_back(d), castle::status::ok);
    ASSERT_EQ(threads.push_back(e), castle::status::ok);

    detail::sort_threads_by_usage(threads);
    ASSERT_EQ(threads.size(), 5U);
    EXPECT_EQ(threads[0U].thread_id, 3U);
    EXPECT_EQ(threads[1U].thread_id, 4U);
    EXPECT_EQ(threads[2U].thread_id, 1U);
    EXPECT_EQ(threads[3U].thread_id, 5U);
    EXPECT_EQ(threads[4U].thread_id, 2U);
}

TEST(PerfTypes, SortStacksByUsageHandlesEmptySingleSortedReverseAndTies)
{
    castle::dsa::vector<basic_thread_stack_stat<12U>, 6U> stacks{};

    detail::sort_stacks_by_usage(stacks);
    EXPECT_TRUE(stacks.empty());

    basic_thread_stack_stat<12U> s1{};
    s1.thread_id = 1U;
    s1.used_bytes = 2048U;
    s1.usage_percent = 25.0F;
    ASSERT_EQ(stacks.push_back(s1), castle::status::ok);
    detail::sort_stacks_by_usage(stacks);
    EXPECT_EQ(stacks[0U].thread_id, 1U);

    basic_thread_stack_stat<12U> s2{};
    s2.thread_id = 2U;
    s2.used_bytes = 1024U;
    s2.usage_percent = 50.0F;

    basic_thread_stack_stat<12U> s3{};
    s3.thread_id = 3U;
    s3.used_bytes = 4096U;
    s3.usage_percent = 12.5F;

    basic_thread_stack_stat<12U> s4{};
    s4.thread_id = 4U;
    s4.used_bytes = 2048U;
    s4.usage_percent = 50.0F; // ties `s1` on used_bytes, wins on usage_percent

    basic_thread_stack_stat<12U> s5{};
    s5.thread_id = 5U;
    s5.used_bytes = 2048U;
    s5.usage_percent = 25.0F; // exact tie with `s1`

    ASSERT_EQ(stacks.push_back(s2), castle::status::ok);
    ASSERT_EQ(stacks.push_back(s3), castle::status::ok);
    ASSERT_EQ(stacks.push_back(s4), castle::status::ok);
    ASSERT_EQ(stacks.push_back(s5), castle::status::ok);

    detail::sort_stacks_by_usage(stacks);
    ASSERT_EQ(stacks.size(), 5U);
    EXPECT_EQ(stacks[0U].thread_id, 3U);
    EXPECT_EQ(stacks[1U].thread_id, 4U);
    EXPECT_EQ(stacks[2U].thread_id, 1U);
    EXPECT_EQ(stacks[3U].thread_id, 5U);
    EXPECT_EQ(stacks[4U].thread_id, 2U);
}

TEST(PerfTypes, ClearSummariesResetAllFieldsAndUpdateTimestamp)
{
    basic_cpu_summary<4U, 3U, 10U> cpu{};
    cpu.online_cores = 3U;
    cpu.system_usage_percent = 88.0F;
    cpu.total_execution_units = 999U;
    cpu.core_usage_percent[0U] = 10.0F;
    cpu.core_usage_percent[1U] = 20.0F;
    cpu.core_usage_percent[2U] = 30.0F;
    ASSERT_EQ(cpu.threads.push_back(basic_thread_cpu_stat<10U>{}), castle::status::ok);

    detail::clear_cpu_summary(cpu, castle::chrono::milliseconds(1234));
    EXPECT_EQ(cpu.sampled_at.count(), 1234);
    EXPECT_EQ(cpu.online_cores, 0U);
    EXPECT_FLOAT_EQ(cpu.system_usage_percent, 0.0F);
    EXPECT_EQ(cpu.total_execution_units, 0U);
    for (castle::size_type i = 0U; i < cpu.core_usage_percent.size(); ++i)
    {
        EXPECT_FLOAT_EQ(cpu.core_usage_percent[i], 0.0F);
    }
    EXPECT_TRUE(cpu.threads.empty());

    basic_memory_summary<4U, 10U> mem{};
    mem.heap.available = true;
    mem.heap.allocated_bytes = 4096U;
    mem.heap.rss_bytes = 8192U;
    mem.stack_used_bytes = 1024U;
    mem.stack_total_bytes = 4096U;
    ASSERT_EQ(mem.stacks.push_back(basic_thread_stack_stat<10U>{}), castle::status::ok);

    detail::clear_memory_summary(mem, castle::chrono::milliseconds(5678));
    EXPECT_EQ(mem.sampled_at.count(), 5678);
    EXPECT_FALSE(mem.heap.available);
    EXPECT_EQ(mem.heap.allocated_bytes, 0U);
    EXPECT_EQ(mem.heap.rss_bytes, 0U);
    EXPECT_EQ(mem.stack_used_bytes, 0U);
    EXPECT_EQ(mem.stack_total_bytes, 0U);
    EXPECT_TRUE(mem.stacks.empty());
}

} // namespace

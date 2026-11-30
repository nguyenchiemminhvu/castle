#include "sample_support.hpp"

#include "castle/utility/string_builder.hpp"
#include "castle_ext/perf/types.hpp"

int main()
{
    using custom_sample = castle::perf::basic_perf_sample<4U, 2U, 16U>;

    custom_sample snap{};
    snap.cpu.sampled_at = castle::chrono::milliseconds(250);
    snap.cpu.online_cores = 2U;
    snap.cpu.system_usage_percent = 37.5F;
    snap.cpu.total_execution_units = 1200U;
    snap.cpu.core_usage_percent[0U] = 50.0F;
    snap.cpu.core_usage_percent[1U] = 25.0F;

    custom_sample::cpu_summary_type::thread_stat_type worker_cpu{};
    worker_cpu.thread_id = 101U;
    worker_cpu.priority = 10;
    worker_cpu.cpu_core = 0;
    CASTLE_SAMPLE_CHECK(worker_cpu.name.assign("gnss_worker") == castle::status::ok);
    worker_cpu.execution_units = 600U;
    worker_cpu.window_units = 60U;
    worker_cpu.usage_percent = 50.0F;
    CASTLE_SAMPLE_CHECK(snap.cpu.threads.push_back(worker_cpu) == castle::status::ok);

    snap.memory.sampled_at = snap.cpu.sampled_at;
    snap.memory.heap.available = true;
    snap.memory.heap.allocated_bytes = 4096U;
    snap.memory.heap.free_bytes = 12288U;
    snap.memory.heap.max_allocated_bytes = 8192U;

    custom_sample::memory_summary_type::stack_stat_type worker_stack{};
    worker_stack.thread_id = 101U;
    CASTLE_SAMPLE_CHECK(worker_stack.name.assign("gnss_worker") == castle::status::ok);
    worker_stack.used_bytes = 1536U;
    worker_stack.total_bytes = 4096U;
    worker_stack.free_bytes = 2560U;
    worker_stack.usage_percent = 37.5F;
    snap.memory.stack_used_bytes = worker_stack.used_bytes;
    snap.memory.stack_total_bytes = worker_stack.total_bytes;
    CASTLE_SAMPLE_CHECK(snap.memory.stacks.push_back(worker_stack) == castle::status::ok);

    CASTLE_SAMPLE_CHECK(snap.cpu.threads.size() == 1U);
    CASTLE_SAMPLE_CHECK(snap.cpu.threads[0U].name.view() == castle::dsa::string_view("gnss_worker"));
    CASTLE_SAMPLE_CHECK(snap.memory.stacks.size() == 1U);
    CASTLE_SAMPLE_CHECK(snap.memory.stacks[0U].free_bytes == 2560U);

    castle::string_builder<64U> formatted;
    castle::perf::append_byte_size(formatted, 512U);
    formatted.append('/');
    castle::perf::append_byte_size(formatted, snap.memory.stacks[0U].used_bytes);
    formatted.append('/');
    castle::perf::append_byte_size(formatted, snap.memory.heap.allocated_bytes);
    formatted.append('/');
    castle::perf::append_byte_size(formatted, 2ULL * 1024ULL * 1024ULL);
    CASTLE_SAMPLE_CHECK(formatted.view() == castle::dsa::string_view("512B/1.5KiB/4KiB/2MiB"));

    castle::perf::perf_sample default_snap{};
    CASTLE_SAMPLE_CHECK(default_snap.cpu.core_usage_percent.size() == castle::perf::default_max_cores);
    CASTLE_SAMPLE_CHECK(default_snap.cpu.threads.capacity() == castle::perf::default_max_threads);

    return 0;
}

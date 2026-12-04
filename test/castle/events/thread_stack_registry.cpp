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

#include "castle/events/detail/thread_stack_registry.hpp"

#if CASTLE_USING_PTHREAD && defined(__linux__)
    #include <sys/syscall.h>
    #include <unistd.h>
#endif

namespace
{

#if CASTLE_USING_PTHREAD && defined(__linux__)

using castle::events::detail::scoped_thread_stack_guard;
using castle::events::detail::thread_stack_registry;

uint32_t current_tid()
{
    return static_cast<uint32_t>(::syscall(SYS_gettid));
}

TEST(ThreadStackRegistry, RegisterLookupAndUnregisterCurrentThread)
{
    CASTLE_CONST castle::size_type slot = thread_stack_registry::register_current();
    ASSERT_LT(slot, thread_stack_registry::max_entries);

    uintptr_t base = 0U;
    castle::size_type size = 0U;
    ASSERT_TRUE(thread_stack_registry::lookup(current_tid(), base, size));
    EXPECT_NE(base, 0U);
    EXPECT_GT(size, 0U);

    thread_stack_registry::unregister_slot(slot);
    EXPECT_FALSE(thread_stack_registry::lookup(current_tid(), base, size));
    EXPECT_EQ(base, 0U);
    EXPECT_EQ(size, 0U);
}

TEST(ThreadStackRegistry, FullTableRejectsRegistrationsAndIgnoresOutOfRangeSlots)
{
    castle::size_type claimed_slots[thread_stack_registry::max_entries] = {};
    castle::size_type claimed = 0U;
    for (castle::size_type i = 0U; i < thread_stack_registry::max_entries; ++i)
    {
        CASTLE_CONST castle::size_type slot = thread_stack_registry::register_current();
        if (slot >= thread_stack_registry::max_entries)
        {
            break;
        }
        claimed_slots[claimed] = slot;
        ++claimed;
    }
    ASSERT_GT(claimed, 0U);

    // Every slot is occupied now, so the scan finishes without a free entry.
    EXPECT_EQ(thread_stack_registry::register_current(), thread_stack_registry::max_entries);

    thread_stack_registry::unregister_slot(thread_stack_registry::max_entries);
    for (castle::size_type i = 0U; i < claimed; ++i)
    {
        thread_stack_registry::unregister_slot(claimed_slots[i]);
    }
}

TEST(ThreadStackRegistry, LookupRejectsZeroTidAndScopedGuardReleasesSlot)
{
    uintptr_t base = 1U;
    castle::size_type size = 1U;
    EXPECT_FALSE(thread_stack_registry::lookup(0U, base, size));
    EXPECT_EQ(base, 0U);
    EXPECT_EQ(size, 0U);

    {
        scoped_thread_stack_guard guard;
        EXPECT_TRUE(thread_stack_registry::lookup(current_tid(), base, size));
        EXPECT_GT(size, 0U);
    }
    EXPECT_FALSE(thread_stack_registry::lookup(current_tid(), base, size));
}

#endif

} // namespace

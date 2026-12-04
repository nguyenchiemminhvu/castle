// MIT License
// Copyright (c) 2026 nguyenchiemminhvu@gmail.com

/**
 * @file thread_stack_registry.hpp
 * @brief Fixed-size registry of active worker thread stack bounds on Linux pthreads.
 *
 * Linux >= 4.5 omits `[stack:<tid>]` annotations in `/proc/self/maps` and zeroes `kstkesp` in
 * `/proc/self/task/<tid>/stat`. Worker threads spawned by `event_handler` and `thread_pool` record
 * their `pthread_getattr_np` stack region (`pd->stackblock`, zero heap allocation) keyed by kernel
 * `tid` so runtime diagnostics can query resident stack pages via `mincore()`.
 */
#ifndef CASTLE_EVENTS_DETAIL_THREAD_STACK_REGISTRY_HPP
#define CASTLE_EVENTS_DETAIL_THREAD_STACK_REGISTRY_HPP

#include "castle/core/compiler.hpp"
#include "castle/core/config.hpp"
#include "castle/core/types.hpp"

#include <stdint.h>

#if CASTLE_USING_PTHREAD && defined(__linux__)

    #include "castle/sync/mutex.hpp"
    #include "castle/sync/scoped_mutex.hpp"

    #include <pthread.h>
    #include <sys/syscall.h>
    #include <unistd.h>

namespace castle
{
namespace events
{
namespace detail
{

class thread_stack_registry
{
public:
    static CASTLE_CONSTEXPR size_type max_entries = 32U;

    struct entry
    {
        uint32_t tid = 0U;
        uintptr_t base = 0U;
        size_type size = 0U;
    };

    static size_type register_current() CASTLE_NOEXCEPT
    {
    #if defined(_GNU_SOURCE)
        CASTLE_CONST long raw_tid = ::syscall(SYS_gettid);
        if (raw_tid <= 0) // LCOV_EXCL_BR_LINE
        {
            return max_entries;
        }
        pthread_attr_t attr;
        if (::pthread_getattr_np(::pthread_self(), &attr) != 0) // LCOV_EXCL_BR_LINE
        {
            return max_entries;
        }
        void* stack_addr = nullptr;
        size_t stack_bytes = 0U;
        CASTLE_CONST int rc = ::pthread_attr_getstack(&attr, &stack_addr, &stack_bytes);
        static_cast<void>(::pthread_attr_destroy(&attr));
        if ((rc != 0) || (stack_addr == nullptr) || (stack_bytes == 0U)) // LCOV_EXCL_BR_LINE
        {
            return max_entries;
        }

        castle::scoped_mutex guard(lock());
        entry* table = entries();
        for (size_type i = 0U; i < max_entries; ++i)
        {
            if (table[i].tid == 0U)
            {
                table[i].tid = static_cast<uint32_t>(raw_tid);
                table[i].base = reinterpret_cast<uintptr_t>(stack_addr);
                table[i].size = static_cast<size_type>(stack_bytes);
                return i;
            }
        }
    #endif
        return max_entries;
    }

    static void unregister_slot(size_type slot) CASTLE_NOEXCEPT
    {
        if (slot >= max_entries)
        {
            return;
        }
        castle::scoped_mutex guard(lock());
        entry* table = entries();
        table[slot] = entry{};
    }

    static bool lookup(uint32_t tid, uintptr_t& base_out, size_type& size_out) CASTLE_NOEXCEPT
    {
        base_out = 0U;
        size_out = 0U;
        if (tid == 0U)
        {
            return false;
        }
        castle::scoped_mutex guard(lock());
        CASTLE_CONST entry* table = entries();
        for (size_type i = 0U; i < max_entries; ++i)
        {
            if (table[i].tid == tid)
            {
                base_out = table[i].base;
                size_out = table[i].size;
                return true;
            }
        }
        return false;
    }

private:
    static castle::mutex& lock() CASTLE_NOEXCEPT
    {
        static castle::mutex instance{};
        return instance;
    }

    static entry* entries() CASTLE_NOEXCEPT
    {
        static entry table[max_entries]{};
        return table;
    }
};

class scoped_thread_stack_guard
{
public:
    scoped_thread_stack_guard() CASTLE_NOEXCEPT
        : slot_(thread_stack_registry::register_current())
    {
    }

    ~scoped_thread_stack_guard()
    {
        thread_stack_registry::unregister_slot(slot_);
    }

    scoped_thread_stack_guard(CASTLE_CONST scoped_thread_stack_guard&) CASTLE_DELETE;
    scoped_thread_stack_guard& operator=(CASTLE_CONST scoped_thread_stack_guard&) CASTLE_DELETE;

private:
    size_type slot_;
};

} // namespace detail
} // namespace events
} // namespace castle

#endif // CASTLE_USING_PTHREAD && __linux__

#endif // CASTLE_EVENTS_DETAIL_THREAD_STACK_REGISTRY_HPP

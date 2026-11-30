/**
 * @file signal_scope.hpp
 * @brief Keeps asynchronous process signals away from the service's own threads.
 *
 * POSIX delivers a process-directed signal (SIGINT, SIGTERM, ...) to any thread that does not
 * block it. If a worker thread receives SIGTERM, a host main() waiting in pause() never wakes up.
 * Threads inherit the signal mask of their creator, so the service blocks these signals while its
 * object graph (and therefore every Castle event_handler / thread_pool thread) is constructed and
 * restores the creator's mask afterwards. The tick thread re-enables only its own timer signal.
 */
#ifndef GNSS_COMMON_SIGNAL_SCOPE_HPP
#define GNSS_COMMON_SIGNAL_SCOPE_HPP

#include "castle/core/config.hpp"

#if CASTLE_USING_POSIX_APIS
    #include <pthread.h>
    #include <signal.h>
#endif

namespace gnss
{

#if CASTLE_USING_POSIX_APIS

/** @brief Fills `set` with the asynchronous signals the service threads must never handle. */
inline void fill_async_signal_set(sigset_t& set) noexcept
{
    static_cast<void>(::sigemptyset(&set));
    static_cast<void>(::sigaddset(&set, SIGINT));
    static_cast<void>(::sigaddset(&set, SIGTERM));
    static_cast<void>(::sigaddset(&set, SIGHUP));
    static_cast<void>(::sigaddset(&set, SIGQUIT));
    static_cast<void>(::sigaddset(&set, SIGUSR1));
    static_cast<void>(::sigaddset(&set, SIGUSR2));
    static_cast<void>(::sigaddset(&set, SIGALRM));
    static_cast<void>(::sigaddset(&set, SIGPIPE));
}

#endif // CASTLE_USING_POSIX_APIS

/**
 * @brief Blocks the asynchronous signal set in the calling thread until restore() or destruction.
 *
 * Declare it as the first member of an owner whose later members create threads; call restore()
 * from the owner's constructor body once those threads exist. No-op on RTOS targets without POSIX
 * process signals.
 */
class async_signal_block
{
public:
    async_signal_block() noexcept
    {
#if CASTLE_USING_POSIX_APIS
        sigset_t blocked;
        fill_async_signal_set(blocked);
        active_ = (::pthread_sigmask(SIG_BLOCK, &blocked, &saved_) == 0);
#endif
    }

    ~async_signal_block()
    {
        restore();
    }

    async_signal_block(const async_signal_block&) = delete;
    async_signal_block& operator=(const async_signal_block&) = delete;

    void restore() noexcept
    {
#if CASTLE_USING_POSIX_APIS
        if (active_)
        {
            static_cast<void>(::pthread_sigmask(SIG_SETMASK, &saved_, nullptr));
            active_ = false;
        }
#endif
    }

private:
#if CASTLE_USING_POSIX_APIS
    sigset_t saved_{};
    bool active_ = false;
#endif
};

} // namespace gnss

#endif // GNSS_COMMON_SIGNAL_SCOPE_HPP

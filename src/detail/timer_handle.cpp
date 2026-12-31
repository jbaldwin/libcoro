#include "coro/detail/timer_handle.hpp"

#include "coro/io_notifier.hpp"

#include <system_error>

namespace coro::detail
{

#if defined(__FreeBSD__) || defined(__APPLE__) || defined(__OpenBSD__) || defined(__NetBSD__)

static auto kqueue_current_timer_fd = std::atomic<fd_t>{0};

timer_handle::timer_handle(const void* timer_handle_ptr, io_notifier& notifier)
    : m_fd{kqueue_current_timer_fd++},
      m_timer_handle_ptr(timer_handle_ptr)
{ (void)notifier; }

#elif defined(__linux__)

timer_handle::timer_handle(const void* timer_handle_ptr, io_notifier& notifier)
    : m_fd(::timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC)),
      m_timer_handle_ptr(timer_handle_ptr)
{
    if (m_fd == -1 || !notifier.watch(m_fd, poll_op::read, const_cast<void*>(m_timer_handle_ptr), true))
    {
        const auto error = errno;
        if (m_fd != -1)
        {
            ::close(m_fd);
        }
        throw std::system_error{error, std::generic_category(), "scheduler timerfd"};
    }
}

#endif

} // namespace coro::detail

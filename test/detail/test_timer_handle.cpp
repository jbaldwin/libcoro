#if defined(__linux__)

    #include "catch_amalgamated.hpp"

    #include "coro/detail/timer_handle.hpp"

    #include <cerrno>
    #include <fcntl.h>

TEST_CASE("timer_handle closes its timerfd on destruction", "[detail::timer_handle]")
{
    coro::io_notifier notifier;
    coro::fd_t        fd;
    {
        coro::detail::timer_handle timer{nullptr, notifier};
        fd = timer.get_fd();
        REQUIRE(::fcntl(fd, F_GETFD) != -1);
    }

    const auto result = ::fcntl(fd, F_GETFD);
    const auto error  = errno;
    REQUIRE(result == -1);
    REQUIRE(error == EBADF);
}

#endif

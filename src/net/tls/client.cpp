#ifdef LIBCORO_FEATURE_TLS

    #include "coro/net/tls/client.hpp"
    #include "coro/sync_wait.hpp"

    #include <cerrno>
    #include <iostream>

namespace coro::net::tls
{
using namespace std::chrono_literals;

namespace
{
auto remaining_timeout(std::chrono::steady_clock::time_point start_time, std::chrono::milliseconds timeout)
    -> std::optional<std::chrono::milliseconds>
{
    if (timeout.count() <= 0)
    {
        return std::chrono::milliseconds{0};
    }

    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time);
    if (elapsed >= timeout)
    {
        return std::nullopt;
    }

    return timeout - elapsed;
}

auto ssl_error_to_io_status(int ssl_err, int saved_errno) -> io_status
{
    switch (ssl_err)
    {
        case SSL_ERROR_NONE:
            return io_status{io_status::kind::ok};
        case SSL_ERROR_ZERO_RETURN:
            return io_status{io_status::kind::closed};
        case SSL_ERROR_SYSCALL:
        {
            const unsigned long err_code = ERR_get_error();
            ERR_clear_error();
            if (err_code != 0)
            {
                return io_status{.type = io_status::kind::tls_error, .native_code = static_cast<int>(err_code)};
            }
            if (saved_errno != 0)
            {
                return make_io_status_from_native(saved_errno);
            }
            return io_status{io_status::kind::closed};
        }
        case SSL_ERROR_SSL:
        {
            const unsigned long err_code = ERR_get_error();
            ERR_clear_error();
            return io_status{.type = io_status::kind::tls_error, .native_code = static_cast<int>(err_code)};
        }
        default:
            ERR_clear_error();
            return io_status{.type = io_status::kind::tls_error, .native_code = 0};
    }
}
} // namespace

client::client(
    std::unique_ptr<coro::scheduler>& scheduler, std::shared_ptr<context> tls_ctx, net::socket_address endpoint)
    : m_scheduler(scheduler.get()),
      m_tls_ctx(std::move(tls_ctx)),
      m_endpoint(std::move(endpoint)),
      m_socket(
          net::make_socket(
              net::socket::options{net::socket::type_t::tcp, net::socket::blocking_t::no}, m_endpoint.domain()))
{
    if (m_scheduler == nullptr)
    {
        throw std::runtime_error{"tls::client cannot have nullptr scheduler"};
    }

    if (m_tls_ctx == nullptr)
    {
        throw std::runtime_error{"tls::client cannot have nullptr tls_ctx"};
    }
}

client::client(
    coro::scheduler*           scheduler,
    std::shared_ptr<context>   tls_ctx,
    net::socket                socket,
    const net::socket_address& endpoint)
    : m_scheduler(scheduler),
      m_tls_ctx(std::move(tls_ctx)),
      m_endpoint(endpoint),
      m_socket(std::move(socket)),
      m_connect_status(net::connect_status::connected),
      m_tls_info(tls_connection_type::accept)
{
    // scheduler is assumed good since it comes from a tls::server.
    // tls_ctx is assumed good since it comes from a tls::server.

    // Force the socket to be non-blocking.
    m_socket.blocking(coro::net::socket::blocking_t::no);
}

client::client(client&& other) noexcept
    : m_scheduler(std::exchange(other.m_scheduler, nullptr)),
      m_tls_ctx(std::move(other.m_tls_ctx)),
      m_endpoint(std::move(other.m_endpoint)),
      m_socket(std::move(other.m_socket)),
      m_connect_status(std::exchange(other.m_connect_status, std::nullopt)),
      m_tls_info(std::move(other.m_tls_info)),
      m_shutdown(other.m_shutdown.exchange(true, std::memory_order::acq_rel)),
      m_is_read_ready(std::exchange(other.m_is_read_ready, false)),
      m_is_write_ready(std::exchange(other.m_is_write_ready, false))
{
}

client::~client()
{
    // If the user didn't shutdown the client block on shutting down to clean up resources.
    if (!m_shutdown.load(std::memory_order::acquire))
    {
        coro::sync_wait(shutdown(std::chrono::seconds{30}));
    }
}

auto client::operator=(client&& other) noexcept -> client&
{
    if (std::addressof(other) != this)
    {
        m_scheduler      = std::exchange(other.m_scheduler, nullptr);
        m_tls_ctx        = std::move(other.m_tls_ctx);
        m_endpoint       = std::move(other.m_endpoint);
        m_socket         = std::move(other.m_socket);
        m_connect_status = std::exchange(other.m_connect_status, std::nullopt);
        m_tls_info       = std::move(other.m_tls_info);
        m_shutdown.store(other.m_shutdown.exchange(true, std::memory_order::acq_rel), std::memory_order::release);
        m_is_read_ready  = std::exchange(other.m_is_read_ready, false);
        m_is_write_ready = std::exchange(other.m_is_write_ready, false);
    }
    return *this;
}

auto client::connect(std::chrono::milliseconds timeout) -> coro::task<net::connect_status>
{
    // Only allow the user to connect per tls client once, if they need to re-connect they should
    // make a new tls::client.
    if (m_connect_status.has_value())
    {
        co_return m_connect_status.value();
    }

    if (m_tls_ctx == nullptr)
    {
        co_return net::connect_status::error;
    }

    // This enforces the connection status is always set on the client object upon returning.
    auto return_value = [this](net::connect_status s) -> net::connect_status
    {
        m_connect_status = s;
        return s;
    };

    const auto start_time = std::chrono::steady_clock::now();
    auto [addr, len]      = m_endpoint.data();

    auto complete_handshake = [this, start_time, timeout]() -> coro::task<net::connect_status>
    {
        auto rem = remaining_timeout(start_time, timeout);
        if (!rem.has_value())
        {
            co_return net::connect_status::timeout;
        }

        auto hstatus = co_await handshake(*rem);
        if (hstatus.is_ok())
        {
            co_return net::connect_status::connected;
        }
        if (hstatus.is_timeout())
        {
            co_return net::connect_status::timeout;
        }
        co_return net::connect_status::error;
    };

    auto cret = ::connect(m_socket.native_handle(), addr, len);
    if (cret == 0)
    {
        co_return return_value(co_await complete_handshake());
    }
    else if (cret == -1)
    {
        // If the connect is happening in the background poll for write on the socket to trigger
        // when the connection is established.
        if (errno == EAGAIN || errno == EINPROGRESS)
        {
            auto pstatus = co_await m_scheduler->poll(m_socket, poll_op::write, timeout);
            if (pstatus == poll_status::write)
            {
                int       result{0};
                socklen_t result_length{sizeof(result)};
                if (getsockopt(m_socket.native_handle(), SOL_SOCKET, SO_ERROR, &result, &result_length) < 0)
                {
                    std::cerr << "connect failed to getsockopt after write poll event\n";
                }

                if (result == 0)
                {
                    co_return return_value(co_await complete_handshake());
                }
            }
            else if (pstatus == poll_status::timeout)
            {
                co_return return_value(net::connect_status::timeout);
            }
        }
    }

    co_return return_value(net::connect_status::error);
}

auto client::poll_for_ssl(
    poll_op op, std::chrono::steady_clock::time_point start_time, std::chrono::milliseconds timeout)
    -> coro::task<io_status>
{
    auto rem = remaining_timeout(start_time, timeout);
    if (!rem.has_value())
    {
        co_return io_status{io_status::kind::timeout};
    }

    auto pstatus = co_await poll(op, *rem);
    if (op == poll_op::read)
    {
        if (pstatus != poll_status::read)
        {
            co_return make_io_status_from_poll_status(pstatus);
        }
        m_is_read_ready = true;
    }
    else
    {
        if (pstatus != poll_status::write)
        {
            co_return make_io_status_from_poll_status(pstatus);
        }
        m_is_write_ready = true;
    }

    co_return io_status{io_status::kind::ok};
}

auto client::read_some_impl(std::span<std::byte> buffer, std::chrono::milliseconds timeout)
    -> coro::task<std::pair<io_status, std::span<std::byte>>>
{
    auto* tls = m_tls_info.m_tls_ptr.get();
    if (tls == nullptr)
    {
        co_return {io_status{io_status::kind::closed}, {}};
    }

    const auto             start_time = std::chrono::steady_clock::now();
    std::optional<poll_op> pending_poll;
    if (!m_is_read_ready && SSL_has_pending(tls) == 0)
    {
        pending_poll = poll_op::read;
    }

    while (true)
    {
        if (pending_poll.has_value())
        {
            auto pstatus = co_await poll_for_ssl(*pending_poll, start_time, timeout);
            if (!pstatus.is_ok())
            {
                co_return {pstatus, {}};
            }
            pending_poll.reset();
        }

        size_t bytes_recv{0};
        ERR_clear_error();
        errno                 = 0;
        const int r           = SSL_read_ex(tls, buffer.data(), buffer.size(), &bytes_recv);
        const int saved_errno = errno;

        if (r > 0)
        {
            co_return {io_status{io_status::kind::ok}, buffer.subspan(0, bytes_recv)};
        }

        const int ssl_err = SSL_get_error(tls, r);
        if (ssl_err == SSL_ERROR_WANT_READ)
        {
            m_is_read_ready = false;
            pending_poll    = poll_op::read;
            continue;
        }
        if (ssl_err == SSL_ERROR_WANT_WRITE)
        {
            m_is_write_ready = false;
            pending_poll     = poll_op::write;
            continue;
        }

        if (ssl_err == SSL_ERROR_SSL || ssl_err == SSL_ERROR_SYSCALL)
        {
            m_tls_info.m_tls_error = true;
        }
        co_return {ssl_error_to_io_status(ssl_err, saved_errno), {}};
    }
}

auto client::read_exact_impl(std::span<std::byte> buffer, std::chrono::milliseconds timeout)
    -> coro::task<std::pair<io_status, std::span<std::byte>>>
{
    const auto           start_time = std::chrono::steady_clock::now();
    std::span<std::byte> remaining  = buffer;

    while (!remaining.empty())
    {
        auto rem = remaining_timeout(start_time, timeout);
        if (!rem.has_value())
        {
            co_return {io_status{io_status::kind::timeout}, buffer.subspan(0, buffer.size() - remaining.size())};
        }

        auto [status, read_span] = co_await read_some_impl(remaining, *rem);
        remaining                = remaining.subspan(read_span.size());

        if (!status.is_ok())
        {
            co_return {status, buffer.subspan(0, buffer.size() - remaining.size())};
        }
    }

    co_return {io_status{io_status::kind::ok}, buffer};
}

auto client::write_some_impl(std::span<const std::byte> buffer, std::chrono::milliseconds timeout)
    -> coro::task<std::pair<io_status, std::span<const std::byte>>>
{
    auto* tls = m_tls_info.m_tls_ptr.get();
    if (tls == nullptr)
    {
        co_return {io_status{io_status::kind::closed}, buffer};
    }

    const auto             start_time = std::chrono::steady_clock::now();
    std::optional<poll_op> pending_poll;
    if (!m_is_write_ready)
    {
        pending_poll = poll_op::write;
    }

    while (true)
    {
        if (pending_poll.has_value())
        {
            auto pstatus = co_await poll_for_ssl(*pending_poll, start_time, timeout);
            if (!pstatus.is_ok())
            {
                co_return {pstatus, buffer};
            }
            pending_poll.reset();
        }

        size_t bytes_sent{0};
        ERR_clear_error();
        errno                 = 0;
        const int r           = SSL_write_ex(tls, buffer.data(), buffer.size(), &bytes_sent);
        const int saved_errno = errno;

        if (r > 0)
        {
            co_return {io_status{io_status::kind::ok}, buffer.subspan(bytes_sent)};
        }

        const int ssl_err = SSL_get_error(tls, r);
        if (ssl_err == SSL_ERROR_WANT_WRITE)
        {
            m_is_write_ready = false;
            pending_poll     = poll_op::write;
            continue;
        }
        if (ssl_err == SSL_ERROR_WANT_READ)
        {
            m_is_read_ready = false;
            pending_poll    = poll_op::read;
            continue;
        }

        if (ssl_err == SSL_ERROR_SSL || ssl_err == SSL_ERROR_SYSCALL)
        {
            m_tls_info.m_tls_error = true;
        }
        co_return {ssl_error_to_io_status(ssl_err, saved_errno), buffer};
    }
}

auto client::write_all_impl(std::span<const std::byte> buffer, std::chrono::milliseconds timeout)
    -> coro::task<std::pair<io_status, std::span<const std::byte>>>
{
    const auto                 start_time = std::chrono::steady_clock::now();
    std::span<const std::byte> remaining  = buffer;

    while (!remaining.empty())
    {
        auto rem = remaining_timeout(start_time, timeout);
        if (!rem.has_value())
        {
            co_return {io_status{io_status::kind::timeout}, remaining};
        }

        auto [status, unsent_span] = co_await write_some_impl(remaining, *rem);
        remaining                  = unsent_span;

        if (!status.is_ok())
        {
            co_return {status, remaining};
        }
    }

    co_return {io_status{io_status::kind::ok}, {}};
}

auto client::handshake(std::chrono::milliseconds timeout) -> coro::task<io_status>
{
    const auto start_time = std::chrono::steady_clock::now();

    m_tls_info.m_tls_ptr = tls_unique_ptr{SSL_new(m_tls_ctx->native_handle())};
    if (m_tls_info.m_tls_ptr == nullptr)
    {
        m_tls_info.m_tls_error = true;
        co_return io_status{.type = io_status::kind::tls_error, .native_code = 0};
    }

    auto* tls = m_tls_info.m_tls_ptr.get();

    if (SSL_set_fd(tls, m_socket.native_handle()) == 0)
    {
        m_tls_info.m_tls_error = true;
        co_return io_status{.type = io_status::kind::tls_error, .native_code = static_cast<int>(ERR_get_error())};
    }

    if (m_tls_info.m_tls_connection_type == tls_connection_type::connect)
    {
        SSL_set_connect_state(tls);
    }
    else
    {
        SSL_set_accept_state(tls);
    }

    while (true)
    {
        ERR_clear_error();
        errno                 = 0;
        const int r           = SSL_do_handshake(tls);
        const int saved_errno = errno;

        if (r == 1)
        {
            // Handshake may have left peer application data in the socket or OpenSSL buffer.
            m_is_read_ready  = true;
            m_is_write_ready = true;
            co_return io_status{io_status::kind::ok};
        }

        const int ssl_err = SSL_get_error(tls, r);
        if (ssl_err == SSL_ERROR_WANT_WRITE)
        {
            m_is_write_ready = false;
            auto pstatus     = co_await poll_for_ssl(poll_op::write, start_time, timeout);
            if (!pstatus.is_ok())
            {
                m_tls_info.m_tls_error = true;
                co_return pstatus;
            }
        }
        else if (ssl_err == SSL_ERROR_WANT_READ)
        {
            m_is_read_ready = false;
            auto pstatus    = co_await poll_for_ssl(poll_op::read, start_time, timeout);
            if (!pstatus.is_ok())
            {
                m_tls_info.m_tls_error = true;
                co_return pstatus;
            }
        }
        else
        {
            m_tls_info.m_tls_error = true;
            co_return ssl_error_to_io_status(ssl_err, saved_errno);
        }
    }
}

auto client::tls_shutdown_and_free(std::chrono::milliseconds timeout) -> coro::task<void>
{
    auto*      tls_ptr    = m_tls_info.m_tls_ptr.get();
    const auto start_time = std::chrono::steady_clock::now();

    while (true)
    {
        ERR_clear_error();
        auto r = SSL_shutdown(tls_ptr);
        if (r == 1) // shutdown complete
        {
            co_return;
        }
        else if (r == 0) // shutdown in progress
        {
            coro::poll_op op{coro::poll_op::read_write};
            auto          err = SSL_get_error(tls_ptr, r);
            if (err == SSL_ERROR_WANT_WRITE)
            {
                op = coro::poll_op::write;
            }
            else if (err == SSL_ERROR_WANT_READ)
            {
                op = coro::poll_op::read;
            }
            else
            {
                co_return;
            }

            auto rem = remaining_timeout(start_time, timeout);
            if (!rem.has_value())
            {
                co_return;
            }

            auto pstatus = co_await m_scheduler->poll(m_socket, op, *rem);
            switch (pstatus)
            {
                case poll_status::timeout:
                case poll_status::error:
                case poll_status::closed:
                case poll_status::cancelled:
                    co_return;
                default:
                    // continue shutdown.
                    break;
            }
        }
        else // r < 0 error
        {
            co_return;
        }
    }
}

} // namespace coro::net::tls

#endif // #ifdef LIBCORO_FEATURE_TLS

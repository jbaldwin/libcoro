#ifdef LIBCORO_FEATURE_TLS

    #include "coro/net/tls/server.hpp"

    #include "coro/scheduler.hpp"

    #include <optional>

namespace coro::net::tls
{
server::server(
    std::unique_ptr<coro::scheduler>& scheduler,
    std::shared_ptr<context>          tls_ctx,
    const net::socket_address&        endpoint,
    options                           opts)
    : m_scheduler(scheduler.get()),
      m_tls_ctx(std::move(tls_ctx)),
      m_options(std::move(opts)),
      m_accept_socket(
          net::make_accept_socket(
              net::socket::options{net::socket::type_t::tcp, net::socket::blocking_t::no}, endpoint, m_options.backlog))
{
    if (m_scheduler == nullptr)
    {
        throw std::runtime_error{"tls::server cannot have a nullptr scheduler"};
    }

    if (m_tls_ctx == nullptr)
    {
        throw std::runtime_error{"tls::server cannot have a nullptr tls_ctx"};
    }
}

server::server(server&& other)
    : m_scheduler(std::exchange(other.m_scheduler, nullptr)),
      m_tls_ctx(std::move(other.m_tls_ctx)),
      m_options(std::move(other.m_options)),
      m_accept_socket(std::move(other.m_accept_socket)),
      m_cancel_trigger(std::move(other.m_cancel_trigger)),
      m_is_read_ready(std::exchange(other.m_is_read_ready, false))
{
}

auto server::operator=(server&& other) -> server&
{
    if (std::addressof(other) != this)
    {
        m_scheduler      = std::exchange(other.m_scheduler, nullptr);
        m_tls_ctx        = std::move(other.m_tls_ctx);
        m_options        = std::move(other.m_options);
        m_accept_socket  = std::move(other.m_accept_socket);
        m_cancel_trigger = std::move(other.m_cancel_trigger);
        m_is_read_ready  = std::exchange(other.m_is_read_ready, false);
    }
    return *this;
}

auto server::accept(std::chrono::milliseconds timeout) -> coro::task<expected<coro::net::tls::client, io_status>>
{
    const auto start_time = std::chrono::steady_clock::now();

    std::optional<tls::client> accepted_client;

    // Fast path
    if (m_is_read_ready)
    {
        auto client = accept_now();
        if (client)
        {
            accepted_client.emplace(std::move(*client));
        }
        else if (client.error().try_again())
        {
            // Failed to accept, marking as unready and going to poll
            m_is_read_ready = false;
        }
        else
        {
            co_return unexpected<io_status>{client.error()};
        }
    }

    if (!accepted_client.has_value())
    {
        // Waiting for readiness
        auto pstatus = co_await poll(timeout);
        if (pstatus != coro::poll_status::read)
        {
            co_return unexpected<io_status>{make_io_status_from_poll_status(pstatus)};
        }
        m_is_read_ready = true;

        auto client = accept_now();
        if (!client)
        {
            co_return unexpected<io_status>{client.error()};
        }
        accepted_client.emplace(std::move(*client));
    }

    auto remaining_timeout = timeout;
    if (timeout.count() > 0)
    {
        auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start_time);
        if (elapsed >= timeout)
        {
            co_return unexpected<io_status>{io_status{io_status::kind::timeout}};
        }
        remaining_timeout = timeout - elapsed;
    }

    auto hstatus = co_await accepted_client->handshake(remaining_timeout);
    if (!hstatus.is_ok())
    {
        co_return unexpected<io_status>{hstatus};
    }

    co_return std::move(*accepted_client);
}

} // namespace coro::net::tls

#endif // #ifdef LIBCORO_FEATURE_TLS

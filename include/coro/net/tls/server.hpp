#ifdef LIBCORO_FEATURE_TLS

    #pragma once

    #include "coro/expected.hpp"
    #include "coro/net/ip_address.hpp"
    #include "coro/net/socket.hpp"
    #include "coro/net/tls/client.hpp"
    #include "coro/task.hpp"

    #include <fcntl.h>
    #include <sys/socket.h>

namespace coro
{
class scheduler;
} // namespace coro

namespace coro::net::tls
{
class context;

class server
{
public:
    struct options
    {
        /// The kernel backlog of connections to buffer.
        int32_t backlog{128};
    };

    explicit server(
        std::unique_ptr<coro::scheduler>& scheduler,
        std::shared_ptr<context>          tls_ctx,
        const net::socket_address&        endpoint,
        options                           opts = options{
            .backlog = 128,
        });

    server(const server&) = delete;
    server(server&& other);
    auto operator=(const server&) -> server& = delete;
    auto operator=(server&& other) -> server&;
    ~server() = default;

    /**
     * Asynchronously waits for an incoming TLS connection, accepts it, and completes the TLS handshake.
     *
     * @param timeout Maximum total time to wait for a connection and complete the TLS handshake; zero waits
     *                indefinitely.
     * @return The newly connected tls client connection on success or an io_status describing the failure.
     */
    auto accept(std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<expected<coro::net::tls::client, io_status>>;

    /**
     * @return The tcp accept socket this server is using.
     * @{
     **/
    [[nodiscard]] auto accept_socket() -> net::socket& { return m_accept_socket; }
    [[nodiscard]] auto accept_socket() const -> const net::socket& { return m_accept_socket; }
    /** @} */

    auto shutdown()
    {
        m_cancel_trigger.signal_stop();
        m_accept_socket.shutdown(coro::poll_op::read_write);
    }

private:
    /**
     * Polls for new incoming tcp connections.
     * @param timeout How long to wait for a new connection before timing out, zero waits indefinitely.
     * @return The result of the poll, 'read' means the poll was successful and there is at least 1
     *         connection ready to be accepted.
     */
    auto poll(std::chrono::milliseconds timeout = std::chrono::milliseconds{0}) -> coro::task<coro::poll_status>
    { return m_scheduler->poll(m_accept_socket, coro::poll_op::read, timeout, m_cancel_trigger.get_token()); }

    /**
     * Accepts an incoming tcp client connection and wraps it in a tls::client ready for handshake.
     * @return The newly accepted tls client connection or an io_status on failure.
     */
    auto accept_now() -> expected<coro::net::tls::client, io_status>
    {
        auto client_endpoint     = net::socket_address::make_uninitialised();
        auto [sockaddr, socklen] = client_endpoint.native_mutable_data();

        int sock_fd = ::accept(m_accept_socket.native_handle(), sockaddr, socklen);
        if (sock_fd == -1)
        {
            return unexpected<io_status>{make_io_status_from_native(errno)};
        }

        return tls::client{m_scheduler, m_tls_ctx, net::socket{sock_fd}, client_endpoint};
    }

private:
    /// The io scheduler for awaiting new connections.
    coro::scheduler* m_scheduler{nullptr};
    /// The tls context.
    std::shared_ptr<context> m_tls_ctx{nullptr};
    /// The bind and listen options for this server.
    options m_options;
    /// The socket for accepting new tcp connections on.
    net::socket m_accept_socket{-1};
    /// Stop signal to trigger a cancellation of the async accept poll operation.
    poll_stop_source m_cancel_trigger{};

    /**
     * Readiness flags for epoll Edge-Triggered (ET) mode.
     * In ET mode, notifications are only sent when the descriptor state changes.
     * These flags cache the readiness state to avoid unnecessary poll() calls.
     */
    bool m_is_read_ready{false};
};

} // namespace coro::net::tls

#endif // #ifdef LIBCORO_FEATURE_TLS

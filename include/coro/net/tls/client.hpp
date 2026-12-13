#ifdef LIBCORO_FEATURE_TLS

    #pragma once

    #include "coro/concepts/buffer.hpp"
    #include "coro/net/connect.hpp"
    #include "coro/net/io_status.hpp"
    #include "coro/net/ip_address.hpp"
    #include "coro/net/socket.hpp"
    #include "coro/net/socket_address.hpp"
    #include "coro/net/tls/context.hpp"
    #include "coro/poll.hpp"
    #include "coro/scheduler.hpp"
    #include "coro/task.hpp"

    #include <atomic>
    #include <chrono>
    #include <memory>
    #include <optional>
    #include <span>

namespace coro::net::tls
{
class server;

class client
{
public:
    /**
     * Creates a new tls client that can connect to an ip address + port.
     * @param scheduler The io scheduler to drive the tls client.
     * @param tls_ctx The tls context.
     * @param endpoint The endpoint to connect to.
     */
    explicit client(
        std::unique_ptr<coro::scheduler>& scheduler, std::shared_ptr<context> tls_ctx, net::socket_address endpoint);
    client(const client&) = delete;
    client(client&& other) noexcept;
    auto operator=(const client&) -> client& = delete;
    auto operator=(client&& other) noexcept -> client&;
    ~client();

    /**
     * @return The tcp socket this client is using.
     * @{
     **/
    [[nodiscard]] auto socket() -> net::socket& { return m_socket; }
    [[nodiscard]] auto socket() const -> const net::socket& { return m_socket; }
    /** @} */

    /**
     * Connects to the address+port with the given timeout and completes the tls handshake.
     * Once connected calling this function only returns the connected status, it will not reconnect.
     * @param timeout How long to wait for the connection and handshake to establish? Timeout of zero is indefinite.
     * @return The result status of trying to connect.
     */
    auto connect(std::chrono::milliseconds timeout = std::chrono::milliseconds{0}) -> coro::task<net::connect_status>;

    /**
     * Attempts to asynchronously read decrypted data from the TLS connection into the provided buffer.
     *
     * The function may read fewer bytes than requested. In that case, the returned
     * status will be 'ok' and the returned span will reference the prefix of the
     * buffer that was filled with received data.
     *
     * @note
     *   This function is not safe to call concurrently from multiple coroutines
     *   on the same client.
     *
     * @see read_exact()
     *
     * @param buffer Destination buffer to read data into.
     * @param timeout Maximum time to wait for data to become readable.
     *                Use 0 for infinite timeout.
     * @return A pair of:
     *          - status of the operation
     *          - span pointing to the read part of buffer
     */
    template<
        concepts::mutable_buffer buffer_type,
        typename element_type = typename concepts::mutable_buffer_traits<buffer_type>::element_type>
    auto read_some(buffer_type& buffer, const std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<element_type>>>
    {
        if (buffer.empty())
        {
            co_return {io_status{io_status::kind::ok}, {}};
        }
        auto [status, buf] = co_await read_some_impl(std::as_writable_bytes(std::span{buffer}), timeout);
        co_return {status, std::span<element_type>{reinterpret_cast<element_type*>(buf.data()), buf.size()}};
    }

    /**
     * Asynchronously reads decrypted data from the TLS connection into the provided buffer.
     *
     * This function repeatedly invokes read_some() until either:
     * - the whole buffer is filled, or
     * - an error or timeout occurs.
     *
     * The timeout is treated as a soft overall deadline for the entire operation.
     *
     * @note
     *   This function is not safe to call concurrently from multiple coroutines
     *   on the same client.
     *
     * @see read_some()
     *
     * @param buffer
     *        Destination buffer to read data into.
     * @param timeout
     *        Maximum total time allowed for the operation.
     *        A value of 0 results in infinite timeout.
     * @return A pair of:
     *         - status of the operation
     *         - span pointing to the read part of buffer
     */
    template<
        concepts::mutable_buffer buffer_type,
        typename element_type = typename concepts::mutable_buffer_traits<buffer_type>::element_type>
    auto read_exact(buffer_type& buffer, const std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<element_type>>>
    {
        if (buffer.empty())
        {
            co_return {io_status{io_status::kind::ok}, {}};
        }
        auto [status, buf] = co_await read_exact_impl(std::as_writable_bytes(std::span{buffer}), timeout);
        co_return {status, std::span<element_type>{reinterpret_cast<element_type*>(buf.data()), buf.size()}};
    }

    /**
     * Attempts to asynchronously write data from the provided buffer over the TLS connection.
     *
     * The operation may write only a portion of the provided buffer.
     * In that case, the returned status will be 'ok' and the returned span
     * will reference the portion of the original buffer that was not sent.
     *
     * @note
     * - The returned span always refers to the original buffer.
     * - This function is not safe to call concurrently from multiple coroutines
     *   on the same client.
     *
     * @see write_all()
     * @param buffer
     *        Buffer containing the data to write.
     * @param timeout
     *        Maximum time to wait for the connection to become ready to write.
     *        A value of 0 results in infinite timeout.
     * @return A pair of:
     *         - status of the operation
     *         - span pointing to the unsent portion of the buffer;
     *           empty if all data was sent successfully
     */
    template<
        concepts::const_buffer buffer_type,
        typename element_type = typename concepts::const_buffer_traits<buffer_type>::element_type>
    auto write_some(const buffer_type& buffer, const std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<element_type>>>
    {
        static_assert(sizeof(element_type) == 1);

        if (buffer.empty())
        {
            co_return {io_status{io_status::kind::ok}, {}};
        }
        auto [status, buf] = co_await write_some_impl(std::as_bytes(std::span{buffer}), timeout);
        co_return {status, std::span<element_type>{reinterpret_cast<element_type*>(buf.data()), buf.size()}};
    }

    /**
     * Asynchronously writes the entire contents of the provided buffer over the TLS connection.
     *
     * This function repeatedly invokes write_some() until either:
     * - all bytes have been sent successfully, or
     * - an error or timeout occurs.
     *
     * The timeout is treated as a soft overall deadline for the entire operation.
     *
     * @note
     *   This function is not safe to call concurrently from multiple coroutines
     *   on the same client.
     *
     * @see write_some()
     *
     * @param buffer
     *        The data to write to the TLS connection.
     * @param timeout
     *        Maximum total time allowed for the operation.
     *        A value of 0 results in infinite timeout.
     * @return A pair of:
     *         - status of the operation
     *         - span pointing to the unsent portion of the buffer;
     *           empty if all data was sent successfully
     */
    template<
        concepts::const_buffer buffer_type,
        typename element_type = typename concepts::const_buffer_traits<buffer_type>::element_type>
    auto write_all(const buffer_type& buffer, const std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<element_type>>>
    {
        static_assert(sizeof(element_type) == 1);

        if (buffer.empty())
        {
            co_return {io_status{io_status::kind::ok}, {}};
        }
        auto [status, buf] = co_await write_all_impl(std::as_bytes(std::span{buffer}), timeout);
        co_return {status, std::span<element_type>{reinterpret_cast<element_type*>(buf.data()), buf.size()}};
    }

    /**
     * Shuts down the tls client with a 30 second timeout.
     *
     * IMPORTANT:
     * This is very important to call manually for each client as the client's destructor will synchronously wait
     * to shutdown if this isn't called before the client is destructed, possibly hanging the thread of execution
     * until it completes.
     * @return Task.
     */
    auto shutdown() -> coro::task<void> { co_await shutdown(std::chrono::seconds{30}); }

    template<typename rep, typename period>
    auto shutdown(std::chrono::duration<rep, period> timeout) -> coro::task<void>
    {
        // Only allow the client to be shutdown once.
        if (m_shutdown.exchange(true, std::memory_order::acq_rel) != false)
        {
            co_return;
        }

        // If the client exists and it didn't have an error.
        if (m_tls_info.m_tls_ptr != nullptr && !m_tls_info.m_tls_error)
        {
            co_await tls_shutdown_and_free(std::chrono::duration_cast<std::chrono::milliseconds>(timeout));
        }
    }

private:
    auto read_some_impl(std::span<std::byte> buffer, std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<std::byte>>>;

    auto read_exact_impl(std::span<std::byte> buffer, std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<std::byte>>>;

    auto write_some_impl(
        std::span<const std::byte> buffer, std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<const std::byte>>>;

    auto write_all_impl(
        std::span<const std::byte> buffer, std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<std::pair<io_status, std::span<const std::byte>>>;

    /**
     * @param timeout How long to allow for the tls handshake to successfully complete?
     * @return The result of the tls handshake.
     */
    auto handshake(std::chrono::milliseconds timeout = std::chrono::milliseconds{0}) -> coro::task<io_status>;

    /**
     * Polls for the given operation on this client's socket.
     * @param op The poll operation to perform, use read for incoming data and write for outgoing.
     * @param timeout The amount of time to wait for the poll event to be ready. Use zero for infinite timeout.
     * @return The status result of the poll operation.
     */
    auto poll(coro::poll_op op, std::chrono::milliseconds timeout = std::chrono::milliseconds{0})
        -> coro::task<poll_status>
    { return m_scheduler->poll(m_socket, op, timeout); }

    auto poll_for_ssl(poll_op op, std::chrono::steady_clock::time_point start_time, std::chrono::milliseconds timeout)
        -> coro::task<io_status>;

    struct tls_deleter
    {
        auto operator()(SSL* ssl) const -> void { SSL_free(ssl); }
    };

    using tls_unique_ptr = std::unique_ptr<SSL, tls_deleter>;

    enum class tls_connection_type
    {
        /// This connection is a client connecting to a server.
        connect,
        /// This connection is an accepted connection on a server.
        accept
    };

    struct tls_info
    {
        tls_info() = default;
        explicit tls_info(tls_connection_type type) : m_tls_connection_type(type) {}
        tls_info(const tls_info&) noexcept = delete;
        tls_info(tls_info&& other) noexcept
            : m_tls_connection_type(std::exchange(other.m_tls_connection_type, tls_connection_type::connect)),
              m_tls_ptr(std::move(other.m_tls_ptr)),
              m_tls_error(std::exchange(other.m_tls_error, false))
        {
        }

        auto operator=(const tls_info&) noexcept -> tls_info& = delete;

        auto operator=(tls_info&& other) noexcept -> tls_info&
        {
            if (std::addressof(other) != this)
            {
                m_tls_connection_type = std::exchange(other.m_tls_connection_type, tls_connection_type::connect);
                m_tls_ptr             = std::move(other.m_tls_ptr);
                m_tls_error           = std::exchange(other.m_tls_error, false);
            }
            return *this;
        }

        /// What kind of connection is this, client initiated connect or server side accept?
        tls_connection_type m_tls_connection_type{tls_connection_type::connect};
        /// OpenSSL ssl connection.
        tls_unique_ptr m_tls_ptr{nullptr};
        /// Was there an error with the SSL/TLS connection?
        bool m_tls_error{false};
    };

    /// The tls::server creates already connected clients and provides a tcp socket pre-built.
    friend server;
    client(
        coro::scheduler*           scheduler,
        std::shared_ptr<context>   tls_ctx,
        net::socket                socket,
        const net::socket_address& endpoint);

    /// The scheduler that will drive this tls client.
    coro::scheduler* m_scheduler{nullptr};
    /// The tls context.
    std::shared_ptr<context> m_tls_ctx{nullptr};
    /// Options for what server to connect to.
    net::socket_address m_endpoint;
    /// The tcp socket.
    net::socket m_socket{-1};
    /// Cache the status of the connect in the event the user calls connect() again.
    std::optional<net::connect_status> m_connect_status{std::nullopt};
    /// SSL/TLS specific information.
    tls_info m_tls_info{};
    /// Flag to signal if this tls client has already been shutdown or not.
    std::atomic<bool> m_shutdown{false};

    /**
     * Readiness flags for epoll Edge-Triggered (ET) mode.
     * In ET mode, notifications are only sent when the descriptor state changes.
     * These flags cache the readiness state to avoid unnecessary poll() calls.
     */
    bool m_is_read_ready{false};
    bool m_is_write_ready{false};

    auto tls_shutdown_and_free(std::chrono::milliseconds timeout = std::chrono::milliseconds{0}) -> coro::task<void>;
};

} // namespace coro::net::tls

#endif // #ifdef LIBCORO_FEATURE_TLS

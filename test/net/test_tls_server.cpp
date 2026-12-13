#include "catch_amalgamated.hpp"
#include "catch_extensions.hpp"
#include "catch_net_extensions.hpp"
#include "coro/net/socket_address.hpp"

#ifdef LIBCORO_FEATURE_NETWORKING
    #ifdef LIBCORO_FEATURE_TLS

        #include <coro/coro.hpp>

        #include <array>
        #include <iostream>

TEST_CASE("tls_server", "[tls_server]")
{ std::cerr << "[tls_server]\n\n"; }

TEST_CASE("tls_server nullptr scheduler or context", "[tls_server]")
{
    std::unique_ptr<coro::scheduler> scheduler;
    auto                             valid_scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});
    auto tls_ctx = std::make_shared<coro::net::tls::context>(coro::net::tls::verify_peer_t::no);
    std::shared_ptr<coro::net::tls::context> null_ctx;
    const auto                               address = coro::net::socket_address{"127.0.0.1", 8080};

    CHECK_THROWS_AS((coro::net::tls::client{scheduler, tls_ctx, address}), std::runtime_error);
    CHECK_THROWS_AS((coro::net::tls::client{valid_scheduler, null_ctx, address}), std::runtime_error);
    CHECK_THROWS_AS((coro::net::tls::server{scheduler, tls_ctx, address}), std::runtime_error);
    CHECK_THROWS_AS((coro::net::tls::server{valid_scheduler, null_ctx, address}), std::runtime_error);
}

auto make_tls_client_ping_task(
    std::unique_ptr<coro::scheduler>& scheduler,
    const std::string&                client_msg,
    const std::string&                server_msg,
    const coro::net::socket_address&  endpoint,
    bool                              is_exact) -> coro::task<void>
{
    co_await scheduler->schedule();
    coro::net::tls::client client{
        scheduler, std::make_shared<coro::net::tls::context>(coro::net::tls::verify_peer_t::no), endpoint};

    std::cerr << "tls client connect()\n";
    auto cstatus = co_await client.connect();

    // Should return the same cached status.
    auto cstatus_again = co_await client.connect();
    CHECK(cstatus == cstatus_again);
    REQUIRE(cstatus == coro::net::connect_status::connected);

    std::cerr << "tls client write_all()\n";
    auto [sstatus, remaining] = co_await client.write_all(client_msg);
    REQUIRE_THAT(sstatus, IsOk());
    REQUIRE(remaining.empty());

    if (is_exact)
    {
        std::string buffer(server_msg.size(), '\0');
        std::cerr << "tls client read_exact()\n";
        auto [rstatus, rspan] = co_await client.read_exact(buffer);
        REQUIRE_THAT(rstatus, IsOk());
        REQUIRE(rspan.size() == server_msg.size());
        REQUIRE(buffer == server_msg);
    }
    else
    {
        std::string buffer(256, '\0');
        std::cerr << "tls client read_some()\n";
        auto [rstatus, rspan] = co_await client.read_some(buffer);
        REQUIRE_THAT(rstatus, IsOk());
        REQUIRE(rspan.size() == server_msg.length());
        buffer.resize(rspan.size());
        REQUIRE(buffer == server_msg);
    }

    co_await client.shutdown();
    std::cerr << "tls client return\n";
    co_return;
}

auto make_tls_server_ping_task(
    std::unique_ptr<coro::scheduler>& scheduler,
    const std::string&                client_msg,
    const std::string&                server_msg,
    const coro::net::socket_address&  endpoint,
    bool                              is_exact) -> coro::task<void>
{
    co_await scheduler->schedule();
    coro::net::tls::server server{
        scheduler,
        std::make_shared<coro::net::tls::context>(
            "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
        endpoint};

    std::cerr << "tls server accept()\n";
    auto client = co_await server.accept();
    REQUIRE(client.has_value());

    if (is_exact)
    {
        std::string buffer(client_msg.size(), '\0');
        std::cerr << "tls server read_exact()\n";
        auto [rstatus, rspan] = co_await client->read_exact(buffer);
        REQUIRE_THAT(rstatus, IsOk());
        REQUIRE(rspan.size() == client_msg.size());
        REQUIRE(buffer == client_msg);
    }
    else
    {
        std::string buffer(256, '\0');
        std::cerr << "tls server read_some()\n";
        auto [rstatus, rspan] = co_await client->read_some(buffer);
        REQUIRE_THAT(rstatus, IsOk());
        REQUIRE(rspan.size() == client_msg.size());
        buffer.resize(rspan.size());
        REQUIRE(buffer == client_msg);
    }

    std::cerr << "tls server write_all()\n";
    auto [wstatus, remaining] = co_await client->write_all(server_msg);
    REQUIRE_THAT(wstatus, IsOk());
    REQUIRE(remaining.empty());

    co_await client->shutdown();
    std::cerr << "tls server return\n";
    co_return;
}

TEST_CASE("tls_server ping server", "[tls_server]")
{
    const auto endpoint = GENERATE(
        as<coro::net::socket_address>{},
        coro::net::socket_address{"127.0.0.1", 8080},
        coro::net::socket_address{"::1", 8080, coro::net::domain_t::ipv6});

    const auto [test_name, data_size, exact] = GENERATE(
        table<std::string, size_t, bool>(
            {{"small data (read_some)", 32, false}, {"large data (read_exact)", 1024 * 1024, true}}));

    auto scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});

    std::string client_msg(data_size, 'C');
    std::string server_msg(data_size, 'S');

    DYNAMIC_SECTION("Domain: " << to_string(endpoint.domain()) << " | " << test_name)
    {
        std::cerr << "BEGIN tls_server, domain: " << to_string(endpoint.domain()) << " | " << test_name << "\n";

        coro::sync_wait(
            coro::when_all(
                make_tls_server_ping_task(scheduler, client_msg, server_msg, endpoint, exact),
                make_tls_client_ping_task(scheduler, client_msg, server_msg, endpoint, exact)));
        std::cerr << "END tls_server\n";
    }
}

constexpr static std::size_t tls_timeout_buf_size = 10;

auto make_tls_server_timeout_task(
    std::unique_ptr<coro::scheduler>& scheduler,
    const coro::net::socket_address&  bound_address,
    const std::chrono::milliseconds&  timeout_duration,
    bool                              is_exact) -> coro::task<void>
{
    co_await scheduler->schedule();
    coro::net::tls::server server{
        scheduler,
        std::make_shared<coro::net::tls::context>(
            "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
        bound_address};

    auto client_conn = co_await server.accept();
    REQUIRE(client_conn.has_value());

    if (is_exact)
    {
        std::array<std::byte, tls_timeout_buf_size> buf{};
        buf.fill(static_cast<std::byte>(0xAA));
        auto [wstatus, remaining] = co_await client_conn->write_all(buf);
        REQUIRE_THAT(wstatus, IsOk());
        REQUIRE(remaining.empty());
    }

    co_await scheduler->yield_for(timeout_duration * 2);
    co_await client_conn->shutdown();
    co_return;
}

auto make_tls_client_timeout_task(
    std::unique_ptr<coro::scheduler>& scheduler,
    const coro::net::socket_address&  addr,
    const std::chrono::milliseconds&  timeout_duration,
    bool                              is_exact) -> coro::task<void>
{
    co_await scheduler->schedule();
    coro::net::tls::client client{
        scheduler, std::make_shared<coro::net::tls::context>(coro::net::tls::verify_peer_t::no), addr};

    auto cstatus = co_await client.connect();
    REQUIRE(cstatus == coro::net::connect_status::connected);

    if (is_exact)
    {
        std::string buffer(100, '\0');
        auto [status, rspan] = co_await client.read_exact(buffer, timeout_duration);

        CHECK(status.type == coro::net::io_status::kind::timeout);
        CHECK(rspan.size() == tls_timeout_buf_size);
    }
    else
    {
        std::string buffer(10, '\0');
        auto [status, rspan] = co_await client.read_some(buffer, timeout_duration);

        CHECK(status.type == coro::net::io_status::kind::timeout);
        CHECK(rspan.empty());
    }

    co_await client.shutdown();
    co_return;
}

TEST_CASE("tls_server timeout", "[tls_server]")
{
    auto scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});

    coro::net::socket_address       address{"127.0.0.1", 8080};
    const std::chrono::milliseconds timeout_duration{50};
    auto                            exact = GENERATE(true, false);

    DYNAMIC_SECTION("exact: " << exact)
    {
        coro::sync_wait(
            coro::when_all(
                make_tls_server_timeout_task(scheduler, address, timeout_duration, exact),
                make_tls_client_timeout_task(scheduler, address, timeout_duration, exact)));
    }
}

TEST_CASE("tls_server graceful shutdown via socket", "[tls_server]")
{
    std::cerr << "BEGIN tls_server graceful shutdown via socket\n";
    auto scheduler = coro::scheduler::make_unique(
        coro::scheduler::options{.execution_strategy = coro::scheduler::execution_strategy_t::process_tasks_inline});
    coro::net::tls::server server{
        scheduler,
        std::make_shared<coro::net::tls::context>(
            "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
        {"127.0.0.1", 8080}};
    coro::event started{};

    auto make_accept_task = [](coro::net::tls::server& server, coro::event& started) -> coro::task<void>
    {
        started.set();
        auto client = co_await server.accept();
        REQUIRE_FALSE(client.has_value());
        REQUIRE(client.error().type == coro::net::io_status::kind::cancelled);
    };

    scheduler->spawn_detached(make_accept_task(server, started));

    coro::sync_wait(started);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    server.shutdown();

    scheduler->shutdown();
    std::cerr << "END tls_server graceful shutdown via socket\n";
}

TEST_CASE("tls_server shutdown after accept timeout", "[tls_server]")
{
    auto scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});
    coro::net::tls::server server{
        scheduler,
        std::make_shared<coro::net::tls::context>(
            "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
        {"127.0.0.1", 0}};

    auto client = coro::sync_wait(server.accept(std::chrono::milliseconds{10}));
    REQUIRE_FALSE(client.has_value());
    REQUIRE(client.error().type == coro::net::io_status::kind::timeout);

    auto make_accept_task = [](coro::net::tls::server& server) -> coro::task<void>
    {
        auto client = co_await server.accept(std::chrono::milliseconds{500});
        REQUIRE_FALSE(client.has_value());
        REQUIRE(client.error().type == coro::net::io_status::kind::cancelled);
    };

    auto make_shutdown_task = [](std::unique_ptr<coro::scheduler>& scheduler,
                                 coro::net::tls::server&           server) -> coro::task<void>
    {
        co_await scheduler->schedule();
        server.shutdown();
    };

    coro::sync_wait(coro::when_all(make_accept_task(server), make_shutdown_task(scheduler, server)));
}

TEST_CASE("tls_server handshake error handling", "[tls_server]")
{
    auto scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});
    const coro::net::socket_address endpoint{"127.0.0.1", 8080};

    auto server_task = [&scheduler, &endpoint]() -> coro::task<void>
    {
        co_await scheduler->schedule();
        coro::net::tls::server server{
            scheduler,
            std::make_shared<coro::net::tls::context>(
                "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
            endpoint};

        auto client = co_await server.accept(std::chrono::milliseconds{500});
        REQUIRE_FALSE(client.has_value());
        CHECK(client.error().is_tls_error());
        CHECK_FALSE(client.error().message().empty());
    };

    auto bad_client_task = [&scheduler, &endpoint]() -> coro::task<void>
    {
        co_await scheduler->schedule();
        coro::net::tcp::client client{scheduler, endpoint};
        REQUIRE(co_await client.connect() == coro::net::connect_status::connected);

        const std::string garbage = "GET / HTTP/1.1\r\nHost: localhost\r\n\r\n";
        auto [wstatus, remaining] = co_await client.write_all(garbage);
        REQUIRE_THAT(wstatus, IsOk());
        REQUIRE(remaining.empty());
    };

    coro::sync_wait(coro::when_all(server_task(), bad_client_task()));
}

TEST_CASE("tls_server peer clean close", "[tls_server]")
{
    auto scheduler =
        coro::scheduler::make_unique(coro::scheduler::options{.pool = coro::thread_pool::options{.thread_count = 1}});
    const coro::net::socket_address endpoint{"127.0.0.1", 8080};

    auto server_task = [&scheduler, &endpoint]() -> coro::task<void>
    {
        co_await scheduler->schedule();
        coro::net::tls::server server{
            scheduler,
            std::make_shared<coro::net::tls::context>(
                "cert.pem", coro::net::tls::tls_file_type::pem, "key.pem", coro::net::tls::tls_file_type::pem),
            endpoint};

        auto client = co_await server.accept();
        REQUIRE(client.has_value());

        std::string buf(64, '\0');
        auto [rstatus, rspan] = co_await client->read_some(buf);
        CHECK_THAT(rstatus, IsError(coro::net::io_status::kind::closed));
        CHECK(rspan.empty());

        co_await client->shutdown();
    };

    auto client_task = [&scheduler, &endpoint]() -> coro::task<void>
    {
        co_await scheduler->schedule();
        coro::net::tls::client client{
            scheduler, std::make_shared<coro::net::tls::context>(coro::net::tls::verify_peer_t::no), endpoint};

        REQUIRE(co_await client.connect() == coro::net::connect_status::connected);
        co_await client.shutdown();
    };

    coro::sync_wait(coro::when_all(server_task(), client_task()));
}

TEST_CASE("~tls_server", "[tls_server]")
{ std::cerr << "[~tls_server]\n\n"; }

    #endif // LIBCORO_FEATURE_TLS
#endif     // LIBCORO_FEATURE_NETWORKING

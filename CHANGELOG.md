# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- `io_status::kind::tls_error` and `io_status::is_tls_error()`, with `io_status::message()` formatting OpenSSL errors via `ERR_error_string_n` when `LIBCORO_FEATURE_TLS` is enabled [@PyXiion]

### Changed
- **Breaking:** `coro::net::tls::client` now matches `coro::net::tcp::client` semantics: `recv()`/`send()` are replaced by `read_some()`, `read_exact()`, `write_some()`, and `write_all()` returning `std::pair<io_status, std::span<element_type>>` with `std::chrono::milliseconds timeout = 0ms`, and `connect()` now returns `coro::net::connect_status` [@PyXiion]
- **Breaking:** `coro::net::tls::server::accept()` now polls internally, takes `std::chrono::milliseconds timeout = 0ms` covering both TCP accept and the TLS handshake, and returns `coro::task<expected<coro::net::tls::client, io_status>>`; `tls::server::poll()` is now private [@PyXiion]
- `tls::client` now caches edge-triggered readiness and checks `SSL_has_pending()` before polling, avoiding redundant `poll()` calls (TLS thread-pool echo benchmark improved from ~113k to ~197k ops/s) [@PyXiion]

### Removed
- **Breaking:** `coro::net::tls::recv_status`, `coro::net::tls::send_status`, and `coro::net::tls::connection_status` (`coro/net/tls/{recv_status,send_status,connection_status}.hpp`); use `coro::net::io_status` and `coro::net::connect_status` instead [@PyXiion]

### Fixed
- `tls::client` now tracks a single deadline across TCP connect + TLS handshake and multi-step `WANT_READ`/`WANT_WRITE` polls, preventing total wait time from exceeding the caller's timeout [@PyXiion]
- `tls::client` now skips `SSL_shutdown()` in `~client()` after fatal `SSL_ERROR_SSL` or `SSL_ERROR_SYSCALL` errors, since OpenSSL forbids calling `SSL_shutdown()` on failed connections and doing so could block for the 30s shutdown timeout [@PyXiion]
- Release workflow now preserves referenced `[...]` link definitions from the bottom of `CHANGELOG.md` when extracting release notes, so PR and author links don't render as broken text on GitHub Releases [@PyXiion]

## [0.17.0] - 2026-11-22

### Added
- `io_status::kind::unknown` [#444] [@jbaldwin]
- This changelog [#465] [@PyXiion]
- Release workflow that publishes a GitHub release with notes from this changelog when a `vX.Y.Z` tag is pushed [#465] [@PyXiion]

### Changed
- `coro::scheduler` no longer takes a lock when scheduling or resuming tasks; they are enqueued on an atomic waiter list and run in order. Directly resumed `std::coroutine_handle<>`s allocate a `schedule_operation`, `co_await`ed tasks do not. Operations with timeouts via `poll_info` still use a global lock [#444] [@jbaldwin]
- `-Wall`, `-Wextra` and `/W4` are now private to the project instead of being propagated to consumers [#457] [@daantimmer]
- Removed the `-pipe` compile flag [#456] [@jbaldwin]
- **Breaking:** `coro::thread_pool` now uses per-worker LIFO queues with work stealing instead of one shared FIFO queue, so recursive fork-join workloads run depth first and use far less memory (nqueens peak RSS 5.66 GiB -> 11 MiB). External submissions, `resume()`, `yield()` and `spawn_*` still use the shared FIFO queue, which workers check periodically to avoid starvation [#460] [@PyXiion]
- **Breaking:** `schedule()` called from a pool worker now runs local work in LIFO order; use `yield()` to give other queued tasks a turn [#460] [@PyXiion]
- **Breaking:** `coro::scheduler::process_events()` now returns `bool` [#460] [@PyXiion]
- `thread_pool` shutdown rejects new publications and drains accepted resumptions. Tasks suspended on external events must be joined before shutting down the pool [#460] [@PyXiion]

### Removed
- **Breaking:** `thread_pool::size()`, `thread_pool::queue_size()` and `scheduler::size()`. Use `empty()` where available [#460] [@PyXiion]

### Fixed
- `coro::task_group` no longer blocks forever when awaited without any tasks having been started [#451] [@ripose-jp]
- Android CI uses `android-actions/setup-android@v4` [#463] [@jbaldwin]
- `coro::scheduler::poll()` no longer leaves a poll registration behind after returning, which let a later event make the event loop read a freed `poll_info`. Registrations, including the stop token's pipe, are now removed only after the coroutine has suspended, for both epoll and kqueue [#462] [@Sola1Go] [@PyXiion] [@jbaldwin]


[#444]: https://github.com/jbaldwin/libcoro/pull/444
[#451]: https://github.com/jbaldwin/libcoro/pull/451
[#456]: https://github.com/jbaldwin/libcoro/pull/456
[#457]: https://github.com/jbaldwin/libcoro/pull/457
[#460]: https://github.com/jbaldwin/libcoro/pull/460
[#462]: https://github.com/jbaldwin/libcoro/pull/462
[#463]: https://github.com/jbaldwin/libcoro/pull/463
[#465]: https://github.com/jbaldwin/libcoro/pull/465
[@PyXiion]: https://github.com/PyXiion
[@jbaldwin]: https://github.com/jbaldwin
[@ripose-jp]: https://github.com/ripose-jp
[@daantimmer]: https://github.com/daantimmer
[@Sola1Go]: https://github.com/Sola1Go
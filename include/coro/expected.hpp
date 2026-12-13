#pragma once

#include <version>

#if defined(__cpp_lib_expected) && (__cpp_lib_expected >= 202202L)
    #include <expected>
namespace coro
{
template<typename T, typename E>
using expected = std::expected<T, E>;

template<typename E>
using unexpected = std::unexpected<E>;
} // namespace coro
#else
    #include "coro/detail/tl_expected.hpp"
namespace coro
{
template<typename T, typename E>
using expected = tl::expected<T, E>;

template<typename E>
using unexpected = tl::unexpected<E>;
} // namespace coro
#endif

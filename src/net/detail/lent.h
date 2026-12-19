//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The lent operations of net's handles (DESIGN 825 point 2, 827): a read,
// a write or a datagram over memory the caller keeps alive — a buffer of
// its frame, a std::string, a block it holds by a raw pointer — that has
// no owner a slice could hold. A synchronous form uses the memory until it
// returns; an async form until its task, awaited at once, ends. Never on an
// empty handle. The handles' own async forms take a slice, which their
// frame holds; these are the library's, for what it reads and writes in
// its own buffers. Bodies in src/net/connection.cpp, src/net/socket.cpp
// and src/net/http/websocket.cpp.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::http {
    class websocket;
}

namespace sgcl::inline v1::net::detail {
    SGCL_API expected<size_t, io::error> lent_read(const connection& c, span<byte> buffer);

    SGCL_API async::task<expected<size_t, io::error>> async_lent_read(const connection& c, span<byte> buffer) noexcept;

    // All of the buffer, or unexpected_eof with the count read
    SGCL_API expected<size_t, io::error> lent_read_full(const connection& c, span<byte> buffer);

    SGCL_API async::task<expected<size_t, io::error>> async_lent_read_full(const connection& c, span<byte> buffer) noexcept;

    SGCL_API expected<size_t, io::error> lent_write(const connection& c, span<const byte> data);

    SGCL_API async::task<expected<size_t, io::error>> async_lent_write(const connection& c, span<const byte> data) noexcept;

    // Text where it lies (a std::string, a std::string_view, a literal)
    SGCL_API expected<size_t, io::error> lent_write(const connection& c, std::string_view text);

    SGCL_API async::task<expected<size_t, io::error>> async_lent_write(const connection& c, std::string_view text) noexcept;

    SGCL_API async::task<expected<udp::datagram, io::error>> async_lent_receive_from(const udp::socket& s, span<byte> buffer) noexcept;

    SGCL_API async::task<expected<size_t, io::error>> async_lent_send_to(const udp::socket& s, span<const byte> data, const endpoint& to) noexcept;

    SGCL_API async::task<expected<size_t, io::error>> async_lent_send(const udp::socket& s, span<const byte> data) noexcept;

    // A message of bytes (body in src/net/http/websocket.cpp); a secret
    // one (a login's packet) uncompressed, the frame's copies of it zeroed
    // when the write ends (DESIGN 1033)
    SGCL_API async::task<expected<void, io::error>> async_lent_send(const http::websocket& w, span<const byte> data, bool secret = false) noexcept;
}

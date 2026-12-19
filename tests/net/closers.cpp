//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: the members of io's family of the streams that close (DESIGN 661,
// RULES §4 "Shared interfaces"; io's side: tests/io/closers.cpp). A
// connection and an SFTP file list io::family::closer in their families
// line and meet its contract. What closes in net without being
// a stream — a socket of datagrams, a listener, a websocket, a client's
// session — declares nothing; it passes the structural requirement as a
// type of the program's with such a close would, and a server, whose close
// gives nothing, does not.
#include <tests/types.h>
#include <tests/expected_access.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/io/family.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/net.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/http.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/sftp.h>

#include <string>


// The structural questions the families' contracts answer (io/family.h): a
// type with the method, declared or not; the async half is no family
template<class T>
constexpr bool has_close = sgcl::io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>>; };

template<class T>
concept has_async_read = requires(std::remove_cvref_t<T>& t, const sgcl::slice<sgcl::byte>& b) { { t.async_read(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

template<class T>
concept has_async_write = requires(std::remove_cvref_t<T>& t, const sgcl::slice<const sgcl::byte>& b) { { t.async_write(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

using namespace sgcl;

namespace {
    template<class T>
    constexpr bool declares = sgcl::req::declares<T, io::family::closer>;

    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }
}

static_assert(declares<net::connection> && sgcl::req::declares<net::connection, io::family::closer> && has_async_close<net::connection>);
static_assert(declares<net::sftp::file> && sgcl::req::declares<net::sftp::file, io::family::closer> && has_async_close<net::sftp::file>);

// Closers that are no streams: outside the family, structurally closers
static_assert(!declares<net::udp::socket> && has_close<net::udp::socket>);
static_assert(!declares<net::listener> && has_close<net::listener>);
static_assert(!declares<net::dtls::connection> && has_close<net::dtls::connection>);
static_assert(!declares<net::http::websocket> && has_close<net::http::websocket>);
static_assert(!declares<net::imap::client> && has_close<net::imap::client>);
static_assert(!declares<net::sftp::client> && has_close<net::sftp::client>);

// A server's close gives nothing: no closer at all; a response writer has no close
static_assert(!declares<net::http::server> && !has_close<net::http::server>);
static_assert(!declares<net::http::response_writer> && !has_close<net::http::response_writer>);

// The handles stay one word
static_assert(sizeof(net::connection) == sizeof(void*) && sizeof(net::sftp::file) == sizeof(void*));

// A connection closed through the requirement: the peer reads what came
// before and then the end, the connection says it is closed, a second close
// does nothing, and a write after it is io::errc::closed. The pair in memory
// buffers nothing (a write waits for the read that takes it): the write runs
// in a task
TEST(NetClosers_Tests, AConnectionClosedThroughTheRequirement) {
    auto [a, b] = net::connection::in_memory();
    auto sender = async::spawn([](net::connection c) -> async::task<expected<size_t, io::error>> {
        co_return co_await c.async_write(string("before the close"));
    }(a));
    tracked_ptr block = make_tracked<array<byte, 16>>();
    slice<byte> into(block, block->data(), block->size());
    auto got = b.read_full(into);
    ASSERT_TRUE(got);
    EXPECT_EQ(*got, 16u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(block->data()), 16), "before the close");
    ASSERT_TRUE(sender.wait());
    ASSERT_TRUE(close_it(a));
    EXPECT_TRUE(a.is_closed());
    EXPECT_TRUE(close_it(a));
    auto end = b.read(into);
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
    auto late = a.write("after");
    ASSERT_FALSE(late);
    EXPECT_EQ(late.error().code(), io::make_error_code(io::errc::closed));
}

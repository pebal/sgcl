//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::jsonrpc::client::close() (DESIGN 1351): the HTTP client the handle
// made (client(url)) closed whole; one the program gave left open, its idle
// connections closed; a call after it answers io::errc::closed, for every
// copy; an empty handle throws logic_error. On the old code the handle had
// no close(): the old-code run drops the call, and a call after it is sent.
#include <tests/types.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/net/http.h>
#include <sgcl/net/jsonrpc.h>
#include <src/net/http/client_state.h>
#include <src/net/jsonrpc/client_state.h>

#include <gtest/gtest.h>

#include <mutex>
#include <string>

using namespace sgcl;

namespace {
    namespace rpc = sgcl::net::jsonrpc;
    namespace http = sgcl::net::http;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // A service answering every call with the result 3 for the id 1
    http::server sum_service() {
        http::server srv;
        srv.route("POST /rpc", [](http::request, http::response_writer w) {
            w.set_header("Content-Type", "application/json");
            w.write("{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":3}");
        });
        return srv;
    }

    size_t idle_of(const http::client& c) {
        http::detail::Pool& p = *http::detail::ClientAccess::pool(c);
        std::lock_guard<std::mutex> g(p.lock);
        size_t n = 0;
        for (auto& [k, list] : p.idle) {
            n += list.size();
        }
        return n;
    }
}

TEST(JsonrpcClientClose_Tests, ClosesTheClientItMade) {
    http::test_server ts(sum_service());
    rpc::client c(string::concat(ts.url(), "/rpc"));
    auto first = c.call("sum");
    ASSERT_TRUE(first) << text(first.error().message());
    const http::client& made = sgcl::detail::HandleWord::word(c)->http;
    EXPECT_EQ(idle_of(made), 1u);
    const rpc::client copy = c;
    copy.close();
    EXPECT_TRUE(http::detail::ClientAccess::pool(made)->closed.load()) << "the client the handle made is open";
    EXPECT_EQ(idle_of(made), 0u);
    auto later = c.call("sum");
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), io::errc::closed) << text(later.error().message());
    auto note = c.notify("ping");
    ASSERT_FALSE(note);
    EXPECT_EQ(note.error().code(), io::errc::closed);
    c.close();   // twice: nothing more
}

TEST(JsonrpcClientClose_Tests, EndsItsUseOfAGivenClient) {
    http::test_server ts(sum_service());
    const string url = string::concat(ts.url(), "/rpc");
    http::client given;
    rpc::client c(url, given);
    ASSERT_TRUE(c.call("sum"));
    EXPECT_EQ(idle_of(given), 1u);
    c.close();
    EXPECT_EQ(idle_of(given), 0u) << "the idle connection of the given client's pool left";
    auto later = c.call("sum");
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), io::errc::closed);
    auto still = given.post(url, "application/json", "{}");   // the program's client stays open
    ASSERT_TRUE(still) << text(still.error().message());
    EXPECT_EQ(still->status(), 200);
}

TEST(JsonrpcClientClose_Tests, AnEmptyHandleThrows) {
    rpc::client none;
    EXPECT_THROW(none.close(), std::logic_error);
}

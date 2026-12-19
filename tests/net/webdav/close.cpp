//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav::client::close() (DESIGN 1351): the Basic credential zeroed,
// the HTTP client the handle made closed whole, one the program gave left
// open with its idle connections closed; a call after it answers
// io::errc::closed, for every copy; an empty handle throws logic_error. On
// the old code the handle had no close(): the old-code run drops the call,
// and a call after it is sent.
#include <tests/types.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>
#include <src/net/http/client_state.h>
#include <src/net/webdav/client_state.h>

#include <gtest/gtest.h>

#include <atomic>
#include <mutex>
#include <string>

using namespace sgcl;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // A file at /dav/hello.txt; the Authorization of each request kept
    http::server one_file(tracked_ptr<std::atomic<int>> authorized) {
        http::server srv;
        srv.route("GET /dav/hello.txt", [authorized](http::request r, http::response_writer w) {
            if (!r.header("Authorization").empty()) {
                authorized->fetch_add(1);
            }
            w.write("hello");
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

TEST(WebdavClientClose_Tests, ClosesTheClientItMadeAndItsCredential) {
    tracked_ptr<std::atomic<int>> authorized = make_tracked<std::atomic<int>>(0);
    http::test_server ts(one_file(authorized));
    dav::client c(string::concat(ts.url(), "/dav/"), {.user = "alice", .password = "secret"});
    auto first = c.read("/hello.txt");
    ASSERT_TRUE(first) << text(first.error().message());
    EXPECT_EQ(text(*first), "hello");
    EXPECT_EQ(authorized->load(), 1);
    const http::client& made = sgcl::detail::HandleWord::word(c)->http;
    const dav::client copy = c;
    copy.close();
    EXPECT_TRUE(http::detail::ClientAccess::pool(made)->closed.load()) << "the client the handle made is open";
    EXPECT_TRUE(sgcl::detail::HandleWord::word(c)->authorization.empty()) << "the Basic credential left";
    auto later = c.read("/hello.txt");
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), io::errc::closed) << text(later.error().message());
    auto mk = c.mkdir("/x");
    ASSERT_FALSE(mk);
    EXPECT_EQ(mk.error().code(), io::errc::closed);
    EXPECT_EQ(authorized->load(), 1);
    c.close();   // twice: nothing more
}

TEST(WebdavClientClose_Tests, EndsItsUseOfAGivenClient) {
    tracked_ptr<std::atomic<int>> authorized = make_tracked<std::atomic<int>>(0);
    http::test_server ts(one_file(authorized));
    http::client given;
    dav::client c(string::concat(ts.url(), "/dav/"), given);
    ASSERT_TRUE(c.read("/hello.txt"));
    EXPECT_EQ(idle_of(given), 1u);
    c.close();
    EXPECT_EQ(idle_of(given), 0u) << "the idle connection of the given client's pool left";
    auto later = c.read("/hello.txt");
    ASSERT_FALSE(later);
    EXPECT_EQ(later.error().code(), io::errc::closed);
    auto still = given.get(string::concat(ts.url(), "/dav/hello.txt"));   // the program's client stays open
    ASSERT_TRUE(still) << text(still.error().message());
    EXPECT_EQ(still->status(), 200);
}

TEST(WebdavClientClose_Tests, AnEmptyHandleThrows) {
    dav::client none;
    EXPECT_THROW(none.close(), std::logic_error);
}

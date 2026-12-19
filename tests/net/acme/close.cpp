//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::acme::client::close() (DESIGN 1351): the HTTP client is the
// program's (options::http, its default counted so): its idle connections
// closed, the client itself left open; the copy of its credentials zeroed,
// the nonces dropped; a request after it answers io::errc::closed, for
// every copy. On the old code the client had no close(): the old-code run
// drops the call, and a request after it is sent.
#include <tests/types.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/acme/test_server.h>
#include <sgcl/net/http.h>
#include <src/net/acme/client_state.h>
#include <src/net/http/client_state.h>

#include <gtest/gtest.h>

#include <mutex>
#include <string>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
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

TEST(AcmeClientClose_Tests, EndsItsUseOfTheClientAndRefusesLaterRequests) {
    net::acme::test_server ca;
    net::acme::client::options o;
    o.http.credentials = http::credentials{string("ann"), crypto::secret_text("a password")};
    net::acme::client c(ca.directory_url(), net::acme::account_key(), o);
    auto d = c.directory();
    ASSERT_TRUE(d.has_value()) << text(d.error().message());
    auto a = c.register_account({.contact = {"mailto:a@example.test"}, .terms_agreed = true});
    ASSERT_TRUE(a.has_value()) << text(a.error().message());
    auto& st = *sgcl::detail::HandleWord::word(c);
    EXPECT_GE(idle_of(st.http), 1u);
    const net::acme::client copy = c;
    copy.close();
    EXPECT_EQ(idle_of(st.http), 0u) << "the idle connection left";
    EXPECT_FALSE(http::detail::ClientAccess::pool(st.http)->closed.load()) << "the program's client closed";
    {
        std::lock_guard<std::mutex> g(st.lock);
        EXPECT_TRUE(st.nonces.empty()) << "the nonces kept";
    }
    auto later = c.account();
    ASSERT_FALSE(later.has_value());
    EXPECT_EQ(later.error().code(), io::errc::closed) << text(later.error().message());
    c.close();   // twice: nothing more
}

// A nonce the answer of a request in flight at close() brings back is not
// kept: the client's state is called as the request's end calls it (the
// order no test of the wire can choose). On the old code the nonce went
// into the list close() had emptied (fix round 1; the old code c252b9c30)
TEST(AcmeClientClose_Tests, ANonceAnAnswerBringsAfterCloseIsNotKept) {
    net::acme::client c("http://127.0.0.1:1/directory", net::acme::account_key());
    c.close();
    auto& st = *sgcl::detail::HandleWord::word(c);
    st.keep_nonce(string("a-nonce-of-an-answer"));
    std::lock_guard<std::mutex> g(st.lock);
    EXPECT_TRUE(st.nonces.empty()) << "a nonce kept after close()";
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// http: reverse_proxy's balancing::consistent_hash (DESIGN 522 item 9): a
// key sticks to one backend; two proxies of one list agree; a backend
// taken out of the list moves only its own keys; a backend that fails sends
// its keys to one neighbour, the same for every request of the key; a
// request without the key goes in turn; each kind of key (the client's
// address, a header, a cookie, a parameter); the ring's points.
#include <tests/types.h>
#include <sgcl/net/http/http.h>

#include <map>
#include <set>
#include <string>

using namespace sgcl;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    struct Named {
        net::http::test_server ts;

        explicit Named(const std::string& name)
        : ts([name](net::http::request, net::http::response_writer w) { w.write(sgcl::string(name)); }) {
        }
    };

    sgcl::string dead_url() {
        auto l = *net::tcp::listen("127.0.0.1:0");
        auto port = l.local_endpoint().port();
        (void)l.close();
        return sgcl::string("http://127.0.0.1:" + std::to_string(port));
    }

    using hash_key = net::http::reverse_proxy::hash_key;

    net::http::reverse_proxy hashing(const vector<sgcl::string>& urls, hash_key key = hash_key::header("X-User"), size_t points = 160) {
        net::http::reverse_proxy::options o;
        o.policy = net::http::reverse_proxy::balancing::consistent_hash;
        o.key = key;
        o.ring_points = points;
        return net::http::reverse_proxy(urls, o);
    }

    // The backend that answered a request of the user (and the path's query)
    std::string ask(const net::http::reverse_proxy& p, const std::string& user, const char* header = "X-User", const std::string& target = "/") {
        auto req = net::http::test_request("GET", sgcl::string(target));
        if (!user.empty()) {
            req.set_header(sgcl::string(header), sgcl::string(user));
        }
        net::http::response_recorder rec;
        p(req, rec.writer()).wait();
        return rec.status() == 200 ? text(rec.body()) : "error " + std::to_string(rec.status());
    }
}

TEST(HttpReverseProxyHash, KeysStick) {
    Named a("a"), b("b"), c("c");
    auto p = hashing({a.ts.url(), b.ts.url(), c.ts.url()});
    std::set<std::string> used;
    for (int u = 0; u < 60; ++u) {
        std::string user = "user" + std::to_string(u);
        std::string first = ask(p, user);
        ASSERT_NE(first.rfind("error", 0), 0u) << first;
        used.insert(first);
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(ask(p, user), first) << user;
        }
    }
    EXPECT_EQ(used.size(), 3u);   // sixty users spread over all three
    // a second proxy of the same list agrees
    auto q = hashing({a.ts.url(), b.ts.url(), c.ts.url()});
    for (int u = 0; u < 60; ++u) {
        std::string user = "user" + std::to_string(u);
        EXPECT_EQ(ask(q, user), ask(p, user));
    }
}

TEST(HttpReverseProxyHash, RemovingABackendMovesOnlyItsKeys) {
    Named a("a"), b("b"), c("c"), d("d"), e("e");
    auto five = hashing({a.ts.url(), b.ts.url(), c.ts.url(), d.ts.url(), e.ts.url()});
    auto four = hashing({a.ts.url(), b.ts.url(), c.ts.url(), d.ts.url()});
    int on_e = 0, moved = 0;
    const int n = 400;
    for (int u = 0; u < n; ++u) {
        std::string user = "k" + std::to_string(u);
        std::string before = ask(five, user), after = ask(four, user);
        if (before == "e") {
            ++on_e;
            EXPECT_NE(after, "e");
        } else {
            moved += before != after;
        }
    }
    EXPECT_EQ(moved, 0);
    EXPECT_GT(on_e, n / 10);   // about a fifth were e's
    EXPECT_LT(on_e, n * 3 / 10);
}

TEST(HttpReverseProxyHash, AFailedBackendsKeysGoToOneNeighbour) {
    Named a("a"), b("b"), c("c");
    sgcl::string dead = dead_url();
    auto p = hashing({a.ts.url(), b.ts.url(), c.ts.url(), dead});
    for (int u = 0; u < 40; ++u) {
        std::string user = "f" + std::to_string(u);
        std::string first = ask(p, user);
        EXPECT_NE(first.rfind("error", 0), 0u) << user << " " << first;
        EXPECT_EQ(ask(p, user), first) << user;
    }
}

TEST(HttpReverseProxyHash, WithoutTheKeyInTurn) {
    Named a("a"), b("b");
    auto p = hashing({a.ts.url(), b.ts.url()});
    std::string order;
    for (int i = 0; i < 4; ++i) {
        order += ask(p, "");
    }
    EXPECT_TRUE(order == "abab" || order == "baba") << order;
}

TEST(HttpReverseProxyHash, EachKindOfKey) {
    Named a("a"), b("b"), c("c");
    vector<sgcl::string> urls = {a.ts.url(), b.ts.url(), c.ts.url()};
    // the client's address: every request of the loopback's one address to one backend
    {
        auto p = hashing(urls, hash_key::ip());
        net::http::server s;
        s.route("/", p);
        net::http::test_server front(s);
        std::set<std::string> seen;
        for (int i = 0; i < 6; ++i) {
            auto r = front.client().get(front.url() + sgcl::string("/"));
            ASSERT_TRUE(r);
            seen.insert(text(*r->text()));
        }
        EXPECT_EQ(seen.size(), 1u);
    }
    // a cookie
    {
        auto p = hashing(urls, hash_key::cookie("session"));
        std::string one = ask(p, "session=s1; other=x", "Cookie");
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(ask(p, "other=y; session=s1", "Cookie"), one);
        }
    }
    // a parameter
    {
        auto p = hashing(urls, hash_key::query("tenant"));
        std::string one = ask(p, "", "X", "/x?tenant=t1");
        for (int i = 0; i < 3; ++i) {
            EXPECT_EQ(ask(p, "", "X", "/y?a=1&tenant=t1"), one);
        }
    }
    EXPECT_EQ(hash_key::cookie("s"), hash_key::cookie("s"));
    EXPECT_FALSE(hash_key::cookie("s") == hash_key::header("s"));
    EXPECT_EQ(hash_key::ip().from, hash_key::source::ip);
    EXPECT_TRUE(hash_key::ip().name.empty());
}

TEST(HttpReverseProxyHash, RingPointsAndOneBackend) {
    Named a("a"), b("b");
    // a ring of one point a backend still balances, and zero points is taken as the default
    for (size_t points : {size_t(1), size_t(0), size_t(1000)}) {
        auto p = hashing({a.ts.url(), b.ts.url()}, hash_key::header("X-User"), points);
        std::string first = ask(p, "u");
        EXPECT_EQ(ask(p, "u"), first);
    }
    // one backend: never hashed
    auto one = hashing({a.ts.url()});
    EXPECT_EQ(ask(one, "u"), "a");
    EXPECT_EQ(ask(one, ""), "a");
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// acme::test_server as an object (DESIGN 675): a move hands the server on
// and leaves the source moved-from, closed for nothing; a test_server held
// by a managed object that becomes garbage, closed or not, is destroyed by
// the sweep without touching a state that dies with it.
#include <tests/net/acme/acme_test.h>
#include <tests/common/eventually.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <atomic>
#include <cstdlib>
#include <vector>

using namespace sgcl;
using namespace acme_test;

namespace {
    // The directory's status through a client of its own, or 0 when the
    // server is not reached
    int directory_status(const sgcl::string& url) {
        net::http::client c;
        auto r = c.get(url);
        if (!r) {
            return 0;
        }
        (void)r->text();
        return r->status();
    }

    bool refuses(uint16_t port) {
        return !net::tcp::connect(net::endpoint(net::ip_address::v4(127, 0, 0, 1), port));
    }
}

// C3: tracked_ptr's move is a copy (RULES, pitfall 25), so a moved-from
// test_server kept the state, and its destructor closed the server the
// moved-to one serves: the old code refused the second request
// ("Connection refused"). The move constructor and the move assignment
TEST(AcmeTestServer_Tests, AMovedServerServesAfterItsSourceDies) {
    optional<net::acme::test_server> a;
    a.emplace();
    net::acme::test_server b(std::move(*a));
    const sgcl::string url = b.directory_url();
    ASSERT_EQ(directory_status(url), 200);
    a.reset();   // the moved-from server destroyed
    EXPECT_EQ(directory_status(url), 200) << "the moved-from server's destructor closed the server";

    optional<net::acme::test_server> c;
    c.emplace();
    net::acme::test_server d;
    const sgcl::string replaced = d.directory_url();
    const sgcl::string moved = c->directory_url();
    d = std::move(*c);   // closes the server d held
    EXPECT_EQ(directory_status(replaced), 0);
    c.reset();
    EXPECT_EQ(directory_status(moved), 200) << "the moved-from server's destructor closed the server";
    EXPECT_EQ(d.directory_url(), moved);
}

// The moved-from server answers as a server closed for nothing (as
// http::test_server's): no URL, no roots, no orders or certificates, close()
// does nothing; what would change its state is a mistake of the program
// (invalid_argument). Its assignment from a live one makes it that server
TEST(AcmeTestServer_Tests, MovedFrom) {
    net::acme::test_server a;
    const sgcl::string url = a.directory_url();
    net::acme::test_server b(std::move(a));
    EXPECT_EQ(a.directory_url(), "");
    EXPECT_EQ(a.orders(), 0u);
    EXPECT_EQ(a.certificates(), 0u);
    EXPECT_TRUE(a.roots().empty());
    EXPECT_THROW(a.fail_next(net::acme::errc::rate_limited), invalid_argument);
    EXPECT_THROW(a.set_renewal_window(time::datetime(), time::datetime()), invalid_argument);
    a.close();   // nothing
    a = std::move(a);   // the same object: nothing
    EXPECT_EQ(directory_status(url), 200);
    a = std::move(b);
    EXPECT_EQ(a.directory_url(), url);
    EXPECT_EQ(b.directory_url(), "");
    EXPECT_EQ(directory_status(url), 200);
}

// C2: a test_server held by a managed object that becomes garbage. Serving,
// its routes hold its state (the serving roots the server), so the state
// lives and the destructor, in the sweep, closes the server: its port
// refuses after. Closed first, nothing holds the state but the test_server,
// which dies with it in one sweep: the old destructor called close(), whose
// `_s->srv.close()` read a state destroyed first, and the collector's
// thread crashed (SIGSEGV, 2 of 2 in the audit's probe). In a process of
// its own; the states' page made before the holders' (a Release build
// sweeps page after page), and a Debug build names a holder to the sweep
// first (collector_debug.h: sweep_first)
namespace {
    struct HoldsAnAcmeServer {
        net::acme::test_server ts;
        ~HoldsAnAcmeServer() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    SGCL_NOINLINE void make_an_acme_server_first() {
        net::acme::test_server first;
        first.close();
    }

    SGCL_NOINLINE void drop_held_acme_servers(int n, bool closed, std::vector<uint16_t>& ports) {
        for (int i = 0; i < n; ++i) {
            tracked_ptr<HoldsAnAcmeServer> h = make_tracked<HoldsAnAcmeServer>();   // tracked: a unique_ptr would destroy it here
            ports.push_back(net::url::parse(h->ts.directory_url())->port().value_or(0));
            if (closed) {
                h->ts.close();
            }
#if !defined(NDEBUG)
            if (i == 0) {
                sgcl::detail::sweep_first(h.get());
            }
#endif
        }
    }

    // 0: every holder destroyed and every port refusing; 1, 2: not
    int held_acme_servers_in_the_sweep(int n, bool closed) {
        make_an_acme_server_first();
        const int before = HoldsAnAcmeServer::destroyed;
        std::vector<uint16_t> ports;
        drop_held_acme_servers(n, closed, ports);
        for (int i = 0; i < 30 && HoldsAnAcmeServer::destroyed - before < n; ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        if (HoldsAnAcmeServer::destroyed - before != n) {
            return 1;
        }
        for (auto port : ports) {   // 30 s a net, not a measure
            if (!test_wait::eventually([&] { return refuses(port); })) {
                return 2;
            }
        }
        return 0;
    }
}

TEST(AcmeTestServer_Tests, AServerInAGarbageObjectIsDestroyedInTheSweep) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    for (bool closed : {true, false}) {
        for (int n : {8, 32}) {
            EXPECT_EXIT(std::_Exit(held_acme_servers_in_the_sweep(n, closed)), ::testing::ExitedWithCode(0), "") << n << (closed ? " closed" : " serving") << " holders";
        }
    }
}

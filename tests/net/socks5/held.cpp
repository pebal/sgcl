//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The list of the connections a socks5::server holds open (DESIGN 1479): an
// end takes its entry out in constant work, at any count of tunnels (RULES
// §5, the group rules). Before (round 0) an end scanned the list for its
// connection, and so did a client's end: n ends cost O(n^2). The work is
// counted, not timed: let_go answers the entries it touched (1, or 2 where
// the last one moved into the place), the same per end at n and at 4n
#include <tests/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/socks5.h>
#include <src/net/socks5_server_state.h>

#include <cstddef>
#include <mutex>

using namespace sgcl;

namespace {
    // n connections held (empty handles: the list does not look at them),
    // then let go of from the front (the last entry moved in, half of the
    // ends) or from the back (nothing moved); the entries touched in all,
    // the most one end touched, and what the list keeps after
    struct Work {
        size_t total = 0;
        size_t most = 0;
        size_t left = 0;
    };

    Work ends(size_t n, bool from_front) {
        net::socks5::server srv;
        const auto& impl = net::detail::Socks5ServerAccess::impl(srv);
        vector<tracked_ptr<net::detail::Socks5Held>> held;
        for (size_t i = 0; i < n; ++i) {
            held.push_back(impl->hold(net::connection()));
        }
        Work w;
        for (size_t i = 0; i < n; ++i) {
            const size_t touched = impl->let_go(held[from_front ? i : n - 1 - i]);
            w.total += touched;
            w.most = touched > w.most ? touched : w.most;
        }
        std::lock_guard<std::mutex> g(impl->lock);
        w.left = impl->conns.size();
        return w;
    }
}

TEST(Socks5Held, AnEndTakesConstantWorkAtNAndAt4N) {
    for (bool from_front : {true, false}) {
        SCOPED_TRACE(from_front ? "from the front: the last moved in" : "from the back: nothing moved");
        const size_t n = 2000;
        const Work small = ends(n, from_front);
        const Work large = ends(4 * n, from_front);
        EXPECT_EQ(small.left, 0u);
        EXPECT_EQ(large.left, 0u);
        EXPECT_LE(small.most, 2u);   // one end: its place, and the last entry's
        EXPECT_LE(large.most, 2u);
        // from the front: each end of the first half moves the last entry
        // into its place (2), each of the second half finds its own entry
        // last, moved there before (1): 3n/2 for an even n; from the back:
        // none moves (n). 4n ends cost four times n's, no more
        EXPECT_EQ(small.total, from_front ? 3 * n / 2 : n);
        EXPECT_EQ(large.total, from_front ? 3 * (4 * n) / 2 : 4 * n);
        EXPECT_EQ(large.total, 4 * small.total);
    }
}

// An entry let go of twice (a path that let go of it, then the client's
// end): the second touches nothing and moves no other entry
TEST(Socks5Held, ASecondLetGoTouchesNothing) {
    net::socks5::server srv;
    const auto& impl = net::detail::Socks5ServerAccess::impl(srv);
    tracked_ptr<net::detail::Socks5Held> a = impl->hold(net::connection());
    tracked_ptr<net::detail::Socks5Held> b = impl->hold(net::connection());
    EXPECT_EQ(impl->let_go(a), 2u);   // b moved into a's place
    EXPECT_EQ(impl->let_go(a), 0u);
    EXPECT_EQ(b->at, 0u);
    EXPECT_EQ(impl->let_go(b), 1u);
    EXPECT_EQ(impl->let_go(b), 0u);
}

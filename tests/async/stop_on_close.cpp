//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// async::detail::stop_on_close (stop_token.h, DESIGN 997): a stop source
// linked to a channel's close, the way io::watch ends its source when the
// program closes the channel it was given. The close stops the source once,
// after it wakes both lists; a child source linked so is stopped by its
// parent or by the close, whichever comes first
#include <tests/types.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/stop_token.h>

#include <gtest/gtest.h>

using namespace sgcl;

TEST(AsyncStopOnClose_Tests, TheCloseStopsTheLinkedSourceOnce) {
    async::channel<int> ch(2);
    async::stop_source s;
    async::detail::stop_on_close(ch, s);
    EXPECT_FALSE(s.stop_requested());
    EXPECT_TRUE(ch.send(1).wait());
    EXPECT_FALSE(s.stop_requested());   // traffic stops nothing
    ch.close();
    EXPECT_TRUE(s.stop_requested());
    ch.close();   // a second close: nothing more
    EXPECT_TRUE(s.stop_requested());
    auto v = ch.receive().wait();   // what was sent before the close is still received
    ASSERT_TRUE(v);
    EXPECT_EQ(*v, 1);
}

TEST(AsyncStopOnClose_Tests, AChildIsStoppedByItsParentOrByTheClose) {
    {
        async::stop_source parent;
        async::stop_source child(parent.token());   // a child, as io::watch makes its own
        async::channel<int> ch(1);
        async::detail::stop_on_close(ch, child);
        parent.request_stop();
        EXPECT_TRUE(child.stop_requested());
        ch.close();   // the link finds the source stopped already
        EXPECT_TRUE(child.stop_requested());
    }
    {
        async::stop_source parent;
        async::stop_source child(parent.token());   // a child, as io::watch makes its own
        async::channel<int> ch(1);
        async::detail::stop_on_close(ch, child);
        ch.close();
        EXPECT_TRUE(child.stop_requested());
        EXPECT_FALSE(parent.stop_requested());   // the close stops the child alone
    }
}

// The channel's state holds the link: a source whose handle the program
// dropped (its token kept) is still stopped by the close after a collection
TEST(AsyncStopOnClose_Tests, TheLinkHoldsTheSourceAcrossACollection) {
    async::channel<int> ch(1);
    async::stop_token token;
    {
        async::stop_source s;
        token = s.token();
        async::detail::stop_on_close(ch, s);
    }
    collector::force_collect(true);
    EXPECT_FALSE(token.stop_requested());
    ch.close();
    EXPECT_TRUE(token.stop_requested());
}

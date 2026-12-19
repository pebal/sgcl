//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The test helpers of tests/net/loopback_target.h (DESIGN 1482): the
// listeners of a test on both loopbacks, with the bind of [::1] failing as a
// host without an IPv6 loopback fails it (EADDRNOTAVAIL, EAFNOSUPPORT) and as
// a port another program holds on ::1 fails it (EADDRINUSE), injected into the
// listen function, so that every outcome is run on this machine, which has
// ::1; the hold of [::1] at a port.
#include <tests/types.h>
#include <sgcl/net/net.h>
#include <tests/net/loopback_target.h>

#include <string>
#include <system_error>

using namespace sgcl;

namespace {
    // tcp::listen, its bind of [::1] failing with `code` the first `fails`
    // times (every time when fails < 0); the addresses asked, in order
    struct Injected {
        std::errc code;
        int fails;
        int v6_asked = 0;
        int v4_asked = 0;

        expected<net::listener, io::error> listen(const sgcl::string& at) {
            if (at.as_string_view().starts_with("[::1]")) {
                ++v6_asked;
                if (fails < 0 || v6_asked <= fails) {
                    return unexpected(io::error(std::make_error_code(code), "listen tcp", at));
                }
            } else {
                ++v4_asked;
            }
            return net::tcp::listen(at);
        }
    };

    template<class Both>
    void close_both(Both& both) {
        if (both.v4) {
            (void)both.v4.close();
        }
        if (both.v6) {
            (void)both.v6.close();
        }
    }
}

// Both loopbacks at one port where the host has them (this machine has ::1)
TEST(LoopbackTarget_Tests, BothLoopbacksAtOnePort) {
    auto both = sgcl_test::listen_both_loopbacks();
    ASSERT_TRUE(both.ok);
    ASSERT_TRUE(both.v4);
    ASSERT_TRUE(both.v6);
    EXPECT_EQ(both.v4.local_endpoint().port(), both.port);
    EXPECT_EQ(both.v6.local_endpoint().port(), both.port);
    EXPECT_EQ(both.v4.local_endpoint().address(), net::ip_address::loopback_v4());
    EXPECT_EQ(both.v6.local_endpoint().address(), net::ip_address::loopback_v6());
    close_both(both);
}

// A host without an IPv6 loopback: 127.0.0.1 alone, held, no other try
// (a dial of ::1 fails there at once, so the name cannot meet the trap)
TEST(LoopbackTarget_Tests, WithoutAnIpv6LoopbackTheFirstAlone) {
    for (std::errc code : {std::errc::address_not_available, std::errc::address_family_not_supported}) {
        Injected in{code, -1};
        auto both = sgcl_test::listen_both_loopbacks([&in](const sgcl::string& at) { return in.listen(at); });
        ASSERT_TRUE(both.ok) << std::make_error_code(code).message();
        ASSERT_TRUE(both.v4);
        EXPECT_FALSE(both.v6);
        EXPECT_EQ(both.v4.local_endpoint().port(), both.port);
        EXPECT_EQ(in.v4_asked, 1);
        EXPECT_EQ(in.v6_asked, 1);
        close_both(both);
    }
}

// The port taken on ::1 by another program: another port tried, both held
// on the third; taken on every try: not held, the caller skips
TEST(LoopbackTarget_Tests, ThePortTakenOnTheSecondLoopbackAnotherTried) {
    Injected in{std::errc::address_in_use, 2};
    auto both = sgcl_test::listen_both_loopbacks([&in](const sgcl::string& at) { return in.listen(at); });
    ASSERT_TRUE(both.ok);
    EXPECT_TRUE(both.v4);
    EXPECT_TRUE(both.v6);
    EXPECT_EQ(in.v6_asked, 3);
    EXPECT_EQ(in.v4_asked, 3);
    close_both(both);

    Injected always{std::errc::address_in_use, -1};
    auto none = sgcl_test::listen_both_loopbacks([&always](const sgcl::string& at) { return always.listen(at); }, 4);
    EXPECT_FALSE(none.ok);
    EXPECT_FALSE(none.v4);
    EXPECT_FALSE(none.v6);
    EXPECT_EQ(always.v6_asked, 4);
}

// Another failure of [::1] (not a taken port, not an absent loopback): not
// held, no other try
TEST(LoopbackTarget_Tests, AnotherFailureOfTheSecondLoopbackEndsTheTries) {
    Injected in{std::errc::permission_denied, -1};
    auto both = sgcl_test::listen_both_loopbacks([&in](const sgcl::string& at) { return in.listen(at); });
    EXPECT_FALSE(both.ok);
    EXPECT_FALSE(both.v4);
    EXPECT_EQ(in.v6_asked, 1);
}

#if !defined(_WIN32)
// [::1] at a port held, bound and not listening: no other listener can take
// it while it is held, and the port is free again once it goes
TEST(LoopbackTarget_Tests, TheHeldLoopbackKeepsOtherListenersOff) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    const int port = l->local_endpoint().port();
    {
        sgcl_test::OtherLoopbackHeld held(port);
        if (!held.held()) {
            (void)l->close();
            GTEST_SKIP() << (held.absent() ? "no IPv6 loopback" : "the port taken on ::1");
        }
        EXPECT_FALSE(held.absent());
        auto other = net::tcp::listen(sgcl::string("[::1]:" + std::to_string(port)));
        EXPECT_FALSE(other);
        if (!other) {
            EXPECT_EQ(other.error().code(), std::errc::address_in_use);
        }
    }
    auto again = net::tcp::listen(sgcl::string("[::1]:" + std::to_string(port)));
    EXPECT_TRUE(again);
    if (again) {
        (void)again->close();
    }
    (void)l->close();
}
#endif

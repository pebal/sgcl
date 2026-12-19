//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::pop3::server's share of one peer address in its connections
// (max_connections_per_address, DESIGN 1044): the bodies of
// tests/net/mail_per_address.h over this server.
#include <tests/net/mail_per_address.h>
#include <sgcl/net/pop3.h>
#include <src/net/pop3/server_state.h>   // ServerAccess, Pop3ServerImpl, the test hooks

#include <atomic>

namespace {
    struct Side {
        using server = sgcl::net::pop3::server;
        using access = sgcl::net::pop3::detail::ServerAccess;
        static constexpr const char* greeting = "+OK ";
        static constexpr const char* refusal = "-ERR [SYS/TEMP] Too many connections";
        // a session's hook that throws (DESIGN 1144): check_password, at
        // PASS, which ends the session and is reported, and on_error, which
        // throws too; the server lets nothing reach on_unhandled
        static constexpr int unhandled_per_throw = 0;
        // the server's hooks of its look at the shutdown and of close()
        // (close_ends_a_session_at_its_look_without_a_word): a session looks
        // after its greeting, so nothing is sent to bring it there
        static std::atomic<void (*)()>& look_hook() {
            return sgcl::net::pop3::detail::server_look_test_hook;
        }
        static std::atomic<void (*)()>& closing_hook() {
            return sgcl::net::pop3::detail::server_closing_test_hook;
        }
        static void to_look(mail_per_address::Peer&) {
        }
        static void arm(server& s) {
            s.check_password = [](const sgcl::string&, std::string_view) -> bool { throw std::runtime_error("the program's check_password threw"); };
            s.on_error = [](const sgcl::string&) { throw std::runtime_error("the program's on_error threw"); };
        }
        static void provoke(mail_per_address::Peer& p) {
            p.send("USER someone\r\n");
            EXPECT_EQ(p.line().rfind("+OK", 0), 0u);
            p.send("PASS secret\r\n");
            while (p.line() != "EOF") {
            }
        }
    };
}

TEST(Pop3PerAddress, TheShareOfOneAddress) {
    mail_per_address::the_share_of_one_address<Side>();
}

TEST(Pop3PerAddress, ZeroIsNoShare) {
    mail_per_address::zero_is_no_share<Side>();
}

TEST(Pop3PerAddress, TheServerLimitComesFirst) {
    mail_per_address::the_server_limit_comes_first<Side>();
}

TEST(Pop3PerAddress, CloseEmptiesTheTable) {
    mail_per_address::close_empties_the_table<Side>();
}

TEST(Pop3PerAddress, CloseEndsASessionAtItsLookWithoutAWord) {
    mail_per_address::close_ends_a_session_at_its_look_without_a_word<Side>();
}

TEST(Pop3PerAddress, AMovedFromServerKeepsItsShare) {
    mail_per_address::a_moved_from_server_keeps_its_share<Side>();
}

TEST(Pop3PerAddress, BothLimitsAtOne) {
    mail_per_address::both_limits_at_one<Side>();
}

TEST(Pop3PerAddress, TheDefaultShareHolds) {
    mail_per_address::the_default_share_holds<Side>();
}

TEST(Pop3PerAddress, AUnixSocketCountsInNoAddress) {
    mail_per_address::a_unix_socket_counts_in_no_address<Side>();
}

TEST(Pop3PerAddress, TheTableCostsARowPerAddress) {
    mail_per_address::the_table_costs_a_row_per_address<sgcl::net::pop3::detail::Pop3ServerImpl>();
}

TEST(Pop3PerAddress, AThrowingHookGivesItsPlaceBack) {
    mail_per_address::a_throwing_hook_gives_its_place_back<Side>();
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp::server's share of one peer address in its connections
// (max_connections_per_address, DESIGN 1044): the bodies of
// tests/net/mail_per_address.h over this server.
#include <tests/net/mail_per_address.h>
#include <sgcl/net/smtp.h>
#include <src/net/smtp/server_state.h>   // ServerAccess, SmtpServerImpl, the test hooks

#include <atomic>

namespace {
    struct Side {
        using server = sgcl::net::smtp::server;
        using access = sgcl::net::smtp::detail::ServerAccess;
        static constexpr const char* greeting = "220 ";
        static constexpr const char* refusal = "421 4.3.2 Too many connections";
        // a session's hook that throws (DESIGN 1144): on_sender, at MAIL;
        // the session ends, on_error is told and nothing reaches
        // on_unhandled (DESIGN 1244)
        static constexpr int unhandled_per_throw = 0;
        // the server's hooks of its look at the shutdown and of close()
        // (close_ends_a_session_at_its_look_without_a_word): a session looks
        // after its greeting, so nothing is sent to bring it there
        static std::atomic<void (*)()>& look_hook() {
            return sgcl::net::smtp::detail::server_look_test_hook;
        }
        static std::atomic<void (*)()>& closing_hook() {
            return sgcl::net::smtp::detail::server_closing_test_hook;
        }
        static void to_look(mail_per_address::Peer&) {
        }
        static void arm(server& s) {
            s.on_sender = [](const sgcl::net::smtp::envelope&) -> sgcl::net::smtp::reply { throw std::runtime_error("the program's on_sender threw"); };
            s.on_error = [](const sgcl::string&) { throw std::runtime_error("the program's on_error threw"); };
        }
        static void provoke(mail_per_address::Peer& p) {
            p.send("EHLO test\r\n");
            for (std::string l = p.line(); l.rfind("250 ", 0) != 0; l = p.line()) {
                if (l == "EOF") {
                    ADD_FAILURE() << "no answer to EHLO";
                    return;
                }
            }
            p.send("MAIL FROM:<a@example.com>\r\n");
            while (p.line() != "EOF") {
            }
        }
    };
}

TEST(SmtpPerAddress, TheShareOfOneAddress) {
    mail_per_address::the_share_of_one_address<Side>();
}

TEST(SmtpPerAddress, ZeroIsNoShare) {
    mail_per_address::zero_is_no_share<Side>();
}

TEST(SmtpPerAddress, TheServerLimitComesFirst) {
    mail_per_address::the_server_limit_comes_first<Side>();
}

TEST(SmtpPerAddress, CloseEmptiesTheTable) {
    mail_per_address::close_empties_the_table<Side>();
}

TEST(SmtpPerAddress, CloseEndsASessionAtItsLookWithoutAWord) {
    mail_per_address::close_ends_a_session_at_its_look_without_a_word<Side>();
}

TEST(SmtpPerAddress, AMovedFromServerKeepsItsShare) {
    mail_per_address::a_moved_from_server_keeps_its_share<Side>();
}

TEST(SmtpPerAddress, BothLimitsAtOne) {
    mail_per_address::both_limits_at_one<Side>();
}

TEST(SmtpPerAddress, TheDefaultShareHolds) {
    mail_per_address::the_default_share_holds<Side>();
}

TEST(SmtpPerAddress, AUnixSocketCountsInNoAddress) {
    mail_per_address::a_unix_socket_counts_in_no_address<Side>();
}

TEST(SmtpPerAddress, TheTableCostsARowPerAddress) {
    mail_per_address::the_table_costs_a_row_per_address<sgcl::net::smtp::detail::SmtpServerImpl>();
}

TEST(SmtpPerAddress, AThrowingHookGivesItsPlaceBack) {
    mail_per_address::a_throwing_hook_gives_its_place_back<Side>();
}

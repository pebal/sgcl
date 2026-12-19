//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap::server's share of one peer address in its connections
// (max_connections_per_address, DESIGN 1044): the bodies of
// tests/net/mail_per_address.h over this server.
#include <tests/net/mail_per_address.h>
#include <sgcl/net/imap.h>
#include <src/net/imap/detail/server_state_state.h>   // ServerAccess, ServerImpl, the test hooks

#include <atomic>

namespace {
    struct Side {
        using server = sgcl::net::imap::server;
        using access = sgcl::net::imap::detail::ServerAccess;
        static constexpr const char* greeting = "* OK ";
        static constexpr const char* refusal = "* BYE [UNAVAILABLE] Too many connections";
        // a session's hook that throws (DESIGN 1144): check_password, at
        // LOGIN, which the command answers NO and reports, and on_error,
        // which throws too; the server lets nothing reach on_unhandled
        static constexpr int unhandled_per_throw = 0;
        // the server's hooks of its look at the shutdown and of close()
        // (close_ends_a_session_at_its_look_without_a_word): a session looks
        // after each command it answered, so a NOOP brings it there
        static std::atomic<void (*)()>& look_hook() {
            return sgcl::net::imap::detail::server_look_test_hook;
        }
        static std::atomic<void (*)()>& closing_hook() {
            return sgcl::net::imap::detail::server_closing_test_hook;
        }
        static void to_look(mail_per_address::Peer& p) {
            p.send("a NOOP\r\n");
            for (std::string l = p.line(); l.rfind("a ", 0) != 0; l = p.line()) {
                if (l == "EOF") {
                    ADD_FAILURE() << "no answer to NOOP";
                    return;
                }
            }
        }
        static void arm(server& s) {
            s.check_password = [](const sgcl::string&, std::string_view) -> bool { throw std::runtime_error("the program's check_password threw"); };
            s.on_error = [](const sgcl::string&) { throw std::runtime_error("the program's on_error threw"); };
        }
        static void provoke(mail_per_address::Peer& p) {
            p.send("a LOGIN someone secret\r\n");
            for (std::string l = p.line(); l.rfind("a ", 0) != 0; l = p.line()) {
                if (l == "EOF") {
                    return;   // before: the session ended on the on_error's exception
                }
            }
        }
    };
}

TEST(ImapPerAddress, TheShareOfOneAddress) {
    mail_per_address::the_share_of_one_address<Side>();
}

TEST(ImapPerAddress, ZeroIsNoShare) {
    mail_per_address::zero_is_no_share<Side>();
}

TEST(ImapPerAddress, TheServerLimitComesFirst) {
    mail_per_address::the_server_limit_comes_first<Side>();
}

TEST(ImapPerAddress, CloseEmptiesTheTable) {
    mail_per_address::close_empties_the_table<Side>();
}

TEST(ImapPerAddress, CloseEndsASessionAtItsLookWithoutAWord) {
    mail_per_address::close_ends_a_session_at_its_look_without_a_word<Side>();
}

TEST(ImapPerAddress, AMovedFromServerKeepsItsShare) {
    mail_per_address::a_moved_from_server_keeps_its_share<Side>();
}

TEST(ImapPerAddress, BothLimitsAtOne) {
    mail_per_address::both_limits_at_one<Side>();
}

TEST(ImapPerAddress, TheDefaultShareHolds) {
    mail_per_address::the_default_share_holds<Side>();
}

TEST(ImapPerAddress, AUnixSocketCountsInNoAddress) {
    mail_per_address::a_unix_socket_counts_in_no_address<Side>();
}

TEST(ImapPerAddress, TheTableCostsARowPerAddress) {
    mail_per_address::the_table_costs_a_row_per_address<sgcl::net::imap::detail::ServerImpl>();
}

TEST(ImapPerAddress, AThrowingHookGivesItsPlaceBack) {
    mail_per_address::a_throwing_hook_gives_its_place_back<Side>();
}

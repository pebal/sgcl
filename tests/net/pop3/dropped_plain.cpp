//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// pop3::server: what an authenticated session over a large maildrop leaves
// in plain memory for the collector's sweep when its client goes away
// without QUIT (DESIGN 1413, tests/net/dropped_plain.h). The session keeps
// the maildrop's listing (a size and a UID a message) from its login;
// before package 1413 (f20a17078) it was a std::vector that the session's
// end did not give back, left to the sweep of the session's record (probe
// 1385's row); since that package it is counted and given back by release()
// at every end of the session. The second loop: the reply being written, a
// listing the client asked for and does not read (the session's `out`, kept
// plain), given back at the session's end (DESIGN 1423).
#include <tests/net/pop3/helpers.h>
#include <tests/net/dropped_plain.h>

#include <chrono>
#include <string>
#include <thread>

using namespace pop3_test;

namespace {
    // `messages` small messages in INBOX of carol (password "pass")
    void fill(net::imap::memory_backend& mail, size_t messages) {
        mail.add_user("carol", "pass");
        for (size_t i = 0; i < messages; ++i) {
            ASSERT_TRUE(mail.append("carol", "INBOX", "Subject: m\r\n\r\nx\r\n"));
        }
    }

    // One session: the greeting, USER and PASS (bob, an empty maildrop, for
    // the control; carol, the large one, with input), the login's reply
    // read; then the client goes away without QUIT, and the server's end of
    // the session waited for (its count, never a time: the 60 s is a net)
    void one(const Server& s, bool input) {
        Talk t(s.address());
        ASSERT_EQ(t.line().substr(0, 3), "+OK");
        ASSERT_EQ(t.ask(input ? "USER carol" : "USER bob").substr(0, 3), "+OK");
        const std::string r = t.ask(input ? "PASS pass" : "PASS hunter2");
        ASSERT_EQ(r.substr(0, 3), "+OK") << r;
        (void)t.c.close();
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (s.srv.connections() != 0) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a session still served after 60 s";
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
}

// The bound: 4 096 B a session beyond the control, counted or not (the
// heap's noise over a loop of a few dozen sessions), against a listing of
// 4 000 messages, 96 000 B in 24 bytes a message (a capacity of 98 304 B as
// the vector grows). Over the code before package 1413 this test failed:
// the listing of each session left to the sweep, 33 766 B a session as it
// printed then (over 3adc9f9ce, the commit before that package; the
// collector's cycles during the loop swept part of them). The final code
// prints 20 B a session of the whole figure, 0 counted
TEST(Pop3DroppedPlain, SessionsLetGoOfWithoutQuitLeaveNoPlainMemory) {
    Server s([](pop3::server& srv) { srv.max_connections_per_address = 0; });
    fill(s.mail, 4000);
    {
        Talk t(s.address());
        ASSERT_EQ(t.line().substr(0, 3), "+OK");
        ASSERT_EQ(t.ask("USER carol").substr(0, 3), "+OK");
        EXPECT_EQ(t.ask("PASS pass"), "+OK Maildrop has 4000 messages (68000 octets)") << "the maildrop the loop reads";
        (void)t.ask("QUIT");
    }
    auto d = sgcl_test::dropped_plain("pop3 listing", 32, [&](bool input) { one(s, input); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " sessions";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
}

namespace {
    // One session of carol's (input) or bob's (the control): the login,
    // then LIST, whose reply the client never reads; the client goes away
    // and the server's end of the session waited for
    void listing_unread(const Server& s, bool input) {
        Talk t(s.address());
        ASSERT_EQ(t.line().substr(0, 3), "+OK");
        ASSERT_EQ(t.ask(input ? "USER carol" : "USER bob").substr(0, 3), "+OK");
        const std::string r = t.ask(input ? "PASS pass" : "PASS hunter2");
        ASSERT_EQ(r.substr(0, 3), "+OK") << r;
        t.send("LIST\r\n");
        (void)t.c.close();
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (s.srv.connections() != 0) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a session still served after 60 s";
            }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
}

// The reply being made (the session's `out`, plain: one reply, the room past
// BufferKeep given back after each write, all of it at the session's end):
// a listing of 40 000 messages, about 500 KB of "n size" lines, more than
// the loopback's buffers hold, asked for and never read, the client gone
// while the server writes it. The session ends on the write that fails or
// on the read that sees the end, and gives the reply back there. The bound
// as above, of the heap's whole figure: the reply is plain, so the counted
// figure stays out of it (DESIGN 1423). The final code prints 13 B a
// session
TEST(Pop3DroppedPlain, SessionsLetGoOfWithAListingUnreadLeaveNoPlainMemory) {
    Server s([](pop3::server& srv) { srv.max_connections_per_address = 0; });
    fill(s.mail, 40000);
    auto d = sgcl_test::dropped_plain("pop3 reply", 16, [&](bool input) { listing_unread(s, input); });
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " sessions";
}

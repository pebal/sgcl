//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// imap::client: what a command's frame holds of a response the server is
// still sending (DESIGN 1433; the loop of tests/net/client_frames.h). A
// command gathers the server's response, its lines and literals, in a local
// across its reads (client.cpp: run, read_response); on 6578f7a08 it was a
// std::string the collector's count does not see. The server is the
// test's own, by hand: a greeting with its capabilities (no TLS, no login),
// then a NOOP answered with the start of an untagged line, 120 000 bytes of
// it (the control: nothing), never ended; the call and the client let go of
// by the program.
#include <tests/types.h>
#include <tests/net/client_frames.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/net.h>

#include <chrono>
#include <string>

using namespace sgcl;
namespace imap = sgcl::net::imap;

namespace {
    constexpr size_t Sent = 120000;   // the line's bytes sent

    void one(const net::listener& l, sgcl_test::HeldEnds& held, bool input) {
        imap::client::options o;
        o.security = imap::security::none;
        o.timeout = duration();   // none: the call waits for the server's line
        auto connecting = async::spawn(imap::client::async_connect(string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), o));
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.send("* OK [CAPABILITY IMAP4rev1] ready\r\n"));
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.let_go(c->async_noop());   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        ASSERT_TRUE(s.take_through("NOOP\r\n"));
        if (input) {
            ASSERT_TRUE(s.send("* "));
            static const std::string line(Sent, 'x');   // the test's own: a managed copy would bring cycles
            ASSERT_TRUE(s.send(line));
        }
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the line's bytes
// (the count lags the truth by up to 64 KB a thread, tests/common/
// plain_bytes.h) and under 262 144 B (120 002 bytes appended by the
// reader's blocks into a buffer that grows by doubling: at most twice what
// came, rounded to the doubling's 131 072); everything given back once the
// server's end closes. At k 8 and 32. On 6578f7a08 the local was a
// std::string: the rise is about 0
TEST(ImapClientFrames, ACommandInsideAResponseLineHoldsItCounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("imap command response", k, Sent * 3 / 4, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, held, input); });
        EXPECT_GE(f.per_client(k), double(Sent) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
}

// fetch_unseen: the UIDs of the server's SEARCH answer written into the
// FETCH command's text, which run() holds across the write lock's wait, the
// write and the answer's wait (src/net/imap/client.cpp, _co_fetch_unseen,
// _co_fetch, run). The server: SELECT answered, UID SEARCH UNSEEN answered
// with 20 000 odd UIDs (no range joins them: a FETCH line of 114 517 bytes;
// the control: one), the UID FETCH read whole and never answered
namespace {
    constexpr size_t Uids = 20000;

    void unseen(const net::listener& l, sgcl_test::HeldEnds& held, bool input, size_t* fetch_bytes) {
        imap::client::options o;
        o.security = imap::security::none;
        o.timeout = duration();
        auto connecting = async::spawn(imap::client::async_connect(string("127.0.0.1:" + std::to_string(l.local_endpoint().port())), o));
        sgcl_test::ServerEnd s(l.accept().value());
        ASSERT_TRUE(s.send("* OK [CAPABILITY IMAP4rev1] ready\r\n"));
        auto c = connecting.wait();
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.let_go(c->async_fetch_unseen());   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        std::string line;
        ASSERT_TRUE(s.take_line(line));
        std::string tag = line.substr(0, line.find(' '));
        ASSERT_NE(line.find("SELECT"), std::string::npos) << line;
        ASSERT_TRUE(s.send("* 100000 EXISTS\r\n" + tag + " OK [READ-WRITE] done\r\n"));
        ASSERT_TRUE(s.take_line(line));
        tag = line.substr(0, line.find(' '));
        ASSERT_NE(line.find("SEARCH"), std::string::npos) << line;
        std::string search = "* SEARCH";
        for (size_t i = 0; i < (input ? Uids : 1); ++i) {
            search += ' ';
            search += std::to_string(2 * i + 1);
        }
        ASSERT_TRUE(s.send(search + "\r\n" + tag + " OK done\r\n"));
        ASSERT_TRUE(s.take_line(line));
        ASSERT_NE(line.find("UID FETCH"), std::string::npos) << line.substr(0, 80);
        if (fetch_bytes) {
            *fetch_bytes = line.size() + 2;
        }
        held.keep(s);
    }
}

// The bound, a client: the malloc heap less the count under half the FETCH
// line's bytes while the server holds the answer, so that no copy of the
// server's UIDs stays uncounted (the command's text counted). At k 32 and
// 128: the count lags the truth by up to 64 KB a thread, which reads as
// uncounted here, and the text's block of each client is counted on the
// workers' threads; over 8 clients that lag read 58 604 B a client in a run
// of the counted form, past the bound. Now 6 955 and 706 B a client (k 32
// and 128, Release). On b14497113 the text was a std::string of run()'s
// frame: 227 897 and 226 827 B a client at k 32 and 128 (the review's probe
// read 231 496 and 221 140 at k 8 and 32) for a line of 114 517 bytes
TEST(ImapClientFrames, AFetchOfTheServersUnseenHoldsNoUidsUncounted) {
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l.has_value());
    size_t fetch_bytes = 0;
    for (size_t k : {size_t(32), size_t(128)}) {
        auto f = sgcl_test::held_heap("imap fetch_unseen", k, [&](bool input, sgcl_test::HeldEnds& held) { unseen(*l, held, input, input ? &fetch_bytes : nullptr); });
        ASSERT_GT(fetch_bytes, size_t(100000));   // the input's line as the test means it
        EXPECT_LT(f.per_client(k), double(fetch_bytes) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
    }
    (void)l->close();
}

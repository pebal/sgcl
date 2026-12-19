//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// imap::server: what a session whose client went away inside a command
// leaves in plain memory for the collector's sweep (DESIGN 1388, tests/net/
// dropped_plain.h). The command being read (a line before the login, a
// literal after it) grows the session's command buffer; at 39f17e0a1 that
// buffer, the reply's, the scratch line's and the 16 KB read block stayed
// with the session until the sweep (probe 1385's F3: 98 924 B a session
// against 17 002 B of the control, no cycle in 100 sessions).
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_counted.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/net.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <thread>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    struct Serving {
        net::imap::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Serving(net::imap::server s)
        : server(s) {
            server.max_connections_per_address = 0;
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~Serving() {
            server.close();
            (void)serving.wait();
        }
    };

    // One session: the greeting read, the bytes sent, our end of writing,
    // what the server answers read to its close, then the server's end of
    // the session waited for (its count, never a time: the 60 s is a net)
    void one(const Serving& r, const std::string& bytes) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(r.listener.local_endpoint().port())));
        ASSERT_TRUE(c);
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        std::byte b[4096];
        auto greeting = c->read(b);
        ASSERT_TRUE(greeting && *greeting > 0);
        if (!bytes.empty()) {
            // from the caller's bytes: a managed copy of them (60 KB a
            // session) would bring the collector's cycle that sweeps what
            // the loop measures
            ASSERT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        }
        (void)c->close_write();
        for (;;) {
            auto n = c->read(b);
            if (!n || *n == 0) {
                break;
            }
        }
        (void)c->close();
        const auto limit = std::chrono::steady_clock::now() + 60s;
        while (r.server.connections() != 0) {
            if (std::chrono::steady_clock::now() > limit) {
                FAIL() << "a session still served after 60 s";
            }
            std::this_thread::sleep_for(200us);
        }
    }
}

// Before the login: "a1 LOGIN " and 60 000 bytes, never ended (under
// max_command_bytes, 64 KB), against the greeting alone. At 39f17e0a1 this
// test fails (81 951 B a session beyond the control, as it printed there). The
// bound: 4 096 B a session beyond the control (the heap's noise over a
// loop of a few dozen sessions), of the memory the trigger does not see and
// of the counted memory alike: the session's buffers are counted since
// DESIGN 1402 and given back at the session's end, so a let-go taken out
// shows in the counted figure
TEST(ImapDroppedPlain, ACommandNeverEndedLeavesNoPlainMemory) {
    Serving r{net::imap::server()};
    const std::string line = "a1 LOGIN " + std::string(60000, 'x');
    auto d = sgcl_test::dropped_plain("imap command", 32, [&](bool input) { one(r, input ? line : std::string()); });
    EXPECT_LT(d.per_connection(), 4096.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " sessions";
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n << " sessions";
}

// After the login: an APPEND whose literal (LITERAL+, 600 000 bytes
// announced, under max_literal_bytes) comes to 300 000 bytes and stops,
// against the login alone: the literal goes into the command's buffer,
// which past the login may grow to max_literal_bytes (64 MiB). The bound
// as above
TEST(ImapDroppedPlain, ALiteralNeverEndedLeavesNoPlainMemory) {
    net::imap::memory_backend mail;
    mail.add_user(string("u"), "p");
    net::imap::server s;
    s.backend = net::imap::backend(mail);
    Serving r{s};
    const std::string login = "a1 LOGIN u p\r\n";
    const std::string append = login + "a2 APPEND INBOX {600000+}\r\n" + std::string(300000, 'm');
    auto d = sgcl_test::dropped_plain("imap literal", 16, [&](bool input) { one(r, input ? append : login); });
    EXPECT_LT(d.per_connection(), 4096.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " sessions";
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n << " sessions";
}

namespace {
    // A mailbox of `n` short messages for user u (password p)
    void fill(const net::imap::memory_backend& mail, uint32_t n) {
        mail.add_user(string("u"), "p");
        const string text("Subject: s\r\n\r\nb\r\n");
        for (uint32_t i = 0; i < n; ++i) {
            ASSERT_TRUE(mail.append("u", "INBOX", text));
        }
    }
}

// After the login, a SELECT of a mailbox of 20 000 messages and the client's
// end, against the login alone: the session's view of the mailbox keeps its
// numbering and its waiting lists (4 B a message, 80 000 B the numbering
// here) in counted plain memory, given back when the session leaves the
// mailbox (DESIGN 1402; managed memory from DESIGN 886 to it): the
// counted figure fails with Session::unselect's frees taken out. The bound
// as above
TEST(ImapDroppedPlain, ASelectedMailboxsListsLeaveNoPlainMemory) {
    net::imap::memory_backend mail;
    fill(mail, 20000);
    net::imap::server s;
    s.backend = net::imap::backend(mail);
    Serving r{s};
    const std::string login = "a1 LOGIN u p\r\n";
    const std::string select = login + "a2 SELECT INBOX\r\n";
    auto d = sgcl_test::dropped_plain("imap select", 16, [&](bool input) { one(r, input ? select : login); });
    EXPECT_LT(d.per_connection(), 4096.0) << "control " << d.control << " B, input " << d.input << " B over " << d.n << " sessions";
    EXPECT_LT(d.counted_per_connection(), 4096.0) << "counted: control " << d.control_counted << " B, input " << d.input_counted << " B over " << d.n << " sessions";
}

// Sessions held, each with a mailbox of 50 000 messages selected and an
// APPEND whose literal (600 000 bytes announced) came to 300 000 bytes: the
// collector's trigger counts what the sessions hold, the view's numbering
// (200 000 B) and the command (300 000 B and its room) each, against
// sessions held after the login alone. The count is waited for (the
// server's reads of the bytes sent; 60 s a net): at c3b67f3ab the command
// was plain memory the trigger did not count and the lists managed, and
// the wait ends at the net (it fails there). The wait is for what the
// figure needs: the start, the control's rise (what every session holds
// after its login, which the figure takes off) and k sessions' 500 000 B.
// Waiting for the start and k times 500 000 alone ended up to the
// control's rise early: package 1438's run with assertions read a control
// of 66 384 B and an input of 4 011 080 (past its goal of 4 000 000), so
// (4 011 080 - 66 384) / 8 = 493 087 B a session against 500 000. The
// figure is read once the count is past that goal and holds still (three
// readings 20 ms apart, equal and past it): the sessions' reads are over.
// Read as the count first passed the goal, it was a moment of the
// sessions' growth, where a buffer's new block is counted before its old
// one is given back: the count fell by up to 523 904 B in one step while
// the sessions grew, it passed the goal and fell under it again before
// the next look in 4 of 6 runs of a probe (DESIGN 1662), and the figure
// read 3 944 696 B against a goal of 4 066 384 (484 789 B a session; rel,
// the repeated pass, its second iteration) and 4 028 312 against 4 105 232
// (490 385; shared, the same); at rest the sessions hold about 1.2 MB
// each. A wait that ends at its net says so. The heap's growth less the
// count's is printed beside it (SELECT's work leaves the workers' blocks)
TEST(ImapDroppedPlain, ALiveSessionsBuffersAreCounted) {
    net::imap::memory_backend mail;
    fill(mail, 50000);
    net::imap::server s;
    s.backend = net::imap::backend(mail);
    Serving r{s};
    const std::string login = "a1 LOGIN u p\r\n";
    const std::string held = login + "a2 SELECT INBOX\r\na3 APPEND INBOX {600000+}\r\n" + std::string(300000, 'm');
    const size_t port = r.listener.local_endpoint().port();
    constexpr size_t Want = 200000 + 300000;   // the numbering and the literal's bytes, a session
    struct Measured {
        size_t heap = 0;
        size_t counted = 0;
    };
    // `over`: the control's rise, which the figure takes off the input's
    auto hold = [&](size_t k, bool input, size_t over) -> Measured {
        collector::force_collect(true);
        const size_t h0 = memory_meter::process_heap_in_use();
        const size_t p0 = counted_plain_bytes();
        vector<net::connection> conns;
        conns.reserve(k);
        const std::string& bytes = input ? held : login;
        for (size_t i = 0; i < k; ++i) {
            auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(port)));
            EXPECT_TRUE(c);
            if (!c) {
                return {};
            }
            std::byte b[4096];
            auto greeting = c->read(b);
            EXPECT_TRUE(greeting && *greeting > 0);
            EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
            conns.push_back(*c);
        }
        // the server's reads of what was sent, waited for by the count past
        // the goal and holding still (the 60 s is a net, not a measure)
        const size_t want = input ? over + k * Want : 0;
        const auto limit = std::chrono::steady_clock::now() + 60s;
        size_t p1 = counted_plain_bytes();
        int still = 0;
        while (still < 3 && std::chrono::steady_clock::now() < limit) {
            std::this_thread::sleep_for(20ms);
            const size_t now = counted_plain_bytes();
            still = now == p1 && now >= p0 + want ? still + 1 : 0;
            p1 = now;
        }
        if (still < 3) {
            ADD_FAILURE() << (input ? "input" : "control") << ": the count was not past its goal and still within the net (" << p1 - std::min(p1, p0) << " B over the start, the goal "
                          << want << ")";
        }
        Measured m;
        const size_t h1 = memory_meter::process_heap_in_use();
        m.heap = h1 > h0 ? h1 - h0 : 0;
        m.counted = p1 > p0 ? p1 - p0 : 0;
        for (auto& c : conns) {
            (void)c.close();
        }
        const auto end = std::chrono::steady_clock::now() + 60s;   // a net
        while (r.server.connections() != 0 && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(200us);
        }
        return m;
    };
    const size_t k = 8;
    const Measured control = hold(k, false, 0);
    const Measured input = hold(k, true, control.counted);
    const double counted = input.counted > control.counted ? double(input.counted - control.counted) / double(k) : 0.0;
    const size_t uncounted_control = control.heap > control.counted ? control.heap - control.counted : 0;
    const size_t uncounted_input = input.heap > input.counted ? input.heap - input.counted : 0;
    const double uncounted = uncounted_input > uncounted_control ? double(uncounted_input - uncounted_control) / double(k) : 0.0;
    std::printf("imap held: k=%zu control heap=%zu counted=%zu input heap=%zu counted=%zu counted_per_session=%.0f uncounted_per_session=%.0f\n", k, control.heap,
                control.counted, input.heap, input.counted, counted, uncounted);
    EXPECT_GE(counted, double(Want));
}

namespace {
    // What the server sent on c read until a line tagged `tag` came whole
    // (its end of line); false on an end, an error or a tagged NO/BAD
    bool until_tagged(net::connection& c, const std::string& tag) {
        std::string got;
        std::byte b[4096];
        const std::string head = tag + " ";
        for (;;) {
            for (size_t line = 0, end; (end = got.find("\r\n", line)) != std::string::npos; line = end + 2) {
                if (got.compare(line, head.size(), head) == 0) {
                    return got.compare(line + head.size(), 2, "OK") == 0;
                }
            }
            auto n = c.read(b);
            if (!n || *n == 0) {
                return false;
            }
            got.append(reinterpret_cast<const char*>(b), *n);
        }
    }

    bool send(net::connection& c, const std::string& line) {
        return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(line.data()), line.size())));
    }
}

// Every way out of a mailbox gives its lists back at once, with the session
// still live: CLOSE, UNSELECT, SELECT of another mailbox, RENAME and DELETE
// of the selected mailbox by the session itself (Session::unselect; the
// session's end is the select loop's above). Four sessions, each with a
// mailbox of 50 000 messages of its own selected: the view's numbering
// alone is 200 000 B a session (4 B a message; 200 000 B a session given
// back on each way out as this test printed), and the count must drop by
// three quarters of that a session at least: a SELECT of another mailbox
// takes that one's view (4 B here), and the count is read on this thread,
// a worker's own word behind by less than 64 KiB (16 KiB a session of the
// four). With unselect's frees taken out nothing drops before the sweep
// (it fails then)
TEST(ImapDroppedPlain, LeavingAMailboxGivesItsListsBack) {
    constexpr uint32_t N = 50000;
    constexpr size_t K = 4;
    net::imap::memory_backend mail;
    mail.add_user(string("u"), "p");
    const string text("Subject: s\r\n\r\nb\r\n");
    ASSERT_TRUE(mail.create("u", string("Small"), string()));
    ASSERT_TRUE(mail.append("u", "Small", text));
    for (size_t i = 0; i < K; ++i) {
        const string box("M" + std::to_string(i));
        ASSERT_TRUE(mail.create("u", box, string()));
        for (uint32_t m = 0; m < N; ++m) {
            ASSERT_TRUE(mail.append("u", box, text));
        }
    }
    net::imap::server s;
    s.backend = net::imap::backend(mail);
    Serving r{s};
    const size_t port = r.listener.local_endpoint().port();
    vector<net::connection> conns;
    for (size_t i = 0; i < K; ++i) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(port)));
        ASSERT_TRUE(c);
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        std::byte b[4096];
        auto greeting = c->read(b);
        ASSERT_TRUE(greeting && *greeting > 0);
        ASSERT_TRUE(send(*c, "a1 LOGIN u p\r\n"));
        ASSERT_TRUE(until_tagged(*c, "a1"));
        conns.push_back(*c);
    }
    size_t tag = 1;
    // `into` selects each session's mailbox, `out` leaves it: the count's
    // fall between them, a session
    auto way = [&](const char* what, const std::string& into, const std::string& out) {
        for (size_t i = 0; i < K; ++i) {
            const std::string t = "s" + std::to_string(++tag);
            ASSERT_TRUE(send(conns[i], t + " SELECT " + into + std::to_string(i) + "\r\n"));
            ASSERT_TRUE(until_tagged(conns[i], t)) << what;
        }
        const size_t selected = counted_plain_bytes();
        for (size_t i = 0; i < K; ++i) {
            const std::string t = "o" + std::to_string(++tag);
            std::string cmd = out;
            for (size_t at; (at = cmd.find('#')) != std::string::npos;) {
                cmd.replace(at, 1, std::to_string(i));
            }
            ASSERT_TRUE(send(conns[i], t + " " + cmd + "\r\n"));
            ASSERT_TRUE(until_tagged(conns[i], t)) << what;
        }
        const size_t left = counted_plain_bytes();
        const double back = selected > left ? double(selected - left) / double(K) : 0.0;
        std::printf("imap leave %s: selected=%zu left=%zu given_back_per_session=%.0f\n", what, selected, left, back);
        EXPECT_GE(back, double(N) * 3) << what;
    };
    way("CLOSE", "M", "CLOSE");
    way("UNSELECT", "M", "UNSELECT");
    way("SELECT", "M", "SELECT Small");
    way("RENAME", "M", "RENAME M# R#");
    way("DELETE", "R", "DELETE R#");
    for (auto& c : conns) {
        (void)c.close();
    }
}

namespace {
    // A session that asks for AUTHENTICATE PLAIN without an initial
    // response, reads the continuation, and sends `line` bytes of a
    // response line it never ends
    net::connection sasl_cut(const Serving& r, size_t line) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(r.listener.local_endpoint().port())));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        std::string got;
        std::byte b[4096];
        auto read_until = [&](const std::string& what) {
            while (got.find(what) == std::string::npos) {
                auto n = c->read(b);
                if (!n || *n == 0) {
                    return false;
                }
                got.append(reinterpret_cast<const char*>(b), *n);
            }
            return true;
        };
        EXPECT_TRUE(read_until("\r\n"));   // the greeting
        const std::string ask = "a1 AUTHENTICATE PLAIN\r\n";
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(ask.data()), ask.size())));
        EXPECT_TRUE(read_until("+ "));
        const std::string part(line, 'A');   // base64 letters
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(part.data()), part.size())));
        return *c;
    }
}

// The SASL response line being read, before the login: 50 000 bytes of it
// (under max_command_bytes, 64 KiB), against 1 byte: the line, which the
// command's frame holds while it waits for the line's end, is counted
// (DESIGN 1423). Over the code before this package (63e36522b) it was a
// std::string the count does not see
TEST(ImapDroppedPlain, ASaslLineBeingReadIsCounted) {
    Serving r{net::imap::server()};
    const double per = sgcl_test::held_counted("imap sasl line", 8, 50000, [&](bool in) { return sasl_cut(r, in ? 50000 : 1); },
                                               [&] { return r.server.connections(); });
    EXPECT_GE(per, 25000.0);   // half the line: the count lags the truth by up to 64 KB a thread (plain_bytes.h)
}

// Sessions let go of with such a line, their clients gone: what they leave
// the sweep, against a line of 1 byte. The bound: 4 096 B a session of the
// heap's whole figure, at n and 4n
TEST(ImapDroppedPlain, SaslLinesNeverEndedLeaveNoPlainMemory) {
    Serving r{net::imap::server()};
    for (size_t n : {size_t(8), size_t(32)}) {
        auto d = sgcl_test::dropped_plain("imap sasl line", n, [&](bool in) {
            auto c = sasl_cut(r, in ? 50000 : 1);
            (void)c.close();
            const auto limit = std::chrono::steady_clock::now() + 60s;
            while (r.server.connections() != 0 && std::chrono::steady_clock::now() < limit) {
                std::this_thread::sleep_for(200us);
            }
        }, 2);
        EXPECT_LT(d.heap_per_connection(), 4096.0) << "n " << n << ": control " << d.control_heap << " B, input " << d.input_heap << " B";
    }
}

namespace {
    std::string base64(std::string_view s) {
        static constexpr char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        size_t i = 0;
        for (; i + 3 <= s.size(); i += 3) {
            const uint32_t v = (uint32_t((unsigned char)s[i]) << 16) | (uint32_t((unsigned char)s[i + 1]) << 8) | uint32_t((unsigned char)s[i + 2]);
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += A[(v >> 6) & 63];
            out += A[v & 63];
        }
        if (i + 1 == s.size()) {
            const uint32_t v = uint32_t((unsigned char)s[i]) << 16;
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += "==";
        } else if (i + 2 == s.size()) {
            const uint32_t v = (uint32_t((unsigned char)s[i]) << 16) | (uint32_t((unsigned char)s[i + 1]) << 8);
            out += A[v >> 18];
            out += A[(v >> 12) & 63];
            out += A[(v >> 6) & 63];
            out += '=';
        }
        return out;
    }

    // A session that asks for AUTHENTICATE `mech` without an initial
    // response, reads the continuation, sends `response` (base64 of it,
    // ended) and reads the server's next continuation, `next`, whole; then
    // it holds the session, never answering
    net::connection sasl_step(const Serving& r, const std::string& mech, const std::string& response, const std::string& next) {
        auto c = net::tcp::connect(string("127.0.0.1:" + std::to_string(r.listener.local_endpoint().port())));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(60));   // a net, not a measure
        std::string got;
        std::byte b[4096];
        auto read_until = [&](const std::string& what) {
            while (got.find(what) == std::string::npos) {
                auto n = c->read(b);
                if (!n || *n == 0) {
                    return false;
                }
                got.append(reinterpret_cast<const char*>(b), *n);
            }
            return true;
        };
        EXPECT_TRUE(read_until("\r\n"));   // the greeting
        const std::string ask = "a1 AUTHENTICATE " + mech + "\r\n";
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(ask.data()), ask.size())));
        EXPECT_TRUE(read_until("+ \r\n"));
        got.clear();
        const std::string line = base64(response) + "\r\n";
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(line.data()), line.size())));
        EXPECT_TRUE(read_until(next)) << mech;
        EXPECT_TRUE(read_until("\r\n")) << mech;   // the continuation whole
        return *c;
    }

    net::imap::server scram_server() {
        net::imap::server srv;
        srv.scram_credentials = [](const string&, net::sasl::scram_hash h) -> optional<net::sasl::scram_credentials> {
            return net::sasl::scram_credentials::derive("secret", h, vector<byte>(16, byte(7)), 4096);
        };
        return srv;
    }

    net::imap::server token_server() {
        net::imap::server srv;
        srv.check_token = [](const string&, string_view) { return false; };
        return srv;
    }
}

// SCRAM's server-first, the challenge the session holds while it waits for
// the client-final, before the login (DESIGN 1423, round 1): it carries the
// client's nonce whole, which only the line limit bounds. A client-first
// of a 40 000-character nonce (its base64 53 352 bytes, under
// max_command_bytes, 64 KiB) against one of 8, 16 sessions: the
// challenge, about 53 KB of base64, is counted, and so is what else of
// the session the nonce sizes; 152 946 B a session, as the final code
// printed. Over the round's old code (9d21feb0b) 0 at 16 sessions, and
// 61 019 and 1 994 B in two runs at 8, the count lagging the truth by up
// to 64 KB a thread (tests/common/plain_bytes.h): the bound, 87 000 B, is
// the largest of those and half the challenge
TEST(ImapDroppedPlain, AScramChallengeHeldIsCounted) {
    Serving r{scram_server()};
    auto first = [](size_t nonce) { return "n,,n=user,r=" + std::string(nonce, 'N'); };
    const double per = sgcl_test::held_counted("imap scram challenge", 16, 87000,
                                               [&](bool in) { return sasl_step(r, "SCRAM-SHA-256", first(in ? 40000 : 8), "+ "); },
                                               [&] { return r.server.connections(); });
    EXPECT_GE(per, 87000.0);
}

// XOAUTH2's user, which the session holds across the failure's challenge
// and the client's empty answer, before the login (DESIGN 1423, round 1):
// a response naming a user of 40 000 characters (its base64 53 364 bytes,
// under the line limit) against one of 1, the token refused, 16 sessions:
// the user is counted, 30 815 B a session as the final code printed; the
// bound is half the user. Over the round's old code (9d21feb0b) 0 B a
// session
TEST(ImapDroppedPlain, ATokensUserHeldIsCounted) {
    Serving r{token_server()};
    auto response = [](size_t user) { return "user=" + std::string(user, 'u') + "\x01" "auth=Bearer t\x01\x01"; };
    const double per = sgcl_test::held_counted("imap token user", 16, 20000,
                                               [&](bool in) { return sasl_step(r, "XOAUTH2", response(in ? 40000 : 1), "+ eyJ"); },
                                               [&] { return r.server.connections(); });
    EXPECT_GE(per, 20000.0);
}

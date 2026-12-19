//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::pop3 against input chosen to hurt it (DESIGN 540, the audit's
// net-imap findings 11, 13 and 18, package P9): CR, LF or NUL in the user
// name or the password (from a URL too), a multi-line response that comes
// in many pieces, a UIDL listing in another order than LIST's, the
// server's connection limit by default; a RETR written in parts (DESIGN
// 561). Each test uses only what the code
// before the repair has and fails on it, but MultilineEndFoundAcrossPieces:
// a guard of the answers the resumed search gives (the old search was
// right, only quadratic, which the test before it measures). Last, a SCRAM
// exchange cut after the client-first (the review of DESIGN 770, F2),
// which reads the test hook of scram_end that its fix adds. Last, a reply
// line of the limit however the network cuts it (DESIGN 959).
#include <tests/net/pop3/helpers.h>
#include <src/net/pop3/client_state.h>
#include <src/net/pop3/detail/wire.h>
#include <tests/common/linearity.h>
#include <tests/net/scram_end_probe.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

using namespace pop3_test;

namespace {
    bool is_invalid_argument(const io::error& e) {
        return e.code() == std::errc::invalid_argument;
    }

    // A scripted POP3 server of one connection: the greeting, then each
    // command line answered by what `answer` gives ("" closes); QUIT
    // answered by itself
    using Answer = std::function<std::string(const std::string& line)>;

    async::task<> scripted(net::listener l, Answer answer) {
        auto c = co_await l.async_accept();
        if (!c) {
            co_return;
        }
        std::string out = "+OK scripted\r\n";
        std::string buf;
        sgcl::vector<byte> tmp(16384);   // an async read keeps its buffer: a managed one
        for (;;) {
            if (!out.empty() && !co_await c->async_write(out)) {
                break;
            }
            size_t eol;
            bool closed = false;
            while ((eol = buf.find("\r\n")) == std::string::npos) {
                auto r = co_await c->async_read(tmp.as_slice());
                if (!r || *r == 0) {
                    closed = true;
                    break;
                }
                buf.append(reinterpret_cast<const char*>(tmp.data()), *r);
            }
            if (closed) {
                break;
            }
            const std::string line = buf.substr(0, eol);
            buf.erase(0, eol + 2);
            if (line == "QUIT") {
                out = "+OK bye\r\n";
                (void)co_await c->async_write(out);
                break;
            }
            out = answer(line);
            if (out.empty()) {
                break;
            }
        }
        (void)co_await c->async_close();
    }

    // list() of n messages whose UIDL listing comes in the reverse order of
    // LIST's: the messages listed
    size_t reversed_uidl(size_t n) {
        auto l = net::tcp::listen("127.0.0.1:0");
        EXPECT_TRUE(l);
        if (!l) {
            return 0;
        }
        auto task = async::spawn(scripted(*l, [n](const std::string& line) -> std::string {
            if (line == "CAPA") {
                return "+OK\r\nUIDL\r\nTOP\r\n.\r\n";
            }
            if (line == "LIST") {
                std::string r = "+OK\r\n";
                for (size_t i = 1; i <= n; ++i) {
                    r += std::to_string(i) + " " + std::to_string(i * 10) + "\r\n";
                }
                return r + ".\r\n";
            }
            if (line == "UIDL") {
                std::string r = "+OK\r\n";
                for (size_t i = n; i >= 1; --i) {
                    r += std::to_string(i) + " uid-" + std::to_string(i) + "\r\n";
                }
                return r + ".\r\n";
            }
            return "-ERR what\r\n";
        }));
        pop3::client::options o;
        o.security = pop3::security::none;
        auto c = pop3::client::connect(l->local_endpoint().to_string(), o);
        EXPECT_TRUE(c);
        size_t listed = 0;
        if (c) {
            auto ls = c->list();
            EXPECT_TRUE(ls);
            if (ls) {
                listed = ls->size();
                EXPECT_EQ(ls->size(), n);
                for (const auto& m : *ls) {
                    EXPECT_EQ(str(m.uid), "uid-" + std::to_string(m.number));
                }
            }
            (void)c->quit();
        }
        (void)l->close();
        task.wait();
        return listed;
    }
}

// net-imap 11: USER, PASS and APOP took the name and the password as they
// were: "pop3://a%0D%0ADELE%201@host" ran DELE 1
TEST(Pop3Hardening, ClientRefusesLineBreaksInCredentials) {
    Server s;
    auto url = pop3::client::connect(sgcl::string("pop3://a%0D%0ANOOP@" + str(s.address())), plain_options("", ""));
    ASSERT_FALSE(url);
    EXPECT_TRUE(is_invalid_argument(url.error())) << str(url.error().message());
    auto pass = pop3::client::connect(s.address(), plain_options("alice", "secret\r\nDELE 1"));
    ASSERT_FALSE(pass);
    EXPECT_TRUE(is_invalid_argument(pass.error()));
    pop3::client::options o = plain_options();
    o.user = sgcl::string("ali\0ce", 6);   // NUL parts the fields of SASL PLAIN
    auto nul = pop3::client::connect(s.address(), o);
    ASSERT_FALSE(nul);
    EXPECT_TRUE(is_invalid_argument(nul.error()));
    o = plain_options("alice", "secret");
    o.mechanism = pop3::mechanism::apop;
    o.user = "alice\nbob";
    auto apop = pop3::client::connect(s.address(), o);
    ASSERT_FALSE(apop);
    EXPECT_TRUE(is_invalid_argument(apop.error()));
    // nothing was deleted: alice's two messages are there
    auto c = pop3::client::connect(s.address(), plain_options());
    ASSERT_TRUE(c) << str(c.error().message());
    auto st = c->status();
    ASSERT_TRUE(st);
    EXPECT_EQ(st->messages, 2u);
}

// net-imap 13: each piece of a multi-line response searched the whole of
// it again for its end (a message of 100 MB: 6400 pieces of 16 KB)
TEST(Pop3Hardening, MultilineEndSearchedOnce) {
    EXPECT_LINEAR(
        [](size_t n) {
            std::string body;
            body.reserve(n + 64);
            while (body.size() < n) {
                body += "a line of the message, 40 bytes long...\r\n";
            }
            return body + ".\r\n";
        },
        [](const std::string& wire) {
            pop3::detail::Pop3Wire w{net::connection()};
            std::string out;
            bool too_long = false;
            for (size_t at = 0; at < wire.size(); at += 16384) {
                w.buf.append(wire, at, 16384);
                if (w.take_multiline(out, too_long, size_t(1) << 30)) {
                    break;
                }
            }
            return out.size();
        },
        linearity::Options{.n = size_t(64) << 10});
}

// A guard of the answers (passes on the code before the repair too)
TEST(Pop3Hardening, MultilineEndFoundAcrossPieces) {
    const std::string body = "first\r\n..stuffed\r\nlast\r\n";
    const std::string wire = body + ".\r\n+OK next\r\n";
    // the bytes in pieces of every size from 1 to the whole
    for (size_t piece = 1; piece <= wire.size(); ++piece) {
        pop3::detail::Pop3Wire w{net::connection()};
        std::string out, line;
        bool too_long = false, found = false;
        for (size_t at = 0; at < wire.size() && !found; at += piece) {
            w.buf.append(wire, at, piece);
            found = w.take_multiline(out, too_long, size_t(1) << 20);
        }
        ASSERT_TRUE(found) << piece;
        EXPECT_EQ(out, "first\r\n.stuffed\r\nlast\r\n") << piece;
        w.buf.append(wire, w.buf.size(), std::string::npos);   // the rest of the bytes, if any
        ASSERT_TRUE(w.take_line(line, 100, too_long)) << piece;
        EXPECT_EQ(line, "+OK next");
    }
    // an empty body, then another response searched from its own start
    pop3::detail::Pop3Wire w{net::connection()};
    std::string out;
    bool too_long = false;
    w.buf = ".\r\n";
    ASSERT_TRUE(w.take_multiline(out, too_long, 100));
    EXPECT_EQ(out, "");
    w.buf += "x\r\n";
    EXPECT_FALSE(w.take_multiline(out, too_long, 100));
    w.buf += ".\r\n";
    ASSERT_TRUE(w.take_multiline(out, too_long, 100));
    EXPECT_EQ(out, "x\r\n");
    // past the limit with no end
    pop3::detail::Pop3Wire big{net::connection()};
    big.buf = std::string(200, 'x');
    EXPECT_FALSE(big.take_multiline(out, too_long, 100));
    EXPECT_TRUE(too_long);
}

// The body taken in one filter pass (the dot after each CRLF found sixteen
// places a step, the bytes between copied whole) against RFC 1939 §3 line
// by line, written here: random bodies of lines that begin with a dot or
// not, bare CR and bare LF inside lines, a dot on each place of a block,
// the whole at once and in pieces
TEST(Pop3Hardening, MultilineUnstuffedAsTheRuleSays) {
    std::mt19937 rng(20261014);
    const std::vector<std::string> pieces = {".", "..", "x", "abcdefghijklmnopqrstu", "\r", "\n", " .", ".\r", "\n."};
    for (int round = 0; round < 3000; ++round) {
        std::string body;
        for (size_t lines = rng() % 9; lines > 0; --lines) {
            for (size_t k = rng() % 5; k > 0; --k) {
                body += pieces[rng() % pieces.size()];
            }
            if (body.size() >= 2 && body.compare(body.size() - 2, 2, "\r\n") != 0 && body.back() == '\r') {
                body += 'y';   // no CRLF but the line's own
            }
            body += "\r\n";
        }
        if (body.find("\r\n.\r\n") != std::string::npos || body.starts_with(".\r\n")) {
            continue;   // an end inside: another case
        }
        std::string expected;   // RFC 1939 §3: the first dot of a line that begins with one dropped
        for (size_t p = 0; p < body.size();) {
            size_t eol = body.find("\r\n", p);
            expected.append(body, body[p] == '.' ? p + 1 : p, eol - (body[p] == '.' ? p + 1 : p));
            expected += "\r\n";
            p = eol + 2;
        }
        const std::string wire = body + ".\r\n+OK\r\n";
        const size_t piece = rng() % 2 ? wire.size() : 1 + rng() % 40;
        pop3::detail::Pop3Wire w{net::connection()};
        std::string out;
        bool too_long = false, found = false;
        for (size_t at = 0; at < wire.size() && !found; at += piece) {
            w.buf.append(wire, at, piece);
            found = w.take_multiline(out, too_long, size_t(1) << 20);
        }
        ASSERT_TRUE(found) << round;
        ASSERT_EQ(out, expected) << round;
    }
    for (size_t place = 0; place < 70; ++place) {
        const std::string body = std::string(place, 'a') + "\r\n..x\r\n.\r\r\n" + std::string(70 - place, 'b') + "\r\n";
        pop3::detail::Pop3Wire w{net::connection()};
        std::string out;
        bool too_long = false;
        w.buf = body + ".\r\n";
        ASSERT_TRUE(w.take_multiline(out, too_long, size_t(1) << 20));
        EXPECT_EQ(out, std::string(place, 'a') + "\r\n.x\r\n\r\r\n" + std::string(70 - place, 'b') + "\r\n") << place;
    }
}

// net-imap 18c: a UIDL line out of LIST's order was looked for by a scan
// of the whole list (four times the messages took sixteen times as long).
// The work is counted (EXPECT_LINEAR: instructions, the whole process's, the
// scripted server's too), not timed (RULES, tests under load). The
// sizes of before, 10000 and 40000 messages (max_n keeps n from growing),
// where the scan's square outweighs the linear parse
TEST(Pop3Hardening, UidlOutOfOrderMatchedByNumber) {
    EXPECT_LINEAR([](size_t n) { return n; }, [](size_t n) { return reversed_uidl(n); },
                  linearity::Options{.n = 10000, .max_n = size_t(1) << 16});
}

// group (h): a server's connections had no limit by default
TEST(Pop3Hardening, ServerDefaultConnectionLimit) {
    pop3::server srv;
    EXPECT_EQ(srv.max_connections, 1000u);
}

namespace {
    // A store whose open breaks (a backend's defect: it throws)
    struct ThrowingMail {
        using families = sgcl::families<net::family::imap_backend>;   // DESIGN 783: a store of the program's declares the family
        net::imap::memory_backend mail;

        bool authenticate(sgcl::string_view u, sgcl::string_view p) const {
            return mail.authenticate(u, p);
        }
        auto mailboxes(sgcl::string_view u) const {
            return mail.mailboxes(u);
        }
        auto create(sgcl::string_view u, const sgcl::string& n, const sgcl::string& special_use) const {
            return mail.create(u, n, special_use);
        }
        auto remove(sgcl::string_view u, sgcl::string_view n) const {
            return mail.remove(u, n);
        }
        auto rename(sgcl::string_view u, sgcl::string_view from, const sgcl::string& to) const {
            return mail.rename(u, from, to);
        }
        auto subscribe(sgcl::string_view u, const sgcl::string& n, bool on) const {
            return mail.subscribe(u, n, on);
        }
        auto open(sgcl::string_view u, sgcl::string_view n) const {
            if (u == sgcl::string("alice")) {
                throw std::runtime_error("the backend broke");
            }
            return mail.open(u, n);
        }
        auto read(sgcl::string_view u, sgcl::string_view n, uint32_t uid) const {
            return mail.read(u, n, uid);
        }
        auto append(sgcl::string_view u, sgcl::string_view n, const sgcl::string& message, const sgcl::vector<sgcl::string>& flags,
                    const time::datetime& date) const {
            return mail.append(u, n, message, flags, date);
        }
        auto store(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<net::imap::flag_update>& changes) const {
            return mail.store(u, n, changes);
        }
        auto expunge(sgcl::string_view u, sgcl::string_view n, const sgcl::vector<uint32_t>& uids) const {
            return mail.expunge(u, n, uids);
        }
    };
}

// A session that ends on an exception (here the backend's open at PASS)
// closes its connection: the client sees the end at once, not a wait to
// its deadline (the session's coroutine ended on the exception and
// nothing closed the connection). The deadline is 60 s, past the net of
// 30 s: an end seen within the net is the server's close, whatever the
// load. On the code before, the server's close then waits for the stuck
// session: run it alone there
TEST(Pop3Hardening, SessionThatThrowsClosesItsConnection) {
    Server s([](pop3::server& srv) {
        ThrowingMail broken;
        broken.mail.add_user("alice", "secret");
        broken.mail.add_user("bob", "hunter2");
        srv.backend = std::move(broken);   // a store of the test's as a temporary (DESIGN 783)
        srv.on_error = [](const sgcl::string&) {};
    });
    Talk t(s.address());
    t.c.set_deadline(sgcl::clock::now() + 60s);
    EXPECT_EQ(t.line().rfind("+OK", 0), 0u);
    EXPECT_EQ(t.ask("USER alice").rfind("+OK", 0), 0u);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(t.ask("PASS secret"), "EOF");
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(30));   // the end, not the deadline of 60 s: a net, not a measure
    // the server goes on: another user is served
    Talk u(s.address());
    EXPECT_EQ(u.line().rfind("+OK", 0), 0u);
    EXPECT_EQ(u.ask("USER bob").rfind("+OK", 0), 0u);
    EXPECT_EQ(u.ask("PASS hunter2").rfind("+OK", 0), 0u);
}

// Memory survey B5 (DESIGN 561): a RETR's body is written in parts, never
// whole in the session's buffer. The parts together are what the whole
// writer writes (RFC 1939 §3: CRLF line breaks, a leading dot doubled, the
// line of one dot), byte for byte, at every part size: a line longer than
// a part, a CR at a part's end with its LF in the next, a dot at the
// start of a line that begins a part, a text without a last line break
namespace {
    std::string parts_of(std::string_view text, size_t limit, size_t& most) {
        std::string all, out;
        size_t at = 0;
        bool line_start = true;
        most = 0;
        for (int guard = 0; guard < 1000000; ++guard) {
            const bool done = pop3::detail::pop3_put_multiline_part(out, text, at, line_start, limit);
            most = std::max(most, out.size());
            all += out;
            out.clear();
            if (done) {
                return all;
            }
        }
        ADD_FAILURE() << "no end";
        return all;
    }
}

TEST(Pop3Hardening, RetrWrittenInPartsIsTheWholeReply) {
    std::vector<std::string> texts = {"", ".", "a", "\r", "\n", "\r\n", ".\n..\r\n...", "x\r", "line\r\nnext", "a\rb\r\n.c\n\n.",
                                      "." + std::string(5000, 'a') + "\r\n." + std::string(3000, 'b')};
    // a CR at 1023, 1024 and 1025 with its LF after it, a dot after each
    for (size_t cr : {size_t(1022), size_t(1023), size_t(1024), size_t(1025)}) {
        texts.push_back(std::string(cr, 'c') + "\r\n.next\r\n" + std::string(cr, 'd') + "\r\r\n");
    }
    std::mt19937 rng(561);
    for (int i = 0; i < 20; ++i) {
        std::string t(1 + rng() % 9000, '\0');
        for (auto& c : t) {
            const char alphabet[] = {'a', '.', '\r', '\n', 'b'};
            c = alphabet[rng() % 5];
        }
        texts.push_back(t);
    }
    for (const std::string& t : texts) {
        std::string whole;
        pop3::detail::pop3_put_multiline(whole, t);
        for (size_t limit : {size_t(1), size_t(2), size_t(100), size_t(1023), size_t(1024), size_t(1025), size_t(4096), size_t(65536)}) {
            size_t most = 0;
            const std::string parts = parts_of(t, limit, most);
            ASSERT_TRUE(parts == whole) << "limit " << limit << ", text of " << t.size();
            // a part: under the limit, then one window (at least 1 KiB) at
            // most doubled (".\n" -> "..\r\n"), and the line of one dot
            EXPECT_LE(most, std::max<size_t>(limit, 1024) * 3 + 3) << limit;
        }
    }
}

// RULES 3.17 (the review of DESIGN 770, F2): a SCRAM exchange cut after the
// client-first (the server closes on AUTH's line, which carries it) zeroes
// its prepared password when the login returns, not in the sweep
TEST(Pop3Hardening, ScramExchangeCutShortLeavesNoPassword) {
    scram_end_probe::Watch w;
    auto l = net::tcp::listen("127.0.0.1:0");
    ASSERT_TRUE(l);
    auto task = async::spawn(scripted(*l, [](const std::string& line) -> std::string {
        if (line == "CAPA") {
            return "+OK\r\nSASL SCRAM-SHA-256\r\n.\r\n";
        }
        return "";   // AUTH's line, or anything else: the end
    }));
    pop3::client::options o;
    o.security = pop3::security::none;
    o.user = "alice";
    o.password = "pencil";
    o.mechanism = pop3::mechanism::scram_sha256;
    auto c = pop3::client::connect(l->local_endpoint().to_string(), o);
    ASSERT_FALSE(c);
    EXPECT_EQ(w.cut(), 1);
    (void)l->close();
    task.wait();
}

namespace {
    // The server's side of an in-memory pair: each piece one write, which a
    // read of the client takes alone (a write of connection::in_memory waits
    // for the reads that take it, nothing buffered between the ends), then
    // the end of the stream
    async::task<> written_in_pieces(net::connection c, std::vector<std::string> pieces) {
        for (const std::string& p : pieces) {
            if (!co_await c.async_write(sgcl::string(p))) {
                break;
            }
        }
        (void)c.close_write();
    }

    // A reply as the client's reader reads it from those pieces
    expected<pop3::detail::Pop3Reply, io::error> reply_from(std::vector<std::string> pieces) {
        auto [client, server] = net::connection::in_memory();
        tracked_ptr s = make_tracked<pop3::detail::Pop3ClientState>();
        s->server = sgcl::string("memory");
        s->timeout = 60s;   // a net: every byte is written before the reader waits for it
        s->wire = make_tracked<pop3::detail::Pop3Wire>(client);
        auto writing = async::spawn(written_in_pieces(server, std::move(pieces)));
        auto r = async::spawn(pop3::detail::pop3_reply(s, "greeting")).wait();
        (void)client.close();
        writing.wait();
        (void)server.close();
        return r;
    }
}

// A reply line of exactly the reader's limit (MaxReplyLine: 8192 bytes
// without its CRLF) is taken however the reads cut it, also when one ends
// between its CR and its LF: the buffer then holds the limit and the CR,
// no line past the limit yet (DESIGN 959, as smtp's reader and server
// machine judge it). Cut there it was refused as too long. A line one
// byte longer is refused however it comes, also whole, which the reader
// took before: with its LF there it checked no length.
TEST(Pop3Hardening, AReplyLineOfTheLimitCutBetweenItsCrAndLf) {
    using pieces = std::vector<std::string>;
    const size_t max = pop3::detail::MaxReplyLine;
    const std::string at_limit = "+OK " + std::string(max - 4, 'x');
    ASSERT_EQ(at_limit.size(), 8192u);
    for (const pieces& p : {pieces{at_limit + "\r\n"}, pieces{at_limit + "\r", "\n"}, pieces{at_limit, "\r", "\n"}}) {
        auto r = reply_from(p);
        ASSERT_TRUE(r) << p.size() << " pieces: " << str(r.error().message());
        EXPECT_TRUE(r->ok);
        EXPECT_EQ(r->text.size(), max - 4);
    }
    const std::string over = at_limit + "x";
    for (const pieces& p : {pieces{over + "\r\n"}, pieces{over + "\r", "\n"}, pieces{over, "\r\n"}}) {
        auto r = reply_from(p);
        ASSERT_FALSE(r) << p.size() << " pieces";
        EXPECT_EQ(r.error().code(), pop3::errc::malformed_response);
        EXPECT_NE(str(r.error().message()).find("too long"), std::string::npos) << str(r.error().message());
    }
}

// The server's limit of a command line (4096 bytes without its CRLF) by the
// same reader: a line of the limit is a command, answered; one byte longer
// is refused ("Line too long", the session ended) also when it comes whole
// with its CRLF in one read, which the reader took before (DESIGN 959). The
// line of the limit is an unknown command: an -ERR, not the refusal.
TEST(Pop3Hardening, ACommandLinePastTheLimitIsRefusedWhole) {
    Server s;
    Talk c(s.address());
    EXPECT_EQ(c.line(), "+OK POP3 server ready");
    c.send(std::string(4096, 'x') + "\r\n");
    const std::string answer = c.line();
    EXPECT_EQ(answer.rfind("-ERR", 0), 0u) << answer;
    EXPECT_NE(answer, "-ERR Line too long");
    c.send(std::string(4097, 'x') + "\r\n");
    EXPECT_EQ(c.line(), "-ERR Line too long");
    EXPECT_EQ(c.line(), "EOF");
}

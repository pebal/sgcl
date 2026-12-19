//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of part 1 in
// net::imap, each shown on today's code by a test whose assertion is the
// bound the repaired code must meet (disabled until the repair). The
// server's session and the client run on the test's thread, on an
// executor (async::executor: a task there is resumed only by the thread
// that runs the executor), so that memory_meter, which counts the calling
// thread alone, sees their allocations; the peer at the other end of the
// pipe in memory runs on the pool, where nothing is counted. B1 command
// buffer kept after a large APPEND; B2 FETCH BODY[] copying the message
// (partials too); B13 an untagged response copied into every command in
// flight, raw FETCH responses held to the command's end; B14 the APPEND
// command copied before its write; B15 a short ESEARCH ALL expanded into
// millions of UIDs; B16 the Maildir backend's folder cache never let go.
#include <tests/net/imap/helpers.h>
#include <src/net/imap/detail/session.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/imap/detail/server_state_state.h>
#include <src/net/imap/maildir_state.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;

namespace {
    namespace d = sgcl::net::imap::detail;

    // The bytes of unmanaged memory the calling thread holds now (its
    // operator new less its delete since its first meter): a difference of
    // two readings is what the thread's work in between kept
    int64_t mss_live() {
        return memory_meter_detail::start_thread().live;
    }

    // Exactly n bytes of a message (n >= 64): a short header, lines of 78
    // characters, a last line that makes up the size; no line starts with
    // a dot, every line ends with CRLF
    // What the system's allocator itself gives per byte between one block of
    // n1 and one of n2 bytes (the meter counts a block as the allocator
    // made it: past a megabyte macOS's classes round it up by several per
    // cent, 1.07 at 4 MiB): the floor of any bound per byte of these sizes
    double mss_allocator_per_unit(size_t n1, size_t n2) {
        auto one = [](size_t n) {
            // through a volatile pointer: a new and delete of nothing else may be elided by the compiler
            void* (*volatile take)(size_t) = &::operator new;
            void (*volatile give)(void*) noexcept = &::operator delete;
            memory_meter m;
            void* p = take(n);
            m.stop();
            give(p);
            return double(m.unmanaged().allocated_bytes);
        };
        return (one(n2) - one(n1)) / double(n2 - n1);
    }

    std::string mss_mail_text(size_t n) {
        std::string s = "Subject: memory survey\r\nFrom: <a@b.test>\r\n\r\n";
        const std::string line(78, 'x');
        while (s.size() + 80 + 3 <= n) {
            s += line;
            s += "\r\n";
        }
        s.append(n - s.size() - 2, 'y');
        s += "\r\n";
        return s;
    }

    // One step of a client of a line protocol: what it writes (send, then
    // a message of `fill` bytes made on the client's thread, then
    // send_after), and the reply it waits for: whole at the end of the
    // first line that starts with `until` (a line that `until` ends itself
    // when it ends with CRLF)
    struct MssStep {
        std::string send;
        std::string until;
        size_t fill = 0;
        std::string send_after;
    };

    // What a client's steps got: false when the stream ended or failed
    // before a reply was whole; each reply's size and its last 1 KB
    struct MssReplies {
        bool ok = true;
        std::vector<size_t> sizes;
        std::vector<std::string> tails;

        bool tail_has(size_t step, const std::string& what) const {
            return step < tails.size() && tails[step].find(what) != std::string::npos;
        }

        std::string tail(size_t step) const {
            return step < tails.size() ? tails[step] : std::string("<no reply>");
        }
    };

    void mss_keep(MssReplies& r, const std::string& reply) {
        r.sizes.push_back(reply.size());
        r.tails.push_back(reply.size() > 1024 ? reply.substr(reply.size() - 1024) : reply);
    }

    async::task<MssReplies> mss_converse(net::connection c, std::vector<MssStep> steps) noexcept {
        MssReplies r;
        sgcl::vector<byte> buf(size_t(64) << 10);   // an async read keeps its buffer: a managed one
        std::string pending;   // bytes read past a reply: the next one's
        for (const MssStep& s : steps) {
            if (!s.send.empty() && !co_await c.async_write(s.send)) {
                r.ok = false;
                co_return r;
            }
            if (s.fill) {
                const std::string text = mss_mail_text(s.fill);
                if (!co_await c.async_write(text)) {
                    r.ok = false;
                    co_return r;
                }
            }
            if (!s.send_after.empty() && !co_await c.async_write(s.send_after)) {
                r.ok = false;
                co_return r;
            }
            std::string reply = std::move(pending);
            pending.clear();
            size_t found = std::string::npos;
            size_t scanned = 0;
            const bool until_ends_line = s.until.size() >= 2 && s.until.compare(s.until.size() - 2, 2, "\r\n") == 0;
            for (;;) {
                if (found == std::string::npos) {
                    const size_t from = scanned > s.until.size() ? scanned - s.until.size() : 0;
                    for (size_t p = reply.find(s.until, from); p != std::string::npos && p < reply.size(); p = reply.find(s.until, p + 1)) {
                        if (p == 0 || reply[p - 1] == '\n') {
                            found = p;
                            break;
                        }
                    }
                }
                if (found != std::string::npos) {
                    const size_t eol = until_ends_line ? found + s.until.size() - 2 : reply.find("\r\n", found + s.until.size());
                    if (eol != std::string::npos) {
                        pending = reply.substr(eol + 2);
                        reply.resize(eol + 2);
                        break;
                    }
                }
                scanned = reply.size();
                auto got = co_await c.async_read(buf.as_slice());
                if (!got || *got == 0) {
                    r.ok = false;
                    mss_keep(r, reply);
                    co_return r;
                }
                reply.append(reinterpret_cast<const char*>(buf.data()), *got);
            }
            mss_keep(r, reply);
        }
        co_return r;
    }

    // What the executor has queued, run (a frame woken before the step
    // that ended the wait: the session's way back to its next read)
    void mss_drain(async::executor& ex) {
        while (ex.poll() != 0) {
        }
    }

    // --- the server's session on the test's thread ---------------------------

    tracked_ptr<d::ServerSettings> mss_settings(const imap::memory_backend& mail) {
        tracked_ptr<d::ServerSettings> cfg = make_tracked<d::ServerSettings>(imap::backend(mail));
        cfg->idle_timeout = std::chrono::seconds(30);   // nets (RULES, tests under load), not measures
        cfg->login_timeout = std::chrono::seconds(30);
        cfg->poll_interval = duration::zero();
        cfg->max_literal = size_t(64) << 20;   // imap::server's max_literal_bytes
        cfg->max_command = size_t(64) << 10;   // imap::server's max_command_bytes
        cfg->max_auth_failures = 3;
        cfg->compress = false;
        cfg->greeting = string("memory survey");
        cfg->on_error = [](const string&) {};
        return cfg;
    }

    // A session made as serve_connection makes it, kept by the test so
    // that its buffers can be read
    tracked_ptr<d::Session> mss_session(const tracked_ptr<d::ServerImpl>& impl, const tracked_ptr<d::ServerSettings>& cfg, const net::connection& c) {
        tracked_ptr<d::Session> s = make_tracked<d::Session>(impl, cfg, c, false);
        s->me = s;
        s->entry = make_tracked<d::ConnEntry>();
        s->entry->c = c;
        return s;
    }

    // The session's loop (Session::run, as serve_connection runs it), then its end
    async::task<void> mss_serve(tracked_ptr<d::Session> session) noexcept {
        co_await d::Session::run(session);
        session->leave();
        (void)co_await session->conn.async_close();
        session->me = tracked_ptr<d::Session>();
    }

    imap::memory_backend mss_mail() {
        imap::memory_backend mail;
        mail.add_user("alice", "secret");
        return mail;
    }

    // --- a scripted server for the client ---------------------------------

    using MssAnswer = std::function<std::string(const std::string& tag, const std::string& text)>;

    // "{n}" or "{n+}" at the end of a line
    bool mss_literal_at_end(const std::string& line, uint64_t& n, bool& plus) {
        if (line.empty() || line.back() != '}') {
            return false;
        }
        const size_t open = line.rfind('{');
        if (open == std::string::npos) {
            return false;
        }
        std::string digits = line.substr(open + 1, line.size() - open - 2);
        plus = !digits.empty() && digits.back() == '+';
        if (plus) {
            digits.pop_back();
        }
        if (digits.empty() || digits.size() > 18) {
            return false;
        }
        n = 0;
        for (char ch : digits) {
            if (ch < '0' || ch > '9') {
                return false;
            }
            n = n * 10 + uint64_t(ch - '0');
        }
        return true;
    }

    // More of the stream appended to buf (the caller's frame holds tmp and buf); false at its end
    async::task<bool> mss_fill(net::connection c, sgcl::vector<byte>& tmp, std::string& buf) noexcept {
        auto r = co_await c.async_read(tmp.as_slice());
        if (!r || *r == 0) {
            co_return false;
        }
        buf.append(reinterpret_cast<const char*>(tmp.data()), *r);
        co_return true;
    }

    // One connection of a scripted IMAP server (on the pool): the
    // greeting, then each command read whole (its literals skipped, "+"
    // sent for a synchronizing one) and answered by what `answer` gives
    // for its tag and text ("" writes nothing now); LOGOUT answered by
    // itself
    async::task<void> mss_imap_peer(net::connection c, std::string greeting, MssAnswer answer) noexcept {
        sgcl::vector<byte> tmp(size_t(64) << 10);   // an async read keeps its buffer: a managed one
        std::string buf;
        std::string out = std::move(greeting);
        bool closed = false;
        while (!closed) {
            if (!out.empty()) {
                if (!co_await c.async_write(out)) {
                    break;
                }
                std::string().swap(out);
            }
            std::string command;
            for (;;) {
                size_t eol;
                while ((eol = buf.find("\r\n")) == std::string::npos) {
                    if (!co_await mss_fill(c, tmp, buf)) {
                        closed = true;
                        break;
                    }
                }
                if (closed) {
                    break;
                }
                const std::string line = buf.substr(0, eol);
                buf.erase(0, eol + 2);
                command += line;
                uint64_t n = 0;
                bool plus = false;
                if (!mss_literal_at_end(line, n, plus)) {
                    break;
                }
                if (!plus) {
                    const std::string go = "+ go\r\n";
                    if (!co_await c.async_write(go)) {
                        closed = true;
                        break;
                    }
                }
                while (n) {
                    if (buf.empty() && !co_await mss_fill(c, tmp, buf)) {
                        closed = true;
                        break;
                    }
                    const size_t take = size_t(std::min<uint64_t>(n, buf.size()));
                    buf.erase(0, take);
                    n -= take;
                }
                if (closed) {
                    break;
                }
            }
            if (closed) {
                break;
            }
            const size_t sp = command.find(' ');
            const std::string tag = command.substr(0, sp);
            const std::string text = sp == std::string::npos ? std::string() : command.substr(sp + 1);
            if (text.rfind("LOGOUT", 0) == 0) {
                out = "* BYE bye\r\n" + tag + " OK LOGOUT done\r\n";
                (void)co_await c.async_write(out);
                break;
            }
            out = answer(tag, text);
        }
        (void)co_await c.async_close();
    }

    const char* const MssGreeting = "* OK [CAPABILITY IMAP4rev2 LITERAL+] memory survey\r\n";

    imap::client::options mss_client_options() {
        imap::client::options o;
        o.security = imap::security::none;
        o.user = "alice";
        o.password = "secret";
        o.timeout = std::chrono::seconds(30);
        return o;
    }

    std::string mss_select_answer(const std::string& tag, uint32_t exists, uint32_t uid_next) {
        return "* " + std::to_string(exists) + " EXISTS\r\n* OK [UIDVALIDITY 7] v\r\n* OK [UIDNEXT " + std::to_string(uid_next) + "] n\r\n" + tag +
               " OK [READ-WRITE] SELECT done\r\n";
    }
}

// memory survey B1: measured 9.6-9.7 MB held after an 8 MiB APPEND and 100 NOOPs (cmd capacity 8.4 MB) on 675b0e0e2; fixed by fix-mem-pb: 215 KB held, cmd capacity 22 (Release)
// The session's command buffer (Session::cmd) holds a command whole, its
// literals inline: an APPEND of an n-byte message grows it to n and more
// (Reader::read_exact grows it by doubling up to the literal), and
// read_command only clears it, so the session keeps that capacity while it
// lives (an idle client keeps it for idle_timeout, 30 minutes by default;
// part 1: 1 000 sessions after one 64 MiB APPEND each hold 64 GiB).
// Measured: the unmanaged bytes the session's thread (this one: the
// session runs on the test's executor) holds after the APPEND of 8 MiB and
// 100 NOOPs, against before the session was made; cmd's capacity printed
// too. The fix (part 1): let go of cmd when its capacity is past 1 MiB, the
// rule flush() applies to out. Bound: each of cmd and out then keeps at
// most 1 MiB, and the rest of an idle session is its Reader's 16 KiB block
// and a few short strings (tag, scratch): at most 2 MiB held, against about
// 8 MiB (n) today.
TEST(ImapMemorySurvey, B1_CommandBufferKeepsTheLargestAppend) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n = size_t(8) << 20;
    const imap::memory_backend mail = mss_mail();
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    const tracked_ptr<d::ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<d::ServerImpl> impl = make_tracked<d::ServerImpl>();
    async::executor ex;
    std::vector<MssStep> login = {
        {"", "* OK"},
        {"t1 LOGIN alice secret\r\n", "t1 "},
        {"t2 APPEND INBOX {" + std::to_string(n) + "+}\r\n", "t2 ", n, "\r\n"},
    };
    std::vector<MssStep> noops;
    for (int i = 0; i < 100; ++i) {
        const std::string tag = "n" + std::to_string(i);
        noops.push_back({tag + " NOOP\r\n", tag + " "});
    }
    const int64_t before = mss_live();
    tracked_ptr<d::Session> session = mss_session(impl, cfg, server_end);
    auto serving = ex.spawn(mss_serve(session));
    auto first = async::spawn(mss_converse(client_end, std::move(login)));
    ex.run_until(first);
    auto idle = async::spawn(mss_converse(client_end, std::move(noops)));
    ex.run_until(idle);
    mss_drain(ex);
    const int64_t held = mss_live() - before;
    const size_t cmd_capacity = session->cmd.capacity();
    const size_t out_capacity = session->out.capacity();
    std::printf("memory-survey B1: input=%zu retained=%lld cmd_capacity=%zu out_capacity=%zu\n", n, (long long)held, cmd_capacity, out_capacity);
    auto bye = async::spawn(mss_converse(client_end, {{"z LOGOUT\r\n", "z "}}));
    ex.run_until(bye);
    (void)client_end.close();
    ex.run_until(serving);
    ASSERT_TRUE(first.result().ok);
    EXPECT_TRUE(first.result().tail_has(2, "t2 OK")) << first.result().tail(2);
    EXPECT_TRUE(idle.result().ok);
    EXPECT_LE(held, int64_t(2) << 20);
}

// memory survey B2: measured 7.3 MB more allocated for BODY.PEEK[]<0.16> of a 4 MiB message than of a 1 MiB one on 675b0e0e2; fixed by close-net
// FETCH BODY[] (and BINARY[] of a multipart) copies the whole message from
// the backend's string into a std::string (`bytes`) before it writes the
// literal into out, and a partial (<0.16>) is cut from that copy: 16 bytes
// sent cost the message's size. Measured: the unmanaged bytes the session
// allocates (the session runs on this thread) for FETCH 1 and FETCH 2 of a
// mailbox of two messages of n1 = 1 MiB and n2 = 4 MiB (the memory
// backend's read gives its own string, no copy: nothing of the message is
// allocated but the session's own). Fix (part 1): the literal written from
// content.as_string_view(), the partial applied to the view. Bound: nothing the
// partial allocates follows the message's size, so its allocations at n2
// and at n1 differ by no more than a few allocator rounding bytes (4 KiB
// allowed); today they differ by n2 - n1 (3 MiB).
TEST(ImapMemorySurvey, B2_PartialFetchCopiesTheWholeMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n1 = size_t(1) << 20, n2 = size_t(4) << 20;
    const imap::memory_backend mail = mss_mail();
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n1))));
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n2))));
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    const tracked_ptr<d::ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<d::ServerImpl> impl = make_tracked<d::ServerImpl>();
    async::executor ex;
    tracked_ptr<d::Session> session = mss_session(impl, cfg, server_end);
    auto serving = ex.spawn(mss_serve(session));
    auto setup = async::spawn(mss_converse(client_end, {{"", "* OK"},
                                                         {"t1 LOGIN alice secret\r\n", "t1 "},
                                                         {"t2 SELECT INBOX\r\n", "t2 "},
                                                         {"w1 FETCH 1 BODY.PEEK[]<0.16>\r\n", "w1 "}}));   // the first FETCH's one-time work, unmeasured
    ex.run_until(setup);
    mss_drain(ex);
    auto partial = [&](const std::string& tag, int seq) {
        auto t = async::spawn(mss_converse(client_end, {{tag + " FETCH " + std::to_string(seq) + " BODY.PEEK[]<0.16>\r\n", tag + " "}}));
        memory_meter m;
        ex.run_until(t);
        mss_drain(ex);
        m.stop();
        EXPECT_TRUE(t.result().ok && t.result().tail_has(0, tag + " OK")) << t.result().tail(0);
        EXPECT_TRUE(t.result().tail_has(0, "BODY[]<0> {16}")) << t.result().tail(0);
        return m.unmanaged();
    };
    const memory_meter::amounts a1 = partial("p1", 1);
    const memory_meter::amounts a2 = partial("p2", 2);
    auto bye = async::spawn(mss_converse(client_end, {{"z LOGOUT\r\n", "z "}}));
    ex.run_until(bye);
    (void)client_end.close();
    ex.run_until(serving);
    ASSERT_TRUE(setup.result().ok);
    const int64_t grew = int64_t(a2.allocated_bytes) - int64_t(a1.allocated_bytes);
    std::printf("memory-survey B2: case=partial input=%zu,%zu allocated=%zu,%zu peak=%zu,%zu allocated_difference=%lld per_unit=%.3f\n", n1, n2, a1.allocated_bytes,
                a2.allocated_bytes, a1.peak_bytes, a2.peak_bytes, (long long)grew, double(grew) / double(n2 - n1));
    EXPECT_LE(grew, int64_t(4096));
}

// memory survey B2: measured 7.3 B allocated, 5.0 B peak per message byte of a whole FETCH on 675b0e0e2; fixed by close-net
// FETCH BODY[] whole: the copy into `bytes` (n), then out grows to hold
// the literal (n, exactly: an append past twice the capacity is sized to
// fit); and the ")\r\n" after it may outgrow out when the literal left
// fewer than three bytes of its capacity (libc++ rounds a string's size up
// to its alignment less one: with a 29-byte head and a message of a
// multiple of 16 bytes, as here, it does at a 16-byte rounding), which
// doubles it (2n): today 2 to 4 bytes allocated per byte, peak alike (the
// printed numbers say which). Measured: the session's unmanaged bytes (this thread) of FETCH 1
// and FETCH 2 BODY.PEEK[] over messages of 1 MiB and 4 MiB, per byte of
// the difference. Fix: the literal from content.as_string_view() (part 1), and out
// reserved once for the response's size (the head, the literal, ")\r\n")
// before the literal goes in. Bound: the response is the one buffer that
// follows the message, at most 1 byte per byte plus rounding: 1.0625 per
// byte allocated and peak.
TEST(ImapMemorySurvey, B2_FullFetchCopiesTheMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    // 64 KiB and 256 KiB (close-net): past a megabyte macOS may give a block from a cache of larger ones, whose
    // usable size (what the meter counts) varies from run to run; per byte the sizes do not matter
    const size_t n1 = size_t(64) << 10, n2 = size_t(256) << 10;
    const imap::memory_backend mail = mss_mail();
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n1))));
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n2))));
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    const tracked_ptr<d::ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<d::ServerImpl> impl = make_tracked<d::ServerImpl>();
    async::executor ex;
    tracked_ptr<d::Session> session = mss_session(impl, cfg, server_end);
    auto serving = ex.spawn(mss_serve(session));
    auto setup = async::spawn(mss_converse(client_end, {{"", "* OK"},
                                                         {"t1 LOGIN alice secret\r\n", "t1 "},
                                                         {"t2 SELECT INBOX\r\n", "t2 "},
                                                         {"w1 FETCH 1 BODY.PEEK[]<0.16>\r\n", "w1 "}}));
    ex.run_until(setup);
    mss_drain(ex);
    auto whole = [&](const std::string& tag, int seq) {
        auto t = async::spawn(mss_converse(client_end, {{tag + " FETCH " + std::to_string(seq) + " BODY.PEEK[]\r\n", tag + " "}}));
        memory_meter m;
        ex.run_until(t);
        mss_drain(ex);
        m.stop();
        EXPECT_TRUE(t.result().ok && t.result().tail_has(0, tag + " OK")) << t.result().tail(0);
        return m.unmanaged();
    };
    const memory_meter::amounts a1 = whole("f1", 1);
    const memory_meter::amounts a2 = whole("f2", 2);
    auto bye = async::spawn(mss_converse(client_end, {{"z LOGOUT\r\n", "z "}}));
    ex.run_until(bye);
    (void)client_end.close();
    ex.run_until(serving);
    ASSERT_TRUE(setup.result().ok);
    const double allocated_per_unit = (double(a2.allocated_bytes) - double(a1.allocated_bytes)) / double(n2 - n1);
    const double peak_per_unit = (double(a2.peak_bytes) - double(a1.peak_bytes)) / double(n2 - n1);
    std::printf("memory-survey B2: case=whole input=%zu,%zu allocated=%zu,%zu peak=%zu,%zu allocated_per_unit=%.3f peak_per_unit=%.3f\n", n1, n2, a1.allocated_bytes,
                a2.allocated_bytes, a1.peak_bytes, a2.peak_bytes, allocated_per_unit, peak_per_unit);
    // the response's one buffer: what the allocator makes of a block of its size, and 1/16 for the literal's room
    const double floor = mss_allocator_per_unit(n1 + 64, n2 + 64);
    EXPECT_LE(allocated_per_unit, floor + 0.0625) << "the allocator's own " << floor;
    EXPECT_LE(peak_per_unit, floor + 0.0625) << "the allocator's own " << floor;
}

// memory survey B13: measured 8.0 B allocated, 6.3 B peak per byte of an untagged response with 4 commands in flight on 675b0e0e2; fixed by close-net
// The client hands an untagged response to every command in flight: with
// more than one waiting, each gets its own copy (take():
// p->result.untagged.push_back(buf)), and buf keeps the original. Four
// NOOPs in flight and one FETCH response with an n-byte literal: the read
// (Reader::read_exact grows buf by doubling: n + n/2 + ... < 2n
// allocated, n/2 + n held at the last step) and four copies (4n), held
// together until the commands end: about 6 bytes allocated and 5 held per
// byte. Measured: this thread's unmanaged bytes (the four commands run on
// the test's executor) for a literal of 1 MiB and of 4 MiB, per byte of the
// difference. Fix (part 1): one immutable buffer shared by the commands in
// flight. Bound (close-net): the response is read one of two ways, as the
// bytes happen to be there: straight into the reading command's buffer
// (its growth by doubling: under 2n allocated, 1.5n held), or gathered in
// the connection's reader (its buffer doubling to C < 2n, under 2C
// allocated) and copied out once (n), the buffer and the copy held
// together (C + n < 3n); the shared buffer is then that one, moved. So at
// most 5 bytes allocated and 3 held per byte, whatever the commands in
// flight (four copies, one per command, were 8 and 6.3; measured now 2.3
// and 1.8 one way, 4.0 and 3.0 the other); 1/4 more held for the rounding
// of a buffer to the allocator's blocks. Since DESIGN 666 the shared
// response is a managed string, one copy of the bytes, and the reading
// command's buffer is let go after it: the plain bound stays, and with the
// managed memory (counted in Debug) one byte more of each, 6 and 4.25.
TEST(ImapMemorySurvey, B13_UntaggedResponseCopiedToEveryCommand) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    // 64 KiB and 256 KiB (close-net): past a megabyte macOS may give a block from a cache of larger ones, whose
    // usable size (what the meter counts) varies from run to run; per byte the sizes do not matter
    const size_t n1 = size_t(64) << 10, n2 = size_t(256) << 10;
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    // each fourth NOOP answered by the FETCH of the round's size, then the four
    MssAnswer answer = [tags = std::vector<std::string>(), round = size_t(0), sizes = std::vector<size_t>{n1, n2}](const std::string& tag,
                                                                                                                const std::string& text) mutable -> std::string {
        if (text.rfind("NOOP", 0) != 0) {
            return tag + " OK done\r\n";
        }
        tags.push_back(tag);
        if (tags.size() < 4) {
            return std::string();
        }
        const std::string body = mss_mail_text(sizes[std::min(round, sizes.size() - 1)]);
        ++round;
        std::string r = "* 1 FETCH (UID 1 BODY[] {" + std::to_string(body.size()) + "}\r\n" + body + ")\r\n";
        for (const auto& t : tags) {
            r += t + " OK NOOP done\r\n";
        }
        tags.clear();
        return r;
    };
    auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
    async::executor ex;
    auto c = ex.run(imap::client::async_connect(client_end, mss_client_options()));
    ASSERT_TRUE(c) << text(c.error().message());
    const imap::client& cl = *c;
    auto run_round = [&]() {
        memory_meter m;
        auto t1 = ex.spawn(cl.async_noop());
        auto t2 = ex.spawn(cl.async_noop());
        auto t3 = ex.spawn(cl.async_noop());
        auto t4 = ex.spawn(cl.async_noop());
        ex.run_until(t1);
        ex.run_until(t2);
        ex.run_until(t3);
        ex.run_until(t4);
        m.stop();
        EXPECT_TRUE(t1.result() && t2.result() && t3.result() && t4.result());
        return std::make_pair(m.unmanaged(), m.total());
    };
    const auto [a1, all1] = run_round();
    const auto [a2, all2] = run_round();
    (void)cl.close();
    (void)client_end.close();
    peer.wait();
    const double allocated_per_unit = (double(a2.allocated_bytes) - double(a1.allocated_bytes)) / double(n2 - n1);
    const double peak_per_unit = (double(a2.peak_bytes) - double(a1.peak_bytes)) / double(n2 - n1);
    std::printf("memory-survey B13: case=fan-out input=%zu,%zu commands=4 allocated=%zu,%zu peak=%zu,%zu allocated_per_unit=%.3f peak_per_unit=%.3f\n", n1, n2,
                a1.allocated_bytes, a2.allocated_bytes, a1.peak_bytes, a2.peak_bytes, allocated_per_unit, peak_per_unit);
    EXPECT_LE(allocated_per_unit, 5.0);
    EXPECT_LE(peak_per_unit, 3.25);
    if (memory_meter::managed_counted) {
        // the shared response a managed string (DESIGN 666), copied once out
        // of the reading command's buffer, which is then let go: one byte
        // more allocated and held per byte than the plain part above, never
        // one per command (four commands here), whichever way it was read
        const double all_allocated = (double(all2.allocated_bytes) - double(all1.allocated_bytes)) / double(n2 - n1);
        const double all_peak = (double(all2.peak_bytes) - double(all1.peak_bytes)) / double(n2 - n1);
        std::printf("memory-survey B13: case=fan-out-total allocated_per_unit=%.3f peak_per_unit=%.3f\n", all_allocated, all_peak);
        EXPECT_LE(all_allocated, 6.0);
        EXPECT_LE(all_peak, 4.25);
    }
}

// memory survey B13: measured 130 KB peak per 64 KiB message of a FETCH on 675b0e0e2; fixed by close-net
// A FETCH's raw responses are kept in the command's Done (untagged, one
// std::string each) until the tagged OK, and parsed only then: k messages
// of 64 KiB hold k raw responses (about 64 KiB of unmanaged memory each)
// besides the parsed messages. Measured: this thread's unmanaged peak (the
// client runs on the test's executor; the parsed messages are managed and
// not in it) for UID FETCH 1:16 and 1:64 of 64 KiB messages, per message
// of the difference. Fix: each FETCH response parsed as it is read and its
// raw bytes let go (part 1 says "parse each raw response and drop it at
// once"; done after the tagged OK that does not lower the peak, since
// every raw response is held when the parsing starts: the parse must move
// into the reading). Bound: then one response buffer, reused, whatever k:
// the unmanaged peak per message only what bookkeeping a message may need
// (an index entry), at most 4 KiB per message against about 64 KiB today.
TEST(ImapMemorySurvey, B13_FetchHoldsEveryRawResponse) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t body = size_t(64) << 10;
    const size_t k1 = 16, k2 = 64;
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    MssAnswer answer = [body, k2](const std::string& tag, const std::string& text) -> std::string {
        if (text.rfind("SELECT", 0) == 0) {
            return mss_select_answer(tag, uint32_t(k2), uint32_t(k2 + 1));
        }
        if (text.rfind("UID FETCH 1:", 0) == 0) {
            size_t k = 0;
            for (size_t i = 12; i < text.size() && text[i] >= '0' && text[i] <= '9'; ++i) {
                k = k * 10 + size_t(text[i] - '0');
            }
            const std::string message = mss_mail_text(body);
            std::string r;
            for (size_t i = 1; i <= k; ++i) {
                r += "* " + std::to_string(i) + " FETCH (UID " + std::to_string(i) + " BODY[] {" + std::to_string(message.size()) + "}\r\n" + message + ")\r\n";
            }
            return r + tag + " OK FETCH done\r\n";
        }
        return tag + " OK done\r\n";
    };
    auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
    async::executor ex;
    auto c = ex.run(imap::client::async_connect(client_end, mss_client_options()));
    ASSERT_TRUE(c) << text(c.error().message());
    const imap::client& cl = *c;
    auto s = ex.run(cl.async_select(string("INBOX")));
    ASSERT_TRUE(s) << text(s.error().message());
    imap::fetch_options f;
    f.flags = false;
    f.sections.push_back(string(""));
    auto fetch = [&](size_t k) {
        memory_meter m;
        auto got = ex.run(cl.async_fetch(imap::sequence_set(1, uint32_t(k)), f));
        m.stop();
        EXPECT_TRUE(got) << text(got.error().message());
        if (got) {
            EXPECT_EQ(got->size(), k);
            if (!got->empty()) {
                EXPECT_EQ(got->front().text().size(), body);
            }
        }
        return m.unmanaged();
    };
    const memory_meter::amounts a1 = fetch(k1);
    const memory_meter::amounts a2 = fetch(k2);
    (void)cl.close();
    (void)client_end.close();
    peer.wait();
    const double peak_per_message = (double(a2.peak_bytes) - double(a1.peak_bytes)) / double(k2 - k1);
    std::printf("memory-survey B13: case=fetch input=%zu,%zu message_bytes=%zu peak=%zu,%zu allocated=%zu,%zu peak_per_message=%.1f\n", k1, k2, body, a1.peak_bytes,
                a2.peak_bytes, a1.allocated_bytes, a2.allocated_bytes, peak_per_message);
    EXPECT_LE(peak_per_message, 4096.0);
}

// memory survey B14: measured 2.0 B allocated and peak per APPEND byte on 675b0e0e2; fixed by close-net
// APPEND: the command's text (Command::text) takes the message (n); run()
// then copies it again before writing (`part = cmd.text.substr(...)`, n);
// and end()'s CRLF may outgrow a text the literal filled to its capacity
// (libc++'s 16-byte rounding; whether it does depends on the length of the
// tag and the mailbox), doubling it (2n): today 2 or 4 bytes allocated per
// byte. Measured: this thread's unmanaged allocations (the client runs on
// the test's executor; the message is a managed string made before) for
// APPEND of 1 MiB and of 4 MiB to a scripted server, per byte of the
// difference. Fix (part 1): write views of cmd.text (no `part`); with it,
// the text reserved once for the command's whole size (head, literal,
// CRLF). Bound: the text is then the one copy of the message the client
// makes, 1 byte per byte plus rounding: 1.0625.
TEST(ImapMemorySurvey, B14_AppendCopiesTheCommand) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    // 64 KiB and 256 KiB (close-net): past a megabyte macOS may give a block from a cache of larger ones, whose
    // usable size (what the meter counts) varies from run to run; per byte the sizes do not matter
    const size_t n1 = size_t(64) << 10, n2 = size_t(256) << 10;
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    MssAnswer answer = [](const std::string& tag, const std::string& text) -> std::string {
        if (text.rfind("APPEND", 0) == 0) {
            return tag + " OK [APPENDUID 7 1] APPEND done\r\n";
        }
        return tag + " OK done\r\n";
    };
    auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
    async::executor ex;
    auto c = ex.run(imap::client::async_connect(client_end, mss_client_options()));
    ASSERT_TRUE(c) << text(c.error().message());
    const imap::client& cl = *c;
    auto append = [&](size_t n) {
        const sgcl::string message(mss_mail_text(n));
        memory_meter m;
        auto got = ex.run(cl.async_append(string("INBOX"), message));
        m.stop();
        EXPECT_TRUE(got) << text(got.error().message());
        return m.unmanaged();
    };
    const memory_meter::amounts a1 = append(n1);
    const memory_meter::amounts a2 = append(n2);
    (void)cl.close();
    (void)client_end.close();
    peer.wait();
    const double allocated_per_unit = (double(a2.allocated_bytes) - double(a1.allocated_bytes)) / double(n2 - n1);
    const double peak_per_unit = (double(a2.peak_bytes) - double(a1.peak_bytes)) / double(n2 - n1);
    std::printf("memory-survey B14: input=%zu,%zu allocated=%zu,%zu peak=%zu,%zu allocated_per_unit=%.3f peak_per_unit=%.3f\n", n1, n2, a1.allocated_bytes,
                a2.allocated_bytes, a1.peak_bytes, a2.peak_bytes, allocated_per_unit, peak_per_unit);
    const double floor = mss_allocator_per_unit(n1 + 64, n2 + 64);   // the command's one buffer, as the allocator makes it
    EXPECT_LE(allocated_per_unit, floor + 0.0625) << "the allocator's own " << floor;
}

// memory survey B15: measured 40 B -> 4,194,304 UIDs, 16.9 MB managed on 675b0e0e2; fixed by close-net
// A search's ESEARCH ALL is expanded into UIDs up to mailbox_bound: the
// mailbox's UIDNEXT - 1 plus EXISTS, never past max_literal_bytes / 4. A
// server that announced UIDNEXT 4294967295 at SELECT (with 5 messages)
// passes the first, and "ALL 1:N" of some 30 bytes becomes N UIDs of 4
// bytes up to the ceiling (part 1: 40 bytes -> 256 MiB at the default
// 256 MiB max_literal_bytes; here max_literal_bytes = 16 MiB, so the
// ceiling is 4 Mi UIDs, 16 MiB). Measured: the result's size, and in Debug
// the managed bytes this thread allocated for the search (the client runs
// on the test's executor; the result is a managed vector). Bound: a UID
// SEARCH names messages of the mailbox (RFC 9051 §6.4.4), and the client
// knew 5 (EXISTS) before the command; this response raised no EXISTS. So
// the fixed client refuses the answer as malformed or returns at most 5
// UIDs, and allocates no more than a command's own frames and buffers
// (a few KiB; 64 KiB allowed), against 4 Mi UIDs and 16 MiB today. A
// bound by UIDNEXT, which the server sends too, is no bound; a server can
// raise EXISTS in the same response as well, which only an option
// (max_search_results) bounds: not covered here.
TEST(ImapMemorySurvey, B15_EsearchAllExpandsPastTheMailbox) {
    const uint32_t ceiling = uint32_t((size_t(16) << 20) / 4);
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    const std::string all = "1:" + std::to_string(ceiling);
    MssAnswer answer = [all](const std::string& tag, const std::string& text) -> std::string {
        if (text.rfind("SELECT", 0) == 0) {
            return mss_select_answer(tag, 5, 4294967295u);
        }
        if (text.rfind("UID SEARCH", 0) == 0) {
            return "* ESEARCH (TAG \"" + tag + "\") UID ALL " + all + "\r\n" + tag + " OK SEARCH done\r\n";
        }
        return tag + " OK done\r\n";
    };
    auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
    async::executor ex;
    imap::client::options o = mss_client_options();
    o.max_literal_bytes = size_t(16) << 20;
    auto c = ex.run(imap::client::async_connect(client_end, o));
    ASSERT_TRUE(c) << text(c.error().message());
    const imap::client& cl = *c;
    auto s = ex.run(cl.async_select(string("INBOX")));
    ASSERT_TRUE(s) << text(s.error().message());
    memory_meter m;
    auto found = ex.run(cl.async_search(string("ALL")));
    m.stop();
    const size_t count = found ? found->size() : 0;
    const size_t response = std::string("* ESEARCH (TAG \"A0\") UID ALL ").size() + all.size() + 2;
    std::printf("memory-survey B15: input=%zu result=%zu managed_allocated=%zu unmanaged_peak=%zu refused=%d\n", response, count, m.managed().allocated_bytes,
                m.unmanaged().peak_bytes, int(!found));
    (void)cl.close();
    (void)client_end.close();
    peer.wait();
    EXPECT_LE(count, size_t(5));
    if (memory_meter::managed_counted) {
        EXPECT_LE(m.managed().allocated_bytes, size_t(64) << 10);
    }
}

// memory survey B16: measured 16 KB kept per folder opened on 675b0e0e2; fixed by close-net
// maildir_backend kept a folder's index (MdFolder: each message's base
// name, flags, size, the sizes counted from files) in `folders` from its
// first open to a DELETE or RENAME of it: a long-running server kept the
// index of every mailbox any user ever opened (part 1: 10 000 users x
// 50 000 messages, 50-75 GiB until a restart). Measured: the unmanaged
// bytes this thread holds (the backend is called here directly, as a
// session's SELECT calls open()) after opening n1 and n2 folders of 50
// messages each, every result let go, per folder of the difference. The
// fix (DESIGN 564 pt 3): an LRU of MdFolderCache (64) folders nobody holds.
// n1 = 64 fills it; the n2 - n1 = 32 folders opened after it each drop the
// least recently used, so the difference is 0 a folder; 1 KiB per folder
// allowed for the allocator's noise, against about 50 x 250 B = 12 KiB
// before the fix.
TEST(ImapMemorySurvey, B16_MaildirKeepsEveryFolderOpened) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n1 = d::MdFolderCache, n2 = d::MdFolderCache + 32, messages = 50;
    const std::string dir = scratch_dir("memory-survey-b16");
    {
        imap::maildir_backend md{sgcl::string(dir)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        const std::string content = "Subject: m\r\nFrom: <a@b.test>\r\n\r\nhello\r\n";
        for (size_t i = 0; i < n2; ++i) {
            const sgcl::string name("F" + std::to_string(i));
            ASSERT_TRUE(md.create("alice", name, sgcl::string()));
            const std::string folder(md.path("alice", name).as_string_view());
            for (size_t j = 0; j < messages; ++j) {
                std::ofstream f(folder + "/new/1760000000.M" + std::to_string(j) + "P" + std::to_string(i) + ".memory-survey.test", std::ios::binary);
                f << content;
            }
        }
        auto open = [&](size_t i) {
            auto r = md.open("alice", sgcl::string("F" + std::to_string(i)));
            ASSERT_TRUE(r) << text(r.error().message());
            EXPECT_EQ(r->messages.size(), messages);
        };
        const int64_t before = mss_live();
        for (size_t i = 0; i < n1; ++i) {
            open(i);
        }
        const int64_t held1 = mss_live() - before;
        for (size_t i = n1; i < n2; ++i) {
            open(i);
        }
        const int64_t held2 = mss_live() - before;
        const double per_folder = double(held2 - held1) / double(n2 - n1);
        std::printf("memory-survey B16: input=%zu,%zu messages_per_folder=%zu retained=%lld,%lld retained_per_folder=%.1f\n", n1, n2, messages, (long long)held1,
                    (long long)held2, per_folder);
        EXPECT_LE(per_folder, 1024.0);
    }
    std::filesystem::remove_all(dir);
}

// A folder dropped from the cache (B16) is read again from its files at its
// next open: its UIDVALIDITY, UIDNEXT, HIGHESTMODSEQ, each message's UID,
// flags and mod-sequence as they were, and a message appended after takes
// the next UID, never one given before
TEST(ImapMemorySurvey, B16_AFolderDroppedFromTheCacheIsTheSameAfter) {
    const std::string dir = scratch_dir("memory-survey-b16-again");
    {
        imap::maildir_backend md{sgcl::string(dir)};
        ASSERT_TRUE(md.add_user("alice", "secret"));
        ASSERT_TRUE(md.create("alice", sgcl::string("Kept"), sgcl::string()));
        const sgcl::string message("Subject: m\r\nFrom: <a@b.test>\r\n\r\nhello\r\n");
        ASSERT_TRUE(md.append("alice", sgcl::string("Kept"), message));
        ASSERT_TRUE(md.append("alice", sgcl::string("Kept"), message));
        ASSERT_TRUE(md.store("alice", sgcl::string("Kept"), {imap::flag_update{2, {sgcl::string("\\Seen")}}}));
        auto before = md.open("alice", sgcl::string("Kept"));
        ASSERT_TRUE(before) << text(before.error().message());
        for (size_t i = 0; i < d::MdFolderCache + 8; ++i) {   // the cache filled past it: "Kept" the least recently used
            const sgcl::string name("Other" + std::to_string(i));
            ASSERT_TRUE(md.create("alice", name, sgcl::string()));
            ASSERT_TRUE(md.open("alice", name));
        }
        auto after = md.open("alice", sgcl::string("Kept"));
        ASSERT_TRUE(after) << text(after.error().message());
        EXPECT_EQ(after->uid_validity, before->uid_validity);
        EXPECT_EQ(after->uid_next, before->uid_next);
        EXPECT_EQ(after->highest_modseq, before->highest_modseq);
        ASSERT_EQ(after->messages.size(), before->messages.size());
        for (size_t i = 0; i < after->messages.size(); ++i) {
            EXPECT_EQ(after->messages[i].uid, before->messages[i].uid);
            EXPECT_EQ(after->messages[i].modseq, before->messages[i].modseq);
            EXPECT_EQ(after->messages[i].flags, before->messages[i].flags);
        }
        auto third = md.append("alice", sgcl::string("Kept"), message);
        ASSERT_TRUE(third);
        EXPECT_EQ(third->uid, before->uid_next);
    }
    std::filesystem::remove_all(dir);
}

// B15's bounds at their edges: a mailbox of EXISTS 5 and UIDNEXT 100 (the
// five messages have UIDs below 100; only a message come since has one at
// or past it, and those may skip, RFC 9051 §2.3.1.1). An ESEARCH ALL of 5
// UIDs below 100 is the answer; one of 6 is more than the mailbox holds,
// and a UID of 100 or 105 with nothing come one it has not given: each a
// malformed response, refused before anything is expanded; an EXISTS in
// the same answer (two come) raises the count and takes two UIDs past
// UIDNEXT however far (4000), not three (fix-imap-m M4: the old ceiling,
// UIDNEXT - 1 + EXISTS, took 100 and 104 without an arrival and refused
// 4000)
TEST(ImapMemorySurvey, B15_EsearchAllWithinTheMailboxIsTheAnswer) {
    struct Case {
        std::string all;
        std::string before;   // untagged before the ESEARCH (an EXISTS)
        size_t want;          // UIDs; SIZE_MAX: refused
    };
    const std::vector<Case> cases = {
        {"1:5", "", 5},
        {"2,4,97,98,99", "", 5},
        {"1:6", "", SIZE_MAX},
        {"1:4,100", "", SIZE_MAX},
        {"1:4,105", "", SIZE_MAX},
        {"1:7", "* 7 EXISTS\r\n", 7},
        {"1:8", "* 7 EXISTS\r\n", SIZE_MAX},
        {"1:5,100,4000", "* 7 EXISTS\r\n", 7},
        {"1:4,100:102", "* 7 EXISTS\r\n", SIZE_MAX},
    };
    for (const auto& k : cases) {
        SCOPED_TRACE(k.all);
        auto [client_pipe, server_pipe] = net::connection::in_memory();
        net::connection client_end = client_pipe;
        net::connection server_end = server_pipe;
        client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
        server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
        MssAnswer answer = [k](const std::string& tag, const std::string& text) -> std::string {
            if (text.rfind("SELECT", 0) == 0) {
                return mss_select_answer(tag, 5, 100);
            }
            if (text.rfind("UID SEARCH", 0) == 0) {
                return k.before + "* ESEARCH (TAG \"" + tag + "\") UID ALL " + k.all + "\r\n" + tag + " OK SEARCH done\r\n";
            }
            return tag + " OK done\r\n";
        };
        auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
        async::executor ex;
        auto c = ex.run(imap::client::async_connect(client_end, mss_client_options()));
        ASSERT_TRUE(c) << text(c.error().message());
        const imap::client& cl = *c;
        ASSERT_TRUE(ex.run(cl.async_select(string("INBOX"))));
        auto found = ex.run(cl.async_search(string("ALL")));
        if (k.want == SIZE_MAX) {
            ASSERT_FALSE(found);
            EXPECT_EQ(found.error().code(), imap::errc::malformed_response);
        } else {
            ASSERT_TRUE(found) << text(found.error().message());
            EXPECT_EQ(found->size(), k.want);
        }
        (void)cl.close();
        (void)client_end.close();
        peer.wait();
    }
}

// reg-netcodec N2 (directive audit 2026-10-14): a FETCH reserved its list of
// messages at the first one by the mailbox's count as the server announced
// it (EXISTS, capped at max_literal_bytes / 4 only: 64 Mi messages at the
// default 256 MiB, gigabytes of managed memory for one short response). The
// count is trusted only as far as the messages that arrived (IngressReserve):
// the first reservation is 1 024 messages (FetchReserveFirst in
// src/net/imap/client.cpp), each next one doubles. Here the server announces
// 2^31 messages, the request names 1:2^31, three arrive; max_literal_bytes =
// 1 MiB puts the old reservation at 256 Ki messages (the ceiling), so the
// old code fails the capacity check below, the fixed one keeps about 1 024. In
// Debug the managed bytes the command allocated are checked too: 1 024
// messages' slots plus a command's frames and buffers (256 KiB allowed),
// against 256 Ki messages' slots before.
TEST(ImapMemorySurvey, N2_FetchReservesByMessagesThatArrived) {
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    server_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(60));
    MssAnswer answer = [](const std::string& tag, const std::string& text) -> std::string {
        if (text.rfind("SELECT", 0) == 0) {
            return mss_select_answer(tag, 2147483648u, 2147483649u);
        }
        if (text.rfind("UID FETCH", 0) == 0) {
            return "* 1 FETCH (UID 1 FLAGS (\\Seen))\r\n* 2 FETCH (UID 2 FLAGS ())\r\n* 3 FETCH (UID 3 FLAGS ())\r\n" + tag + " OK FETCH done\r\n";
        }
        return tag + " OK done\r\n";
    };
    auto peer = async::spawn(mss_imap_peer(server_end, MssGreeting, std::move(answer)));
    async::executor ex;
    imap::client::options o = mss_client_options();
    o.max_literal_bytes = size_t(1) << 20;
    auto c = ex.run(imap::client::async_connect(client_end, o));
    ASSERT_TRUE(c) << text(c.error().message());
    const imap::client& cl = *c;
    ASSERT_TRUE(ex.run(cl.async_select(string("INBOX"))));
    memory_meter m;
    auto got = ex.run(cl.async_fetch(imap::sequence_set(1, 2147483648u)));
    m.stop();
    (void)cl.close();
    (void)client_end.close();
    peer.wait();
    ASSERT_TRUE(got) << text(got.error().message());
    std::printf("memory-survey N2: announced=2147483648 arrived=%zu capacity=%zu managed_allocated=%zu\n", got->size(), got->capacity(),
                m.managed().allocated_bytes);
    ASSERT_EQ(got->size(), 3u);
    EXPECT_EQ((*got)[0].uid, 1u);
    EXPECT_EQ((*got)[2].uid, 3u);
    // reserve(1024) rounds up to the managed buffer's size class (1060 measured, sizeof(message) apart): below 2 048, the
    // next doubling, against 262 144 (the ceiling) before
    EXPECT_LT(got->capacity(), size_t(2048));
    if (memory_meter::managed_counted) {
        EXPECT_LE(m.managed().allocated_bytes, 1024 * sizeof(imap::message) + (size_t(256) << 10));
    }
}

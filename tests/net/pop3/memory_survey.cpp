//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicion of part 1 in
// net::pop3's server (B5), shown on today's code by tests whose assertions
// are the bounds the repaired code must meet (disabled until the repair):
// RETR builds the whole message, byte-stuffed, in the session's output
// buffer, which is cleared after the write and never shrunk. The server's
// session (detail::pop3_serve_connection, as the server runs it) runs on
// the test's thread, on an executor (async::executor: a task there is
// resumed only by the thread that runs it), so that memory_meter, which
// counts the calling thread alone, sees its allocations; the client at the
// other end of the pipe in memory runs on the pool, where nothing is
// counted. The maildrop is a memory_backend, whose read gives its own
// managed string: the session's own buffers are the only unmanaged memory
// a RETR takes.
#include <tests/net/pop3/helpers.h>
#include <src/net/pop3/detail/wire.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/pop3/detail/session.h>
#include <src/net/pop3/server_state.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace sgcl;
using namespace pop3_test;
namespace imap = sgcl::net::imap;

namespace {
    namespace p3d = sgcl::net::pop3::detail;

    // The bytes of unmanaged memory the calling thread holds now (its
    // operator new less its delete since its first meter): a difference of
    // two readings is what the thread's work in between kept
    int64_t mss_live() {
        return memory_meter_detail::start_thread().live;
    }

    // Exactly n bytes of a message (n >= 64): a short header, lines of 78
    // characters, a last line that makes up the size; no line starts with
    // a dot, every line ends with CRLF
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

    // One step of a client of a line protocol: what it writes, and the
    // reply it waits for: whole at the end of the first line that starts
    // with `until` ("" the first line; a line `until` ends itself when it
    // ends with CRLF)
    struct MssStep {
        std::string send;
        std::string until;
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

    tracked_ptr<p3d::Pop3ServerSettings> mss_settings(const imap::memory_backend& mail) {
        tracked_ptr<p3d::Pop3ServerSettings> cfg = make_tracked<p3d::Pop3ServerSettings>(imap::backend(mail));
        cfg->idle_timeout = std::chrono::seconds(30);   // a net (RULES, tests under load), not a measure
        cfg->greeting = string("memory survey");
        cfg->hostname = string("pop.test");
        cfg->on_error = [](const string&) {};
        return cfg;
    }

    // The greeting, USER, PASS (each a line "+OK ...")
    std::vector<MssStep> mss_login() {
        return {{"", ""}, {"USER alice\r\n", ""}, {"PASS secret\r\n", ""}};
    }

    // A RETR's reply: its status line, the message, the line of one dot
    MssStep mss_retr(int number) {
        return {"RETR " + std::to_string(number) + "\r\n", ".\r\n"};
    }
}

// memory survey B5: measured 17.6-17.8 MB held after RETR of an 8 MiB message on 675b0e0e2; fixed by fix-mem-pb: 265 KB held (Release)
// RETR puts the whole message, byte-stuffed, into the session's out
// (pop3_put_multiline reserves n + n/64 + 5), and the session's loop
// clears out after the write without shrinking it: the session keeps the
// largest message's capacity until it ends (part 1: 1 000 sessions after a
// 50 MiB RETR each hold 50 GiB until their timeout). Measured: the
// unmanaged bytes this thread holds (the session runs on the test's
// executor) after RETR of an 8 MiB message and 10 NOOPs, against before the
// session. Fix (part 1): let go of out after the write when its capacity is
// past 1 MiB, as imap's flush() does (or the streamed RETR of the next
// test, which never grows it). Bound: out keeps at most 1 MiB, and the rest
// of an idle session is its wire's buffer (the client's short commands)
// and its list of one message: at most 2 MiB held, against about
// 8.1 MiB today.
TEST(Pop3MemorySurvey, B5_RetrBufferKeepsTheLargestMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n = size_t(8) << 20;
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n))));
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(30));
    const tracked_ptr<p3d::Pop3ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<p3d::Pop3ServerImpl> impl = make_tracked<p3d::Pop3ServerImpl>();
    impl->running.add();
    async::executor ex;
    std::vector<MssStep> noops;
    for (int i = 0; i < 10; ++i) {
        noops.push_back({"NOOP\r\n", ""});
    }
    const int64_t before = mss_live();
    auto serving = ex.spawn(p3d::pop3_serve_connection(impl, cfg, server_end, false));
    auto login = async::spawn(mss_converse(client_end, mss_login()));
    ex.run_until(login);
    auto retr = async::spawn(mss_converse(client_end, {mss_retr(1)}));
    ex.run_until(retr);
    auto quiet = async::spawn(mss_converse(client_end, std::move(noops)));
    ex.run_until(quiet);
    mss_drain(ex);
    const int64_t held = mss_live() - before;
    const size_t got = retr.result().sizes.empty() ? 0 : retr.result().sizes[0];
    std::printf("memory-survey B5: case=retention input=%zu reply=%zu retained=%lld\n", n, got, (long long)held);
    auto quit = async::spawn(mss_converse(client_end, {{"QUIT\r\n", ""}}));
    ex.run_until(quit);
    (void)client_end.close();
    ex.run_until(serving);
    ASSERT_TRUE(login.result().ok && login.result().tail_has(2, "+OK")) << login.result().tail(0) << login.result().tail(1) << login.result().tail(2);
    EXPECT_TRUE(retr.result().ok);
    EXPECT_GE(got, n);
    EXPECT_TRUE(quiet.result().ok);
    EXPECT_LE(held, int64_t(2) << 20);
}

// memory survey B5: measured 2.3 B peak per message byte (the whole RETR in out) on 675b0e0e2; fixed by fix-mem-pb: the peaks at 1 and 4 MiB differ by 48 B (Release)
// The same RETR at two sizes: today the reply is made whole in out before
// any of it is written, so the session's peak follows the message, about
// 1.016 bytes per byte (the reserve of n + n/64 + 5; the message itself is
// the backend's managed string, not in this count). Measured: this
// thread's unmanaged peak (the session runs on the test's executor) for
// RETR of 1 MiB and of 4 MiB messages. Fix (part 1's better one): the
// stuffed message written in blocks of about 64 KiB as it is made, never
// whole in out. Bound: a streamed reply holds one block whatever the
// message's size, so the peaks at the two sizes differ by at most one
// block, 64 KiB, against about 3.05 MiB today.
TEST(Pop3MemorySurvey, B5_RetrHoldsTheWholeMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n1 = size_t(1) << 20, n2 = size_t(4) << 20;
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n1))));
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(mss_mail_text(n2))));
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(30));
    const tracked_ptr<p3d::Pop3ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<p3d::Pop3ServerImpl> impl = make_tracked<p3d::Pop3ServerImpl>();
    impl->running.add();
    async::executor ex;
    auto serving = ex.spawn(p3d::pop3_serve_connection(impl, cfg, server_end, false));
    auto login = async::spawn(mss_converse(client_end, mss_login()));
    ex.run_until(login);
    mss_drain(ex);
    auto retr = [&](int number) {
        auto t = async::spawn(mss_converse(client_end, {mss_retr(number)}));
        memory_meter m;
        ex.run_until(t);
        mss_drain(ex);
        m.stop();
        EXPECT_TRUE(t.result().ok && t.result().tail_has(0, "\r\n.\r\n")) << t.result().tail(0);
        return m.unmanaged();
    };
    const memory_meter::amounts a1 = retr(1);
    const memory_meter::amounts a2 = retr(2);
    auto quit = async::spawn(mss_converse(client_end, {{"QUIT\r\n", ""}}));
    ex.run_until(quit);
    (void)client_end.close();
    ex.run_until(serving);
    ASSERT_TRUE(login.result().ok && login.result().tail_has(2, "+OK")) << login.result().tail(2);
    const int64_t grew = int64_t(a2.peak_bytes) - int64_t(a1.peak_bytes);
    std::printf("memory-survey B5: case=peak input=%zu,%zu peak=%zu,%zu allocated=%zu,%zu peak_difference=%lld peak_per_unit=%.3f\n", n1, n2, a1.peak_bytes,
                a2.peak_bytes, a1.allocated_bytes, a2.allocated_bytes, (long long)grew, double(grew) / double(n2 - n1));
    EXPECT_LE(grew, int64_t(64) << 10);
}

// The RETR written in parts (B5's fix) is the whole reply, and a command
// sent behind it in the same write is answered after the body's last part,
// never inside it. The message: lines with a leading dot (doubled on the
// wire), a line longer than a part (300 KiB), and no line break at its end
// (one added); the reply expected is the status line
// and pop3_put_multiline's bytes for the text (RFC 1939 §3), its size and
// its last KiB compared
TEST(Pop3MemorySurvey, B5_ARetrInPartsIsAnsweredInOrder) {
    std::string text = "Subject: parts\r\n\r\n.dot\r\n";
    text += std::string(size_t(300) << 10, 'L');
    text += "\r\n..two dots\r\n";
    while (text.size() < (size_t(1) << 20)) {
        text += ".line of the body\r\n";
    }
    text += "last";
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    ASSERT_TRUE(mail.append("alice", "INBOX", sgcl::string(text)));
    auto [client_pipe, server_pipe] = net::connection::in_memory();
    net::connection client_end = client_pipe;
    net::connection server_end = server_pipe;
    client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(30));
    const tracked_ptr<p3d::Pop3ServerSettings> cfg = mss_settings(mail);
    const tracked_ptr<p3d::Pop3ServerImpl> impl = make_tracked<p3d::Pop3ServerImpl>();
    impl->running.add();
    async::executor ex;
    auto serving = ex.spawn(p3d::pop3_serve_connection(impl, cfg, server_end, false));
    auto login = async::spawn(mss_converse(client_end, mss_login()));
    ex.run_until(login);
    auto retr = async::spawn(mss_converse(client_end, {{"RETR 1\r\nNOOP\r\n", ".\r\n"}, {"", ""}}));
    ex.run_until(retr);
    auto quit = async::spawn(mss_converse(client_end, {{"QUIT\r\n", ""}}));
    ex.run_until(quit);
    (void)client_end.close();
    ex.run_until(serving);
    std::string body;
    p3d::pop3_put_multiline(body, text);
    const std::string want = "+OK " + std::to_string(text.size()) + " octets\r\n" + body;
    ASSERT_TRUE(retr.result().ok);
    ASSERT_EQ(retr.result().sizes.size(), 2u);
    EXPECT_EQ(retr.result().sizes[0], want.size());
    EXPECT_EQ(retr.result().tail(0), want.substr(want.size() - 1024));
    EXPECT_EQ(retr.result().tail(1).rfind("+OK", 0), 0u) << retr.result().tail(1);
}

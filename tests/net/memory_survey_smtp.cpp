//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): the suspicions of part 1 in
// net::smtp's server, each shown on today's code by a test whose assertion
// is the bound the repaired code must meet (disabled until the repair). The
// server's session (detail::serve_connection, as the server runs it) runs
// on the test's thread, on an executor (async::executor: a task there is
// resumed only by the thread that runs it), so that memory_meter, which
// counts the calling thread alone, sees its allocations; the client at the
// other end of the pipe in memory runs on the pool, where nothing is
// counted. B3 the accepted message copied at its hand-off to the handler
// (and twice more with the sender checks); B4 the DATA buffer kept at the
// size of the largest message.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async.h>
#include <sgcl/net.h>
#include <sgcl/net/smtp.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/smtp/server_state.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
namespace smtp = sgcl::net::smtp;

namespace {
    namespace sd = sgcl::net::smtp::detail;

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

    // One step of a client of a line protocol: what it writes (send, then
    // a message of `fill` bytes made on the client's thread, then
    // send_after), and the reply it waits for: whole at the end of the
    // first line that starts with `until` ("" the first line)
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

    // One session of the server on this thread: the transaction's head
    // (EHLO, MAIL, RCPT, DATA), a message of n bytes metered (its bytes
    // read and handed to a handler that drops it), then `noops` NOOPs, the
    // unmanaged bytes the session holds then, and QUIT
    struct MssSmtpRun {
        bool ok = false;
        memory_meter::amounts data;   // this thread's, from the message's first byte to its 250
        int64_t held = 0;             // unmanaged, after the NOOPs, against before the session
    };

    // refuse_at: max_message_bytes (0: the server's default); a message past
    // it is read to its end and refused with 552
    MssSmtpRun mss_smtp_session(size_t n, bool checks, int noops, uint64_t refuse_at = 0) {
        MssSmtpRun out;
        auto [client_pipe, server_pipe] = net::connection::in_memory();
        net::connection client_end = client_pipe;   // plain variables, which a lambda can capture
        net::connection server_end = server_pipe;
        client_end.set_deadline(sgcl::clock::now() + std::chrono::seconds(30));
        const tracked_ptr<sd::SmtpServerImpl> impl = make_tracked<sd::SmtpServerImpl>();
        impl->handler.plain = function<smtp::reply(smtp::message)>([](smtp::message) { return smtp::reply(); });
        const tracked_ptr<sd::SmtpServerSettings> cfg = make_tracked<sd::SmtpServerSettings>();
        cfg->machine.hostname = string("mx.test");
        if (refuse_at) {
            cfg->machine.max_message_bytes = refuse_at;
        }
        cfg->timeout = std::chrono::seconds(30);   // a net for a session that stalls, not a measure
        cfg->on_error = [](const string&) {};
        if (checks) {
            // no lookup made (no DNS): the copies of the path alone
            cfg->checks = smtp::sender_checks{.spf = false, .dkim = false, .dmarc = false, .arc = false, .authserv_id = string("mx.test")};
        }
        impl->running.add();
        async::executor ex;
        std::vector<MssStep> idle;
        for (int i = 0; i < noops; ++i) {
            idle.push_back({"NOOP\r\n", ""});
        }
        const int64_t before = mss_live();
        auto serving = ex.spawn(sd::serve_connection(impl, cfg, server_end, false));
        auto head = async::spawn(mss_converse(client_end, {{"", ""},
                                                            {"EHLO c.test\r\n", "250 "},
                                                            {"MAIL FROM:<a@b.test>\r\n", ""},
                                                            {"RCPT TO:<x@y.test>\r\n", ""},
                                                            {"DATA\r\n", ""}}));
        ex.run_until(head);
        mss_drain(ex);
        auto data = async::spawn(mss_converse(client_end, {{"", "", n, ".\r\n"}}));
        {
            memory_meter m;
            ex.run_until(data);
            mss_drain(ex);
            m.stop();
            out.data = m.total();
            std::printf("memory-survey B3: part=session input=%zu managed_allocated=%zu unmanaged_allocated=%zu\n", n, m.managed().allocated_bytes, m.unmanaged().allocated_bytes);
        }
        auto quiet = async::spawn(mss_converse(client_end, std::move(idle)));
        ex.run_until(quiet);
        mss_drain(ex);
        out.held = mss_live() - before;
        auto quit = async::spawn(mss_converse(client_end, {{"QUIT\r\n", ""}}));
        ex.run_until(quit);
        (void)client_end.close();
        ex.run_until(serving);
        const MssReplies& h = head.result();
        out.ok = h.ok && h.tail_has(0, "220 ") && h.tail_has(4, "354 ") && data.result().ok && data.result().tail_has(0, refuse_at ? "552 " : "250 2.0.0") && quiet.result().ok;
        EXPECT_TRUE(out.ok) << h.tail(0) << h.tail(1) << h.tail(2) << h.tail(3) << h.tail(4) << data.result().tail(0);
        return out;
    }

    // The same message through the machine alone, fed as the session's
    // reads give it (8 KiB pieces, then the end's ".\r\n"), and accepted
    // with nothing handed over: what reading the message costs
    memory_meter::amounts mss_machine_data(size_t n) {
        sd::ServerMachine m;
        m.cfg.hostname = string("mx.test");
        m.greet();
        for (const char* line : {"EHLO c.test\r\n", "MAIL FROM:<a@b.test>\r\n", "RCPT TO:<x@y.test>\r\n", "DATA\r\n"}) {
            m.feed(line);
            (void)m.step();
            m.out.clear();
        }
        const std::string text = mss_mail_text(n);
        const std::string dot = ".\r\n";
        size_t messages = 0;
        auto feed = [&](std::string_view piece) {
            m.feed(piece);
            for (;;) {
                const sd::MachineStep s = m.step();
                if (s == sd::MachineStep::message) {
                    ++messages;
                    m.message_done(smtp::reply());
                    continue;
                }
                break;
            }
            m.out.clear();
        };
        memory_meter meter;
        for (size_t at = 0; at < text.size(); at += 8192) {
            feed(std::string_view(text).substr(at, 8192));
        }
        feed(dot);
        meter.stop();
        EXPECT_EQ(messages, 1u);
        std::printf("memory-survey B3: part=machine input=%zu managed_allocated=%zu unmanaged_allocated=%zu\n", n, meter.managed().allocated_bytes, meter.unmanaged().allocated_bytes);
        return meter.total();
    }

    // The bytes the hand-off allocates per byte of message: the session's
    // DATA phase less the machine's reading of the same bytes, at two sizes
    double mss_handoff_per_unit(bool checks, size_t n1, size_t n2, const char* id) {
        const MssSmtpRun s1 = mss_smtp_session(n1, checks, 0);
        const MssSmtpRun s2 = mss_smtp_session(n2, checks, 0);
        // what the session's reading costs of its own (0.4 B a byte: the machine alone, which was the
        // baseline before close-net, does not read a connection): the same session with the message
        // refused at its first byte (max_message_bytes 1), every byte read and dropped, no data made
        const MssSmtpRun r1 = mss_smtp_session(n1, checks, 0, 1);
        const MssSmtpRun r2 = mss_smtp_session(n2, checks, 0, 1);
        const memory_meter::amounts m1 = mss_machine_data(n1);
        const memory_meter::amounts m2 = mss_machine_data(n2);
        const double h1 = double(s1.data.allocated_bytes) - double(r1.data.allocated_bytes) - double(m1.allocated_bytes);
        const double h2 = double(s2.data.allocated_bytes) - double(r2.data.allocated_bytes) - double(m2.allocated_bytes);
        const double per_unit = (h2 - h1) / double(n2 - n1);
        std::printf("memory-survey B3: case=%s input=%zu,%zu session_allocated=%zu,%zu reading_allocated=%zu,%zu machine_allocated=%zu,%zu session_peak=%zu,%zu handoff_per_unit=%.3f\n",
                    id, n1, n2, s1.data.allocated_bytes, s2.data.allocated_bytes, r1.data.allocated_bytes, r2.data.allocated_bytes, m1.allocated_bytes,
                    m2.allocated_bytes, s1.data.peak_bytes, s2.data.peak_bytes, per_unit);
        return per_unit;
    }
}

// memory survey B3: measured 1.43 B per message byte for the hand-off (Debug) on 675b0e0e2; fixed by close-net
// At a whole message, serve_connection hands the handler a message made
// by MessageAccess::make, which copies the session's buffer (the machine's
// _data, a std::string) into a new managed vector<byte> (n bytes) and
// then clears the buffer: one copy of every message, besides the buffer.
// Measured: the bytes (unmanaged and managed: Debug, where both are
// counted) this thread allocates from the message's first byte to its 250
// (the session runs on the test's executor), less what the machine alone
// allocates reading the same bytes in the same pieces (no hand-off) and
// what the session's reading costs of its own (close-net: the same session
// with the message refused at its first byte; 0.4 B a byte), for messages
// of 1 MiB and 4 MiB, per byte of the difference: today about 1.
// Fix (part 1): the message adopts the session's buffer (moved, not
// copied). Bound: then nothing of the hand-off follows the message's size;
// 0.0625 per byte absorbs the allocator's rounding of the sizes' blocks.
TEST(SmtpMemorySurvey, B3_HandOffCopiesTheMessage) {
    if (!memory_meter::managed_counted || !memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the copy is managed memory (MessageState::data): counted in Debug only";
    }
    const double per_unit = mss_handoff_per_unit(false, size_t(1) << 20, size_t(4) << 20, "plain");
    EXPECT_LE(per_unit, 0.0625);
}

// memory survey B3: measured 4.74 B per message byte with the sender checks (Debug) on 675b0e0e2; fixed by close-net
// With the sender checks on, the hand-off makes two more copies: the
// checks take the message as a new managed string (string(m.data()), n),
// and the Authentication-Results field is put in front of a new
// std::string of the whole message (with_results, n), before the copy
// into the message (n): today about 3 bytes per byte. The checks here
// make no lookup (SPF, DKIM, DMARC, ARC off), so only the copies of the
// path are measured; the measure is the one of B3 above (Debug, this
// thread, the machine's reading taken off). Fix (part 1): the checks read
// a view, the field is built in place (one buffer for field and message,
// reserved once), and the message adopts that buffer. Bound: the one
// buffer the field needs, 1 byte per byte, plus the same 0.0625.
TEST(SmtpMemorySurvey, B3_SenderChecksCopyTheMessage) {
    if (!memory_meter::managed_counted || !memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the copies are partly managed memory: counted in Debug only";
    }
    const double per_unit = mss_handoff_per_unit(true, size_t(1) << 20, size_t(4) << 20, "checks");
    EXPECT_LE(per_unit, 1.0625);
}

// memory survey B4: measured 16.8-17.7 MB held after one 8 MiB DATA on 675b0e0e2; fixed by fix-mem-pb: 143 KB held (Release)
// The machine's DATA buffer (_data) grows with the message (by doubling,
// to n and up to 2n), and after the hand-off it is cleared, never shrunk:
// the session keeps the largest message's capacity while the client stays
// (NOOP or RSET, more small transactions, until the timeout; senders are
// not authenticated: part 1, 1 000 connections x 32 MiB = 32 GiB). Measured:
// the unmanaged bytes this thread holds (the session runs on the test's
// executor) after one 8 MiB message and 20 NOOPs, against before the
// session. Fix (part 1): _end_transaction lets go of _data when its
// capacity is past 1 MiB (or the hand-off moves it out, B3). Bound: _data
// keeps at most 1 MiB, and the rest of an idle session is the input's
// buffer (compacted, at most 64 KiB plus a read of 8 KiB) and its short
// strings (out, the envelope): at most 2 MiB held, against 8 to 16 MiB
// today.
TEST(SmtpMemorySurvey, B4_DataBufferKeepsTheLargestMessage) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "this program's operator new is not the meter's";
    }
    const size_t n = size_t(8) << 20;
    const MssSmtpRun r = mss_smtp_session(n, false, 20);
    std::printf("memory-survey B4: input=%zu retained=%lld data_peak=%zu data_allocated=%zu\n", n, (long long)r.held, r.data.peak_bytes, r.data.allocated_bytes);
    EXPECT_LE(r.held, int64_t(2) << 20);
}

// B4's fix at the machine's edges: a message within BufferKeep (64 KiB)
// leaves the data buffer its room (the next message costs no allocation);
// one past it, accepted or refused as too big (552 at its end, the rest of
// its bytes not kept), leaves none
namespace {
    // The machine after one DATA of n bytes in pieces of 16 KiB, the handler's
    // answer given when the message is whole
    size_t mss_data_room_after(size_t n, uint64_t max_message) {
        sd::ServerMachine m;
        m.cfg.hostname = string("mx.test");
        m.cfg.max_message_bytes = max_message;
        m.greet();
        for (const char* line : {"EHLO c.test\r\n", "MAIL FROM:<a@b.test>\r\n", "RCPT TO:<x@y.test>\r\n", "DATA\r\n"}) {
            m.feed(line);
            (void)m.step();
            m.out.clear();
        }
        const std::string bytes = mss_mail_text(n) + ".\r\n";
        std::string replies;
        for (size_t at = 0; at < bytes.size(); at += 16384) {
            m.feed(std::string_view(bytes).substr(at, 16384));
            while (m.step() == sd::MachineStep::message) {
                m.message_done(smtp::reply());
            }
            replies += m.out;
            m.out.clear();
        }
        EXPECT_NE(replies.find(n <= max_message ? "250 " : "552 "), std::string::npos) << replies;
        return m.data_capacity();
    }
}

// (since close-net, B3: the data is read into the message's own string,
// which leaves with it; so no room stays after any message, small or large)
TEST(SmtpMemorySurvey, B4_ASmallMessageLeavesTheRoomALargeOneDoesNot) {
    EXPECT_EQ(mss_data_room_after(size_t(16) << 10, uint64_t(32) << 20), 0u) << "accepted, within 64 KiB";
    EXPECT_EQ(mss_data_room_after(size_t(1) << 20, uint64_t(32) << 20), 0u) << "accepted, past 64 KiB";
    EXPECT_EQ(mss_data_room_after(size_t(2) << 20, uint64_t(1) << 20), 0u) << "refused as too big";
}

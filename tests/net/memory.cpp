//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net: connection::in_memory, the pair of ends in memory (Go's net.Pipe): a write
// handed over whole to reads of any size, the end of the stream after a
// close or a close_write, deadlines on the manual clock, a close from
// another task ending a read and a write, lines and copies over it, the
// blocking forms from threads, a write that fails part way, the timers
// close_write and close leave, the lines read_line takes out of its block
// and the memory a line read in a task costs; read_full at its boundaries,
// the waits a task's read and write make in their own frame and every way
// they end, and the memory a round trip costs.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/memory_meter.h>
#include <sgcl/async/timeout.h>
#include <sgcl/net/net.h>
#include <src/async/timer_state.h>      // timers_instance().thread_running (white box)
#include <src/net/connection_state.h>   // MemoryConn::deadline_timer, waits (white box)
#include <src/net/detail/lent.h>        // async_lent_read_full

using namespace sgcl::net;
using namespace sgcl::async;

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace {
    using namespace std::chrono_literals;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    task<expected<size_t, io::error>> write(net::connection c, std::string s) {
        co_return co_await c.async_write(sgcl::string(s));
    }

    // Everything read in pieces of `piece` bytes
    task<std::string> read_in_pieces(net::connection c, size_t piece) {
        std::string out;
        vector<byte> buf;
        buf.resize(piece);
        for (;;) {
            auto r = co_await c.async_read(buf.as_slice());
            if (!r || *r == 0) {
                co_return out;
            }
            out.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
    }
}

TEST(NetMemory_Tests, WritesReachReadsOfAnySize) {
    for (size_t piece : {1, 2, 3, 7, 64, 100000}) {
        auto [a, b] = net::connection::in_memory();
        std::string payload;
        for (int i = 0; i < 1000; ++i) {
            payload += std::to_string(i) + ",";
        }
        auto reader = spawn(read_in_pieces(b, piece));
        auto w = spawn(write(a, payload)).wait();
        ASSERT_TRUE(w);
        EXPECT_EQ(*w, payload.size());   // returned only after the reads took it all
        a.close();
        EXPECT_EQ(reader.wait(), payload) << piece;
        EXPECT_FALSE(a.local_endpoint().is_valid());
        EXPECT_TRUE(a.path().empty());
        b.close();
    }
}

TEST(NetMemory_Tests, EndsAndErrors) {
    auto [a, b] = net::connection::in_memory();
    ASSERT_TRUE(a.close_write());
    sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
    auto end = spawn(b.async_read(buf.as_slice())).wait();   // the writer is done: the end of the stream
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
    auto w = a.write("x");
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_closed());           // this end's writing half is closed
    auto reply = spawn(read_in_pieces(a, 3));      // the other direction still open
    ASSERT_TRUE(spawn(write(b, "reply")).wait());
    b.close();
    EXPECT_EQ(reply.wait(), "reply");
    auto after = a.read(buf);
    ASSERT_TRUE(after);
    EXPECT_EQ(*after, 0u);                        // the peer closed: the end
    auto own = b.read(buf);
    ASSERT_FALSE(own);
    EXPECT_TRUE(own.error().is_closed());         // this end closed: an error
    auto gone = a.write(sgcl::string("to nobody"));
    EXPECT_FALSE(gone);
    auto [c, d] = net::connection::in_memory();
    d.close();
    auto broken = c.write("x");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
    EXPECT_TRUE(c.write(sgcl::string()));         // nothing to hand over: no wait
    c.close();
    EXPECT_TRUE(c.close());
    EXPECT_FALSE(c.set_no_delay(true));           // not TCP
}

TEST(NetMemory_Tests, CloseFromAnotherTaskEndsAReadAndAWrite) {
    auto [a, b] = net::connection::in_memory();
    auto reader = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(b));
    auto writer = spawn(write(a, "nobody reads this"));   // b's reader takes 8 bytes, then nobody
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    auto r = reader.wait();
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 8u);
    EXPECT_FALSE(writer.done());
    a.close();
    auto w = writer.wait();
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_closed());
    auto waiting = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(b));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    auto end = waiting.wait();                     // a's close is b's end of stream
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
    auto [c, d] = net::connection::in_memory();
    auto blocked = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(d));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    d.close();                                     // its own close
    auto cut = blocked.wait();
    ASSERT_FALSE(cut);
    EXPECT_TRUE(cut.error().is_closed());
    c.close();
}

TEST(NetMemory_Tests, DeadlinesOnTheManualClock) {
    auto [a, b] = net::connection::in_memory();
    sgcl::async::manual_clock clock;
    clock.install();
    b.set_read_deadline(clock.now() + 2s);
    EXPECT_EQ(b.read_deadline(), clock.now() + 2s);   // the getters (DESIGN 328)
    EXPECT_EQ(b.write_deadline(), time_point());
    EXPECT_EQ(b.max_line(), size_t(64 * 1024));
    b.set_max_line(100);
    EXPECT_EQ(b.max_line(), 100u);
    b.set_max_line(64 * 1024);
    auto reader = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(b));
    clock.advance(1s);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(reader.done());
    b.set_read_deadline(clock.now() + 5s);         // moved while the read waits
    clock.advance(2s);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    EXPECT_FALSE(reader.done());
    clock.advance(3s);
    auto r = reader.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout()) << r.error().message();
    a.set_write_deadline(clock.now() + 1s);        // nobody reads: the write times out
    auto writer = spawn(write(a, "stuck"));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    clock.advance(1s);
    auto w = writer.wait();
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_timeout());
    b.set_deadline(time_point());
    a.set_deadline(time_point());
    auto blocked = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(b));
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    b.set_read_deadline(clock.now());              // shortened to now from another task: the read ends at once
    auto cut = blocked.wait();
    ASSERT_FALSE(cut);
    EXPECT_TRUE(cut.error().is_timeout());
    b.set_deadline(time_point());
    auto again = spawn(read_in_pieces(b, 4));
    ASSERT_TRUE(spawn(write(a, "after")).wait());
    a.close();
    EXPECT_EQ(again.wait(), "after");
    clock.uninstall();
    b.close();
    sgcl::async::scheduler::stop();
}

// Lines cut across writes of 1, 2, 3 and 7 bytes: every boundary of the
// reader's block falls somewhere else in each run
TEST(NetMemory_Tests, LinesAcrossPiecesOfEverySize) {
    std::string input;
    for (int i : range(200)) {
        input += "line " + std::to_string(i) + (i % 3 ? "\n" : "\r\n");
    }
    input += "last without an end";
    for (size_t piece : {1, 2, 3, 7}) {
        auto [a, b] = net::connection::in_memory();
        auto reader = spawn([](net::connection c) -> task<std::string> {
            std::string out;
            for (;;) {
                auto l = co_await c.async_read_line();
                if (!l || !*l) {
                    co_return out;
                }
                out += text(**l) + "|";
            }
        }(b));
        for (size_t at = 0; at < input.size(); at += piece) {
            ASSERT_TRUE(spawn(write(a, input.substr(at, piece))).wait());
        }
        a.close();
        std::string expected;
        for (int i : range(200)) {
            expected += "line " + std::to_string(i) + "|";
        }
        expected += "last without an end|";
        EXPECT_EQ(reader.wait(), expected) << piece;
        b.close();
    }
    auto [c, d] = net::connection::in_memory();
    d.set_max_line(8);   // taken by the next read_line
    auto too_long = spawn([](net::connection c) -> task<bool> {
        auto l = co_await c.async_read_line();
        co_return !l && l.error().code() == io::errc::line_too_long;
    }(d));
    ASSERT_TRUE(spawn(write(c, "0123456789abcdef\n")).wait());
    EXPECT_TRUE(too_long.wait());
    c.close();
    d.close();
}

TEST(NetMemory_Tests, LinesCopiesAndThreads) {
    auto [a, b] = net::connection::in_memory();
    auto [c, d] = net::connection::in_memory();
    // a proxy: what comes in at b goes out at c, and d reads it
    auto proxy = spawn([](net::connection from, net::connection to) -> task<size_t> {
        auto n = co_await from.async_copy_to(to);
        (void)to.close();
        co_return n ? *n : 0;
    }(b, c));
    auto lines = spawn([](net::connection c) -> task<std::string> {
        std::string out;
        for (;;) {
            auto l = co_await c.async_read_line();
            if (!l || !*l) {
                co_return out;
            }
            out += text(**l) + "|";
        }
    }(d));
    // the blocking forms, from a thread
    std::thread writer([&] {
        a.write("alpha\nbeta\r\n");
        a.write("gamma");
        a.close();
    });
    writer.join();
    EXPECT_EQ(proxy.wait(), 17u);
    EXPECT_EQ(lines.wait(), "alpha|beta|gamma|");
    auto [e, f] = net::connection::in_memory();
    std::string got;
    std::thread reader([&] {
        auto all = f.read_all_text();
        if (all) {
            got = text(*all);
        }
    });
    ASSERT_TRUE(e.write("from a thread to a thread"));
    e.close();
    reader.join();
    EXPECT_EQ(got, "from a thread to a thread");
    f.close();
    b.close();
    d.close();
}

namespace {
    task<expected<size_t, io::error>> write_bytes(net::connection c, size_t n) {
        vector<byte> data;
        data.resize(n);
        for (size_t i = 0; i < n; ++i) {
            data[i] = byte(i);
        }
        co_return co_await c.async_write(data.as_slice());
    }

    task<std::string> read_once(net::connection c, size_t room) {
        vector<byte> buf;
        buf.resize(room);
        auto r = co_await c.async_read(buf.as_slice());
        co_return r ? std::string(reinterpret_cast<const char*>(buf.data()), *r) : std::string("error");
    }

    std::string first_bytes(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += char(i);
        }
        return s;
    }
}

// A write that fails after part of it went (RULES 7 "Network writes": the
// reader's small buffer and a reader that reads once): the error alone, as
// a socket's write that waited past its deadline or met the peer's close
// answers, its count() 0 (io::error::count: only read_full's end part way
// carries one); the reader has the bytes that went, the first of the write
TEST(NetMemory_Tests, AWriteThatFailsPartWayReportsTheErrorAlone) {
    auto [a, b] = net::connection::in_memory();
    sgcl::async::manual_clock clock;
    clock.install();
    a.set_write_deadline(clock.now() + 1s);
    auto writer = spawn(write_bytes(a, 64));
    EXPECT_EQ(spawn(read_once(b, 10)).wait(), first_bytes(10));   // 10 of the 64 went
    EXPECT_FALSE(writer.done());
    clock.advance(1s);
    auto w = writer.wait();
    ASSERT_FALSE(w);
    EXPECT_TRUE(w.error().is_timeout()) << w.error().message();
    EXPECT_EQ(w.error().count(), 0u);
    clock.uninstall();
    a.close();
    b.close();

    auto [c, d] = net::connection::in_memory();   // the peer closes part way
    auto peer = spawn([](net::connection d) -> task<std::string> {
        auto got = co_await read_once(d, 10);
        d.close();
        co_return got;
    }(d));
    auto broken = spawn(write_bytes(c, 64)).wait();
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code(), std::errc::broken_pipe);
    EXPECT_EQ(broken.error().count(), 0u);
    EXPECT_EQ(peer.wait(), first_bytes(10));
    c.close();

    auto [e, f] = net::connection::in_memory();   // the blocking form, from this thread
    auto slow = spawn([](net::connection f) -> task<std::string> {
        auto got = co_await read_once(f, 10);
        f.close();
        co_return got;
    }(f));
    vector<byte> data;
    data.resize(64);
    for (size_t i = 0; i < 64; ++i) {
        data[i] = byte(i);
    }
    auto thread_write = e.write(span<const byte>(data.data(), data.size()));
    ASSERT_FALSE(thread_write);
    EXPECT_EQ(thread_write.error().code(), std::errc::broken_pipe);
    EXPECT_EQ(thread_write.error().count(), 0u);
    EXPECT_EQ(slow.wait(), first_bytes(10));
    e.close();
    sgcl::async::scheduler::stop();
}

// close_write ends the writing half: the write deadline's timer is
// cancelled then, as close cancels both (it would fire into a slot nobody
// waits on), and a write deadline set after it arms none; the read half
// keeps its own
TEST(NetMemory_Tests, CloseWriteCancelsTheWriteDeadlinesTimer) {
    using net::detail::Descriptor;
    auto [a, b] = net::connection::in_memory();
    auto& end = static_cast<net::detail::MemoryConn&>(net::detail::ConnectionAccess::impl(a));
    a.set_write_deadline(sgcl::clock::now() + 1h);
    a.set_read_deadline(sgcl::clock::now() + 1h);
    tracked_ptr<sgcl::async::detail::Timer> w = end.deadline_timer(Descriptor::Write);
    tracked_ptr<sgcl::async::detail::Timer> r = end.deadline_timer(Descriptor::Read);
    ASSERT_TRUE(w);
    ASSERT_TRUE(r);
    ASSERT_TRUE(a.close_write());
    EXPECT_TRUE(w->cancelled.load());
    EXPECT_FALSE(end.deadline_timer(Descriptor::Write));
    EXPECT_FALSE(r->cancelled.load());   // the read half is open: its deadline stays armed
    EXPECT_EQ(end.deadline_timer(Descriptor::Read), r);
    a.set_write_deadline(sgcl::clock::now() + 2h);   // the half ended: the deadline kept, no timer
    EXPECT_FALSE(end.deadline_timer(Descriptor::Write));
    a.close();
    EXPECT_TRUE(r->cancelled.load());
    EXPECT_FALSE(end.deadline_timer(Descriptor::Read));
    a.set_read_deadline(sgcl::clock::now() + 1h);   // closed: no timer
    EXPECT_FALSE(end.deadline_timer(Descriptor::Read));
    b.close();
}

// A deadline set where the timers' thread cannot start (its start refused:
// std::system_error, the process at its limit of threads) is armed all the
// same: set_deadline is noexcept, and the add's throw ended the program
// there (DESIGN 1151). Its timer waits in its heap; the next add starts the
// thread, and the read waiting under the deadline times out when the clock
// passes it
TEST(NetMemory_Tests, ADeadlineWhereTheTimersThreadCannotStartIsArmedForItsNextStart) {
    using net::detail::Descriptor;
    auto [a, b] = net::connection::in_memory();
    auto& end = static_cast<net::detail::MemoryConn&>(net::detail::ConnectionAccess::impl(b));
    sgcl::async::manual_clock clock;
    clock.install();
    sgcl::async::scheduler::stop();   // the timers' thread joined: the deadline's add starts it
    static std::atomic<int> refused = {0};
    refused = 0;
    sgcl::async::detail::timers_start_test_hook.store([]() noexcept {
        refused.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    });
    b.set_read_deadline(clock.now() + 1s);
    sgcl::async::detail::timers_start_test_hook.store(nullptr);
    EXPECT_GE(refused.load(), 1) << "no start of the timers' thread was refused";
    EXPECT_FALSE(sgcl::async::detail::timers_instance().thread_running());
    EXPECT_EQ(b.read_deadline(), clock.now() + 1s);
    ASSERT_TRUE(end.deadline_timer(Descriptor::Read)) << "the deadline armed no timer";
    auto reader = spawn([](net::connection c) -> task<expected<size_t, io::error>> {
        sgcl::vector<byte> buf(8);   // an async read keeps its buffer: a managed one
        co_return co_await c.async_read(buf.as_slice());
    }(b));
    auto later = sgcl::async::after(1h);   // the next add: the thread started
    EXPECT_TRUE(sgcl::async::detail::timers_instance().thread_running());
    clock.advance(1s);
    const bool ended = test_wait::eventually([&] { return reader.done(); });
    EXPECT_TRUE(ended) << "the deadline's timer never fired";
    if (!ended) {
        b.close();   // the read let go of
    }
    auto r = reader.wait();
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_timeout()) << r.error().message();
    later.set();
    clock.uninstall();
    a.close();
    b.close();
    sgcl::async::scheduler::stop();
}

namespace {
    // Every line of c to its end, each with a mark of its own ("!" for an
    // error, then its code's value), "|" after each
    task<std::string> all_lines(net::connection c) {
        std::string out;
        for (;;) {
            auto l = co_await c.async_read_line();
            if (!l) {
                out += "!" + std::to_string(l.error().code().value()) + "|";
                if (l.error().code() == io::errc::line_too_long) {
                    continue;   // skipped whole: the next line is read
                }
                co_return out;
            }
            if (!*l) {
                co_return out;
            }
            out += text(**l) + "|";
        }
    }
}

// The lines of one write as read_line takes them out of its block (copied
// out at once, no slice of the block and no frame of the buffer's) and the
// whole way where the block holds no line: an empty line, a CR LF end, a
// line of the bound and one past it (line_too_long, skipped whole, the
// next line read), a line that the end of the 8 KB block cuts, the bytes
// after a line read by async_read (the block's first); the blocking form
// from a thread; two tasks reading lines of one connection at once, the
// second waiting for the read lock: every line once, each task's in order
TEST(NetMemory_Tests, LinesInTheBlockAndPastIt) {
    auto [a, b] = net::connection::in_memory();
    b.set_max_line(16);
    std::string input = "\n" "a\r\n" + std::string(16, 'x') + "\n" + std::string(17, 'y') + "\nafter\n";
    std::string expected = "|a|" + std::string(16, 'x') + "|!" + std::to_string(int(io::errc::line_too_long)) + "|after|";
    for (int i = 0; input.size() < 8192 + 100; ++i) {   // lines past the block's 8 KB: one of them cut by its end
        input += "line " + std::to_string(i) + "\n";
        expected += "line " + std::to_string(i) + "|";
    }
    const size_t lines_end = input.size();
    input += "the rest, read by read";
    auto reader = spawn([](net::connection c, size_t lines) -> task<std::string> {
        std::string out;
        for (size_t i = 0; i < lines; ++i) {
            auto l = co_await c.async_read_line();
            if (!l) {
                out += "!" + std::to_string(l.error().code().value()) + "|";
                continue;
            }
            out += text(**l) + "|";
        }
        sgcl::vector<byte> buf(64);
        auto r = co_await c.async_read(buf.as_slice());
        if (r) {
            out += "#" + std::string(reinterpret_cast<const char*>(buf.data()), *r);
        }
        co_return out;
    }(b, size_t(std::count(input.begin(), input.begin() + lines_end, '\n'))));   // a read_line a line, the refused one too
    ASSERT_TRUE(spawn(write(a, input)).wait());
    a.close();
    EXPECT_EQ(reader.wait(), expected + "#the rest, read by read");
    b.close();

    auto [e, f] = net::connection::in_memory();   // the blocking form, from a thread
    std::string got;
    std::thread thread_reader([&] {
        for (;;) {
            auto l = f.read_line();
            if (!l || !*l) {
                return;
            }
            got += text(**l) + "|";
        }
    });
    ASSERT_TRUE(e.write("one\ntwo\r\n\nthree"));
    e.close();
    thread_reader.join();
    EXPECT_EQ(got, "one|two||three|");
    f.close();

    auto [g, h] = net::connection::in_memory();   // two readers of one connection
    auto first = spawn(all_lines(h));
    auto second = spawn(all_lines(h));
    std::string many;
    for (int i = 0; i < 4000; ++i) {
        many += std::to_string(i) + "\n";
    }
    ASSERT_TRUE(spawn(write(g, many)).wait());
    g.close();
    std::vector<int> seen;
    for (auto* t : {&first, &second}) {
        std::string lines = t->wait();
        int last = -1;
        for (size_t at = 0; at < lines.size();) {
            size_t bar = lines.find('|', at);
            int k = std::stoi(lines.substr(at, bar - at));
            EXPECT_GT(k, last);   // a task's lines in the order they came
            last = k;
            seen.push_back(k);
            at = bar + 1;
        }
    }
    std::sort(seen.begin(), seen.end());
    ASSERT_EQ(seen.size(), 4000u);
    for (int i = 0; i < 4000; ++i) {
        EXPECT_EQ(seen[size_t(i)], i);
    }
    h.close();
    sgcl::async::scheduler::stop();
}

namespace {
    // n lines of 64 bytes, the new line counted, made before the measure
    // (the writer writes slices of it: nothing of the text copied there)
    sgcl::string lines_of_64(size_t n) {
        std::string line(63, 'l');
        line += '\n';
        std::string out;
        out.reserve(n * 64);
        for (size_t i = 0; i < n; ++i) {
            out += line;
        }
        return sgcl::string(out);
    }

    // The managed bytes of the frame a call `c.async_read_line()` makes, on
    // this thread, before its task starts (a task starts suspended; one
    // never started is destroyed and reads nothing)
    size_t line_frame_bytes() {
        auto [a, b] = net::connection::in_memory();
        memory_meter m;
        {
            auto t = b.async_read_line();
        }
        m.stop();
        a.close();
        b.close();
        return m.managed().allocated_bytes;
    }

    // The managed bytes of a string of 63 characters, a line's
    size_t line_string_bytes() {
        const std::string line(63, 'l');
        memory_meter m;
        {
            sgcl::string s(line);
        }
        m.stop();
        return m.managed().allocated_bytes;
    }
}

// The managed memory of the lines read by async_read_line over the pipe, n
// and 4n lines of 64 bytes written 32 KB at a time, counted over every
// thread (Options::process_wide: the reading and writing tasks run on the
// workers; managed memory is counted in Debug only). A line in the block
// costs the frame of its one task and its string; a refill of the block
// (8 KB, 128 lines) its few frames, and a write of the writer (512 lines)
// its frames: a share of 64 bytes a line holds both. The bound: the frame
// and the string measured here and those 64 bytes (Debug: a frame of 352
// B, a string of 72, 488 B; 453.2 B a line measured). On f923d6e62 a line
// made three frames (the connection's read_line, the buffer's read_line
// and read_until): 2133.2 B a line against a bound of 648 there (its
// frame 512 B)
TEST(NetMemory_Tests, ALineReadInATaskCostsItsFrameAndItsString) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only";
    }
    const double frame = double(line_frame_bytes());
    const double line = double(line_string_bytes());
    ASSERT_GT(frame, 0);
    ASSERT_GT(line, 0);
    const double bound = frame + line + 64;
    auto f = [](const sgcl::string& text) {
        auto [a, b] = net::connection::in_memory();
        auto reading = spawn([](net::connection c) -> task<size_t> {
            size_t n = 0;
            for (;;) {
                auto l = co_await c.async_read_line();
                if (!l || !*l) {
                    co_return n;
                }
                n += (**l).size() == 63;
            }
        }(b));
        auto writing = spawn([](net::connection c, sgcl::string all) -> task<bool> {
            for (size_t at = 0; at < all.size(); at += 32 * 1024) {
                if (!co_await c.async_write(all.substr(at, 32 * 1024))) {
                    co_return false;
                }
            }
            co_return (bool)c.close_write();
        }(a, text));
        const bool wrote = writing.wait();
        const size_t n = reading.wait();
        a.close();
        b.close();
        return wrote ? n : 0;
    };
    const auto r = memory_linearity::measure(lines_of_64, f, memory_linearity::Options{.n = 4096, .peak_per_unit = bound, .allocated_per_unit = bound, .process_wide = true});
    std::printf("a task's frame %.0f B, a line's string %.0f B; %s\n", frame, line, r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
    sgcl::async::scheduler::stop();
}

namespace {
    using net::detail::Descriptor;

    net::detail::MemoryConn& end_of(const net::connection& c) {
        return static_cast<net::detail::MemoryConn&>(net::detail::ConnectionAccess::impl(c));
    }

    // Until f() holds (true) or 30 s passed (false): a net under load,
    // never the assertion
    template<class F>
    bool until(F f) {
        const auto cap = std::chrono::steady_clock::now() + 30s;
        while (!f()) {
            if (std::chrono::steady_clock::now() > cap) {
                return false;
            }
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }

    // Until a task or a thread waits in the end's slot of a direction
    bool until_waiting(const net::connection& c, int dir) {
        return until([&] { return end_of(c).waits(dir); });
    }

    // What an operation gave: the bytes read ("" at the end), "#n" for a
    // write's count, "!closed", "!epipe", "!eof", "!timeout" for an error,
    // its count() after a "/"
    std::string error_mark(const io::error& e) {
        std::string what = e.is_closed()                                  ? "!closed"
                           : e.code() == std::errc::broken_pipe           ? "!epipe"
                           : e.code() == io::errc::unexpected_eof         ? "!eof"
                           : e.is_timeout()                               ? "!timeout"
                                                                          : "!" + text(e.message());
        return what + "/" + std::to_string(e.count());
    }

    std::string read_mark(const expected<size_t, io::error>& r, const vector<byte>& buf) {
        return r ? std::string(reinterpret_cast<const char*>(buf.data()), *r) : error_mark(r.error());
    }

    // A read of up to n bytes in a task, async_read or async_read_full
    task<std::string> read_outcome(net::connection c, size_t n, bool full) {
        vector<byte> buf;
        buf.resize(n);
        if (full) {
            auto r = co_await c.async_read_full(buf.as_slice());
            co_return read_mark(r, buf);
        }
        auto r = co_await c.async_read(buf.as_slice());
        co_return read_mark(r, buf);
    }

    task<std::string> write_outcome(net::connection c, std::string s) {
        auto r = co_await c.async_write(sgcl::string(s));
        co_return r ? "#" + std::to_string(*r) : error_mark(r.error());
    }

    task<expected<void, io::error>> close_of(net::connection c) {
        co_return c.close();
    }

    task<expected<void, io::error>> close_write_of(net::connection c) {
        co_return c.close_write();
    }

    // The ends of the tasks that carry a mark: its destructor counts, on
    // whatever thread destroys the frame (a sweep's on garbage)
    std::atomic<int> marks_ended{0};

    struct EndMark {
        ~EndMark() {
            marks_ended.fetch_add(1, std::memory_order_relaxed);
        }
    };

    task<std::string> marked_read(net::connection c, size_t n) {
        EndMark mark;
        co_return co_await read_outcome(c, n, true);
    }

    task<std::string> marked_write(net::connection c, std::string s) {
        EndMark mark;
        co_return co_await write_outcome(c, s);
    }
}

// read_full over a connection (DESIGN 370), the class's own loop in one
// frame: a buffer of length zero (0 at once, nothing waited for), a peer
// that writes in pieces of one byte, the end part way (unexpected_eof, the
// count read beside it) and before the first byte (0), an error half way
// (the own end closed from another task: the error alone), the line buffer
// beside it (read_line first: the rest of its block, then through it), a
// read_full and a read on one connection in turn (the read lock held from
// the read_full's first piece to its last, the read behind it given what
// comes after), and the lent form the protocols use (async_lent_read_full)
TEST(NetMemory_Tests, ReadFullAtItsBoundaries) {
    {
        auto [a, b] = net::connection::in_memory();
        sgcl::vector<byte> none;
        auto r = spawn(b.async_read_full(none.as_slice())).wait();
        ASSERT_TRUE(r);
        EXPECT_EQ(*r, 0u);
        EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto full = spawn(read_outcome(b, 64, true));
        std::string sent;
        for (int i = 0; i < 64; ++i) {
            const std::string one(1, char('A' + i % 26));
            sent += one;
            ASSERT_TRUE(a.write(one));   // a thread's write: back once the read_full took it
        }
        EXPECT_EQ(full.wait(), sent);
        auto part = spawn(read_outcome(b, 64, true));
        ASSERT_TRUE(a.write("0123456789"));
        ASSERT_TRUE(a.close_write());
        EXPECT_EQ(part.wait(), "!eof/10");
        EXPECT_EQ(spawn(read_outcome(b, 64, true)).wait(), "");
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto cut = spawn(read_outcome(b, 64, true));
        ASSERT_TRUE(a.write("12345"));
        ASSERT_TRUE(until_waiting(b, Descriptor::Read));
        ASSERT_TRUE(spawn(close_of(b)).wait());
        EXPECT_EQ(cut.wait(), "!closed/0");
        a.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto reader = spawn([](net::connection c) -> task<std::string> {
            auto l = co_await c.async_read_line();
            if (!l || !*l) {
                co_return "!line";
            }
            std::string out = text(**l) + "|";
            co_return out + co_await read_outcome(c, 10, true);
        }(b));
        ASSERT_TRUE(a.write("line\nABCDE"));
        ASSERT_TRUE(a.write("FGHIJ"));
        EXPECT_EQ(reader.wait(), "line|ABCDEFGHIJ");
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto first = spawn(read_outcome(b, 8, true));
        ASSERT_TRUE(until_waiting(b, Descriptor::Read));   // the read_full holds the read lock and waits
        auto second = spawn(read_outcome(b, 4, false));
        for (char ch : std::string("abcdefghi")) {
            ASSERT_TRUE(a.write(std::string(1, ch)));
        }
        EXPECT_EQ(first.wait(), "abcdefgh");
        EXPECT_EQ(second.wait(), "i");
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto lent = spawn([](net::connection c) -> task<std::string> {
            char room[8];
            auto r = co_await net::detail::async_lent_read_full(c, span<byte>(reinterpret_cast<byte*>(room), sizeof room));
            std::string out = (r ? std::string(room, *r) : error_mark(r.error())) + "|";
            auto rest = co_await net::detail::async_lent_read_full(c, span<byte>(reinterpret_cast<byte*>(room), sizeof room));
            co_return out + (rest ? std::to_string(*rest) : error_mark(rest.error()));
        }(b));
        for (char ch : std::string("lent byte")) {
            ASSERT_TRUE(a.write(std::string(1, ch)));
        }
        a.close();
        EXPECT_EQ(lent.wait(), "lent byt|!eof/1");
        b.close();
    }
    sgcl::async::scheduler::stop();
}

// A task's read (async_read, async_read_full) and write wait in their own
// frame, on the pipe's slot, with no frame of the transport's; each wait
// ends every way it can: the peer's write or read, the peer's close, the
// peer's close_write (a reader's end; a writer waits on), the own end's
// close and close_write from another task, a stop request (the read raced
// against a timeout that requests its loser's stop: the task, let go of,
// runs on, and the peer's write reaches it), the waiting task dropped and
// a collection run (the slot holds its frame: it waits on, and the peer's
// write or read ends it), and the waiting tasks, their ends and the peers
// all unreachable (the sweep destroys the frames as they wait: their
// locals' destructors run, the wait's and the lock guard's touching
// nothing that dies with them). Nothing waits after any of them
TEST(NetMemory_Tests, WaitsInTheOperationsOwnFrameEndEveryWay) {
    for (bool full : {false, true}) {
        {
            auto [a, b] = net::connection::in_memory();
            auto r = spawn(read_outcome(b, 5, full));
            ASSERT_TRUE(until_waiting(b, Descriptor::Read));
            ASSERT_TRUE(a.write("hello"));
            EXPECT_EQ(r.wait(), "hello");
            EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
            a.close();
            b.close();
        }
        {
            auto [a, b] = net::connection::in_memory();
            auto r = spawn(read_outcome(b, 5, full));
            ASSERT_TRUE(until_waiting(b, Descriptor::Read));
            a.close();
            EXPECT_EQ(r.wait(), "");
            EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
            b.close();
        }
        {
            auto [a, b] = net::connection::in_memory();
            auto r = spawn(read_outcome(b, 5, full));
            ASSERT_TRUE(until_waiting(b, Descriptor::Read));
            ASSERT_TRUE(spawn(close_write_of(a)).wait());
            EXPECT_EQ(r.wait(), "");
            EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
            a.close();
            b.close();
        }
        {
            auto [a, b] = net::connection::in_memory();
            auto r = spawn(read_outcome(b, 5, full));
            ASSERT_TRUE(until_waiting(b, Descriptor::Read));
            ASSERT_TRUE(spawn(close_of(b)).wait());
            EXPECT_EQ(r.wait(), "!closed/0");
            EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
            a.close();
        }
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto w = spawn(write_outcome(a, "0123456789"));
        ASSERT_TRUE(until_waiting(a, Descriptor::Write));
        EXPECT_EQ(spawn(read_outcome(b, 10, true)).wait(), "0123456789");
        EXPECT_EQ(w.wait(), "#10");
        EXPECT_FALSE(end_of(a).waits(Descriptor::Write));
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto w = spawn(write_outcome(a, "0123456789"));
        ASSERT_TRUE(until_waiting(a, Descriptor::Write));
        b.close();
        EXPECT_EQ(w.wait(), "!epipe/0");
        EXPECT_FALSE(end_of(a).waits(Descriptor::Write));
        a.close();
    }
    for (bool whole : {true, false}) {
        auto [a, b] = net::connection::in_memory();
        auto w = spawn(write_outcome(a, "0123456789"));
        ASSERT_TRUE(until_waiting(a, Descriptor::Write));
        ASSERT_TRUE(spawn(whole ? close_of(a) : close_write_of(a)).wait());
        EXPECT_EQ(w.wait(), "!closed/0") << whole;
        EXPECT_FALSE(end_of(a).waits(Descriptor::Write));
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        auto w = spawn(write_outcome(a, "0123456789"));
        ASSERT_TRUE(until_waiting(a, Descriptor::Write));
        ASSERT_TRUE(b.close_write());   // the peer's writing half: the other direction, the write waits on
        EXPECT_TRUE(end_of(a).waits(Descriptor::Write));
        EXPECT_EQ(spawn(read_outcome(b, 10, true)).wait(), "0123456789");
        EXPECT_EQ(w.wait(), "#10");
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        sgcl::async::stop_source loser;
        auto timed = spawn(sgcl::async::with_timeout(read_outcome(b, 5, true), duration(std::chrono::milliseconds(10)), loser)).wait();
        ASSERT_FALSE(timed);   // nothing came: the timeout won
        EXPECT_TRUE(loser.stop_requested());
        ASSERT_TRUE(until_waiting(b, Descriptor::Read));   // the read, let go of, waits on
        ASSERT_TRUE(a.write("hello"));                     // taken by it
        EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
        a.close();
        b.close();
    }
    {
        auto [a, b] = net::connection::in_memory();
        const int before = marks_ended.load();
        off_frame([&] {
            auto r = spawn(marked_read(b, 5));
            auto w = spawn(marked_write(b, "reply"));
            (void)r;
            (void)w;
        });   // both task objects dropped: started, they run to their ends
        ASSERT_TRUE(until_waiting(b, Descriptor::Read));
        ASSERT_TRUE(until_waiting(b, Descriptor::Write));
        collector::force_collect(true);
        EXPECT_TRUE(end_of(b).waits(Descriptor::Read));
        EXPECT_TRUE(end_of(b).waits(Descriptor::Write));
        EXPECT_EQ(marks_ended.load(), before);
        ASSERT_TRUE(a.write("hello"));
        EXPECT_EQ(spawn(read_outcome(a, 5, true)).wait(), "reply");
        ASSERT_TRUE(until([&] { return marks_ended.load() == before + 2; }));
        EXPECT_FALSE(end_of(b).waits(Descriptor::Read));
        EXPECT_FALSE(end_of(b).waits(Descriptor::Write));
        a.close();
        b.close();
    }
    {
        const int before = marks_ended.load();
        bool waited = false;
        off_frame([&] {
            auto [a, b] = net::connection::in_memory();   // a reader on b, nobody writes at a
            auto [c, d] = net::connection::in_memory();   // a writer on c, nobody reads at d
            auto r = spawn(marked_read(b, 5));
            auto w = spawn(marked_write(c, "nobody reads this"));
            waited = until_waiting(b, Descriptor::Read) && until_waiting(c, Descriptor::Write);
        });   // the tasks, the ends and the frames that wait: garbage together
        ASSERT_TRUE(waited);
        settle_heap();
        EXPECT_EQ(marks_ended.load(), before + 2);
    }
    sgcl::async::scheduler::stop();
}

namespace {
    // The managed bytes of the frame a call makes, on this thread, before
    // its task starts (one never started is destroyed and reads nothing)
    template<class F>
    size_t first_frame_bytes(F call) {
        auto [a, b] = net::connection::in_memory();
        sgcl::vector<byte> buf(64);
        memory_meter m;
        {
            auto t = call(b, buf);
        }
        m.stop();
        a.close();
        b.close();
        return m.managed().allocated_bytes;
    }

    // n round trips of 64 bytes, read_full and write on each side
    size_t round_trips(size_t n) {
        auto [a, b] = net::connection::in_memory();
        auto echo = spawn([](net::connection c) -> task<size_t> {
            sgcl::vector<byte> buf(64);
            size_t k = 0;
            for (;;) {
                auto r = co_await c.async_read_full(buf);
                if (!r || *r == 0 || !co_await c.async_write(buf)) {
                    co_return k;
                }
                ++k;
            }
        }(b));
        auto ping = spawn([](net::connection c, size_t n) -> task<size_t> {
            sgcl::vector<byte> buf(64);
            for (size_t i = 0; i < n; ++i) {
                if (!co_await c.async_write(buf)) {
                    co_return i;
                }
                auto r = co_await c.async_read_full(buf);
                if (!r || *r != 64) {
                    co_return i;
                }
            }
            co_return n;
        }(a, n));
        const size_t done = ping.wait();
        a.close();
        const size_t echoed = echo.wait();
        b.close();
        return done == n && echoed == n ? n : 0;
    }
}

// The managed memory of round trips of 64 bytes over the pipe, n and 4n of
// them, counted over every thread (Options::process_wide: the tasks run on
// the workers; managed memory is counted in Debug only). A round trip
// makes four frames, a read_full's and a write's on each side, each read
// and written in its frame with no frame of the transport's: the bound is
// those frames measured here (made by the calls before their tasks start)
// and 64 bytes. On eaf80a5ce a round trip made ten: on each side
// read_full's generic loop and the connection's async_read under it with
// the pipe's read frame, the write and the pipe's write frame
TEST(NetMemory_Tests, ARoundTripCostsTheFramesOfItsReadsAndWrites) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only";
    }
    ASSERT_EQ(round_trips(16), 16u);
    const double read = double(first_frame_bytes([](net::connection& c, sgcl::vector<byte>& buf) { return c.async_read_full(buf); }));
    const double write = double(first_frame_bytes([](net::connection& c, sgcl::vector<byte>& buf) { return c.async_write(buf); }));
    ASSERT_GT(read, 0);
    ASSERT_GT(write, 0);
    const double bound = 2 * (read + write) + 64;
    const auto r = memory_linearity::measure([](size_t n) { return n; }, round_trips,
                                             memory_linearity::Options{.n = 1024, .peak_per_unit = bound, .allocated_per_unit = bound, .process_wide = true});
    std::printf("a read_full's frame %.0f B, a write's %.0f B, bound %.0f B a round trip; %s\n", read, write, bound, r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
    sgcl::async::scheduler::stop();
}

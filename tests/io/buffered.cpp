//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/memory_meter.h>

#include <random>
#include <ranges>

using namespace sgcl::async;

#include <cstdio>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;

    // A reader that hands out its text in pieces of at most n bytes
    class dribble final : public io::mixin::reader<dribble> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        dribble(std::string s, size_t n) : _s(std::move(s)), _n(n) {}

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), _n, _s.size() - _pos});
            std::memcpy(out.data(), _s.data() + _pos, k);
            _pos += k;
            ++reads;
            return k;
        }

        task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

        int reads = 0;

    private:
        std::string _s;
        size_t _pos = 0;
        size_t _n;
    };

    // A writer that counts its calls
    class counting final : public io::mixin::writer<counting> {
    public:
        using families = sgcl::families<io::family::writer>;

    public:
        using io::mixin::writer<counting>::write;
        using io::mixin::writer<counting>::async_write;

        expected<size_t, io::error> write(span<const byte> data) {
            text.append(reinterpret_cast<const char*>(data.data()), data.size());
            ++writes;
            return data.size();
        }

        task<expected<size_t, io::error>> async_write(slice<const byte> data) {
            co_return write(data);
        }

        std::string text;
        int writes = 0;
    };

    // A writer that takes `room` bytes and then fails: EIO the first time,
    // ENOSPC every time after, so that a failure handed on is told from a
    // new one; `calls` counts the writes tried, `closes` the closes
    class failing_after final : public io::mixin::writer<failing_after> {
    public:
        using families = sgcl::families<io::family::closer, io::family::writer>;

    public:
        using io::mixin::writer<failing_after>::write;
        using io::mixin::writer<failing_after>::async_write;

        explicit failing_after(size_t room) : _room(room) {}

        expected<size_t, io::error> write(span<const byte> data) {
            ++calls;
            if (failures || text.size() + data.size() > _room) {
                ++failures;
                return sgcl::unexpected(io::error(sgcl::error_code(failures == 1 ? EIO : ENOSPC, std::system_category()), "write", "disk"));
            }
            text.append(reinterpret_cast<const char*>(data.data()), data.size());
            return data.size();
        }

        task<expected<size_t, io::error>> async_write(slice<const byte> data) {
            co_return write(data);
        }

        expected<void, io::error> close() {
            ++closes;
            return {};
        }

        task<expected<void, io::error>> async_close() {
            co_return close();
        }

        std::string text;
        int calls = 0;
        int failures = 0;
        int closes = 0;

    private:
        size_t _room;
    };

    bool is_eio(const io::error& e) {
        return e.code() == sgcl::error_code(EIO, std::system_category());
    }
}

TEST(IoBuffered_Tests, LinesWithAndWithoutTerminators) {
    buffered_reader r(make_tracked<dribble>("one\ntwo\r\n\nlast", 4));
    auto l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "one");
    l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "two");   // the \r stripped
    l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "");
    l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "last");   // no terminator: a line still
    l = r.read_line();
    ASSERT_TRUE(l);
    EXPECT_FALSE(*l);         // the end
    l = r.read_line();
    ASSERT_TRUE(l);
    EXPECT_FALSE(*l);         // and stays the end
}

// lines() reads a line at the look at it, and ++ reads nothing: take(n)
// reads n lines, and the reader goes on from the next one
TEST(IoBuffered_Tests, TakeOfLinesLeavesTheRestToTheReader) {
    sgcl::tracked_ptr src = make_tracked<dribble>(std::string("one\ntwo\nthree\n"), 1 << 20);
    buffered_reader r(src);
    int taken = 0;
    for (auto line : r.lines() | std::views::take(1)) {
        EXPECT_EQ(line, "one");
        ++taken;
    }
    EXPECT_EQ(taken, 1);
    auto l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "two");
}

TEST(IoBuffered_Tests, ReadsInBlocksNotBytes) {
    std::string text;
    for (int i = 0; i < 1000; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    sgcl::tracked_ptr src = make_tracked<dribble>(text, 1 << 20);
    buffered_reader r(src);
    int n = 0;
    for (auto line : r.lines()) {
        EXPECT_EQ(line, "line " + std::to_string(n));
        ++n;
    }
    EXPECT_EQ(n, 1000);
    EXPECT_FALSE(r.last_error());
    EXPECT_LE(src->reads, 3);   // ~9 KB of text: two blocks and the read that sees the end
}

TEST(IoBuffered_Tests, ALineLongerThanTheBlock) {
    std::string longline(3 * sgcl::config::io_buffer_size + 100, 'L');
    std::string text = "short\n" + longline + "\nafter\n";
    buffered_reader r(make_tracked<dribble>(text, 5000));
    auto l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "short");
    l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ((*l)->size(), longline.size());
    EXPECT_EQ(**l, longline);
    l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "after");
    // a long last line without a terminator
    buffered_reader r2(make_tracked<dribble>(longline, 3000));
    l = r2.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, longline);
}

TEST(IoBuffered_Tests, MaxLineBounds) {
    std::string text = "ok\n" + std::string(100, 'x') + "\nnext\n";
    buffered_reader r(make_tracked<dribble>(text, 1 << 20));
    r.set_max_line(50);
    auto l = r.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ(**l, "ok");
    l = r.read_line();
    ASSERT_FALSE(l);
    EXPECT_EQ(l.error().code(), make_error_code(errc::line_too_long));
    // a bound longer than the block, and a line between the two
    std::string mid(sgcl::config::io_buffer_size + 10, 'm');
    buffered_reader r2(make_tracked<dribble>(mid + "\n" + mid + mid + "\n", 4000));
    r2.set_max_line(2 * sgcl::config::io_buffer_size);
    l = r2.read_line();
    ASSERT_TRUE(l && *l);
    EXPECT_EQ((*l)->size(), mid.size());
    l = r2.read_line();
    ASSERT_FALSE(l);
    EXPECT_EQ(l.error().code(), make_error_code(errc::line_too_long));
}

// A line past the bound is skipped whole, wherever its end is: in what is
// buffered, past it (the reader reads on, dropping the bytes, to the
// delimiter), past the block, or nowhere (the end of the stream). The
// next read starts after it; before, a line whose end was not buffered
// gave line_too_long again at every read
TEST(IoBuffered_Tests, ALineTooLongIsSkipped) {
    auto too_long = [](const expected<optional<string_slice>, io::error>& l) {
        return !l && l.error().code() == make_error_code(errc::line_too_long);
    };
    std::string text = "ok\n" + std::string(100, 'x') + "\nnext\n" + std::string(100, 'y');
    buffered_reader r(make_tracked<dribble>(text, 20));   // 20 bytes a read: the end of the long line not buffered yet
    r.set_max_line(50);
    EXPECT_EQ(value_of(r.read_line()).value(), "ok");
    EXPECT_TRUE(too_long(r.read_line()));
    EXPECT_EQ(value_of(r.read_line()).value(), "next");
    EXPECT_TRUE(too_long(r.read_line()));   // the last line, too long, without its end
    EXPECT_FALSE(value_of(r.read_line()));   // then the end of the stream

    // past the block, read_until's delimiter, a task's read
    std::string mid(sgcl::config::io_buffer_size + 10, 'm');
    buffered_reader r2(make_tracked<dribble>(mid + mid + mid + ";after;", 4000));
    r2.set_max_line(2 * sgcl::config::io_buffer_size);
    auto t = sgcl::async::spawn([r2, too_long]() -> task<std::string> {
        if (!too_long(co_await r2.async_read_until(';'))) {
            co_return "not too long";
        }
        auto next = co_await r2.async_read_until(';');
        co_return next && *next ? std::string(**next) : "no next token";
    });
    EXPECT_EQ(t.wait(), "after;");
    sgcl::async::scheduler::stop();
}

TEST(IoBuffered_Tests, ReadUntilPeekByteDiscard) {
    buffered_reader r(make_tracked<dribble>("a,bb,,ccc", 2));
    auto t = r.read_until(',');
    ASSERT_TRUE(t && *t);
    EXPECT_EQ(**t, "a,");                                   // with its delimiter, as Go's ReadString
    auto p = r.peek(3);
    ASSERT_TRUE(p);
    EXPECT_EQ(std::string_view(reinterpret_cast<const char*>(p->data()), p->size()), "bb,");
    EXPECT_GE(r.buffered(), 3u);
    t = r.read_until(',');
    ASSERT_TRUE(t && *t);
    EXPECT_EQ(**t, "bb,");
    t = r.read_until(',');
    ASSERT_TRUE(t && *t);
    EXPECT_EQ(**t, ",");
    auto b = r.read_byte();
    ASSERT_TRUE(b && *b);
    EXPECT_EQ(**b, byte('c'));
    EXPECT_EQ(value_of(r.discard(1)), 1u);
    t = r.read_until(',');
    ASSERT_TRUE(t && *t);
    EXPECT_EQ(**t, "c");                                    // the last token, with no delimiter after it
    EXPECT_EQ(value_of(r.discard(5)), 0u);
    b = r.read_byte();
    ASSERT_TRUE(b);
    EXPECT_FALSE(*b);
}

TEST(IoBuffered_Tests, ReadMixedWithLines) {
    buffered_reader r(make_tracked<dribble>("head\n" + std::string(20000, 'b') + "tail", 1 << 20));
    EXPECT_EQ(*value_of(r.read_line()), "head");
    byte small[10];
    EXPECT_EQ(value_of(r.read(small)), 10u);            // from the block
    std::string rest(19990, '\0');
    EXPECT_EQ(value_of(r.read_full(std::as_writable_bytes(std::span(rest)))), 19990u);   // larger than the block: through the block, then direct
    EXPECT_EQ(rest, std::string(19990, 'b'));
    EXPECT_EQ(*value_of(r.read_line()), "tail");
}

TEST(IoBuffered_Tests, WriterBuffersAndFlushes) {
    sgcl::tracked_ptr sink = make_tracked<counting>();
    buffered_writer w(sink);
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(w.write("0123456789"));
    }
    EXPECT_EQ(sink->writes, 0);   // 1000 bytes: all in the block
    EXPECT_EQ(w.buffered(), 1000u);
    ASSERT_TRUE(w.flush());
    EXPECT_EQ(sink->writes, 1);
    EXPECT_EQ(sink->text.size(), 1000u);
    // more than the block in one write: the block first, then direct
    std::string big(3 * sgcl::config::io_buffer_size, 'z');
    ASSERT_TRUE(w.write("abc"));
    ASSERT_TRUE(w.write(string(big)));
    EXPECT_EQ(w.buffered(), 0u);
    EXPECT_EQ(sink->text.size(), 1003 + big.size());
    EXPECT_EQ(sink->text.substr(1000, 3), "abc");
    // exactly filling the block flushes it
    std::string fill(sgcl::config::io_buffer_size, 'f');
    ASSERT_TRUE(w.write(string(fill)));
    EXPECT_EQ(w.buffered(), 0u);
    ASSERT_TRUE(w.close());
    EXPECT_TRUE(w.is_closed());
    auto after = w.write("x");
    ASSERT_FALSE(after);
    EXPECT_TRUE(after.error().is_closed());
}

// The first failure of the writer underneath is kept: every write and
// flush after it gives that failure at once and writes nothing, close()
// gives it (and still closes w), a second close too; last_error() holds it
TEST(IoBuffered_Tests, AWriterKeepsItsFirstFailure) {
    // the block's flush fails
    sgcl::tracked_ptr sink = make_tracked<failing_after>(4);
    buffered_writer w(sink);
    ASSERT_TRUE(w.write("0123456789"));   // in the block
    EXPECT_FALSE(w.last_error());
    auto flushed = w.flush();
    ASSERT_FALSE(flushed);
    EXPECT_TRUE(is_eio(flushed.error()));
    EXPECT_EQ(sink->calls, 1);
    auto more = w.write("x");
    ASSERT_FALSE(more);
    EXPECT_TRUE(is_eio(more.error()));
    auto big = w.write(string(std::string(2 * sgcl::config::io_buffer_size, 'z')));
    ASSERT_FALSE(big);
    EXPECT_TRUE(is_eio(big.error()));
    auto again = w.flush();
    ASSERT_FALSE(again);
    EXPECT_TRUE(is_eio(again.error()));
    auto closed = w.close();
    ASSERT_FALSE(closed);
    EXPECT_TRUE(is_eio(closed.error()));
    EXPECT_EQ(sink->closes, 1);
    auto second = w.close();
    ASSERT_FALSE(second);
    EXPECT_TRUE(is_eio(second.error()));
    EXPECT_EQ(sink->closes, 1);
    EXPECT_EQ(sink->calls, 1);   // nothing tried after the failure
    ASSERT_TRUE(w.last_error());
    EXPECT_TRUE(is_eio(*w.last_error()));

    // a write past the block, straight to w, fails; the task's forms
    auto t = sgcl::async::spawn([]() -> task<std::string> {
        sgcl::tracked_ptr sink = make_tracked<failing_after>(100);
        buffered_writer w(sink);
        auto big = co_await w.async_write(string(std::string(sgcl::config::io_buffer_size, 'z')));
        if (big || !is_eio(big.error())) co_return "big";
        auto more = co_await w.async_write("x");
        if (more || !is_eio(more.error())) co_return "write after";
        auto flushed = co_await w.async_flush();
        if (flushed || !is_eio(flushed.error())) co_return "flush after";
        auto closed = co_await w.async_close();
        if (closed || !is_eio(closed.error())) co_return "close";
        if (sink->calls != 1 || sink->closes != 1 || sink->text.size() != 0) co_return "written after";
        co_return "ok";
    }());
    EXPECT_EQ(t.wait(), "ok");
    sgcl::async::scheduler::stop();
}

// A write after close is the caller's error, kept as a failure of w is:
// a flush and every close after it give it, w closed once
TEST(IoBuffered_Tests, AWriteAfterCloseIsKept) {
    sgcl::tracked_ptr sink = make_tracked<failing_after>(100);
    buffered_writer w(sink);
    ASSERT_TRUE(w.write("abc"));
    ASSERT_TRUE(w.close());
    ASSERT_TRUE(w.close());   // a second close does nothing
    EXPECT_FALSE(w.last_error());
    auto late = w.write("x");
    ASSERT_FALSE(late);
    EXPECT_TRUE(late.error().is_closed());
    auto more = w.write("y");
    ASSERT_FALSE(more);
    EXPECT_TRUE(more.error() == late.error());
    auto flushed = w.flush();
    ASSERT_FALSE(flushed);
    EXPECT_TRUE(flushed.error() == late.error());
    auto closed = w.close();
    ASSERT_FALSE(closed);
    EXPECT_TRUE(closed.error() == late.error());
    ASSERT_TRUE(w.last_error());
    EXPECT_TRUE(*w.last_error() == late.error());
    EXPECT_EQ(sink->text, "abc");
    EXPECT_EQ(sink->closes, 1);
}

// A writer let go of unclosed, a few bytes in its block: the block
// (config::io_buffer_size, 8 KB) waits for the writer's sweep in counted
// plain memory (DESIGN 1419), so that a loop of such writers brings the
// collector's cycle by its own growth. Counted: the block a writer, to the
// byte; held: at most what the block takes of the heap and the engine's
// slack (tests/common/let_go_plain.h: counted_block). 8 KB is a class of
// its own: 8 192 B held a writer in a library without assertions, 10 240 B
// in one with them, where the counted allocator's head of 16 bytes takes
// the block over that class. Before DESIGN 1419 the block was on the
// ordinary allocator (DESIGN 886): 0 counted bytes a writer
TEST(IoBuffered_Tests, WritersLetGoOfUnclosedAreCounted) {
    auto one = [](size_t) {
        buffered_writer w(io::discard);
        ASSERT_TRUE(w.write("abc"));
    };
    for (size_t n : {size_t(200), size_t(800)}) {
        LetGoPlain r = let_go_plain("buffered_writer_unclosed", n, one);
        EXPECT_NEAR(r.counted, double(sgcl::config::io_buffer_size), 1.0) << "n=" << n;
        EXPECT_LE(r.held, allocated({sgcl::config::io_buffer_size}) + engine_slack(r)) << "n=" << n << " slack " << engine_slack(r);
    }
}

// The work's ends give the block back at once: close(), and the first
// failure (a flush of w that fails), after which no operation reads the
// block again. A loop of such writers let go of holds next to nothing for
// their sweep. Before DESIGN 1419 each kept its 8 KB block to the sweep
TEST(IoBuffered_Tests, AClosedOrFailedWriterHoldsNoBlock) {
    auto closed = [](size_t) {
        buffered_writer w(io::discard);
        ASSERT_TRUE(w.write("abc"));
        ASSERT_TRUE(w.close());
    };
    auto failed = [](size_t) {
        sgcl::tracked_ptr sink = make_tracked<failing_after>(4);
        buffered_writer w(sink);
        ASSERT_TRUE(w.write("0123456789"));
        ASSERT_FALSE(w.flush());
        EXPECT_EQ(w.buffered(), 10u);   // the bytes not written, counted still
        ASSERT_FALSE(w.write("x"));
    };
    for (size_t n : {size_t(200), size_t(800)}) {
        LetGoPlain c = let_go_plain("buffered_writer_closed", n, closed);
        EXPECT_LT(c.held, 1024.0) << "n=" << n;
        EXPECT_LT(c.counted, 64.0) << "n=" << n;
        LetGoPlain f = let_go_plain("buffered_writer_failed", n, failed);
        EXPECT_LT(f.held, 1024.0) << "n=" << n;
        EXPECT_LT(f.counted, 64.0) << "n=" << n;
    }
}

TEST(IoBuffered_Tests, AsyncLines) {
    auto t = sgcl::async::spawn([]() -> task<int> {
        std::string text;
        for (int i = 0; i < 300; ++i) {
            text += std::to_string(i) + "\n";
        }
        buffered_reader r(make_tracked<dribble>(text, 77));
        int n = 0;
        for (;;) {
            auto l = co_await r.async_read_line();
            if (!l || !*l) {
                break;
            }
            if (**l != std::to_string(n)) {
                co_return -1;
            }
            ++n;
        }
        sgcl::tracked_ptr sink = make_tracked<counting>();
        buffered_writer w(sink);
        co_await w.async_write("async");
        co_await w.async_flush();
        if (sink->text != "async") {
            co_return -2;
        }
        co_return n;
    }());
    EXPECT_EQ(t.wait(), 300);
    sgcl::async::scheduler::stop();
}

// The line mask kept between read_line calls (64 bytes of '\n' bits, from
// the block's bytes as they are): random texts of lines of every length
// around the mask's 64 bytes and past the 8 KB block (the block refilled
// mid-line, its bytes moved to the front, a line spilled into the long
// buffer), LF and CRLF ends (a CR and its LF split by a refill), read in
// pieces of every size; read_line mixed with read, read_byte, peek,
// discard and read_until(','), each answer checked against the text at
// the position the reads before it reached
namespace {
    std::string mask_test_text(std::mt19937& rng) {
        std::string text;
        const size_t lines = 1 + rng() % 120;
        for (size_t k = 0; k < lines; ++k) {
            size_t len;
            switch (rng() % 6) {
                case 0: len = 62 + rng() % 4; break;           // around the mask's width
                case 1: len = rng() % 3; break;                  // empty and tiny lines
                case 2: len = 8180 + rng() % 30; break;          // around the block
                case 3: len = rng() % 20000 < 200 ? 20000 + rng() % 3000 : rng() % 200; break;   // past the block now and then
                default: len = rng() % 150; break;
            }
            for (size_t i = 0; i < len; ++i) {
                text += char(rng() % 7 == 0 ? ',' : 'a' + rng() % 26);
            }
            text += rng() % 3 ? "\n" : "\r\n";
        }
        if (rng() % 2) {
            text += "last line without its end";
        }
        return text;
    }
}

TEST(IoBuffered_Tests, TheLineMaskAtEveryBoundary) {
    std::mt19937 rng(20261015);
    const size_t pieces[] = {1, 7, 63, 64, 65, 100, 4095, 8192, 1 << 20};
    for (int round = 0; round < 400; ++round) {
        const std::string text = mask_test_text(rng);
        const size_t piece = pieces[rng() % std::size(pieces)];
        buffered_reader r(make_tracked<dribble>(text, piece));
        size_t pos = 0;   // what the reads so far have consumed
        const bool mixed = round % 2;
        for (int step = 0; step < 100000; ++step) {
            const unsigned op = mixed ? rng() % 10 : 0;
            if (op <= 4) {
                auto l = r.read_line();
                ASSERT_TRUE(l) << round;
                if (pos == text.size()) {
                    ASSERT_FALSE(*l) << round;
                    break;
                }
                ASSERT_TRUE(*l) << round << " at " << pos;
                size_t lf = text.find('\n', pos);
                std::string expected = text.substr(pos, (lf == std::string::npos ? text.size() : lf) - pos);
                if (lf != std::string::npos && !expected.empty() && expected.back() == '\r') {
                    expected.pop_back();
                }
                ASSERT_EQ(std::string_view(**l), expected) << round << " at " << pos << " piece " << piece;
                pos = lf == std::string::npos ? text.size() : lf + 1;
            } else if (op == 5) {
                vector<byte> out(90);   // managed: a read into a slice needs its owner (DESIGN 825)
                const size_t want = 1 + rng() % 90;
                auto n = r.read(out.as_slice(0, want));
                ASSERT_TRUE(n);
                ASSERT_LE(*n, std::min(want, text.size() - pos));
                ASSERT_EQ(std::string_view(reinterpret_cast<const char*>(out.data()), *n), std::string_view(text).substr(pos, *n)) << round;
                pos += *n;
            } else if (op == 6) {
                auto b = r.read_byte();
                ASSERT_TRUE(b);
                if (pos == text.size()) {
                    ASSERT_FALSE(*b);
                } else {
                    ASSERT_TRUE(*b);
                    ASSERT_EQ(char(**b), text[pos]) << round;
                    ++pos;
                }
            } else if (op == 7) {
                const size_t want = 1 + rng() % 200;
                auto p = r.peek(want);
                ASSERT_TRUE(p);
                ASSERT_EQ(p->size(), std::min(want, text.size() - pos)) << round;
                ASSERT_EQ(std::string_view(reinterpret_cast<const char*>(p->data()), p->size()), std::string_view(text).substr(pos, p->size())) << round;
            } else if (op == 8) {
                const size_t want = rng() % 100;
                auto n = r.discard(want);
                ASSERT_TRUE(n);
                ASSERT_EQ(*n, std::min(want, text.size() - pos)) << round;
                pos += *n;
            } else {
                auto t = r.read_until(',');
                ASSERT_TRUE(t);
                if (pos == text.size()) {
                    ASSERT_FALSE(*t);
                } else {
                    ASSERT_TRUE(*t);
                    const size_t comma = text.find(',', pos);
                    const size_t end = comma == std::string::npos ? text.size() : comma + 1;
                    ASSERT_EQ(std::string_view(**t), std::string_view(text).substr(pos, end - pos)) << round;
                    pos = end;
                }
            }
        }
        ASSERT_EQ(pos, text.size()) << round;
    }
}

// The same over the task's reads (the refill there is its own code):
// async_read_line mixed with async_read
TEST(IoBuffered_Tests, TheLineMaskOverAsyncReads) {
    auto t = sgcl::async::spawn([]() -> task<int> {
        std::mt19937 rng(20261016);
        const size_t pieces[] = {1, 63, 64, 65, 4095, 8192, 1 << 20};
        for (int round = 0; round < 100; ++round) {
            const std::string text = mask_test_text(rng);
            buffered_reader r(make_tracked<dribble>(text, pieces[rng() % std::size(pieces)]));
            size_t pos = 0;
            for (;;) {
                if (rng() % 3 == 0) {
                    // a read of a few bytes: when the block is empty, its refill
                    // from the front (the line mask of the bytes before must go)
                    vector<byte> out(40);   // managed: a read into a slice needs its owner (DESIGN 825)
                    const size_t want = 1 + rng() % 40;
                    auto n = co_await r.async_read(out.as_slice(0, want));
                    if (!n || std::string_view(reinterpret_cast<const char*>(out.data()), *n) != std::string_view(text).substr(pos, *n)) {
                        co_return -3000 - round;
                    }
                    pos += *n;
                    if (pos == text.size()) {
                        break;
                    }
                    continue;
                }
                auto l = co_await r.async_read_line();
                if (!l) {
                    co_return -1;
                }
                if (!*l) {
                    break;
                }
                size_t lf = text.find('\n', pos);
                std::string expected = text.substr(pos, (lf == std::string::npos ? text.size() : lf) - pos);
                if (lf != std::string::npos && !expected.empty() && expected.back() == '\r') {
                    expected.pop_back();
                }
                if (std::string_view(**l) != expected) {
                    co_return -2 - round;
                }
                pos = lf == std::string::npos ? text.size() : lf + 1;
            }
            if (pos != text.size()) {
                co_return -1000 - round;
            }
        }
        co_return 1;
    }());
    EXPECT_EQ(t.wait(), 1);
    sgcl::async::scheduler::stop();
}

TEST(IoBuffered_Tests, ALineIsASliceThatHoldsTheBlock) {
    // A line is a slice of the reader's block: kept past the next reads
    // it still points into that block, alive as long as the slice is —
    // its characters those of the moment it was made, not reused memory
    std::string text;
    for (int i = 0; i < 3000; ++i) {
        text += "line " + std::to_string(i) + "\n";           // several blocks' worth
    }
    buffered_reader r(make_tracked<dribble>(text, 1 << 20));
    auto first = r.read_line();
    ASSERT_TRUE(first && *first);
    string_slice kept = **first;
    EXPECT_TRUE(kept.owner());
    EXPECT_EQ(kept, "line 0");
    for (int i = 1; i < 3000; ++i) {                             // the block refilled many times over
        auto l = r.read_line();
        ASSERT_TRUE(l && *l);
    }
    collector::force_collect(true);
    EXPECT_EQ(kept.size(), 6u);                                 // the slice's memory is alive: the block it holds
    string copy(kept);                                          // a string of a slice that is not a string's: a copy
    EXPECT_EQ(copy.size(), 6u);
    std::string own(kept.begin(), kept.end());
    EXPECT_TRUE(own.rfind("line ", 0) == 0);                    // the block is reused for later lines: a kept line is copied when its text matters
    buffered_reader r2(make_tracked<dribble>("short\n" + std::string(3 * sgcl::config::io_buffer_size, 'L') + "\n", 5000));
    auto s0 = r2.read_line();
    auto s1 = r2.read_line();                                  // the long line: a slice of the reader's vector
    ASSERT_TRUE(s1 && *s1);
    EXPECT_TRUE((*s1)->owner());
    ASSERT_TRUE(s0 && *s0);
    EXPECT_NE((*s1)->owner(), (*s0)->owner());                  // another object than the block
    EXPECT_EQ((*s1)->size(), 3u * sgcl::config::io_buffer_size);
}

// The buffered streams are handles: copies share one reader (one block,
// one position) or one writer (one block, one kept error); a stream made
// of a temporary handle keeps its state; an empty handle is an empty stream
TEST(IoBuffered_Tests, TheBufferedStreamsAreHandles) {
    static_assert(sizeof(buffered_reader) == sizeof(sgcl::tracked_ptr<void>));
    static_assert(sizeof(buffered_writer) == sizeof(sgcl::tracked_ptr<void>));
    buffered_reader r(make_tracked<dribble>("one\ntwo\nthree\n", 3));
    buffered_reader copy = r;
    EXPECT_TRUE(copy == r);
    EXPECT_EQ(*value_of(r.read_line()), "one");
    EXPECT_EQ(*value_of(copy.read_line()), "two");                       // the same position
    EXPECT_EQ(r.buffered(), copy.buffered());

    io::reader through(buffered_reader(make_tracked<dribble>("kept\n", 2)));
    collector::force_collect(true);
    EXPECT_EQ(std::string_view(value_of(through.read_all_text())), "kept\n");

    sgcl::tracked_ptr sink = make_tracked<counting>();
    buffered_writer w(sink);
    buffered_writer other = w;
    ASSERT_TRUE(w.write("ab"));
    ASSERT_TRUE(other.write("cd"));
    EXPECT_EQ(w.buffered(), 4u);                                // one block
    ASSERT_TRUE(other.flush());
    EXPECT_EQ(sink->text, "abcd");
    io::writer out{buffered_writer(sink)};
    collector::force_collect(true);
    ASSERT_TRUE(out.write(std::string("ef")));
    ASSERT_TRUE(out.close());                                   // flushed by its close
    EXPECT_EQ(sink->text, "abcdef");

    buffered_reader none;
    EXPECT_FALSE(none);
    EXPECT_FALSE(io::reader(none));
    EXPECT_FALSE(io::writer(buffered_writer()));
}


namespace {
    // n lines of 64 bytes, the new line counted, in an io::buffer
    io::buffer buffer_of_lines(size_t n) {
        std::string line(63, 'l');
        line += '\n';
        io::buffer b;
        for (size_t i = 0; i < n; ++i) {
            (void)b.write(line);
        }
        return b;
    }

    // The managed bytes of the frame a call `r.async_read_line()` makes, on
    // this thread, before its task starts (one never started reads nothing)
    size_t async_line_frame_bytes() {
        buffered_reader r(io::reader(buffer_of_lines(1)));
        memory_meter m;
        {
            auto t = r.async_read_line();
        }
        m.stop();
        return m.managed().allocated_bytes;
    }
}

// The managed memory of the lines async_read_line gives, n and 4n lines of
// 64 bytes of an io::buffer, counted over every thread (the task runs on a
// worker; managed memory is counted in Debug only): a line in the block is
// the frame of its one task (the line a slice of the block, nothing
// copied), a refill (8 KB, 128 lines) a few frames more, a share of 32
// bytes a line (Debug: a frame of 512 B, 525.5 B a line measured). On
// f923d6e62 a line made two frames (read_line's and read_until's): 1541.5
// B a line against the same bound of 544
TEST(IoBuffered_Tests, AnAsyncLineInTheBlockCostsTheFrameOfItsTask) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed allocations are counted in Debug builds only";
    }
    const double frame = double(async_line_frame_bytes());
    ASSERT_GT(frame, 0);
    const double bound = frame + 32;
    auto f = [](const io::buffer& text) {
        return sgcl::async::spawn([](io::buffer text) -> task<size_t> {
            buffered_reader r{io::reader(text)};
            size_t n = 0;
            for (;;) {
                auto l = co_await r.async_read_line();
                if (!l || !*l) {
                    co_return n;
                }
                n += (**l).size() == 63;
            }
        }(text)).wait();
    };
    const auto r = memory_linearity::measure(buffer_of_lines, f, memory_linearity::Options{.n = 4096, .peak_per_unit = bound, .allocated_per_unit = bound, .process_wide = true});
    std::printf("a task's frame %.0f B; %s\n", frame, r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
    sgcl::async::scheduler::stop();
}

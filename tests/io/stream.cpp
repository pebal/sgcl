//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>

using namespace sgcl::async;

#include <mutex>
#include <string_view>
#include <thread>
#include <vector>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;

    std::string_view as_text(std::span<const byte> b) {
        return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
    }

    // A reader that hands out its text in pieces of at most n bytes
    class dribble final : public io::mixin::reader<dribble> {
    public:
        using families = sgcl::families<io::family::reader>;

        dribble(std::string_view s, size_t n) : _s(s), _n(n) {}

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), _n, _s.size()});
            std::memcpy(out.data(), _s.data(), k);
            _s.remove_prefix(k);
            return k;
        }

        task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        std::string_view _s;
        size_t _n;
    };

    // A reader that fails after its text
    class failing final : public io::mixin::reader<failing> {
    public:
        using families = sgcl::families<io::family::reader>;

        explicit failing(std::string_view s) : _s(s) {}

        expected<size_t, io::error> read(span<byte> out) {
            if (_s.empty()) {
                return sgcl::unexpected(error(std::make_error_code(std::errc::io_error), "read", "failing"));
            }
            size_t k = std::min(out.size(), _s.size());
            std::memcpy(out.data(), _s.data(), k);
            _s.remove_prefix(k);
            return k;
        }

        task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        std::string_view _s;
    };
}

TEST(IoStream_Tests, ErrorCarriesOpPathAndCode) {
    error e(std::make_error_code(std::errc::no_such_file_or_directory), "open", "log.txt");
    EXPECT_TRUE(e.is_not_found());
    EXPECT_FALSE(e.is_permission());
    EXPECT_EQ(e.op(), "open");
    EXPECT_EQ(e.path(), "log.txt");
    EXPECT_EQ(std::string_view(e.message()).substr(0, 14), "open log.txt: ");
    error eof(errc::unexpected_eof, "read");
    EXPECT_TRUE(eof.is_eof());
    EXPECT_EQ(eof.code().category().name(), std::string_view("io"));
    EXPECT_EQ(std::string_view(eof.message()), "read: unexpected end of stream");
    EXPECT_EQ(std::string_view(error(errc::invalid_path, "", "x").message()), "x: invalid path");   // no operation: no space before the path
    EXPECT_EQ(std::string_view(error(errc::invalid_path, "").message()), "invalid path");
    EXPECT_TRUE(error(errc::closed, "x").is_closed());
    EXPECT_TRUE(error(std::make_error_code(std::errc::operation_would_block), "x").is_timeout());
}

TEST(IoStream_Tests, BufferReadsWhatWasWritten) {
    buffer b;
    EXPECT_TRUE(b.empty());
    ASSERT_TRUE(b.write("hello "));
    ASSERT_TRUE(b.write("world"));
    EXPECT_EQ(b.size(), 11u);
    EXPECT_EQ(b.text(), "hello world");
    byte out[5];
    auto r = b.read(out);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 5u);
    EXPECT_EQ(as_text(std::span<const byte>(out, 5)), "hello");
    EXPECT_EQ(b.text(), " world");
    auto all = b.read_all_text();
    ASSERT_TRUE(all);
    EXPECT_EQ(std::string_view(*all), " world");
    EXPECT_TRUE(b.empty());
    r = b.read(out);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 0u);   // the end
    b.write("again");
    auto taken = b.release();
    EXPECT_EQ(as_text(std::span<const byte>(taken.data(), taken.size())), "again");
    EXPECT_TRUE(b.empty());
}

// A buffer seeks as a file does, for writing: a write in the middle
// overwrites and runs on, one past the end fills the gap with zeros, the
// position follows the end until moved, and a read moves it back with the
// bytes it takes; a seek before the start is invalid_argument
TEST(IoStream_Tests, ABufferSeeksAsAFile) {
    buffer b;
    ASSERT_TRUE(b.write("0123456789"));
    EXPECT_EQ(value_of(b.tell()), 10u);
    EXPECT_EQ(value_of(b.seek(2)), 2u);
    ASSERT_TRUE(b.write("ab"));
    EXPECT_EQ(value_of(b.tell()), 4u);
    EXPECT_EQ(b.text(), "01ab456789");
    EXPECT_EQ(value_of(b.seek(-2, seek_from::end)), 8u);
    ASSERT_TRUE(b.write("XYZW"));   // over the last two bytes and on
    EXPECT_EQ(b.text(), "01ab4567XYZW");
    EXPECT_EQ(value_of(b.seek(3, seek_from::end)), 15u);
    ASSERT_TRUE(b.write("!"));
    EXPECT_EQ(b.text(), std::string("01ab4567XYZW\0\0\0!", 16));
    EXPECT_EQ(value_of(b.seek(-1, seek_from::current)), 15u);
    ASSERT_TRUE(b.rewind());
    ASSERT_TRUE(b.write("#"));
    EXPECT_EQ(b.text().as_string_view().substr(0, 3), "#1a");
    byte out[4];
    ASSERT_EQ(value_of(b.read(out)), 4u);   // the position (1) moves back with them, to the front
    EXPECT_EQ(value_of(b.tell()), 0u);
    EXPECT_EQ(value_of(b.seek(0, seek_from::end)), 12u);
    ASSERT_TRUE(b.write("."));      // at the end again: appends
    EXPECT_EQ(b.text(), std::string("4567XYZW\0\0\0!.", 13));
    auto bad = b.seek(-1);
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), std::make_error_code(std::errc::invalid_argument));
    EXPECT_EQ(b.size(), 13u);   // the buffer's own size() (the mixin's is hidden)
}

// write takes a string, a text slice (a piece of a string, a line of a
// buffered reader), a literal and a std::string_view, each written from
// where it lies
TEST(IoStream_Tests, WriteTextTakesAStringASliceALiteralAndAStdView) {
    buffer b;
    string s = "alpha beta";
    const char* p = "!";
    ASSERT_TRUE(b.write(s));
    ASSERT_TRUE(b.write(s.as_slice(6)));
    ASSERT_TRUE(b.write("x"));
    ASSERT_TRUE(b.write(p));
    std::string std_text = "?";
    ASSERT_TRUE(b.write(std_text));                 // a std::string, through its view
    ASSERT_TRUE(b.write(std::string_view(std_text).substr(0, 0)));
    EXPECT_EQ(b.text(), "alpha betabetax!?");
    auto t = sgcl::async::spawn([b, s]() -> task<size_t> {
        size_t total = *co_await b.async_write(s.as_slice(0, 5));
        total += *co_await b.async_write("y");
        co_return total;
    });
    EXPECT_EQ(t.wait(), 6u);
    EXPECT_EQ(b.text(), "alpha betabetax!?alphay");
    sgcl::async::scheduler::stop();
}

TEST(IoStream_Tests, CharArraysStopAtTheirEnd) {
    // an array filled to the brim has no NUL: what follows it in memory
    // is not written (strlen read on into it)
    buffer b;
    struct {
        char full[4];
        char after[4];
    } s = {{'a', 'b', 'c', 'd'}, {'x', 'y', 'z', 0}};
    ASSERT_EQ(value_of(b.write(s.full)), 4u);
    EXPECT_EQ(b.text(), "abcd");
    char padded[8] = "ef";                                          // up to the first NUL
    ASSERT_EQ(value_of(b.write(padded)), 2u);
    ASSERT_EQ(value_of(b.write("g\0h")), 1u);                  // a literal likewise
    char* mutable_pointer = padded;
    const char* pointer = padded;
    ASSERT_EQ(value_of(b.write(mutable_pointer)), 2u);          // a pointer to its NUL
    ASSERT_EQ(value_of(b.write(pointer)), 2u);
    char room[8] = {'i', 'j'};
    ASSERT_EQ(value_of(b.write(string_view(room, 2))), 2u);    // a view of mutable characters
    EXPECT_EQ(b.text(), "abcdefgefefij");
    auto t = sgcl::async::spawn([b, &s]() -> task<size_t> {
        co_return *co_await b.async_write(s.full);
    });
    EXPECT_EQ(t.wait(), 4u);
    sgcl::async::scheduler::stop();
}

TEST(IoStream_Tests, WriteByteOnAThreadAndInATask) {
    buffer b;
    ASSERT_EQ(value_of(b.write(byte('a'))), 1u);
    auto t = sgcl::async::spawn([b]() -> task<size_t> {
        co_return *co_await io::async_write(b, byte('b'));
    });
    EXPECT_EQ(t.wait(), 1u);
    EXPECT_EQ(b.text(), "ab");
    sgcl::async::scheduler::stop();
}

// One-byte writes take their own road while the buffer has room (a store,
// no range insert): the same bytes as through a slice, at the capacity's
// edge (the room full, then grown), after reads consumed the front (the
// slide), and at a write position a seek moved back (an overwrite, never an
// append). Expected values: the bytes written, in order, by construction
TEST(IoStream_Tests, OneByteWritesAtTheEdgesOfTheRoom) {
    buffer b;
    b.reserve(4);
    std::string want;
    for (int i = 0; i < 40; ++i) {   // past the reserved room, through the growths
        ASSERT_EQ(value_of(b.write(byte('a' + i % 26))), 1u);
        want += char('a' + i % 26);
    }
    EXPECT_EQ(b.text(), want);
    byte out[30];
    ASSERT_EQ(value_of(b.read(span<byte>(out, 30))), 30u);   // the front consumed: the next writes may slide
    want.erase(0, 30);
    for (int i = 0; i < 100; ++i) {
        ASSERT_EQ(value_of(b.write(byte('0' + i % 10))), 1u);
        want += char('0' + i % 10);
    }
    EXPECT_EQ(b.text(), want);
    EXPECT_EQ(b.size(), want.size());
    ASSERT_EQ(value_of(b.seek(2)), 2u);   // a write position inside: overwrites
    ASSERT_EQ(value_of(b.write(byte('X'))), 1u);
    want[2] = 'X';
    EXPECT_EQ(b.text(), want);
    EXPECT_EQ(b.size(), want.size());
}

// Writes of many bytes take the same road while they fit the room (a copy
// into the capacity, no range insert): an empty write, a write that fills
// the room exactly, one byte past it (the growth), a write after reads
// consumed the front and wider than the room (the slide), the buffer's own
// bytes with room to spare and without, and a write at a position a seek
// moved back. Expected values: the bytes written, in order, by construction
TEST(IoStream_Tests, WritesAtTheEdgesOfTheRoom) {
    const std::string_view letters = "abcdefghijklmnopqrstuvwxyz";
    auto piece = [&](size_t from, size_t n) {
        return std::span<const byte>(reinterpret_cast<const byte*>(letters.data()) + from, n);
    };
    buffer b;
    b.reserve(16);
    std::string want;
    EXPECT_EQ(value_of(b.write(std::span<const byte>())), 0u);   // nothing: nothing changes
    EXPECT_EQ(b.size(), 0u);
    ASSERT_EQ(value_of(b.write(piece(0, 10))), 10u);
    ASSERT_EQ(value_of(b.write(piece(10, 6))), 6u);   // the room filled exactly
    want = "abcdefghijklmnop";
    EXPECT_EQ(b.text(), want);
    EXPECT_EQ(value_of(b.write(std::span<const byte>())), 0u);   // a full room, nothing written
    ASSERT_EQ(value_of(b.write(piece(16, 1))), 1u);   // one byte past the room: grown
    want += 'q';
    EXPECT_EQ(b.text(), want);
    byte out[12];
    ASSERT_EQ(value_of(b.read(out)), 12u);   // the front consumed
    want.erase(0, 12);
    ASSERT_EQ(value_of(b.write(piece(0, 26))), 26u);   // wider than any room left
    want += letters;
    EXPECT_EQ(b.text(), want);
    EXPECT_EQ(b.size(), want.size());

    buffer c;
    c.reserve(64);
    ASSERT_EQ(value_of(c.write(piece(0, 5))), 5u);
    ASSERT_EQ(value_of(c.write(c.data())), 5u);   // its own bytes, with room to spare
    EXPECT_EQ(c.text(), "abcdeabcde");
    for (int i = 0; i < 4; ++i) {   // its own bytes, until the room runs out and it grows
        const size_t held = c.size();
        ASSERT_EQ(value_of(c.write(c.data())), held);
    }
    std::string fives;
    for (int i = 0; i < 32; ++i) {
        fives += "abcde";
    }
    EXPECT_EQ(c.text(), fives);
    ASSERT_EQ(value_of(c.seek(1)), 1u);   // a write position inside: overwrites, never appends
    ASSERT_EQ(value_of(c.write(piece(23, 3))), 3u);
    fives.replace(1, 3, "xyz");
    EXPECT_EQ(c.text(), fives);
}

namespace {
    // n bytes of a pattern with no short period, so a byte copied from the
    // wrong place shows
    std::string pattern_of(size_t n) {
        std::string s(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            s[i] = char((i * 131 + i / 251 + 7) & 0xff);
        }
        return s;
    }

    std::span<const byte> bytes_in(std::string_view s) {
        return std::span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // The lengths: the inline copies below 32 bytes, 32 and past it (the
    // out-of-line copy), past 128 and 4096 (its loop, libc), and past a
    // block of 64 KiB (a large object)
    constexpr size_t AliasLengths[] = {1, 3, 20, 31, 32, 33, 40, 100, 129, 300, 5000, 70000};
}

// A slice of a buffer's own bytes written back into it (an argument that is
// part of the object, RULES §7): the slice holds the buffer's block as its
// owner, so after clear(), or after reads took every byte (the buffer clears
// itself), it still views that block past the buffer's new size, where the
// write puts its bytes; the bytes written are the ones the slice held at the
// call, as Go's copy and pwrite give, whether they lie after the place they
// go to (a clear(), then the slice) or before it (some bytes written first),
// through write, a write at a position a seek set (inside what is held, and
// past it, where the gap of zeros covers the slice) and async_write.
// Expected values: the bytes the slice held, copied just before the call
TEST(IoStream_Tests, ItsOwnBytesWrittenBackAfterClear) {
    for (size_t n : AliasLengths) {
        SCOPED_TRACE(n);
        for (size_t off : {size_t(0), size_t(1), size_t(10)}) {
            SCOPED_TRACE(off);
            buffer b(bytes_in(pattern_of(off + n + 5)));
            auto s = b.data().subslice(off, n);
            b.clear();
            std::string want(as_text(s));
            ASSERT_EQ(value_of(b.write(s)), n);   // the slice after the place it goes to
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        {
            buffer b(bytes_in(pattern_of(n + 10)));
            auto s = b.data().subslice(10);
            std::vector<byte> out(n + 10);
            ASSERT_EQ(value_of(b.read_full(out)), n + 10);   // every byte read: the buffer cleared itself
            std::string want(as_text(s));
            ASSERT_EQ(value_of(b.write(s)), n);
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        {
            buffer b(bytes_in(pattern_of(n + 20)));
            auto s = b.data().subslice(0, n);
            b.clear();
            ASSERT_EQ(value_of(b.write("0123456789")), 10u);   // over the slice's first bytes
            std::string want = "0123456789" + std::string(as_text(s));
            ASSERT_EQ(value_of(b.write(s)), n);   // the slice before the place it goes to
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        for (size_t at : {size_t(2), size_t(30)}) {   // inside the ten bytes held; past them, a gap over the slice
            SCOPED_TRACE(at);
            buffer b(bytes_in(pattern_of(n + 40)));
            auto s = b.data().subslice(10, n);
            b.clear();
            ASSERT_EQ(value_of(b.write("0123456789")), 10u);
            ASSERT_EQ(value_of(b.seek(int64_t(at))), at);
            std::string want = "0123456789";   // what is held, zeros up to the position, the slice over it from there
            want.resize(std::max(want.size(), at + n), '\0');
            want.replace(at, n, as_text(s));
            ASSERT_EQ(value_of(b.write(s)), n);
            EXPECT_TRUE(b.text().as_string_view() == want);
            EXPECT_EQ(value_of(b.tell()), at + n);
        }
        {
            buffer b(bytes_in(pattern_of(n + 15)));
            auto s = b.data().subslice(15);
            b.clear();
            std::string want(as_text(s));
            auto t = sgcl::async::spawn([b, s]() -> task<size_t> {
                co_return value_of(co_await b.async_write(s));
            });
            EXPECT_EQ(t.wait(), n);
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
    }
    sgcl::async::scheduler::stop();
}

// A slice of the bytes a buffer holds appended to it, or written at a
// position inside them: with room to spare (the copy into the tail), without
// it (the growth), after reads took the front (the slide), and over
// themselves at a position a seek set. Expected values: the bytes the slice
// held, copied just before the call
TEST(IoStream_Tests, ItsLiveBytesWrittenBack) {
    for (size_t n : AliasLengths) {
        SCOPED_TRACE(n);
        {
            buffer b(bytes_in(pattern_of(n)));
            b.reserve(4 * n);   // room to spare
            std::string want = pattern_of(n);
            ASSERT_EQ(value_of(b.write(b.data())), n);
            want += want;
            EXPECT_TRUE(b.text().as_string_view() == want);
            auto s = b.data().subslice(n / 2, n);
            want += std::string(as_text(s));
            ASSERT_EQ(value_of(b.write(s)), n);
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        {
            buffer b(bytes_in(pattern_of(n)));   // no room: the vector grows
            std::string want = pattern_of(n);
            ASSERT_EQ(value_of(b.write(b.data())), n);
            want += want;
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        {
            buffer b(bytes_in(pattern_of(n + 8)));
            std::vector<byte> out(8);
            ASSERT_EQ(value_of(b.read_full(out)), 8u);   // the front taken: an append past the room slides
            std::string want = pattern_of(n + 8).substr(8);
            ASSERT_EQ(value_of(b.write(b.data())), n);
            want += want;
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
        {
            buffer b(bytes_in(pattern_of(n + 4)));
            b.reserve(4 * n + 8);
            ASSERT_EQ(value_of(b.seek(2)), 2u);   // over themselves, two bytes on
            auto s = b.data();
            std::string want = pattern_of(n + 4);
            want = want.substr(0, 2) + want;
            ASSERT_EQ(value_of(b.write(s)), n + 4);
            EXPECT_TRUE(b.text().as_string_view() == want);
        }
    }
}

// Go's ReadFull: the buffer filled, its size; the stream ending part way,
// errc::unexpected_eof with the bytes read (the error's count, Go's n);
// ending before the first byte, the end of the stream, a read of 0 (Go's
// io.EOF), which a loop over records ends on
TEST(IoStream_Tests, ReadFullAndUnexpectedEof) {
    sgcl::tracked_ptr d = make_tracked<dribble>("abcdefgh", 3);
    byte out[6];
    auto r = d->read_full(out);
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, 6u);
    EXPECT_EQ(as_text(std::span<const byte>(out, 6)), "abcdef");
    r = d->read_full(out);   // two bytes left, six asked
    ASSERT_FALSE(r);
    EXPECT_TRUE(r.error().is_eof());
    EXPECT_EQ(r.error().code(), errc::unexpected_eof);
    EXPECT_EQ(r.error().count(), 2u);
    EXPECT_EQ(as_text(std::span<const byte>(out, 2)), "gh");
    EXPECT_EQ(value_of(d->read_full(out)), 0u);   // nothing left: the end
    EXPECT_EQ(value_of(d->read_full(slice<byte>())), 0u);   // nothing asked, nothing missing
    EXPECT_EQ(error(errc::closed, "read").count(), 0u);

    sgcl::tracked_ptr records = make_tracked<dribble>("aabbcc", 4);
    std::string seen;
    for (;;) {
        byte rec[2];
        auto n = io::read_full(records, rec);
        ASSERT_TRUE(n);
        if (*n == 0) {
            break;
        }
        seen += as_text(std::span<const byte>(rec, 2));
        seen += '|';
    }
    EXPECT_EQ(seen, "aa|bb|cc|");
}

TEST(IoStream_Tests, ReadAllGrowsPastTheFirstBlock) {
    std::string big(3 * sgcl::config::io_buffer_size + 17, 'x');
    sgcl::tracked_ptr d = make_tracked<dribble>(big, 1000);
    auto r = d->read_all();
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), big.size());
    EXPECT_TRUE(std::all_of(r->begin(), r->end(), [](byte b) { return b == byte('x'); }));
    sgcl::tracked_ptr f = make_tracked<failing>("partial");
    auto e = f->read_all();
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), std::make_error_code(std::errc::io_error));
}

TEST(IoStream_Tests, CopyMovesEverything) {
    std::string big(2 * sgcl::config::io_copy_buffer_size + 5, 'y');
    sgcl::tracked_ptr src = make_tracked<dribble>(big, 7000);
    buffer dst;
    auto n = copy(dst, src);
    ASSERT_TRUE(n);
    EXPECT_EQ(*n, big.size());
    EXPECT_EQ(dst.size(), big.size());
    buffer src2(std::string_view("abc"));
    buffer dst2;
    EXPECT_EQ(value_of(dst2.copy_from(src2)), 3u);
    EXPECT_EQ(dst2.text(), "abc");
    EXPECT_EQ(value_of(src2.copy_to(discard)), 0u);
}

TEST(IoStream_Tests, LimitTeeMulti) {
    buffer src(std::string_view("0123456789"));
    sgcl::tracked_ptr lim = make_tracked<limit_reader>(src, 4);
    auto r = lim->read_all_text();
    ASSERT_TRUE(r);
    EXPECT_EQ(std::string_view(*r), "0123");
    EXPECT_EQ(lim->remaining(), 0u);
    EXPECT_EQ(src.text(), "456789");

    buffer seen;
    sgcl::tracked_ptr tee = make_tracked<tee_reader>(src, seen);
    EXPECT_EQ(std::string_view(value_of(tee->read_all_text())), "456789");
    EXPECT_EQ(seen.text(), "456789");

    sgcl::vector<reader> parts;
    parts.push_back(make_tracked<buffer>(std::string_view("ab")));
    parts.push_back(make_tracked<buffer>(std::string_view("")));
    parts.push_back(make_tracked<dribble>("cde", 1));
    sgcl::tracked_ptr multi = make_tracked<multi_reader>(std::move(parts));
    EXPECT_EQ(std::string_view(value_of(multi->read_all_text())), "abcde");

    buffer w1, w2;
    sgcl::vector<writer> ws;
    ws.push_back(w1);
    ws.push_back(w2);
    sgcl::tracked_ptr mw = make_tracked<multi_writer>(std::move(ws));
    EXPECT_EQ(value_of(mw->write("both")), 4u);
    EXPECT_EQ(w1.text(), "both");
    EXPECT_EQ(w2.text(), "both");
}

TEST(IoStream_Tests, AsyncFormsOnTheScheduler) {
    auto t = sgcl::async::spawn([]() -> task<std::string> {
        sgcl::tracked_ptr src = make_tracked<dribble>("async copy of some text", 5);
        buffer dst;
        auto n = co_await async_copy(dst, src);
        if (!n || *n != 23) {
            co_return "copy failed";
        }
        auto all = co_await dst.async_read_all_text();
        if (!all) {
            co_return "read failed";
        }
        vector<byte> out(4);   // an async read keeps its buffer: a managed one
        sgcl::tracked_ptr d2 = make_tracked<dribble>("xy", 1);
        auto full = co_await d2->async_read_full(out.as_slice());
        if (full || !full.error().is_eof() || full.error().count() != 2) {
            co_return "read_full should fail after 2 bytes";
        }
        auto end = co_await d2->async_read_full(out.as_slice());
        if (!end || *end != 0) {
            co_return "read_full at the end should be 0";
        }
        co_return all->str();
    }());
    EXPECT_EQ(t.wait(), "async copy of some text");
    sgcl::async::scheduler::stop();
}

// A task's copy from a buffer hands over what it holds in one write, as
// the blocking copy does (write_to, async_write_to), not a block at a time
TEST(IoStream_Tests, ATasksCopyFromABufferIsOneWrite) {
    std::string text(70000, 'b');
    buffer src{std::string_view(text)};
    int writes = 0;
    size_t written = 0;
    auto t = sgcl::async::spawn(io::async_copy([&](slice<const byte> b) -> task<expected<size_t, io::error>> {
        ++writes;
        written += b.size();
        co_return b.size();
    }, src));
    EXPECT_EQ(value_of(t.wait()), 70000u);
    EXPECT_EQ(writes, 1);
    EXPECT_EQ(written, 70000u);
    EXPECT_TRUE(src.empty());
    sgcl::async::scheduler::stop();
}

// What io takes as a stream: a type that declares the family and has the
// method, a callable of the same shape, by tracked_ptr or as a temporary;
// the async half a stream lacks is made by the value (DESIGN 763: a task's
// copy of a source with read alone runs the read on the blocking pool)
TEST(IoStream_Tests, AnythingWithTheMethodOrACallable) {
    struct only_sync {
        using families = sgcl::families<io::family::reader>;
        expected<size_t, io::error> read(span<byte> b) { return b.empty() ? 0 : (b[0] = byte('s'), n++ < 3 ? 1 : 0); }
        int n = 0;
    };
    static_assert(sgcl::req::declares<only_sync, io::family::reader> && !io::detail::AsyncReads<only_sync>);
    static_assert(sgcl::req::declares<buffer, io::family::writer> && io::detail::AsyncWrites<io::detail::BufferState>);
    static_assert(!std::is_constructible_v<reader, buffer*>);          // no raw pointer: a handle, a tracked_ptr or a temporary
    static_assert(!std::is_constructible_v<reader, only_sync&>);       // no lvalue of a plain object: make_tracked
    static_assert(std::is_constructible_v<reader, sgcl::tracked_ptr<only_sync>> && std::is_constructible_v<reader, only_sync&&>);
    sgcl::tracked_ptr s = make_tracked<only_sync>();
    buffer out;
    ASSERT_EQ(value_of(io::copy(out, s)), 3u);
    EXPECT_EQ(out.text(), "sss");
    int left = 2;
    ASSERT_EQ(value_of(io::copy(out, [&](span<byte> b) -> size_t { if (!left) return 0; --left; b[0] = byte('!'); return 1; })), 2u);
    std::string seen;
    ASSERT_EQ(value_of(io::copy([&](span<const byte> b) { seen.append(reinterpret_cast<const char*>(b.data()), b.size()); }, out)), 5u);
    EXPECT_EQ(seen, "sss!!");
    // a task's copy between a buffer and a callable returning a task
    buffer src(std::string_view("task"));
    std::string got;
    auto t = sgcl::async::spawn(io::async_copy([&](slice<const byte> b) -> task<expected<size_t, io::error>> {
        got.append(reinterpret_cast<const char*>(b.data()), b.size());
        co_return b.size();
    }, src));
    EXPECT_EQ(value_of(t.wait()), 4u);
    EXPECT_EQ(got, "task");
    sgcl::async::scheduler::stop();
}

// A handle holds any stream; the half it lacks is made from the other,
// and only there
TEST(IoStream_Tests, HandlesAndTheHalfTheyMake) {
    struct only_sync {
        using families = sgcl::families<io::family::reader>;
        expected<size_t, io::error> read(span<byte> b) { return done ? 0 : (done = true, b[0] = byte('x'), size_t(1)); }
        bool done = false;
    };
    sgcl::tracked_ptr s = make_tracked<only_sync>();
    reader r = s;
    EXPECT_TRUE(r.has_read());
    EXPECT_FALSE(r.has_async_read());
    vector<byte> b(4);                                    // an async read keeps its buffer: a managed one
    auto t = sgcl::async::spawn(r.async_read(b.as_slice()));   // on the blocking pool
    EXPECT_EQ(value_of(t.wait()), 1u);
    EXPECT_EQ(b[0], byte('x'));
    buffer buf(std::string_view("abc"));
    reader held = buf;                                    // the buffer kept by the handle
    EXPECT_TRUE(held.has_read() && held.has_async_read());
    EXPECT_EQ(held.fd(), -1);
    EXPECT_EQ(value_of(held.read_all_text()), "abc");
    writer w = make_tracked<buffer>();                    // a unique_ptr from make_tracked: held, not lost
    EXPECT_EQ(value_of(w.write("kept")), 4u);
    EXPECT_TRUE(w.close());                               // a buffer has no close: nothing to close
    writer w2 = w;
    EXPECT_TRUE(w == w2);                                 // the same stream
    sgcl::tracked_ptr owned = make_tracked<buffer>(std::string_view("own"));   // a tracked_ptr: the value holds the object by it
    reader over_unique = owned;
    static_assert(!std::is_constructible_v<reader, decltype(make_tracked<buffer>())&>);   // an lvalue unique_ptr does not bind: moved in, or a tracked_ptr
    EXPECT_EQ(value_of(over_unique.read_all_text()), "own");
    writer out = io::stdout;
    EXPECT_EQ(out.fd(), 1);
    EXPECT_EQ(io::stdout.fd(), 1);
    sgcl::async::scheduler::stop();
}

// A value's async form throws std::logic_error at the call on an empty
// value, before a task is made, and so is not noexcept (DESIGN 781); what
// the task's body throws is the task's
static_assert(!noexcept(std::declval<const io::reader&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::reader&>().async_close()));
static_assert(!noexcept(std::declval<const io::writer&>().async_write(std::declval<const slice<const byte>&>())));
static_assert(!noexcept(std::declval<const io::writer&>().async_close()));
// A handle's async form throws std::logic_error at the call on an empty
// handle, before a task is made, and so is not noexcept (DESIGN 780)
static_assert(!noexcept(std::declval<const io::buffered_reader&>().async_close()));
static_assert(!noexcept(std::declval<const io::buffered_writer&>().async_close()));

// A null pointer makes an empty handle, as an empty one does: a pointer to
// a library's handle (whose state it would read) and to any other stream,
// a tracked_ptr, a root_ptr and an lvalue unique_ptr from make_tracked
TEST(IoStream_Tests, ANullPointerMakesAnEmptyHandle) {
    // empty: false, and every other operation the logic_error of an empty value (DESIGN 781)
    auto empty = [](const reader& r, const writer& w) {
        auto throws = [](auto f) {
            try {
                (void)f();
            } catch (const std::logic_error&) {
                return true;
            }
            return false;
        };
        return !r && !w && throws([&] { return r.fd(); }) && throws([&] { return w.fd(); }) && throws([&] { return r.close(); })
               && throws([&] { return w.close(); }) && throws([&] { return r.has_read(); }) && throws([&] { return w.has_write(); });
    };
    sgcl::tracked_ptr<buffer> none;
    EXPECT_TRUE(empty(none, none));
    EXPECT_TRUE(empty(sgcl::tracked_ptr<buffer>(), sgcl::tracked_ptr<buffer>()));
    sgcl::root_ptr<buffer> rooted;
    EXPECT_TRUE(empty(rooted, rooted));
    EXPECT_TRUE(empty(decltype(make_tracked<buffer>())(), decltype(make_tracked<buffer>())()));   // an empty unique_ptr, moved in
    sgcl::tracked_ptr<io::file> no_file;
    EXPECT_TRUE(empty(no_file, no_file));
    decltype(make_tracked<dribble>("", 1)) no_stream;
    EXPECT_FALSE(reader(std::move(no_stream)));
    sgcl::tracked_ptr<dribble> no_tracked;
    EXPECT_FALSE(reader(no_tracked));
}

TEST(IoStream_Tests, TransformReaderInBothForms) {
    buffer src(std::string_view("abc"));
    auto upper = [](span<byte> b) { for (auto& c : b) c = byte(std::toupper(int(c))); };
    transform_reader up(src, upper);
    EXPECT_EQ(value_of(up.read_all_text()), "ABC");
    buffer src2(std::string_view("def"));
    sgcl::tracked_ptr up2 = make_tracked<transform_reader<decltype(upper)>>(src2, upper);
    auto t = sgcl::async::spawn(up2->async_read_all_text());
    EXPECT_EQ(value_of(t.wait()), "DEF");
    sgcl::async::scheduler::stop();
}

// print and println: the pattern and its values on a writer, a new line
// after println's, one value with no pattern, a pattern read at run time
// printed only when it fits; the names are sgcl's too
TEST(IoStream_Tests, PrintAndPrintln) {
    sgcl::tracked_ptr b = sgcl::make_tracked<io::buffer>();
    io::println(b, "{} items", 3);
    io::print(b, "a{}", 'b');
    sgcl::println(b, "");
    EXPECT_EQ(b->text(), "3 items\nab\n");
    // the forms on the standard streams compile and run
    sgcl::print("");
    sgcl::eprint("");
    sgcl::string name = "x";
    (void)name;
    EXPECT_TRUE(io::print(sgcl::txt::runtime(""), 1) || true);
    EXPECT_FALSE(io::print(sgcl::txt::runtime("{} {}"), 1));
}

// io::buffer is a handle: copies share one buffer; an empty buffer makes
// its state on first use, and a copy of an empty one makes it in the
// buffer copied first, so that both copies see the same bytes; a stream
// made of a temporary buffer keeps its state
TEST(IoStream_Tests, TheBufferIsAHandle) {
    static_assert(sizeof(buffer) == sizeof(sgcl::tracked_ptr<void>));
    buffer empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.size(), 0u);
    byte out[4];
    EXPECT_EQ(value_of(empty.read(out)), 0u);                          // a read of nothing
    buffer copy = empty;                                       // the one state, made by the constructor
    ASSERT_TRUE(empty.write("ab"));
    ASSERT_TRUE(copy.write("cd"));
    EXPECT_EQ(empty.text(), "abcd");
    EXPECT_EQ(copy.text(), "abcd");
    EXPECT_TRUE(copy == empty);
    buffer assigned;
    buffer blank;
    assigned = blank;                                          // assignment likewise
    ASSERT_TRUE(blank.write("x"));
    EXPECT_EQ(assigned.text(), "x");

    io::writer w{buffer()};                                    // a temporary: the writer holds its state
    sgcl::collector::force_collect(true);
    ASSERT_TRUE(w.write(std::string("kept")));
    buffer target;
    io::writer to_target = target;                             // an empty buffer as a stream: shared
    ASSERT_TRUE(to_target.write(std::string("shared")));
    EXPECT_EQ(target.text(), "shared");

    buffer raced;                                              // two threads copy one empty buffer: one state
    buffer first, second;
    std::thread t1([&] { first = raced; });
    std::thread t2([&] { second = raced; });
    t1.join();
    t2.join();
    EXPECT_TRUE(first == raced);
    EXPECT_TRUE(second == raced);
    EXPECT_FALSE(buffer() == buffer());                        // two buffers made apart are two buffers, empty or not
}

// A default buffer has its state from the constructor: a copy shares it,
// and eight threads writing through copies of one default buffer, made
// while none of them has written yet, write into the one state. The state
// was once made lazily by a compare-exchange on the word of the buffer
// copied — a write of another handle's tracked word from the copy, racing
// the plain loads of the others (DESIGN)
TEST(IoStream_Tests, CopiesOfADefaultBufferShareItsState) {
    buffer original;
    buffer copy = original;
    ASSERT_TRUE(copy.write("x"));
    EXPECT_EQ(original.text(), "x");                           // the write through the copy, seen in the original
    original.clear();
    constexpr int Threads = 8, Writes = 1000;
    buffer shared;                                             // never written before the threads copy it
    std::mutex m;                                              // the buffer is one state, not a concurrent one: the writes one at a time
    std::vector<std::thread> threads;
    for ([[maybe_unused]] int t : range(Threads)) {
        threads.emplace_back([&] {
            buffer mine = shared;                              // eight copies made at once
            for (int i = 0; i < Writes; ++i) {
                std::lock_guard lock(m);
                (void)mine.write(byte(1));
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    auto d = shared.data();
    size_t sum = 0;
    for (auto b : d) {
        sum += size_t(b);
    }
    EXPECT_EQ(sum, size_t(Threads * Writes));
}

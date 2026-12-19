//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The operations of io's interface values on an empty value (DESIGN 781).
// A value made by its default constructor, of a null tracked_ptr, of an
// empty unique_ptr, of an empty handle or of an empty stream, or a copy of
// one: operator bool is false and == compares (two empty values are equal);
// every other operation of io::reader, io::writer, io::stream,
// io::random_source and io::fs, close and the observers included, throws
// std::logic_error "sgcl::io::<value>: an operation on an empty value
// (default-constructed)" at the call, the async forms before a task is made,
// the functions of io over values too. On 63320a20d each test of a reader,
// a writer, a stream and a random source ended the process with SIGSEGV (a
// call through the null table), but the observers and close, which answered
// (false, -1, success); an empty fs answered EBADF. A decompressor moved
// from closes nothing, as its page says, now that its emptied input throws.
// io::async_write of one byte to an empty file given as the full class
// threw the file's logic_error inside a noexcept function: std::terminate
// on 63320a20d. The library's constructors that keep a value (io::overlay,
// io::mapped_fs, io::buffered_reader, io::buffered_writer) refuse an empty
// one with std::invalid_argument at the call: on 1afade66b they kept it and
// the value they made threw the empty one's logic_error later. The expected
// answers are the pages'.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/file.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/line_editor.h>
#include <sgcl/io/pty.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/virtual_fs.h>

#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace sgcl;

namespace {
    namespace F = io::family;

    // A block of 8 bytes the operations are given
    struct Block {
        tracked_ptr<array<byte, 8>> block = make_tracked<array<byte, 8>>();

        slice<byte> out() const {
            return slice<byte>(block, block->data(), block->size());
        }

        slice<const byte> in() const {
            return slice<const byte>(block, block->data(), block->size());
        }
    };

    // The message of the logic_error an operation throws, empty when it
    // throws none
    template<class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const std::logic_error& e) {
            return e.what();
        }
        return {};
    }

    std::string empty_message(const char* value) {
        return std::string("sgcl::io::") + value + ": an operation on an empty value (default-constructed)";
    }

    // The minimal members of the program's (MIXINS §9), each made as a
    // null tracked_ptr and an empty unique_ptr
    struct MinReader {
        using families = sgcl::families<F::reader>;

        expected<size_t, io::error> read(span<byte>) {
            return size_t(0);
        }
    };

    struct MinWriter {
        using families = sgcl::families<F::writer>;

        expected<size_t, io::error> write(span<const byte> in) {
            return in.size();
        }
    };

    struct MinStream {
        using families = sgcl::families<F::reader, F::writer, F::closer>;

        expected<size_t, io::error> read(span<byte>) {
            return size_t(0);
        }

        expected<size_t, io::error> write(span<const byte> in) {
            return in.size();
        }

        expected<void, io::error> close() {
            return {};
        }
    };

    struct MinRandom {
        using families = sgcl::families<F::reader_at, F::seeker>;

        expected<size_t, io::error> read_at(span<byte>, uint64_t) {
            return size_t(0);
        }

        expected<uint64_t, io::error> seek(int64_t, io::seek_from) {
            return uint64_t(0);
        }

        expected<uint64_t, io::error> stream_size() {
            return uint64_t(0);
        }
    };

    struct MinFs {
        using families = sgcl::families<F::file_system>;

        expected<io::file_info, io::error> stat(std::string_view) const {
            return io::file_info{};
        }

        expected<vector<io::directory_entry>, io::error> read_dir(std::string_view) const {
            return vector<io::directory_entry>();
        }

        expected<vector<byte>, io::error> read_file(std::string_view) const {
            return vector<byte>();
        }
    };
}

// The throwing forms are not noexcept; bool, ==, the constructors, the
// assignments and the destructor stay noexcept (RULES §4 both ways)
static_assert(!noexcept(std::declval<const io::reader&>().read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::reader&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::reader&>().async_read_full(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::reader&>().async_read_all()));
static_assert(!noexcept(std::declval<const io::reader&>().async_read_all_text()));
static_assert(!noexcept(std::declval<const io::reader&>().async_close()));
static_assert(!noexcept(std::declval<const io::reader&>().async_copy_to(std::declval<io::writer>())));
static_assert(!noexcept(std::declval<const io::reader&>().has_read()));
static_assert(!noexcept(std::declval<const io::reader&>().fd()));
static_assert(!noexcept(std::declval<const io::writer&>().async_write(std::declval<const slice<const byte>&>())));
static_assert(!noexcept(std::declval<const io::writer&>().async_write(byte(1))));
static_assert(!noexcept(std::declval<const io::writer&>().async_close()));
static_assert(!noexcept(std::declval<const io::writer&>().async_copy_from(std::declval<io::reader>())));
static_assert(!noexcept(std::declval<const io::writer&>().has_write()));
static_assert(!noexcept(std::declval<const io::writer&>().fd()));
static_assert(!noexcept(std::declval<const io::stream&>().as_reader()));
static_assert(!noexcept(std::declval<const io::stream&>().async_read(std::declval<const slice<byte>&>())));
static_assert(!noexcept(std::declval<const io::stream&>().async_write(byte(1))));
static_assert(!noexcept(std::declval<const io::stream&>().async_read_all()));
static_assert(!noexcept(std::declval<const io::stream&>().async_close()));
static_assert(!noexcept(std::declval<const io::stream&>().has_async_write()));
static_assert(!noexcept(std::declval<const io::random_source&>().async_read_at(std::declval<const slice<byte>&>(), 0)));
static_assert(!noexcept(std::declval<const io::random_source&>().has_async_read_at()));
static_assert(!noexcept(io::async_read_full(std::declval<io::reader>(), std::declval<slice<byte>>())));
static_assert(!noexcept(io::async_read_all(std::declval<io::reader>())));
static_assert(!noexcept(io::async_read_all_text(std::declval<io::reader>())));
static_assert(!noexcept(io::async_copy(std::declval<io::writer>(), std::declval<io::reader>())));
static_assert(!noexcept(io::async_write(std::declval<io::writer>(), byte(1))));
static_assert(!noexcept(io::async_write(std::declval<io::writer&>(), byte(1))));
static_assert(!noexcept(io::async_write(std::declval<io::file&>(), byte(1))));
static_assert(noexcept(io::async_write(std::declval<io::discard_writer&>(), byte(1))));
static_assert(!noexcept(std::declval<const io::fs&>().exists("x")));

template<class V>
constexpr bool KeepsNoexcept = std::is_nothrow_default_constructible_v<V> && std::is_nothrow_copy_constructible_v<V> && std::is_nothrow_move_constructible_v<V>
                               && std::is_nothrow_copy_assignable_v<V> && std::is_nothrow_move_assignable_v<V> && std::is_nothrow_destructible_v<V>
                               && noexcept(bool(std::declval<const V&>())) && noexcept(std::declval<const V&>() == std::declval<const V&>());

static_assert(KeepsNoexcept<io::reader>);
static_assert(KeepsNoexcept<io::writer>);
static_assert(KeepsNoexcept<io::stream>);
static_assert(KeepsNoexcept<io::random_source>);
static_assert(KeepsNoexcept<io::fs>);
static_assert(std::is_nothrow_constructible_v<io::reader, const io::stream&>);
static_assert(std::is_nothrow_constructible_v<io::writer, const io::stream&>);
static_assert(std::is_nothrow_constructible_v<io::reader, const tracked_ptr<MinReader>&>);
static_assert(std::is_nothrow_constructible_v<io::reader, const io::file&>);
static_assert(!noexcept(io::overlay(std::declval<const io::fs&>(), std::declval<const io::fs&>())));
static_assert(!std::is_nothrow_constructible_v<io::buffered_reader, const io::reader&>);
static_assert(!std::is_nothrow_constructible_v<io::buffered_writer, const io::writer&>);

TEST(IoEmptyValues_Tests, AnEmptyReaderThrowsLogicError) {
    Block b;
    const io::reader none;
    EXPECT_EQ(thrown([&] { return none.read(b.out()); }), empty_message("reader"));
    tracked_ptr<MinReader> null;
    io::writer sink(make_tracked<MinWriter>());
    for (const io::reader& r : {io::reader(), io::reader(null), io::reader(sgcl::unique_ptr<MinReader>()), io::reader(io::file()), io::reader(io::stream()), none}) {
        EXPECT_FALSE(r);
        EXPECT_TRUE(r == none);
        EXPECT_THROW((void)r.read(b.out()), std::logic_error);
        EXPECT_THROW((void)r.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)r.close(), std::logic_error);
        EXPECT_THROW((void)r.async_close(), std::logic_error);
        EXPECT_THROW((void)r.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)r.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)r.read_all(), std::logic_error);
        EXPECT_THROW((void)r.async_read_all(), std::logic_error);
        EXPECT_THROW((void)r.read_all_text(), std::logic_error);
        EXPECT_THROW((void)r.async_read_all_text(), std::logic_error);
        EXPECT_THROW((void)r.copy_to(sink), std::logic_error);
        EXPECT_THROW((void)r.async_copy_to(sink), std::logic_error);
        EXPECT_THROW((void)r.has_read(), std::logic_error);
        EXPECT_THROW((void)r.has_async_read(), std::logic_error);
        EXPECT_THROW((void)r.has_close(), std::logic_error);
        EXPECT_THROW((void)r.fd(), std::logic_error);
        // the functions of io over values: the reader's error at the call
        EXPECT_EQ(thrown([&] { return io::read_full(r, b.out()); }), empty_message("reader"));
        EXPECT_THROW((void)io::async_read_full(r, b.out()), std::logic_error);
        EXPECT_THROW((void)io::read_all(r), std::logic_error);
        EXPECT_THROW((void)io::async_read_all(r), std::logic_error);
        EXPECT_THROW((void)io::read_all_text(r), std::logic_error);
        EXPECT_THROW((void)io::async_read_all_text(r), std::logic_error);
        EXPECT_EQ(thrown([&] { return io::copy(sink, r); }), empty_message("reader"));
        EXPECT_EQ(thrown([&] { return io::async_copy(sink, r); }), empty_message("reader"));
    }
    // a reader given a stream later works
    io::reader later;
    later = io::reader(make_tracked<MinReader>());
    EXPECT_TRUE(later);
    EXPECT_EQ(value_of(later.read(b.out())), 0u);
    EXPECT_TRUE(later.close());   // a stream without close: nothing closed
}

TEST(IoEmptyValues_Tests, AnEmptyWriterThrowsLogicError) {
    Block b;
    const io::writer none;
    EXPECT_EQ(thrown([&] { return none.write(b.in()); }), empty_message("writer"));
    tracked_ptr<MinWriter> null;
    io::reader source(make_tracked<MinReader>());
    for (const io::writer& w : {io::writer(), io::writer(null), io::writer(sgcl::unique_ptr<MinWriter>()), io::writer(io::file()), io::writer(io::stream()), none}) {
        EXPECT_FALSE(w);
        EXPECT_TRUE(w == none);
        EXPECT_THROW((void)w.write(b.in()), std::logic_error);
        EXPECT_THROW((void)w.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)w.write("x"), std::logic_error);
        EXPECT_THROW((void)w.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)w.async_write("x"), std::logic_error);
        EXPECT_THROW((void)w.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)w.close(), std::logic_error);
        EXPECT_THROW((void)w.async_close(), std::logic_error);
        EXPECT_THROW((void)w.copy_from(source), std::logic_error);
        EXPECT_THROW((void)w.async_copy_from(source), std::logic_error);
        EXPECT_THROW((void)w.has_write(), std::logic_error);
        EXPECT_THROW((void)w.has_async_write(), std::logic_error);
        EXPECT_THROW((void)w.has_close(), std::logic_error);
        EXPECT_THROW((void)w.fd(), std::logic_error);
        // the functions of io over values: the writer's error at the call
        EXPECT_EQ(thrown([&] { return io::write(w, "x"); }), empty_message("writer"));
        EXPECT_THROW((void)io::write(w, b.in()), std::logic_error);
        EXPECT_THROW((void)io::write(w, byte(1)), std::logic_error);
        EXPECT_THROW((void)io::async_write(w, "x"), std::logic_error);
        EXPECT_THROW((void)io::async_write(w, byte(1)), std::logic_error);
        EXPECT_EQ(thrown([&] { return io::copy(w, source); }), empty_message("writer"));
        EXPECT_EQ(thrown([&] { return io::async_copy(w, source); }), empty_message("writer"));
        io::writer lvalue = w;   // the full-class form of one byte, on an lvalue of the value
        EXPECT_THROW((void)io::async_write(lvalue, byte(1)), std::logic_error);
    }
    // both empty: the writer's, the first argument; copy_to names its reader
    EXPECT_EQ(thrown([&] { return io::copy(none, io::reader()); }), empty_message("writer"));
    EXPECT_EQ(thrown([&] { return io::reader().copy_to(none); }), empty_message("reader"));
    io::writer later;
    later = io::writer(make_tracked<MinWriter>());
    EXPECT_EQ(value_of(later.write("abc")), 3u);
}

TEST(IoEmptyValues_Tests, AnEmptyStreamThrowsLogicError) {
    Block b;
    const io::stream none;
    EXPECT_EQ(thrown([&] { return none.read(b.out()); }), empty_message("stream"));
    EXPECT_EQ(thrown([&] { return none.read_all(); }), empty_message("stream"));   // a derived one of src/
    tracked_ptr<MinStream> null;
    io::reader source(make_tracked<MinReader>());
    io::writer sink(make_tracked<MinWriter>());
    for (const io::stream& s : {io::stream(), io::stream(null), io::stream(sgcl::unique_ptr<MinStream>()), io::stream(io::pty()), none}) {
        EXPECT_FALSE(s);
        EXPECT_TRUE(s == none);
        // the conversions to the halves are constructors: an empty half, no throw
        EXPECT_FALSE(io::reader(s));
        EXPECT_FALSE(io::writer(s));
        EXPECT_THROW((void)s.as_reader(), std::logic_error);
        EXPECT_THROW((void)s.as_writer(), std::logic_error);
        EXPECT_THROW((void)s.read(b.out()), std::logic_error);
        EXPECT_THROW((void)s.async_read(b.out()), std::logic_error);
        EXPECT_THROW((void)s.write(b.in()), std::logic_error);
        EXPECT_THROW((void)s.async_write(b.in()), std::logic_error);
        EXPECT_THROW((void)s.write("x"), std::logic_error);
        EXPECT_THROW((void)s.write(byte(1)), std::logic_error);
        EXPECT_THROW((void)s.async_write("x"), std::logic_error);
        EXPECT_THROW((void)s.async_write(byte(1)), std::logic_error);
        EXPECT_THROW((void)s.close(), std::logic_error);
        EXPECT_THROW((void)s.async_close(), std::logic_error);
        EXPECT_THROW((void)s.read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)s.async_read_full(b.out()), std::logic_error);
        EXPECT_THROW((void)s.read_all(), std::logic_error);
        EXPECT_THROW((void)s.async_read_all(), std::logic_error);
        EXPECT_THROW((void)s.read_all_text(), std::logic_error);
        EXPECT_THROW((void)s.async_read_all_text(), std::logic_error);
        EXPECT_EQ(thrown([&] { return s.copy_to(sink); }), empty_message("stream"));
        EXPECT_EQ(thrown([&] { return s.async_copy_to(sink); }), empty_message("stream"));
        EXPECT_EQ(thrown([&] { return s.copy_from(source); }), empty_message("stream"));
        EXPECT_EQ(thrown([&] { return s.async_copy_from(source); }), empty_message("stream"));
        EXPECT_THROW((void)s.has_read(), std::logic_error);
        EXPECT_THROW((void)s.has_async_read(), std::logic_error);
        EXPECT_THROW((void)s.has_write(), std::logic_error);
        EXPECT_THROW((void)s.has_async_write(), std::logic_error);
        EXPECT_THROW((void)s.fd(), std::logic_error);
    }
    io::stream later;
    later = io::stream(make_tracked<MinStream>());
    EXPECT_EQ(value_of(later.write("ab")), 2u);
    EXPECT_TRUE(later.close());
}

TEST(IoEmptyValues_Tests, AnEmptyRandomSourceThrowsLogicError) {
    Block b;
    const io::random_source none;
    EXPECT_EQ(thrown([&] { return none.read_at(b.out(), 0); }), empty_message("random_source"));
    EXPECT_EQ(thrown([&] { return none.tell(); }), empty_message("random_source"));   // of src/, through seek
    tracked_ptr<MinRandom> null;
    for (const io::random_source& r : {io::random_source(), io::random_source(null), io::random_source(sgcl::unique_ptr<MinRandom>()), io::random_source(io::file()), none}) {
        EXPECT_FALSE(r);
        EXPECT_TRUE(r == none);
        EXPECT_THROW((void)r.read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)r.async_read_at(b.out(), 0), std::logic_error);
        EXPECT_THROW((void)r.seek(0), std::logic_error);
        EXPECT_THROW((void)r.stream_size(), std::logic_error);
        EXPECT_THROW((void)r.tell(), std::logic_error);
        EXPECT_THROW((void)r.rewind(), std::logic_error);
        EXPECT_THROW((void)r.has_async_read_at(), std::logic_error);
    }
    io::random_source later;
    later = io::random_source(make_tracked<MinRandom>());
    EXPECT_EQ(value_of(later.stream_size()), 0u);
}

// An empty fs answered EBADF on 63320a20d (its page's answer then); a
// null pointer made an empty one as now
TEST(IoEmptyValues_Tests, AnEmptyFsThrowsLogicError) {
    const io::fs none;
    EXPECT_EQ(thrown([&] { return none.stat("a"); }), empty_message("fs"));
    EXPECT_EQ(thrown([&] { return none.stat("../outside"); }), empty_message("fs"));   // before the name is looked at
    tracked_ptr<MinFs> null;
    for (const io::fs& f : {io::fs(), io::fs(null), io::fs(sgcl::unique_ptr<MinFs>()), none}) {
        EXPECT_FALSE(f);
        EXPECT_TRUE(f == none);
        EXPECT_THROW((void)f.stat("a"), std::logic_error);
        EXPECT_THROW((void)f.exists("a"), std::logic_error);
        EXPECT_THROW((void)f.read_dir("."), std::logic_error);
        EXPECT_THROW((void)f.read_file("a"), std::logic_error);
        EXPECT_THROW((void)f.read_text("a"), std::logic_error);
        EXPECT_THROW((void)f.open("a"), std::logic_error);
        EXPECT_THROW((void)f.write_file("a", slice<const byte>()), std::logic_error);
        EXPECT_THROW((void)f.write_file("a", string("x")), std::logic_error);
        EXPECT_THROW((void)f.write_file("a", "x"), std::logic_error);
        EXPECT_THROW((void)f.mkdir("d"), std::logic_error);
        EXPECT_THROW((void)f.mkdir_all("d/e"), std::logic_error);
        EXPECT_THROW((void)f.remove("a"), std::logic_error);
        EXPECT_THROW((void)f.rename("a", "b"), std::logic_error);
        EXPECT_THROW((void)f.sub("d"), std::logic_error);
        EXPECT_THROW((void)f.resolve("a"), std::logic_error);
        EXPECT_THROW((void)f.lstat("a"), std::logic_error);
        EXPECT_THROW((void)f.read_link("a"), std::logic_error);
        EXPECT_THROW((void)f.symlink("t", "a"), std::logic_error);
        EXPECT_THROW((void)f.link("a", "b"), std::logic_error);
        EXPECT_THROW((void)f.open_file("a"), std::logic_error);
        EXPECT_THROW((void)f.set_info("a", io::info_change{}), std::logic_error);
        EXPECT_THROW((void)f.rename("a", "b", true), std::logic_error);
        EXPECT_THROW((void)f.space("."), std::logic_error);
    }
    io::fs later;
    later = io::memory_fs();
    EXPECT_TRUE(later.write_file("a", "x"));
    EXPECT_TRUE(later.exists("a"));
}

// io::async_write of a byte to an io handle given as the full class: noexcept
// as the handle's own form is; an empty file's logic_error at the call
// (DESIGN 780), which the noexcept form turned into std::terminate
TEST(IoEmptyValues_Tests, AsyncWriteOfAByteToAnEmptyFileThrowsLogicError) {
    io::file f;
    EXPECT_EQ(thrown([&] { return io::async_write(f, byte(1)); }), "sgcl::io::file: an operation on an empty handle (default-constructed)");
}

// The decompressors are handles (DESIGN 872): one moved from is the same
// reader, whose close closes in as the other's does; an empty one's close
// throws logic_error at the call, the async form's before its task
TEST(IoEmptyValues_Tests, AMovedFromDecompressorIsTheSameReader) {
    auto check = [](auto& moved, auto& to) {
        EXPECT_TRUE(moved == to);
        EXPECT_TRUE(moved.close());
        EXPECT_TRUE(async::spawn(to.async_close()).wait());
        std::decay_t<decltype(moved)> empty;
        EXPECT_THROW((void)empty.close(), std::logic_error);
        EXPECT_THROW((void)empty.async_close(), std::logic_error);
    };
    io::reader in(io::buffer(std::string_view("")));
    {
        compress::gzip::reader a(in);
        compress::gzip::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::zstd::reader a(in);
        compress::zstd::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::lzma::reader a(in);
        compress::lzma::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::xz::reader a(in);
        compress::xz::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::bzip2::reader a(in);
        compress::bzip2::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::tar::reader a(in);
        compress::tar::reader b(std::move(a));
        check(a, b);
    }
    {
        compress::lzw::reader a(in, compress::lzw::order::lsb, 8);
        compress::lzw::reader b(std::move(a));
        check(a, b);
    }
    async::scheduler::stop();
}

// An overlay or a mapping over an empty fs: std::invalid_argument at the
// call, nothing made (overlay.md, mapped_fs.md); on 1afade66b both returned
// an fs whose every operation threw the empty fs's logic_error
TEST(IoEmptyValues_Tests, OverlayAndMappedFsRefuseAnEmptyFs) {
    auto hook = [](io::fs_op, const string& n) {
        return decision<string>::replace(n);
    };
    EXPECT_THROW((void)io::overlay(io::memory_fs(), io::fs()), std::invalid_argument);
    EXPECT_THROW((void)io::overlay(io::fs(), io::memory_fs()), std::invalid_argument);
    EXPECT_THROW((void)io::overlay(io::fs(), io::fs()), std::invalid_argument);
    EXPECT_THROW((void)io::mapped_fs(io::fs(), hook), std::invalid_argument);
    tracked_ptr<MinFs> null;
    EXPECT_THROW((void)io::overlay(io::memory_fs(), io::fs(null)), std::invalid_argument);
    EXPECT_THROW((void)io::mapped_fs(io::fs(null), hook), std::invalid_argument);
    EXPECT_EQ(thrown([] { return io::overlay(io::memory_fs(), io::fs()); }), "sgcl::io::overlay: an empty fs");
    EXPECT_EQ(thrown([&] { return io::mapped_fs(io::fs(), hook); }), "sgcl::io::mapped_fs: an empty fs");
    io::fs lower = io::memory_fs();
    ASSERT_TRUE(lower.write_file("a", "x"));
    io::fs over = io::overlay(io::memory_fs(), lower);
    EXPECT_TRUE(over.exists("a"));
    EXPECT_FALSE(over.exists("missing"));
    io::fs mapped = io::mapped_fs(lower, hook);
    EXPECT_TRUE(mapped.exists("a"));
}

// A buffered reader or writer over an empty value: std::invalid_argument at
// the constructor, nothing made (buffered_reader.md, buffered_writer.md); on
// 1afade66b the constructor (noexcept) kept it and close threw the empty
// value's logic_error
TEST(IoEmptyValues_Tests, BufferedReaderAndWriterRefuseAnEmptyValue) {
    tracked_ptr<MinReader> no_reader;
    tracked_ptr<MinWriter> no_writer;
    for (const io::reader& r : {io::reader(), io::reader(no_reader), io::reader(io::file())}) {
        EXPECT_THROW(io::buffered_reader{r}, std::invalid_argument);
    }
    for (const io::writer& w : {io::writer(), io::writer(no_writer), io::writer(io::file())}) {
        EXPECT_THROW(io::buffered_writer{w}, std::invalid_argument);
    }
    EXPECT_EQ(thrown([] { return io::buffered_reader(io::reader()); }), "sgcl::io::buffered_reader: an empty reader");
    EXPECT_EQ(thrown([] { return io::buffered_writer(io::writer()); }), "sgcl::io::buffered_writer: an empty writer");
    io::buffered_reader in(io::reader(make_tracked<MinReader>()));
    EXPECT_TRUE(in);
    EXPECT_TRUE(in.close());
    io::buffered_writer out(io::writer(make_tracked<MinWriter>()));
    EXPECT_TRUE(out);
    EXPECT_TRUE(out.write("abc"));
    EXPECT_TRUE(out.close());
}

// The io streams that keep a value they are given refuse an empty one:
// std::invalid_argument at the call, nothing made (DESIGN 782); on
// b593a7d4d each took it (the first read or write threw the empty value's
// logic_error later)
TEST(IoEmptyValues_Tests, TheStreamsThatKeepAValueRefuseAnEmptyOne) {
    const io::reader r;
    const io::writer w;
    const io::reader some(make_tracked<MinReader>());
    const io::writer other(make_tracked<MinWriter>());
    auto identity = [](span<byte>) {};
    EXPECT_EQ(thrown([&] { return io::limit_reader(r, 3); }), "sgcl::io::limit_reader: an empty reader");
    EXPECT_EQ(thrown([&] { return io::tee_reader(r, other); }), "sgcl::io::tee_reader: an empty reader");
    EXPECT_EQ(thrown([&] { return io::tee_reader(some, w); }), "sgcl::io::tee_reader: an empty writer");
    EXPECT_EQ(thrown([&] { return io::transform_reader(r, identity); }), "sgcl::io::transform_reader: an empty reader");
    EXPECT_EQ(thrown([&] { return io::multi_reader(vector<io::reader>{some, r}); }), "sgcl::io::multi_reader: an empty reader");
    EXPECT_EQ(thrown([&] { return io::multi_writer(vector<io::writer>{other, w}); }), "sgcl::io::multi_writer: an empty writer");
    EXPECT_EQ(thrown([&] { return io::line_editor(r, other); }), "sgcl::io::line_editor: an empty reader");
    EXPECT_EQ(thrown([&] { return io::line_editor(some, w); }), "sgcl::io::line_editor: an empty writer");
    static_assert(!noexcept(io::limit_reader(r, 3)));
    static_assert(!noexcept(io::multi_writer(vector<io::writer>())));
    // nonempty values and no values at all are taken
    EXPECT_NO_THROW(io::limit_reader(some, 3));
    EXPECT_NO_THROW(io::multi_reader(vector<io::reader>()));
}

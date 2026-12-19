//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress: the members of io's family of the streams that close (DESIGN
// 661, RULES §4 "Shared interfaces"; io's side: tests/io/closers.cpp). The
// writers and readers of every format and of tar declare io::family::closer
// and meet its contract (and have async_close); the archives and the
// archive writers of zip and 7z, whose close gives the archive's
// compress::error, are outside it; and the members keep their size.
#include <tests/compress/common.h>

#include <sgcl/io/family.h>

#include <string>


// The structural questions the families' contracts answer (io/family.h): a
// type with the method, declared or not; the async half is no family
template<class T>
constexpr bool has_close = sgcl::io::family::closer::contract<std::remove_cvref_t<T>>;

template<class T>
concept has_async_close = requires(std::remove_cvref_t<T>& t) { { t.async_close() } -> std::same_as<sgcl::async::task<sgcl::expected<void, sgcl::io::error>>>; };

template<class T>
concept has_async_read = requires(std::remove_cvref_t<T>& t, const sgcl::slice<sgcl::byte>& b) { { t.async_read(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

template<class T>
concept has_async_write = requires(std::remove_cvref_t<T>& t, const sgcl::slice<const sgcl::byte>& b) { { t.async_write(b) } -> std::same_as<sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>>>; };

using namespace sgcl;
using namespace sgcl::compress;

namespace {
    template<class T>
    constexpr bool member = sgcl::req::declares<T, io::family::closer> && has_async_close<T>;

    // A function of the program's over any stream that closes
    expected<void, io::error> close_it(sgcl::req::declares<io::family::closer> auto& c) {
        return c.close();
    }

    // A writer of each format over a buffer: written, closed through the
    // requirement, then decompressed by the format's own one-shot form
    template<class Writer, class Format>
    void round_trip_through_close(const std::string& text) {
        io::buffer out;
        Writer w{io::writer(out)};
        ASSERT_TRUE(w.write(text));
        EXPECT_FALSE(w.is_closed());
        ASSERT_TRUE(close_it(w));
        EXPECT_TRUE(w.is_closed());
        EXPECT_TRUE(close_it(w));   // a second close does nothing
        auto back = Format::decompress(out.data());
        ASSERT_TRUE(back);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(back->data()), back->size()), text);
    }
}

static_assert(member<flate::writer> && member<flate::reader>);
static_assert(member<zlib::writer> && member<zlib::reader>);
static_assert(member<gzip::writer> && member<gzip::reader>);
static_assert(member<bzip2::writer> && member<bzip2::reader>);
static_assert(member<lzma::writer> && member<lzma::reader>);
static_assert(member<xz::writer> && member<xz::reader>);
static_assert(member<lz4::writer> && member<lz4::reader>);
static_assert(member<snappy::writer> && member<snappy::reader>);
static_assert(member<zstd::writer> && member<zstd::reader>);
static_assert(member<brotli::writer> && member<brotli::reader>);
static_assert(member<lzw::writer> && member<lzw::reader>);
static_assert(member<tar::reader>);

// Outside: the archives and the archive writers of zip and 7z close with the
// archive's compress::error, not a stream's io::error (family::archive and
// family::archive_writer are their families); the formats themselves are no
// streams
static_assert(!sgcl::req::declares<zip::archive, io::family::closer>);
static_assert(!sgcl::req::declares<zip::writer, io::family::closer>);
static_assert(!sgcl::req::declares<sevenzip::archive, io::family::closer>);
static_assert(!sgcl::req::declares<sevenzip::writer, io::family::closer>);
// tar's writer closes as the archive writers do, with the archive's
// compress::error (DESIGN 1023): an io::writer still, a closer no more
static_assert(!sgcl::req::declares<tar::writer, io::family::closer> && sgcl::req::declares<tar::writer, io::family::writer>);
static_assert(!sgcl::req::declares<gzip, io::family::closer>);

TEST(CompressClosers_Tests, EveryWriterClosedThroughTheRequirement) {
    std::string text;
    for (int i = 0; i < 200; ++i) {
        text += "the streams that close, line " + std::to_string(i) + "\n";
    }
    round_trip_through_close<flate::writer, flate>(text);
    round_trip_through_close<zlib::writer, zlib>(text);
    round_trip_through_close<gzip::writer, gzip>(text);
    round_trip_through_close<bzip2::writer, bzip2>(text);
    round_trip_through_close<lzma::writer, lzma>(text);
    round_trip_through_close<xz::writer, xz>(text);
    round_trip_through_close<lz4::writer, lz4>(text);
    round_trip_through_close<snappy::writer, snappy>(text);
    round_trip_through_close<zstd::writer, zstd>(text);
    round_trip_through_close<brotli::writer, brotli>(text);
    round_trip_through_close<flate::writer, flate>("");   // an empty stream: the trailer alone
}

// A reader's close closes its source: a reader of the program's under a
// gzip reader is closed through the requirement once
TEST(CompressClosers_Tests, AReadersCloseClosesItsSource) {
    struct Source {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader>;

        size_t read(span<byte>) {
            return 0;
        }
        expected<void, io::error> close() {
            ++closes;
            return {};
        }
        int closes = 0;
    };
    sgcl::tracked_ptr<Source> source = make_tracked<Source>();
    gzip::reader r{io::reader(source)};
    ASSERT_TRUE(close_it(r));
    EXPECT_EQ(source->closes, 1);
}

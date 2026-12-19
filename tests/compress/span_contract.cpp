//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// compress over io's span contract (DESIGN 833, 835): the readers of the
// module over a source with the asynchronous half alone. A source of that
// kind is read synchronously through io's bounce, a managed block of the
// request a read. The readers of the module never hand the caller's memory
// to such a source: the decompressing readers fill their own input, and
// tar::reader its own buffer, by the source's async_read waited for (the
// reader's own managed blocks: one for the whole stream, or for lz4,
// snappy, zstd, brotli and bzip2 at most four while the input grows from
// 4 to 32 KB; no block per refill), and hand the bytes out of it. So their reads, and the derived reads that
// loop over them (read_all, read_full), grow linearly with the stream, all
// on the calling thread. None of them answers io's bounce question
// (io::detail::SourceBounce): a yes would have the derived reads run the
// reader's own async form on a scheduler thread, which writes the reader's
// state (an error, a managed block) into an object that may lie on the
// caller's stack (RULES 3.1; the placement assertion of a build with
// assertions caught it, DESIGN 835).
#include <tests/compress/common.h>
#include <tests/expected_access.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/io/stream.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace F = io::family;
    namespace tar = compress::tar;

    // A program's source with async_read alone, at most `piece` bytes a
    // call; what it was given: the number of calls, whether every slice had
    // an owner and whether that was always the same one, the number of
    // blocks (a change of owner), the room of each block at its first call
    // (what the blocks cost), the largest slice
    struct AsyncOnlyReader {
        using families = sgcl::families<F::reader>;

        std::vector<byte> data;
        size_t pos = 0;
        size_t piece = 1024;
        bool owned = true;
        size_t calls = 0;
        uintptr_t first_owner = 0;   // the owner of the first slice, as a number: compared, never followed
        bool one_owner = true;
        uintptr_t last_owner = 0;
        size_t blocks = 0;
        size_t block_bytes = 0;
        size_t largest = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            ++calls;
            largest = std::max(largest, out.size());
            owned = owned && (out.empty() || static_cast<bool>(out.owner()));
            const auto owner = reinterpret_cast<uintptr_t>(out.owner().get());
            first_owner = first_owner ? first_owner : owner;
            one_owner = one_owner && owner == first_owner;
            blocks += owner != last_owner;
            block_bytes += owner != last_owner ? out.size() : 0;
            last_owner = owner;
            size_t k = std::min({out.size(), piece, data.size() - pos});
            if (k) {
                std::memcpy(out.data(), data.data() + pos, k);
            }
            pos += k;
            co_return k;
        }
    };

    // n bytes a compressor cannot shrink much but does shrink: 64 symbols
    // drawn by a fixed generator
    std::vector<byte> plain_of(size_t n) {
        std::vector<byte> v(n);
        uint32_t x = 2463534242u;
        for (size_t i = 0; i < n; ++i) {
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            v[i] = byte('0' + (x & 63));
        }
        return v;
    }

    std::vector<byte> std_of(const vector<byte>& v) {
        return std::vector<byte>(v.begin(), v.end());
    }

    tracked_ptr<AsyncOnlyReader> source_of(std::vector<byte> data, size_t piece = 1024) {
        tracked_ptr<AsyncOnlyReader> src(make_tracked<AsyncOnlyReader>());
        src->data = std::move(data);
        src->piece = piece;
        return src;
    }

    // Every decompressing reader of the module: its name, its compressed
    // form of a text, the reader over a source
    enum class Codec { flate, zlib, gzip, lz4, snappy, zstd, brotli, bzip2, lzw, lzma, xz };
    constexpr Codec Codecs[] = {Codec::flate, Codec::zlib, Codec::gzip, Codec::lz4, Codec::snappy, Codec::zstd, Codec::brotli, Codec::bzip2, Codec::lzw, Codec::lzma, Codec::xz};

    const char* name_of(Codec c) {
        constexpr const char* Names[] = {"flate", "zlib", "gzip", "lz4", "snappy", "zstd", "brotli", "bzip2", "lzw", "lzma", "xz"};
        return Names[int(c)];
    }

    std::vector<byte> packed(Codec c, span<const byte> p) {
        switch (c) {
            case Codec::flate: return std_of(compress::flate::compress(p));
            case Codec::zlib: return std_of(compress::zlib::compress(p));
            case Codec::gzip: return std_of(compress::gzip::compress(p));
            case Codec::lz4: return std_of(compress::lz4::compress(p));
            case Codec::snappy: return std_of(compress::snappy::compress(p));
            case Codec::zstd: return std_of(compress::zstd::compress(p));
            case Codec::brotli: return std_of(compress::brotli::compress(p));
            case Codec::bzip2: return std_of(compress::bzip2::compress(p));
            case Codec::lzw: return std_of(compress::lzw::compress(p, compress::lzw::order::lsb, 8));
            case Codec::lzma: return std_of(compress::lzma::compress(p));
            default: return std_of(compress::xz::compress(p));
        }
    }

    // f called with the reader of codec c over in
    template<class Fn>
    void with_reader(Codec c, const io::reader& in, Fn&& f) {
        switch (c) {
            case Codec::flate: { compress::flate::reader r(in); f(r); break; }
            case Codec::zlib: { compress::zlib::reader r(in); f(r); break; }
            case Codec::gzip: { compress::gzip::reader r(in); f(r); break; }
            case Codec::lz4: { compress::lz4::reader r(in); f(r); break; }
            case Codec::snappy: { compress::snappy::reader r(in); f(r); break; }
            case Codec::zstd: { compress::zstd::reader r(in); f(r); break; }
            case Codec::brotli: { compress::brotli::reader r(in); f(r); break; }
            case Codec::bzip2: { compress::bzip2::reader r(in); f(r); break; }
            case Codec::lzw: { compress::lzw::reader r(in, compress::lzw::order::lsb, 8); f(r); break; }
            case Codec::lzma: { compress::lzma::reader r(in); f(r); break; }
            default: { compress::xz::reader r(in); f(r); break; }
        }
    }

    // The operations of the test, each over the reader's own forms
    enum class Op { all, full, pieces };

    // The text read back through codec c's reader over a source of async
    // reads alone, by op: read_all, one read_full of the whole, or reads
    // of 100 bytes; the source, for its counts
    tracked_ptr<AsyncOnlyReader> read_back(Codec c, Op op, const std::vector<byte>& plain, size_t piece = 1024) {
        auto src = source_of(packed(c, plain), piece);
        with_reader(c, io::reader(src), [&](auto& r) {
            if (op == Op::all) {
                auto v = r.read_all();
                ASSERT_TRUE(v) << name_of(c) << ": " << v.error().message();
                EXPECT_TRUE(std_of(*v) == plain) << name_of(c);
                return;
            }
            std::vector<byte> out(plain.size());
            if (op == Op::full) {
                auto n = r.read_full(out);
                ASSERT_TRUE(n) << name_of(c) << ": " << n.error().message();
                EXPECT_EQ(*n, plain.size()) << name_of(c);
            } else {
                size_t got = 0;
                for (;;) {
                    auto n = r.read(span<byte>(out.data() + got, std::min<size_t>(100, out.size() - got)));
                    ASSERT_TRUE(n) << name_of(c) << ": " << n.error().message();
                    if (*n == 0) {
                        break;
                    }
                    got += *n;
                }
                EXPECT_EQ(got, plain.size()) << name_of(c);
            }
            EXPECT_TRUE(out == plain) << name_of(c);
        });
        return src;
    }

    // An archive of one file entry of `size` bytes of the pattern
    std::vector<byte> tar_of(const std::vector<byte>& data) {
        io::buffer sink;
        tar::writer w(sink);
        tar::entry e;
        e.name = string("data.bin");
        e.size = data.size();
        e.mode = io::permissions(0644);
        EXPECT_TRUE(w.write_header(e));
        EXPECT_TRUE(w.write(span<const byte>(data)));
        EXPECT_TRUE(w.close());
        auto d = sink.data();
        return std::vector<byte>(d.begin(), d.end());
    }

    // The entry's data read through tar::reader over a source of async
    // reads alone, by op; the source, for its counts
    tracked_ptr<AsyncOnlyReader> tar_back(Op op, const std::vector<byte>& data, size_t piece = 1024) {
        auto src = source_of(tar_of(data), piece);
        tar::reader r{io::reader(src)};
        auto e = r.next();
        EXPECT_TRUE(e && *e);
        if (op == Op::all) {
            auto v = r.read_all();
            EXPECT_TRUE(v && std_of(*v) == data);
        } else if (op == Op::full) {
            std::vector<byte> out(data.size());
            auto n = r.read_full(out);
            EXPECT_TRUE(n && *n == data.size());
            EXPECT_TRUE(out == data);
        } else {
            std::vector<byte> out(data.size());
            size_t got = 0;
            for (;;) {
                auto n = r.read(span<byte>(out.data() + got, std::min<size_t>(100, out.size() - got)));
                EXPECT_TRUE(n);
                if (!n || *n == 0) {
                    break;
                }
                got += *n;
            }
            EXPECT_EQ(got, data.size());
            EXPECT_TRUE(out == data);
        }
        return src;
    }
}

// No reader of the module answers io's bounce question: their reads never
// go through the bounce, and their async form is never run for them by a
// derived read on another thread
static_assert(!io::detail::SourceBounce::has<compress::flate::reader>);
static_assert(!io::detail::SourceBounce::has<compress::zlib::reader>);
static_assert(!io::detail::SourceBounce::has<compress::gzip::reader>);
static_assert(!io::detail::SourceBounce::has<compress::lz4::reader>);
static_assert(!io::detail::SourceBounce::has<compress::snappy::reader>);
static_assert(!io::detail::SourceBounce::has<compress::zstd::reader>);
static_assert(!io::detail::SourceBounce::has<compress::brotli::reader>);
static_assert(!io::detail::SourceBounce::has<compress::bzip2::reader>);
static_assert(!io::detail::SourceBounce::has<compress::lzw::reader>);
static_assert(!io::detail::SourceBounce::has<compress::lzma::reader>);
static_assert(!io::detail::SourceBounce::has<compress::xz::reader>);
static_assert(!io::detail::SourceBounce::has<compress::tar::reader>);
static_assert(!io::detail::SourceBounce::has<AsyncOnlyReader>);

// A decompressing reader over a source of async reads alone fills its own
// input: the source is given slices of one managed block, the reader's,
// for the whole stream, whichever form reads (read_all, read_full, reads of
// 100 bytes), so the bytes of the blocks the source was given do not grow
// with the stream (N and 4N: the same block). Over pieces of 512 bytes no
// reader's input grows (one owner, as asserted: a read never fills the
// first room of 1 KB, block.h); the next test's source fills every room
TEST(CompressSpanContract_Tests, ADecompressingReaderFillsItsOwnInputFromABouncingSource) {
    const size_t n = 256 * 1024;
    const auto at_n = plain_of(n), at_4n = plain_of(4 * n);
    for (Codec c : Codecs) {
        for (Op op : {Op::all, Op::full, Op::pieces}) {
            auto a = read_back(c, op, at_n, 512);
            auto b = read_back(c, op, at_4n, 512);
            EXPECT_TRUE(a->owned && b->owned) << name_of(c) << ", op " << int(op);
            EXPECT_TRUE(a->one_owner && b->one_owner) << name_of(c) << ", op " << int(op) << ": a block per refill";
            EXPECT_EQ(a->block_bytes, b->block_bytes) << name_of(c) << ", op " << int(op);
            EXPECT_LE(b->block_bytes, size_t(256 * 1024)) << name_of(c) << ", op " << int(op);
            EXPECT_EQ(b->pos, b->data.size()) << name_of(c) << ", op " << int(op) << ": the whole stream read";
        }
    }
    async::scheduler::stop();
}

// The same over a source that fills every room it is given: a reader whose
// input grows when a refill fills it takes a new managed block at each
// rung (block.h: 1 KB, 8 KB, the largest), up to its largest, and none
// after. flate, zlib, gzip and lzw climb to 16 KB: three blocks, rooms of
// at most 1 + 8 + 16 KB = 25 600 B; lz4, snappy, zstd, brotli, bzip2, lzma
// and xz to 32 KB: three blocks, 1 + 8 + 32 KB = 41 984 B; the same at N and
// 4N (DESIGN 835, review finding 3; lzma's and xz's input their own since
// DESIGN 872; the first rung of 1 KB since its fix round)
TEST(CompressSpanContract_Tests, AReaderOverASourceThatFillsEachRoomGrowsItsInputToABound) {
    const size_t n = 256 * 1024;
    const auto at_n = plain_of(n), at_4n = plain_of(4 * n);
    for (Codec c : Codecs) {
        const bool to_32k = c == Codec::lz4 || c == Codec::snappy || c == Codec::zstd || c == Codec::brotli || c == Codec::bzip2 || c == Codec::lzma
                            || c == Codec::xz;
        for (Op op : {Op::all, Op::full, Op::pieces}) {
            auto a = read_back(c, op, at_n, SIZE_MAX);
            auto b = read_back(c, op, at_4n, SIZE_MAX);
            EXPECT_TRUE(a->owned && b->owned) << name_of(c) << ", op " << int(op);
            EXPECT_EQ(a->blocks, b->blocks) << name_of(c) << ", op " << int(op);
            EXPECT_EQ(a->block_bytes, b->block_bytes) << name_of(c) << ", op " << int(op);
            EXPECT_LE(b->blocks, size_t(3)) << name_of(c) << ", op " << int(op);
            EXPECT_LE(b->block_bytes, size_t(to_32k ? 41984 : 25600)) << name_of(c) << ", op " << int(op);
            EXPECT_EQ(b->pos, b->data.size()) << name_of(c) << ", op " << int(op) << ": the whole stream read";
        }
    }
    async::scheduler::stop();
}

// tar::reader over a source of async reads alone: its own buffer filled by
// the source's task, the data handed out of it, whichever form reads; the
// source is given slices of one managed block, the reader's, for the whole
// archive (N and 4N: the same block; the base handed the caller's memory
// on to the bounce, a block of the request a piece: 11 MB of blocks at
// N = 256 KB, 179 MB at 4N through read_all, as this test printed on the
// base)
TEST(CompressSpanContract_Tests, TarReadsOverABounceTakeOneBlock) {
    const size_t n = 256 * 1024;
    for (Op op : {Op::all, Op::full, Op::pieces}) {
        auto a = tar_back(op, plain_of(n));
        auto b = tar_back(op, plain_of(4 * n));
        EXPECT_TRUE(a->owned && b->owned) << "op " << int(op);
        EXPECT_TRUE(a->one_owner && b->one_owner) << "op " << int(op) << ": a block per read";
        EXPECT_EQ(a->block_bytes, b->block_bytes) << "op " << int(op);
        EXPECT_LE(b->block_bytes, size_t(64 * 1024)) << "op " << int(op);
    }
    // a source that gives a whole 4 MB a call is still given the buffer's room
    const size_t big = 4 * 1024 * 1024;
    auto full = tar_back(Op::full, plain_of(big), big);
    EXPECT_TRUE(full->one_owner);
    EXPECT_LE(full->largest, size_t(64 * 1024));
    async::scheduler::stop();
}

// The boundaries of read over a bouncing source, through the waited refill:
// an empty span reads nothing and asks the source nothing; a span larger
// than the stream gives what the stream holds, then 0; a stream that ends
// part way and a damaged stream fail, the bytes before the failure given
TEST(CompressSpanContract_Tests, AReaderOverABouncingSourceAtItsBoundaries) {
    const auto plain = plain_of(20000);
    for (Codec c : Codecs) {
        auto whole = packed(c, plain);
        {
            auto src = source_of(whole);
            with_reader(c, io::reader(src), [&](auto& r) {
                auto e = r.read(span<byte>());
                ASSERT_TRUE(e) << name_of(c);
                EXPECT_EQ(*e, 0u) << name_of(c);
                EXPECT_EQ(src->calls, 0u) << name_of(c) << ": an empty span asks the source nothing";
                std::vector<byte> out(plain.size() + 4096);
                size_t got = 0;
                for (;;) {
                    auto k = r.read(span<byte>(out.data() + got, out.size() - got));
                    ASSERT_TRUE(k) << name_of(c);
                    if (*k == 0) {
                        break;
                    }
                    got += *k;
                }
                EXPECT_EQ(got, plain.size()) << name_of(c);
                EXPECT_TRUE(std::equal(plain.begin(), plain.end(), out.begin())) << name_of(c);
                auto again = r.read(span<byte>(out.data(), 1));
                ASSERT_TRUE(again) << name_of(c);
                EXPECT_EQ(*again, 0u) << name_of(c) << ": the end stays";
            });
        }
        {
            std::vector<byte> cut(whole.begin(), whole.begin() + static_cast<std::ptrdiff_t>(whole.size() / 2));
            auto src = source_of(cut, 100);
            with_reader(c, io::reader(src), [&](auto& r) {
                std::vector<byte> out(plain.size());
                auto k = r.read_full(out);
                ASSERT_FALSE(k) << name_of(c) << ": a stream that ends part way";
                EXPECT_TRUE(std::equal(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(k.error().count()), plain.begin())) << name_of(c);
            });
        }
        {
            std::vector<byte> bad = whole;
            for (size_t i = bad.size() / 3; i < bad.size() / 3 + 64 && i < bad.size(); ++i) {
                bad[i] = byte(uint8_t(bad[i]) ^ 0x5A);
            }
            auto src = source_of(bad, 100);
            with_reader(c, io::reader(src), [&](auto& r) {
                std::vector<byte> out(plain.size());
                auto k = r.read_full(out);
                EXPECT_FALSE(k && out == plain) << name_of(c) << ": a damaged stream read as the text";
            });
        }
    }
    // tar::reader: an empty span; a span larger than the entry (the entry's
    // bytes, then 0); an archive that ends within the data (the bytes
    // before, then unexpected_end, kept); a damaged header (next fails)
    const auto archive = tar_of(plain);
    {
        auto src = source_of(archive);
        tar::reader r{io::reader(src)};
        ASSERT_TRUE(r.next());
        const size_t asked = src->calls;
        auto e = r.read(span<byte>());
        ASSERT_TRUE(e);
        EXPECT_EQ(*e, 0u);
        EXPECT_EQ(src->calls, asked) << "an empty span asks the source nothing";
        std::vector<byte> out(plain.size() + 4096);
        size_t got = 0;
        for (;;) {
            auto k = r.read(span<byte>(out.data() + got, out.size() - got));
            ASSERT_TRUE(k);
            if (*k == 0) {
                break;
            }
            got += *k;
        }
        EXPECT_EQ(got, plain.size());
        EXPECT_TRUE(std::equal(plain.begin(), plain.end(), out.begin()));
        auto next = r.next();
        ASSERT_TRUE(next);
        EXPECT_FALSE(*next) << "the archive's end";
    }
    {
        // past the buffer's room, so that the end is met by a waited fill
        const auto longer = plain_of(200000);
        const auto whole = tar_of(longer);
        std::vector<byte> cut(whole.begin(), whole.begin() + 512 + 150000);
        auto src = source_of(cut, 700);
        tar::reader r{io::reader(src)};
        ASSERT_TRUE(r.next());
        std::vector<byte> out(longer.size());
        auto k = r.read_full(out);
        ASSERT_FALSE(k) << "an archive that ends within the data";
        EXPECT_TRUE(std::equal(out.begin(), out.begin() + 150000, longer.begin()));
        ASSERT_TRUE(r.last_error());
        EXPECT_EQ(r.last_error()->code(), compress::errc::unexpected_end);
        auto again = r.read(span<byte>(out.data(), 10));
        EXPECT_FALSE(again) << "the failure kept";
    }
    {
        std::vector<byte> bad = archive;
        bad[148] = byte('x');   // the header's checksum field
        auto src = source_of(bad);
        tar::reader r{io::reader(src)};
        auto e = r.next();
        EXPECT_FALSE(e) << "a damaged header";
    }
    async::scheduler::stop();
}

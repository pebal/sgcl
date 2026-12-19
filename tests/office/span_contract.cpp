//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// office's streams on io's synchronous contract (DESIGN 833, 837): the
// part reader under the read limits (detail::BoundedReader), the reader of
// a decrypted part's bytes (detail::BytesReader) and the sink of the
// writers' package (detail::VectorSink) take span, memory without an owner
// read into and written from. The part reader hands the caller's memory
// on to the part's stream, so over a stream with async_read alone it
// answers io's bounce question (io/reader.h: SourceBounce) and hands the
// slice on in its own async_read: its derived reads (read_full, read_all)
// take blocks that grow with the stream, not with its square, and its
// limit holds on both paths. The readers of Avro and Arrow streams read a
// block or a message body into a room of their own, which over a stream
// that bounces they ask at most 32 KB a read of: the blocks the stream is
// given grow with the stream, not with the block or body times its pieces.
#include <tests/office/common.h>
#include <src/office/detail/package.h>
#include <src/office/detail/package_crypto.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace office = sgcl::office;
using namespace sgcl;

namespace {
    std::vector<byte> pattern(size_t n) {
        std::vector<byte> v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = byte(uint8_t(i * 131 + (i >> 8)));
        }
        return v;
    }

    // A stream of bytes with the synchronous half, at most `piece` a read
    struct SpanSource {
        using families = sgcl::families<io::family::reader>;

        std::vector<byte> data;
        size_t piece = SIZE_MAX;
        size_t at = 0;

        expected<size_t, io::error> read(span<byte> b) {
            const size_t k = std::min({b.size(), piece, data.size() - at});
            if (k) {
                std::memcpy(b.data(), data.data() + at, k);
            }
            at += k;
            return k;
        }
    };

    // A stream with the asynchronous half alone, 1 KB a call: what the
    // blocks it was given cost (the room of each at its first call), and
    // whether every one had an owner
    struct AsyncOnlySource {
        using families = sgcl::families<io::family::reader>;

        std::vector<byte> data;
        size_t piece = 1024;
        size_t at = 0;
        bool owned = true;
        uintptr_t last_owner = 0;   // compared, never followed
        size_t block_bytes = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            owned = owned && (out.empty() || static_cast<bool>(out.owner()));
            const auto owner = reinterpret_cast<uintptr_t>(out.owner().get());
            block_bytes += owner != last_owner ? out.size() : 0;
            last_owner = owner;
            const size_t k = std::min({out.size(), piece, data.size() - at});
            if (k) {
                std::memcpy(out.data(), data.data() + at, k);
            }
            at += k;
            co_return k;
        }
    };

    template<class S>
    tracked_ptr<S> source_of(std::vector<byte> data, size_t piece) {
        tracked_ptr<S> s(make_tracked<S>());
        s->data = std::move(data);
        s->piece = piece;
        return s;
    }

    enum class Op { all, full };

    struct cell {
        int64_t v = 0;
        void describe(sgcl::field_list& f) {
            f.add("v", v);
        }
    };

    // An Avro file of one block of n strings of 1000 bytes, no codec, read
    // whole through an async-only stream: the blocks the stream was given
    size_t blocks_reading_avro(size_t n) {
        io::buffer out;
        office::avro_write_options o;
        o.codec = office::avro_codec::null;
        o.block_bytes = uint64_t(1) << 30;   // one block
        auto w = office::avro_file_writer::create(out, encoding::avro_schema(string(R"("string")")), o);
        EXPECT_TRUE(w);
        const std::string text(1000, 'a');
        for (size_t i = 0; i < n; ++i) {
            EXPECT_TRUE(w->write_json(encoding::json(string(text))));
        }
        EXPECT_TRUE(w->close());
        auto d = out.data();
        auto src = source_of<AsyncOnlySource>(std::vector<byte>(d.begin(), d.end()), 1024);
        auto r = office::avro_file_reader::open(io::reader(src));
        EXPECT_TRUE(r);
        size_t got = 0;
        if (r) {
            for (auto& j : r->read_json()) {
                EXPECT_TRUE(j);
                got += j ? 1 : 0;
            }
        }
        EXPECT_EQ(got, n);
        EXPECT_TRUE(src->owned);
        return src->block_bytes;
    }

    // An Arrow stream of one batch of n int64 values read through an
    // async-only stream: the blocks the stream was given
    size_t blocks_reading_arrow(size_t n) {
        vector<cell> cells;
        for (size_t i = 0; i < n; ++i) {
            cells.push_back({int64_t(i)});
        }
        auto b = office::record_batch::of(cells);
        EXPECT_TRUE(b);
        io::buffer out;
        auto w = office::arrow_writer::create(out, b->schema(), {.file = false});
        EXPECT_TRUE(w);
        EXPECT_TRUE(w->write(*b));
        EXPECT_TRUE(w->close());
        auto d = out.data();
        auto src = source_of<AsyncOnlySource>(std::vector<byte>(d.begin(), d.end()), 1024);
        auto r = office::arrow_reader::stream(io::reader(src));
        EXPECT_TRUE(r);
        uint64_t rows = 0;
        if (r) {
            for (auto& batch : r->batches()) {
                EXPECT_TRUE(batch);
                rows += batch ? batch->rows() : 0;
            }
        }
        EXPECT_EQ(rows, n);
        EXPECT_TRUE(src->owned);
        return src->block_bytes;
    }

    // A part of n bytes under a limit read whole through the part reader's
    // io::reader value: the blocks its source was given
    size_t blocks_reading(Op op, size_t n) {
        auto src = source_of<AsyncOnlySource>(pattern(n), 1024);
        tracked_ptr<office::detail::BoundedReader> guard(make_tracked<office::detail::BoundedReader>(io::reader(src), UINT64_MAX));
        io::reader in(guard);
        bool ok = false;
        if (op == Op::all) {
            auto v = in.read_all();
            ok = v && v->size() == n && std::memcmp(v->data(), src->data.data(), n) == 0;
        } else {
            std::vector<byte> out(n);
            auto got = in.read_full(span<byte>(out));
            ok = got && *got == n && out == src->data;
        }
        EXPECT_TRUE(ok) << (op == Op::all ? "read_all" : "read_full") << " of " << n;
        EXPECT_TRUE(src->owned);
        EXPECT_EQ(guard->count, n);
        return src->block_bytes;
    }
}

static_assert(req::declares<office::detail::BoundedReader, io::family::reader>);
static_assert(req::declares<office::detail::BytesReader, io::family::reader>);
static_assert(req::declares<office::detail::VectorSink, io::family::writer>);

// The part reader over a synchronous stream: stack memory read into,
// pieces as the stream gives them, an empty span 0; at the limit one byte
// more says whether the part goes on: a part of exactly the limit ends, one
// past it fails and says so
TEST(OfficeSpanContract_Tests, ThePartReaderReadsIntoSpansUnderItsLimit) {
    {
        auto src = source_of<SpanSource>(pattern(10), 4);
        office::detail::BoundedReader r(io::reader(src), 10);
        byte stack[16];
        auto e = r.read(span<byte>());
        ASSERT_TRUE(e);
        EXPECT_EQ(*e, 0u);
        size_t got = 0;
        for (;;) {
            auto n = r.read(span<byte>(stack + got, sizeof stack - got));
            ASSERT_TRUE(n);
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        EXPECT_EQ(got, 10u);
        EXPECT_EQ(std::memcmp(stack, src->data.data(), 10), 0);
        EXPECT_FALSE(r.exceeded);
        EXPECT_EQ(r.count, 10u);
    }
    {
        auto src = source_of<SpanSource>(pattern(11), SIZE_MAX);
        office::detail::BoundedReader r(io::reader(src), 10);
        byte stack[16];
        auto n = r.read(span<byte>(stack, sizeof stack));
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 10u);   // cut to the limit
        auto past = r.read(span<byte>(stack, sizeof stack));
        ASSERT_FALSE(past);
        EXPECT_TRUE(r.exceeded);
    }
}

// The same limit over a stream with async_read alone, through the reader's
// io::reader value: read_all of a part of exactly the limit is whole, of
// one byte past it fails with `exceeded` set
TEST(OfficeSpanContract_Tests, ThePartReadersLimitHoldsOverAnAsyncOnlyStream) {
    {
        auto src = source_of<AsyncOnlySource>(pattern(5000), 700);
        tracked_ptr<office::detail::BoundedReader> guard(make_tracked<office::detail::BoundedReader>(io::reader(src), 5000));
        io::reader in(guard);
        auto v = in.read_all();
        ASSERT_TRUE(v);
        EXPECT_EQ(v->size(), 5000u);
        EXPECT_FALSE(guard->exceeded);
    }
    {
        auto src = source_of<AsyncOnlySource>(pattern(5001), 700);
        tracked_ptr<office::detail::BoundedReader> guard(make_tracked<office::detail::BoundedReader>(io::reader(src), 5000));
        io::reader in(guard);
        auto v = in.read_all();
        ASSERT_FALSE(v);
        EXPECT_TRUE(guard->exceeded);
    }
    {
        auto src = source_of<AsyncOnlySource>(pattern(5001), 700);
        tracked_ptr<office::detail::BoundedReader> guard(make_tracked<office::detail::BoundedReader>(io::reader(src), 5000));
        io::reader in(guard);
        std::vector<byte> out(5001);
        auto got = in.read_full(span<byte>(out));
        ASSERT_FALSE(got);
        EXPECT_TRUE(guard->exceeded);
    }
    async::scheduler::stop();
}

// The bytes of the blocks the source was given grow with the part, not
// with its square: N and 4N, a ratio of at most 6 (linear is 4; a loop of
// read over the bounce, a block of the room left for every 1 KB piece, 16)
// and at most 4 bytes of block a byte read (read_all: 8 KB, then 32 KB
// blocks; read_full: one block of the request, at most 1 MB) and 64 KB
TEST(OfficeSpanContract_Tests, ThePartReadersDerivedReadsOverABounceAreLinear) {
    const size_t n = 256 * 1024;
    for (Op op : {Op::all, Op::full}) {
        const size_t at_n = blocks_reading(op, n), at_4n = blocks_reading(op, 4 * n);
        std::printf("the part reader's %s over a bounce: %zu B of blocks at n, %zu B at 4n\n", op == Op::all ? "read_all" : "read_full", at_n, at_4n);
        EXPECT_LE(at_4n, 6 * at_n) << int(op) << ": " << at_n << " B of blocks at n, " << at_4n << " B at 4n";
        EXPECT_LE(at_4n, 4 * (4 * n) + 64 * 1024) << int(op);
    }
    async::scheduler::stop();
}

// The reader of bytes in memory: into stack memory in pieces, an empty
// span 0, the end 0
TEST(OfficeSpanContract_Tests, TheBytesReaderReadsIntoSpans) {
    const std::vector<byte> p = pattern(7);
    vector<byte> data(p.begin(), p.end());
    office::detail::BytesReader r(data);
    byte stack[4];
    auto e = r.read(span<byte>());
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    auto a = r.read(span<byte>(stack, 4));
    ASSERT_TRUE(a);
    ASSERT_EQ(*a, 4u);
    EXPECT_EQ(std::memcmp(stack, p.data(), 4), 0);
    auto b = r.read(span<byte>(stack, 4));
    ASSERT_TRUE(b);
    ASSERT_EQ(*b, 3u);
    EXPECT_EQ(std::memcmp(stack, p.data() + 4, 3), 0);
    auto end = r.read(span<byte>(stack, 4));
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, 0u);
}

// The writers' sink: spans appended after the front it keeps, an empty one
// takes nothing
TEST(OfficeSpanContract_Tests, TheVectorSinkAppendsSpans) {
    office::detail::VectorSink s(8);
    char stack[] = "abc";
    auto a = s.write(span<const byte>(reinterpret_cast<const byte*>(stack), 3));
    ASSERT_TRUE(a);
    EXPECT_EQ(*a, 3u);
    auto e = s.write(span<const byte>());
    ASSERT_TRUE(e);
    EXPECT_EQ(*e, 0u);
    const std::vector<byte> more = pattern(5);
    auto b = s.write(span<const byte>(more));
    ASSERT_TRUE(b);
    EXPECT_EQ(*b, 5u);
    ASSERT_EQ(s.data.size(), 16u);
    EXPECT_EQ(std::memcmp(s.data.data() + 8, stack, 3), 0);
    EXPECT_EQ(std::memcmp(s.data.data() + 11, more.data(), 5), 0);
}

// The Avro and Arrow readers over a stream that bounces: N and 4N, a ratio
// of at most 6 (linear is 4; a block of the room left for every 1 KB piece,
// 16) and at most 40 bytes of block a byte of the stream (a 32 KB block
// for every 1 KB piece is 32)
TEST(OfficeSpanContract_Tests, TheAvroAndArrowReadersOverABounceAreLinear) {
    const size_t avro_n = blocks_reading_avro(256), avro_4n = blocks_reading_avro(1024);
    std::printf("avro over a bounce: %zu B of blocks at n, %zu B at 4n\n", avro_n, avro_4n);
    EXPECT_LE(avro_4n, 6 * avro_n) << "avro: " << avro_n << " B of blocks at n, " << avro_4n << " B at 4n";
    EXPECT_LE(avro_4n, 40 * 1024 * 1024) << "avro";
    const size_t arrow_n = blocks_reading_arrow(32768), arrow_4n = blocks_reading_arrow(4 * 32768);
    std::printf("arrow over a bounce: %zu B of blocks at n, %zu B at 4n\n", arrow_n, arrow_4n);
    EXPECT_LE(arrow_4n, 6 * arrow_n) << "arrow: " << arrow_n << " B of blocks at n, " << arrow_4n << " B at 4n";
    EXPECT_LE(arrow_4n, size_t(40) * 8 * 4 * 32768 + 64 * 1024) << "arrow";
    async::scheduler::stop();
}

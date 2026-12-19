//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compress streams as one-word handles (DESIGN 866, 872): the readers
// and writers of flate, zlib, gzip, brotli, lz4, snappy, zstd, bzip2, lzma,
// xz and lzw, tar's reader and writer, zip's writer. A copy is the same
// stream (one position, one error), a moved-from handle is the same handle,
// a default-constructed one is empty and every operation on it but
// operator bool and == throws std::logic_error at the call, an async form
// before a task is made; the atomic protocol (DESIGN 267); a cycle through a
// handle collected (DoD 10); the streams at their edges; the engine let go
// of at each end of the work (the coordinator's decision of 2026-10-31: the
// close, the end of the data, the first error); the members that grow with
// the data in managed memory, which the collector counts (RULES 3.2,
// pitfall 34).
#include <tests/compress/common.h>
#include <tests/common/memory_meter.h>
#include <tests/expected_access.h>
#include <sgcl/async.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <src/compress/bzip2_state.h>   // the states, to see their engines let go of (the library's, DESIGN 571)
#include <src/compress/detail/codec_stream_state.h>
#include <src/compress/detail/stream_state.h>
#include <src/compress/lzma_state.h>
#include <src/compress/lzw_state.h>
#include <src/compress/tar_state.h>
#include <src/compress/xz_state.h>
#include <src/compress/zip_state.h>

#ifndef SGCL_TEST_LIBLZMA
#define SGCL_TEST_LIBLZMA 0
#endif
#if SGCL_TEST_LIBLZMA
#include <lzma.h>
#endif

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace compress_test;
using sgcl::byte;
using sgcl::expected;
using sgcl::slice;
using sgcl::span;
using sgcl::unexpected;
using sgcl::collector;

namespace {
    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // Lines of text: compressible, long enough for several refills
    std::string sample(size_t lines = 6000) {
        std::string s;
        for (size_t i = 0; i < lines; ++i) {
            s += "line " + std::to_string(i * 7919 % 1000) + " of the sample\n";
        }
        return s;
    }

    std::string read_rest(const auto& r) {
        auto all = r.read_all();
        EXPECT_TRUE(all);
        return all ? text(*all) : std::string();
    }

    std::string read_some(const auto& r, size_t n) {
        std::string s(n, 0);
        auto got = r.read_full(span<byte>(reinterpret_cast<byte*>(s.data()), s.size()));
        EXPECT_TRUE(got);
        return s;
    }

    // The state a handle holds (the atomic protocol's word)
    template<class H>
    auto& state_of(const H& h) {
        return *sgcl::detail::HandleWord::word(h);
    }

    template<class F>
    std::string thrown(F&& f) {
        try {
            (void)f();
        } catch (const std::logic_error& e) {
            return e.what();
        }
        return {};
    }

    std::string empty_message(const char* type) {
        return std::string("sgcl::compress::") + type + ": an operation on an empty handle (default-constructed)";
    }

    io::error broken() {
        return io::error(sgcl::error_code(EIO, std::system_category()), "write", "disk");
    }

    // A sink whose every write fails
    struct FailingSink {
        using families = sgcl::families<io::family::writer>;

        expected<size_t, io::error> write(span<const byte>) {
            return unexpected<io::error>(broken());
        }
    };
}

namespace {
    // The kinds by their plain handle types; make() and pack() per format
    template<class W, class R>
    struct Format;

#define SGCL_FORMAT(F)                                                                          \
    template<>                                                                                  \
    struct Format<compress::F::writer, compress::F::reader> {                                   \
        using writer = compress::F::writer;                                                     \
        using reader = compress::F::reader;                                                     \
        static constexpr const char* writer_name = #F "::writer";                               \
        static constexpr const char* reader_name = #F "::reader";                               \
        static writer make_writer(const io::writer& out) {                                      \
            return writer(out);                                                                 \
        }                                                                                       \
        static reader make_reader(const io::reader& in) {                                       \
            return reader(in);                                                                  \
        }                                                                                       \
    };

    SGCL_FORMAT(flate)
    SGCL_FORMAT(zlib)
    SGCL_FORMAT(gzip)
    SGCL_FORMAT(brotli)
    SGCL_FORMAT(lz4)
    SGCL_FORMAT(snappy)
    SGCL_FORMAT(zstd)
    SGCL_FORMAT(bzip2)
    SGCL_FORMAT(lzma)
    SGCL_FORMAT(xz)
#undef SGCL_FORMAT

    template<>
    struct Format<compress::lzw::writer, compress::lzw::reader> {
        using writer = compress::lzw::writer;
        using reader = compress::lzw::reader;
        static constexpr const char* writer_name = "lzw::writer";
        static constexpr const char* reader_name = "lzw::reader";
        static writer make_writer(const io::writer& out) {
            return writer(out, compress::lzw::order::lsb, 8);
        }
        static reader make_reader(const io::reader& in) {
            return reader(in, compress::lzw::order::lsb, 8);
        }
    };

    template<class F>
    std::string pack(const std::string& plain) {
        io::buffer b;
        auto w = F::make_writer(io::writer(b));
        EXPECT_TRUE(w.write(span<const byte>(reinterpret_cast<const byte*>(plain.data()), plain.size())));
        EXPECT_TRUE(w.close());
        return contents(b);
    }

    template<class F>
    std::string unpack(const std::string& packed) {
        return read_rest(F::make_reader(io::reader(io::buffer(packed))));
    }

    // A program's writer that holds the stream writing into it, and a
    // program's reader that holds the stream reading from it: a cycle
    // through the handle's state (its stream holds the program's object)
    template<class F>
    struct BackSink {
        using families = sgcl::families<io::family::writer>;
        typename F::writer w;

        expected<size_t, io::error> write(span<const byte> b) {
            return b.size();
        }
    };

    template<class F>
    struct BackSource {
        using families = sgcl::families<io::family::reader>;
        typename F::reader r;

        expected<size_t, io::error> read(span<byte>) {
            return 0;
        }
    };

    // A program's source that answers a read that fills its room with the
    // room's size and one more, a count past the span it was given, and
    // writes nothing past the room (review F5 of handles-compress-streams)
    struct OverReportingSource {
        using families = sgcl::families<io::family::reader>;
        std::string data;
        size_t at = 0;
        size_t over = 0;   // the reads that answered past their room

        expected<size_t, io::error> read(span<byte> b) {
            const size_t n = std::min(b.size(), data.size() - at);
            std::memcpy(b.data(), data.data() + at, n);
            at += n;
            if (n != 0 && n == b.size()) {
                ++over;
                return n + 1;
            }
            return n;
        }
    };
}

template<class F>
class CompressStreamHandles_Tests : public ::testing::Test {};

using Formats = ::testing::Types<Format<compress::flate::writer, compress::flate::reader>, Format<compress::zlib::writer, compress::zlib::reader>,
                                 Format<compress::gzip::writer, compress::gzip::reader>, Format<compress::brotli::writer, compress::brotli::reader>,
                                 Format<compress::lz4::writer, compress::lz4::reader>, Format<compress::snappy::writer, compress::snappy::reader>,
                                 Format<compress::zstd::writer, compress::zstd::reader>, Format<compress::bzip2::writer, compress::bzip2::reader>,
                                 Format<compress::lzma::writer, compress::lzma::reader>, Format<compress::xz::writer, compress::xz::reader>,
                                 Format<compress::lzw::writer, compress::lzw::reader>>;
TYPED_TEST_SUITE(CompressStreamHandles_Tests, Formats);

// One word on a state, copied without a throw, in the atomic protocol; the
// families as they were
TYPED_TEST(CompressStreamHandles_Tests, TheShapeOfAHandle) {
    using W = typename TypeParam::writer;
    using R = typename TypeParam::reader;
    static_assert(sgcl::req::handle<W> && sgcl::req::handle<R>);
    static_assert(sizeof(W) == sizeof(sgcl::tracked_ptr<void>) && sizeof(R) == sizeof(sgcl::tracked_ptr<void>));
    static_assert(std::is_nothrow_default_constructible_v<W> && std::is_nothrow_copy_constructible_v<W> && std::is_nothrow_copy_assignable_v<W>);
    static_assert(std::is_nothrow_default_constructible_v<R> && std::is_nothrow_copy_constructible_v<R> && std::is_nothrow_copy_assignable_v<R>);
    static_assert(sgcl::req::declares<W, compress::family::stream_writer> && sgcl::req::declares<R, compress::family::stream_reader>);
    static_assert(sgcl::req::declares<W, io::family::writer> && sgcl::req::declares<R, io::family::reader>);
    static_assert(!noexcept(std::declval<const W&>().async_write(std::declval<slice<const byte>>())));
    static_assert(!noexcept(std::declval<const R&>().async_read(std::declval<slice<byte>>())));
    static_assert(!noexcept(std::declval<const R&>().async_close()) && !noexcept(std::declval<const W&>().async_close()));
}

// Every operation of an empty handle but operator bool and == throws
// logic_error at the call; a copy of one is empty, one assigned a stream works
TYPED_TEST(CompressStreamHandles_Tests, AnEmptyHandleThrowsLogicError) {
    using W = typename TypeParam::writer;
    using R = typename TypeParam::reader;
    sgcl::vector<byte> block(8);
    const std::string mw = empty_message(TypeParam::writer_name);
    const W w;
    EXPECT_FALSE(w);
    EXPECT_TRUE(w == W());
    EXPECT_EQ(thrown([&] { return w.write(span<const byte>(block.data(), 1)); }), mw);
    EXPECT_EQ(thrown([&] { return w.async_write(slice<const byte>(block.as_slice())); }), mw);
    EXPECT_EQ(thrown([&] { return w.close(); }), mw);
    EXPECT_EQ(thrown([&] { return w.async_close(); }), mw);
    EXPECT_EQ(thrown([&] { return w.is_closed(); }), mw);
    EXPECT_EQ(thrown([&] { return w.last_error(); }), mw);
    EXPECT_EQ(thrown([&] { return w.write(std::string("x")); }), mw);
    EXPECT_EQ(thrown([&] { return w.copy_from(io::reader(io::buffer())); }), mw);
    EXPECT_EQ(thrown([&] { w.reset(io::writer(io::buffer())); return 0; }), mw);
    const std::string mr = empty_message(TypeParam::reader_name);
    const R r;
    EXPECT_FALSE(r);
    EXPECT_TRUE(r == R());
    EXPECT_EQ(thrown([&] { return r.read(span<byte>(block.data(), 1)); }), mr);
    EXPECT_EQ(thrown([&] { return r.async_read(block.as_slice()); }), mr);
    EXPECT_EQ(thrown([&] { return r.close(); }), mr);
    EXPECT_EQ(thrown([&] { return r.async_close(); }), mr);
    EXPECT_EQ(thrown([&] { return r.last_error(); }), mr);
    EXPECT_EQ(thrown([&] { return r.read_all(); }), mr);
    EXPECT_EQ(thrown([&] { r.reset(io::reader(io::buffer())); return 0; }), mr);
    // an io value made of an empty handle is an empty value
    EXPECT_FALSE(io::reader(r));
    // a copy of an empty handle is empty; one assigned a stream works
    W later = w;
    EXPECT_FALSE(later);
    io::buffer out;
    later = TypeParam::make_writer(io::writer(out));
    ASSERT_TRUE(later.write(std::string("cd")));
    ASSERT_TRUE(later.close());
    EXPECT_EQ(unpack<TypeParam>(contents(out)), "cd");
}

// A copy is the same stream: one position, one end
TYPED_TEST(CompressStreamHandles_Tests, ACopyIsTheSameStream) {
    io::buffer out;
    const auto w = TypeParam::make_writer(io::writer(out));
    const auto copy = w;
    EXPECT_TRUE(copy == w);
    ASSERT_TRUE(w.write(std::string("one ")));
    ASSERT_TRUE(copy.write(std::string("stream")));
    ASSERT_TRUE(copy.close());
    EXPECT_TRUE(w.is_closed());
    EXPECT_EQ(unpack<TypeParam>(contents(out)), "one stream");

    const std::string plain = sample();
    const auto r = TypeParam::make_reader(io::reader(io::buffer(pack<TypeParam>(plain))));
    const auto c = r;
    std::string got = read_some(r, 1000);
    got += read_some(c, 2000);
    got += read_rest(r);
    EXPECT_EQ(got, plain);
    byte one[1];
    EXPECT_EQ(value_of(c.read(span<byte>(one, 1))), 0u);   // the end, seen through the copy
}

// One moved from is the same handle; assignments, to itself too, keep it
TYPED_TEST(CompressStreamHandles_Tests, AMovedFromHandleIsTheSameHandle) {
    const std::string plain = sample(500);
    auto r = TypeParam::make_reader(io::reader(io::buffer(pack<TypeParam>(plain))));
    auto moved = std::move(r);
    EXPECT_TRUE(r);
    EXPECT_TRUE(moved == r);
    std::string got = read_some(r, 100);
    typename TypeParam::reader assigned;
    assigned = std::move(moved);
    EXPECT_TRUE(assigned == r);
    auto& same = assigned;
    assigned = same;
    assigned = std::move(same);
    EXPECT_TRUE(assigned == r);
    got += read_rest(moved);
    EXPECT_EQ(got, plain);
}

TYPED_TEST(CompressStreamHandles_Tests, TheAtomicProtocol) {
    using W = typename TypeParam::writer;
    using R = typename TypeParam::reader;
    io::buffer first, second;
    const W a = TypeParam::make_writer(io::writer(first));
    const W b = TypeParam::make_writer(io::writer(second));
    sgcl::atomic<W> current;
    EXPECT_FALSE(current.load());
    current.store(a);
    EXPECT_TRUE(current.load() == a);
    EXPECT_TRUE(current.exchange(b) == a);
    ASSERT_TRUE(current.load().write(std::string("x")));
    ASSERT_TRUE(b.close());
    EXPECT_EQ(unpack<TypeParam>(contents(second)), "x");

    const R r = TypeParam::make_reader(io::reader(io::buffer(pack<TypeParam>("z"))));
    sgcl::atomic<R> reading(r);
    R expected_r = r;
    EXPECT_TRUE(reading.compare_exchange_strong(expected_r, R()));
    EXPECT_FALSE(reading.load());
    reading.store(r);
    EXPECT_EQ(read_rest(reading.load()), "z");
}

// DoD 10: an object of the program holds the handle and the handle's state
// holds that object (its stream); after a collection nothing of either is
// alive, whether the stream was left, closed or failed
TYPED_TEST(CompressStreamHandles_Tests, ACycleThroughTheHandleIsCollected) {
    sgcl::weak_ptr<BackSink<TypeParam>> left_sink, closed_sink;
    sgcl::weak_ptr<BackSource<TypeParam>> left_source, closed_source;
    off_frame([&] {
        sgcl::tracked_ptr<BackSink<TypeParam>> s(sgcl::make_tracked<BackSink<TypeParam>>());
        s->w = TypeParam::make_writer(io::writer(s));
        ASSERT_TRUE(s->w.write(std::string("in the cycle")));
        left_sink = s;
        sgcl::tracked_ptr<BackSink<TypeParam>> c(sgcl::make_tracked<BackSink<TypeParam>>());
        c->w = TypeParam::make_writer(io::writer(c));
        EXPECT_TRUE(c->w.async_close().wait());
        closed_sink = c;
        sgcl::tracked_ptr<BackSource<TypeParam>> source(sgcl::make_tracked<BackSource<TypeParam>>());
        source->r = TypeParam::make_reader(io::reader(source));
        (void)source->r.read_all();   // an empty stream: its error kept in the cycle's state
        left_source = source;
        sgcl::tracked_ptr<BackSource<TypeParam>> closed(sgcl::make_tracked<BackSource<TypeParam>>());
        closed->r = TypeParam::make_reader(io::reader(closed));
        EXPECT_TRUE(io::reader(closed->r).async_close().wait());
        closed_source = closed;
    });
    collector::force_collect(true);
    EXPECT_TRUE(left_sink.expired());
    EXPECT_TRUE(closed_sink.expired());
    EXPECT_TRUE(left_source.expired());
    EXPECT_TRUE(closed_source.expired());
    sgcl::async::scheduler::stop();
}

// A source that answers more than the room it was given is read within the
// room: the count clamped to it, as lzma's and xz's readers clamp it, the
// data decoded whole. On 96d21601f the readers of flate, zlib, gzip, lzw and
// the codecs (brotli, lz4, snappy, zstd, bzip2) added the count as it came, the
// end of their input past the managed block, and the byte past the room
// joined the stream (review F5, DESIGN 835 point 2)
TYPED_TEST(CompressStreamHandles_Tests, ASourceThatAnswersMoreThanItsRoomIsReadWithinIt) {
    // packed data longer than the reader's first read, so that a read fills
    // its room: sample(3000), a thousand lines repeated, packed into 918
    // bytes at zstd's level 3, which no read filled; these 3000 differ
    std::string plain;
    for (size_t i = 0; i < 3000; ++i) {
        plain += "line " + std::to_string(i * 7919 % 65521) + " of the sample\n";
    }
    sgcl::tracked_ptr<OverReportingSource> source(sgcl::make_tracked<OverReportingSource>());
    source->data = pack<TypeParam>(plain);
    const auto r = TypeParam::make_reader(io::reader(source));
    EXPECT_EQ(read_rest(r), plain);
    EXPECT_GT(source->over, 0u);   // the source did answer past its room
}

// The edges: no data, one byte, data cut short: an error, kept — every
// later read gives it again; a stream past its end gives 0; a close after
// the end; a reset after an error reads a new stream
TYPED_TEST(CompressStreamHandles_Tests, TheStreamsAtTheirEdges) {
    const std::string plain = sample(300);
    const std::string packed = pack<TypeParam>(plain);
    for (size_t cut : {size_t(0), size_t(1), packed.size() / 2}) {
        SCOPED_TRACE(cut);
        const auto r = TypeParam::make_reader(io::reader(io::buffer(packed.substr(0, cut))));
        auto all = r.read_all();
        ASSERT_FALSE(all);
        ASSERT_TRUE(r.last_error());
        byte b[16];
        auto again = r.read(span<byte>(b, sizeof b));
        ASSERT_FALSE(again);
        EXPECT_TRUE(again.error() == all.error());
        r.reset(io::reader(io::buffer(packed)));
        EXPECT_FALSE(r.last_error());
        EXPECT_EQ(read_rest(r), plain);
        EXPECT_EQ(value_of(r.read(span<byte>(b, sizeof b))), 0u);
        EXPECT_TRUE(r.close());
    }
    // one byte of data, and none
    for (const std::string& one : {std::string("x"), std::string()}) {
        EXPECT_EQ(unpack<TypeParam>(pack<TypeParam>(one)), one);
    }
}

// The engine (the coder's plain memory) let go of at each end of the work:
// the end of the data, the first error, the close; a reset makes it again.
// Seen in the state, before any collection
TYPED_TEST(CompressStreamHandles_Tests, TheEngineIsLetGoOfWhenTheWorkEnds) {
    const std::string plain = sample();
    const std::string packed = pack<TypeParam>(plain);
    {
        const auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
        (void)read_some(r, 100);
        EXPECT_TRUE(state_of(r).holds_engine());
        EXPECT_EQ(read_rest(r), plain.substr(100));   // to the end
        EXPECT_FALSE(state_of(r).holds_engine());
        r.reset(io::reader(io::buffer(packed)));
        (void)read_some(r, 100);
        EXPECT_TRUE(state_of(r).holds_engine());
        EXPECT_TRUE(r.close());   // before the end
        EXPECT_FALSE(state_of(r).holds_engine());
        byte b[4];
        auto late = r.read(span<byte>(b, sizeof b));
        ASSERT_FALSE(late);
        EXPECT_TRUE(late.error().is_closed());
    }
    {
        const auto r = TypeParam::make_reader(io::reader(io::buffer(packed.substr(0, packed.size() / 2))));
        EXPECT_FALSE(r.read_all());   // the first error
        EXPECT_FALSE(state_of(r).holds_engine());
    }
    {
        const auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
        sgcl::vector<byte> b(100);   // an async read keeps its buffer: a managed one
        auto n = r.async_read(b.as_slice()).wait();
        ASSERT_TRUE(n);
        EXPECT_GT(*n, 0u);
        EXPECT_TRUE(r.async_close().wait());
        EXPECT_FALSE(state_of(r).holds_engine());
    }
    {
        io::buffer out;
        const auto w = TypeParam::make_writer(io::writer(out));
        ASSERT_TRUE(w.write(std::string(plain)));
        EXPECT_TRUE(state_of(w).holds_engine());
        ASSERT_TRUE(w.close());
        EXPECT_FALSE(state_of(w).holds_engine());
        io::buffer again;
        w.reset(io::writer(again));
        ASSERT_TRUE(w.write(std::string("more")));
        EXPECT_TRUE(state_of(w).holds_engine());
        ASSERT_TRUE(w.async_close().wait());
        EXPECT_FALSE(state_of(w).holds_engine());
        EXPECT_EQ(unpack<TypeParam>(contents(again)), "more");
    }
    {
        sgcl::tracked_ptr<FailingSink> sink(sgcl::make_tracked<FailingSink>());
        const auto w = TypeParam::make_writer(io::writer(sink));
        (void)w.write(std::string(plain));
        EXPECT_FALSE(w.close());   // the sink's error, the first: kept
        ASSERT_TRUE(w.last_error());
        EXPECT_FALSE(state_of(w).holds_engine());
        auto late = w.write(std::string("x"));
        ASSERT_FALSE(late);
        EXPECT_TRUE(late.error() == *w.last_error());
    }
    sgcl::async::scheduler::stop();
}

// A reader left part-way keeps its input (and its window) in managed
// memory, which the collector counts and its trigger sees (RULES 3.2): the
// state retains at least the input block
TYPED_TEST(CompressStreamHandles_Tests, TheInputIsManagedMemory) {
    const std::string packed = pack<TypeParam>(sample());
    const auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
    (void)read_some(r, 1000);
    EXPECT_GE(collector::get_retained(&state_of(r)).bytes, size_t(1024));
}

// A short stream's reader makes the first rung of its buffers alone (block.h:
// the input 1 KB, lzw's output 1 KB, the windows 1 KB; DESIGN 872 point 6): a
// reader of a stream of 256 bytes held mid-stream retains its state, a block
// of 1 KB, its window and its source, under 4 KB (1 344-3 264 B, as the test
// prints). On 8879b1470 the first input was 16 KB (flate, zlib, gzip, lzw) or
// 4 KB in a block of 8 KB (the codec readers, lzma, xz), the windows 4 KB and
// lzw's output 32 KB: 8 512-8 624 B retained by the codec readers, lzma and
// xz, 22 264-22 360 B by flate, zlib and gzip, 82 344 B by lzw
TYPED_TEST(CompressStreamHandles_Tests, AShortStreamsReaderMakesTheFirstRungAlone) {
    const std::string plain = sample().substr(0, 256);
    const auto r = TypeParam::make_reader(io::reader(io::buffer(pack<TypeParam>(plain))));
    EXPECT_EQ(read_some(r, 100), plain.substr(0, 100));
    const size_t kept = collector::get_retained(&state_of(r)).bytes;
    std::printf("%s of 256 bytes held mid-stream retains %zu B\n", TypeParam::reader_name, kept);
    EXPECT_LT(kept, size_t(4096));
    EXPECT_EQ(read_rest(r), plain.substr(100));
}

namespace {
    // A source of the bytes given that records the room of every read
    struct RoomsSource {
        using families = sgcl::families<io::family::reader>;
        std::string bytes;
        size_t at = 0;
        size_t first = 0;   // the room of the first read
        size_t most = 0;    // the largest room

        expected<size_t, io::error> read(span<byte> b) {
            if (first == 0) {
                first = b.size();
            }
            most = std::max(most, b.size());
            const size_t n = std::min(b.size(), bytes.size() - at);
            std::memcpy(b.data(), bytes.data() + at, n);
            at += n;
            return n;
        }
    };

    // Bytes that compress to about their size (xorshift), past 64 KB packed
    std::string noise(size_t n) {
        std::string s(n, 0);
        uint64_t x = 0x9e3779b97f4a7c15u;
        for (char& c : s) {
            x ^= x << 13;
            x ^= x >> 7;
            x ^= x << 17;
            c = char(x >> 56);
        }
        return s;
    }
}

// A long stream's reader grows its input by the rungs, a read that fills
// its room at a time: the first read asks for 1 KB, the later ones for the
// format's largest input (16 KB for flate, zlib, gzip and lzw; 32 KB for the
// others), so the bulk of a long stream is read in its largest pieces, and
// the whole decodes (lzw: its output grows from 1 KB too). On 8879b1470 the
// first read asked for 16 KB or 4 KB
TYPED_TEST(CompressStreamHandles_Tests, ALongStreamsReaderGrowsItsInputByTheRungs) {
    const std::string plain = noise(200000) + sample();
    sgcl::tracked_ptr<RoomsSource> src = sgcl::make_tracked<RoomsSource>();
    src->bytes = pack<TypeParam>(plain);
    ASSERT_GT(src->bytes.size(), size_t(65536));
    const auto r = TypeParam::make_reader(io::reader(src));
    EXPECT_EQ(read_rest(r), plain);
    EXPECT_EQ(src->first, size_t(1024));
    EXPECT_GE(src->most, size_t(16384));
}

// lzw's output starts at 1 KB and a code's string may be longer: a run of
// one byte of 1 MB makes strings of up to about 1 450 bytes (a run of n
// bytes takes strings of 1, 2, 3, ... bytes: k of them cover k(k+1)/2 bytes);
// the output climbs its rungs (8 KB, 32 KB) as steps stop for room, and the
// stream decodes whole through a thread's reads of 1 byte, read_all and a
// task's read_all
TEST(CompressStreamHandlesMemory_Tests, LzwDecodesAStringLongerThanItsFirstOutput) {
    using F = Format<compress::lzw::writer, compress::lzw::reader>;
    const std::string run(size_t(1) << 20, 'a');
    const std::string packed = pack<F>(run);
    EXPECT_EQ(unpack<F>(packed), run);
    const auto r = F::make_reader(io::reader(io::buffer(packed)));
    std::string got;
    byte b[1];
    for (;;) {
        auto n = r.read(span<byte>(b, 1));
        ASSERT_TRUE(n);
        if (*n == 0) {
            break;
        }
        got += char(b[0]);
    }
    EXPECT_EQ(got, run);
    const auto t = F::make_reader(io::reader(io::buffer(packed)));
    auto all = t.async_read_all().wait();
    ASSERT_TRUE(all);
    EXPECT_EQ(text(*all), run);
    sgcl::async::scheduler::stop();
}

namespace {
    // The plain memory K readers of one format held mid-stream add, a
    // reader: everything the collector does not count. Made and read on
    // this thread with a meter of its allocations; the input, the window
    // and the output are managed (counted by the collector, not here), so
    // what is left is the engine (the coordinator's decision of 2026-10-31)
    template<class Make>
    size_t plain_bytes_a_reader(Make make, size_t readers) {
        sgcl::vector<decltype(make())> held;
        held.reserve(readers);
        byte b[1000];
        (void)make().read(span<byte>(b, sizeof b));   // warmed up: the first stream's tables
        memory_meter m;
        for (size_t i = 0; i < readers; ++i) {
            held.push_back(make());
            EXPECT_TRUE(held.back().read(span<byte>(b, sizeof b)));
        }
        m.stop();
        return m.unmanaged().peak_bytes / readers;
    }
}

// What a reader holds in plain memory is its engine alone: the input (1 KB
// first, by the rungs to 16 KB for flate, zlib, gzip and lzw), the window (to
// 64 KB and its slack) and lzw's output (1 KB first, to 32 KB) are managed,
// counted by the collector (RULES 3.2, pitfall 34). The bound is the engine's size (InflateState, LzwDecoder) and 4 KB for
// what the stream's value and its io value take; on f923d6e62 the input and
// the window were plain: 93 KB a reader of flate, 72 KB of lzw
TEST(CompressStreamHandlesMemory_Tests, AReaderKeepsOnlyItsEngineInPlainMemory) {
    const std::string plain = sample();
    const std::string flate = pack<Format<compress::flate::writer, compress::flate::reader>>(plain);
    const std::string zlib = pack<Format<compress::zlib::writer, compress::zlib::reader>>(plain);
    const std::string gzip = pack<Format<compress::gzip::writer, compress::gzip::reader>>(plain);
    const std::string lzw = pack<Format<compress::lzw::writer, compress::lzw::reader>>(plain);
    constexpr size_t K = 16;
    const size_t inflate_bound = sizeof(compress::detail::InflateState) + 4096;
    // a buffer of its own for every reader (managed: the collector's, not the meter's)
    const size_t a = plain_bytes_a_reader([&] { return compress::flate::reader(io::reader(io::buffer(flate))); }, K);
    const size_t b = plain_bytes_a_reader([&] { return compress::zlib::reader(io::reader(io::buffer(zlib))); }, K);
    const size_t c = plain_bytes_a_reader([&] { return compress::gzip::reader(io::reader(io::buffer(gzip))); }, K);
    const size_t d = plain_bytes_a_reader([&] { return compress::lzw::reader(io::reader(io::buffer(lzw)), compress::lzw::order::lsb, 8); }, K);
    std::printf("plain bytes a reader held mid-stream: flate %zu zlib %zu gzip %zu (InflateState %zu) lzw %zu (LzwDecoder %zu)\n", a, b, c,
                sizeof(compress::detail::InflateState), d, sizeof(compress::detail::LzwDecoder));
    EXPECT_LT(a, inflate_bound);
    EXPECT_LT(b, inflate_bound);
    EXPECT_LT(c, inflate_bound);
    EXPECT_LT(d, sizeof(compress::detail::LzwDecoder) + 4096);
}

// The writers of flate, zlib and gzip keep their engine's tables in managed
// memory (DESIGN 885; ManagedTable, block.h): a writer held mid-work
// keeps in plain memory only its coder's object and its io value, so a writer
// let go of before its close keeps nothing the collector's trigger does not
// count. The other engines stay plain by measurement (the reasons at their
// members). Writers each written 300 KB of text and flushed, K of them held at
// once, the plain memory they hold (not what a call used and gave back) a
// writer. The bound, 8 KB: the stream's io value, a Deflater's 1.5 KB of
// counters and the engine's own plain memory for
// its large objects, which comes in pieces of 64 KB a thread (2 KB a writer
// over K). On 96d21601f the tables were plain: a writer kept 951 808 B
namespace {
    template<class F>
    size_t plain_bytes_a_writer(const std::string& data, size_t writers) {
        auto one = [&] {
            auto w = F::make_writer(io::writer(io::discard));
            EXPECT_TRUE(w.write(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size())));
            if constexpr (requires { w.flush(); }) {
                EXPECT_TRUE(w.flush());
            }
            return w;
        };
        (void)one();   // warmed up: the first stream's tables, the thread's kept coders
        sgcl::vector<decltype(one())> held;
        held.reserve(writers);
        memory_meter m;
        for (size_t i = 0; i < writers; ++i) {
            held.push_back(one());
        }
        const int64_t kept = m.live_bytes();   // what the writers hold, not what a call used and gave back
        return size_t(std::max<int64_t>(kept, 0)) / writers;
    }

    template<class F>
    void a_writer_keeps_its_tables_managed() {
        const std::string plain = sample(12000);
        constexpr size_t K = 32;
        // a first round, not counted: the engine's one-time table for large
        // objects (~66 KB a thread, RULES 7) comes with the first rounds that
        // hold blocks of 64 KiB and more
        (void)plain_bytes_a_writer<F>(plain, K);
        const size_t w = plain_bytes_a_writer<F>(plain, K);
        std::printf("%s held mid-work: plain %zu B a writer\n", F::writer_name, w);
        EXPECT_LT(w, size_t(8192)) << F::writer_name;
    }
}

TEST(CompressStreamEngineMemory_Tests, AWriterHeldMidWorkKeepsItsTablesInManagedMemory) {
    a_writer_keeps_its_tables_managed<Format<compress::flate::writer, compress::flate::reader>>();
    a_writer_keeps_its_tables_managed<Format<compress::zlib::writer, compress::zlib::reader>>();
    a_writer_keeps_its_tables_managed<Format<compress::gzip::writer, compress::gzip::reader>>();
}

// The options' dictionary, copied into the stream: managed with the state
// (on f923d6e62 a std::vector of the stream object). A reader and a writer of
// zlib with a dictionary of 32 KB retain it in managed memory and take no
// plain memory for it: the plain memory of the pair is the reader's
// InflateState and the streams' values, never the two copies of 32 KB. The
// pair runs once before the meter: the writer's engine is the thread's kept
// Deflater, whose window grows to its full size at its first reset with a
// dictionary (deflate.cpp) and keeps it
TEST(CompressStreamHandlesMemory_Tests, ADictionaryCopyIsManaged) {
    const std::string words = sample(1500).substr(0, 32768);
    const sgcl::vector<byte> dict = bytes(words);
    compress::zlib::options o;
    o.dictionary = dict.as_slice();
    auto pair = [&](memory_meter* m) {
        io::buffer packed;
        const compress::zlib::writer w(io::writer(packed), o);
        EXPECT_GE(collector::get_retained(&state_of(w)).bytes, dict.size());
        EXPECT_TRUE(w.write(span<const byte>(dict.data(), dict.size())));
        EXPECT_TRUE(w.close());
        const compress::zlib::reader r(io::reader(packed), o);
        EXPECT_GE(collector::get_retained(&state_of(r)).bytes, dict.size());
        byte b[1000];
        auto first = r.read(span<byte>(b, sizeof b));
        EXPECT_TRUE(first);
        if (m) {
            m->stop();
        }
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(b), first ? *first : 0) + read_rest(r), words);
    };
    pair(nullptr);   // warmed up: the thread's Deflater and its window
    memory_meter m;
    pair(&m);
    std::printf("plain bytes of a zlib writer and reader with a dictionary of 32 KB: %zu\n", m.unmanaged().peak_bytes);
    EXPECT_LT(m.unmanaged().peak_bytes, sizeof(compress::detail::InflateState) + 16384);
}

// tar's reader and writer: the same handle form
TEST(CompressStreamHandlesTar_Tests, TheShapeAndAnEmptyHandle) {
    static_assert(sgcl::req::handle<compress::tar::reader> && sgcl::req::handle<compress::tar::writer>);
    static_assert(sizeof(compress::tar::reader) == 8 && sizeof(compress::tar::writer) == 8);
    static_assert(sgcl::req::declares<compress::tar::writer, compress::family::archive_writer>);
    const std::string mr = empty_message("tar::reader"), mw = empty_message("tar::writer");
    const compress::tar::reader r;
    EXPECT_FALSE(r);
    EXPECT_EQ(thrown([&] { return r.next(); }), mr);
    EXPECT_EQ(thrown([&] { return r.async_next(); }), mr);
    EXPECT_EQ(thrown([&] { return r.read_all(); }), mr);
    EXPECT_EQ(thrown([&] { return r.close(); }), mr);
    EXPECT_EQ(thrown([&] { return r.last_error(); }), mr);
    const compress::tar::writer w;
    EXPECT_FALSE(w);
    compress::tar::entry e;
    e.name = "a";
    EXPECT_EQ(thrown([&] { return w.write_header(e); }), mw);
    EXPECT_EQ(thrown([&] { return w.async_write_header(e); }), mw);
    EXPECT_EQ(thrown([&] { return w.write(std::string("x")); }), mw);
    EXPECT_EQ(thrown([&] { return w.add_file(sgcl::string("x")); }), mw);
    EXPECT_EQ(thrown([&] { return w.close(); }), mw);
    EXPECT_EQ(thrown([&] { return w.async_close(); }), mw);
    EXPECT_EQ(thrown([&] { return w.last_error(); }), mw);
}

namespace {
    compress::tar::entry tar_file(std::string name, uint64_t size) {
        compress::tar::entry e;
        e.name = sgcl::string(name);
        e.size = size;
        return e;
    }

    // The first header's type flag set, its checksum made again
    void set_flag(std::string& tar, char flag) {
        tar[156] = flag;
        std::fill(tar.begin() + 148, tar.begin() + 156, ' ');
        unsigned sum = 0;
        for (size_t i = 0; i < 512; ++i) {
            sum += uint8_t(tar[i]);
        }
        char digits[8];
        std::snprintf(digits, sizeof digits, "%06o", sum);
        std::copy(digits, digits + 6, tar.begin() + 148);
        tar[154] = '\0';
        tar[155] = ' ';
    }

    std::string tar_of(size_t files) {
        io::buffer out;
        compress::tar::writer w(out);
        for (size_t i = 0; i < files; ++i) {
            EXPECT_TRUE(w.write_header(tar_file("f" + std::to_string(i), 3)));
            EXPECT_TRUE(w.write(std::string("abc")));
        }
        EXPECT_TRUE(w.close());
        return contents(out);
    }
}

// A copy of a tar reader stands where the reader stands; the records and
// the buffer let go of at the archive's end, the first error and the close;
// after the close next() and read give io::errc::closed
TEST(CompressStreamHandlesTar_Tests, TheReaderAsAHandle) {
    const std::string archive = tar_of(3);
    {
        const compress::tar::reader r{io::reader(io::buffer(archive))};
        const auto copy = r;
        auto first = r.next();
        ASSERT_TRUE(first && *first);
        EXPECT_EQ((*first)->name, "f0");
        auto second = copy.next();
        ASSERT_TRUE(second && *second);
        EXPECT_EQ((*second)->name, "f1");
        EXPECT_EQ(read_rest(r), "abc");
        EXPECT_TRUE(state_of(r).holds_engine());
        ASSERT_TRUE(copy.next());
        auto end = r.next();
        ASSERT_TRUE(end);
        EXPECT_FALSE(*end);
        EXPECT_FALSE(state_of(r).holds_engine());   // the archive's end
        EXPECT_TRUE(copy.close());
        auto late = r.next();
        ASSERT_FALSE(late);   // a reader that ended keeps no error: the close gives io::errc::closed
        ASSERT_TRUE(late.error().io_error());
        EXPECT_TRUE(late.error().io_error()->is_closed());
    }
    {
        const compress::tar::reader r{io::reader(io::buffer(archive))};
        ASSERT_TRUE(r.next());
        EXPECT_TRUE(r.close());   // before the end
        EXPECT_FALSE(state_of(r).holds_engine());
        byte b[4];
        auto rd = r.read(span<byte>(b, sizeof b));
        ASSERT_FALSE(rd);
        EXPECT_TRUE(rd.error().is_closed());
    }
    {
        std::string cut = archive.substr(0, 514);   // inside the first file's data (2 of its 3 bytes)
        const compress::tar::reader r{io::reader(io::buffer(cut))};
        ASSERT_TRUE(r.next());
        auto bad = r.next();
        ASSERT_FALSE(bad);
        EXPECT_EQ(bad.error().code(), compress::errc::unexpected_end);
        EXPECT_FALSE(state_of(r).holds_engine());   // the first error that stops the reader
        auto again = r.next();
        ASSERT_FALSE(again);
        EXPECT_EQ(again.error().code(), compress::errc::unexpected_end);
    }
    {
        const compress::tar::reader r{io::reader(io::buffer(archive))};
        auto first = r.async_next().wait();
        ASSERT_TRUE(first && *first);
        sgcl::vector<byte> b(16);
        auto n = r.async_read(b.as_slice()).wait();
        ASSERT_TRUE(n);
        EXPECT_EQ(*n, 3u);
        EXPECT_TRUE(r.async_close().wait());
        EXPECT_FALSE(state_of(r).holds_engine());
    }
    sgcl::async::scheduler::stop();
}

// tar's reader reads a source that answers more than its room within the
// room, as the stream readers do; on 96d21601f the count went into the end of
// the buffer as it came (review F5)
TEST(CompressStreamHandlesTar_Tests, ASourceThatAnswersMoreThanItsRoomIsReadWithinIt) {
    sgcl::tracked_ptr<OverReportingSource> source(sgcl::make_tracked<OverReportingSource>());
    source->data = tar_of(40);
    const compress::tar::reader r{io::reader(source)};
    for (size_t i = 0; i < 40; ++i) {
        auto e = r.next();
        ASSERT_TRUE(e && *e) << i;
        EXPECT_EQ((*e)->name, "f" + std::to_string(i));
        EXPECT_EQ(read_rest(r), "abc");
    }
    auto end = r.next();
    ASSERT_TRUE(end);
    EXPECT_FALSE(*end);
    EXPECT_GT(source->over, 0u);
}

// A copy of a tar writer writes the same archive; the names written let go
// of at the close and at the first error
TEST(CompressStreamHandlesTar_Tests, TheWriterAsAHandle) {
    io::buffer out;
    const compress::tar::writer w(out);
    const auto copy = w;
    ASSERT_TRUE(w.write_header(tar_file("a", 2)));
    ASSERT_TRUE(copy.write(std::string("a")));
    ASSERT_TRUE(w.write(std::string("b")));
    ASSERT_TRUE(copy.async_write_header(tar_file("c", 0)).wait());
    EXPECT_TRUE(state_of(w).holds_engine());
    ASSERT_TRUE(copy.async_close().wait());
    EXPECT_FALSE(state_of(w).holds_engine());
    const compress::tar::reader r{io::reader(io::buffer(contents(out)))};
    auto a = r.next();
    ASSERT_TRUE(a && *a);
    EXPECT_EQ(read_rest(r), "ab");
    auto c = r.next();
    ASSERT_TRUE(c && *c);
    EXPECT_EQ((*c)->name, "c");

    sgcl::tracked_ptr<FailingSink> sink(sgcl::make_tracked<FailingSink>());
    const compress::tar::writer f{io::writer(sink)};
    EXPECT_FALSE(f.write_header(tar_file("x", 0)));
    EXPECT_FALSE(state_of(f).holds_engine());   // the first error
    EXPECT_FALSE(f.close());
    sgcl::async::scheduler::stop();
}

namespace {
    // A program's sink that holds the tar or zip writer writing into it, a
    // program's source that holds the tar reader reading from it (DoD 10)
    template<class W>
    struct ArchiveBackSink {
        using families = sgcl::families<io::family::writer>;
        W w;

        expected<size_t, io::error> write(span<const byte> b) {
            return b.size();
        }
    };

    struct TarBackSource {
        using families = sgcl::families<io::family::reader>;
        compress::tar::reader r;

        expected<size_t, io::error> read(span<byte>) {
            return 0;
        }
    };
}

// DoD 10 for tar's reader and writer and zip's writer: an object of the
// program holds the handle and the handle's state holds that object (its
// stream, and zip's entry writer in turn); after a collection nothing of
// either is alive, whether the archive was left part-way or closed
TEST(CompressStreamHandlesTar_Tests, ACycleThroughTheHandleIsCollected) {
    sgcl::weak_ptr<ArchiveBackSink<compress::tar::writer>> tar_left, tar_closed;
    sgcl::weak_ptr<ArchiveBackSink<compress::zip::writer>> zip_left, zip_closed;
    sgcl::weak_ptr<TarBackSource> source_left;
    off_frame([&] {
        auto t = sgcl::make_tracked<ArchiveBackSink<compress::tar::writer>>();
        sgcl::tracked_ptr<ArchiveBackSink<compress::tar::writer>> tp(std::move(t));
        tp->w = compress::tar::writer(io::writer(tp));
        ASSERT_TRUE(tp->w.write_header(tar_file("a", 2)));
        ASSERT_TRUE(tp->w.write(std::string("a")));   // left mid-entry
        tar_left = tp;
        sgcl::tracked_ptr<ArchiveBackSink<compress::tar::writer>> tc(sgcl::make_tracked<ArchiveBackSink<compress::tar::writer>>());
        tc->w = compress::tar::writer(io::writer(tc));
        ASSERT_TRUE(tc->w.write_header(tar_file("b", 0)));
        EXPECT_TRUE(tc->w.async_close().wait());
        tar_closed = tc;
        sgcl::tracked_ptr<ArchiveBackSink<compress::zip::writer>> zp(sgcl::make_tracked<ArchiveBackSink<compress::zip::writer>>());
        zp->w = compress::zip::writer(io::writer(zp));
        auto e = zp->w.create(sgcl::string("open.txt"));   // an entry writer left open: the state holds it, it holds the state
        ASSERT_TRUE(e);
        ASSERT_TRUE(e->write(std::string("x")));
        zip_left = zp;
        sgcl::tracked_ptr<ArchiveBackSink<compress::zip::writer>> zc(sgcl::make_tracked<ArchiveBackSink<compress::zip::writer>>());
        zc->w = compress::zip::writer(io::writer(zc));
        ASSERT_TRUE(zc->w.add(sgcl::string("a.txt"), span<const byte>()));
        EXPECT_TRUE(zc->w.async_close().wait());
        zip_closed = zc;
        sgcl::tracked_ptr<TarBackSource> sp(sgcl::make_tracked<TarBackSource>());
        sp->r = compress::tar::reader(io::reader(sp));
        auto end = sp->r.next();   // an empty source: the archive's end, the records let go of
        ASSERT_TRUE(end);
        source_left = sp;
    });
    collector::force_collect(true);
    EXPECT_TRUE(tar_left.expired());
    EXPECT_TRUE(tar_closed.expired());
    EXPECT_TRUE(zip_left.expired());
    EXPECT_TRUE(zip_closed.expired());
    EXPECT_TRUE(source_left.expired());
    sgcl::async::scheduler::stop();
}

// A long name: a GNU long name of 300 000 bytes read, a pax path of as
// many written — kept by the stream in managed memory (the name, for the
// messages), its plain memory not growing with it (pitfall 34). On the
// base the reader's buffer and names were std::string and plain blocks
TEST(CompressStreamHandlesTar_Tests, ALongNameIsKeptInManagedMemory) {
    const std::string name(300000, 'n');
    io::buffer out;
    {
        // warmed up first: the engine's one-time table for large objects
        // (~66 KB a thread, RULES 7) is not the stream's
        io::buffer warm;
        ASSERT_TRUE(compress::tar::writer(warm).write_header(tar_file(name, 0)));
        const compress::tar::writer w(out);
        memory_meter m;
        ASSERT_TRUE(w.write_header(tar_file(name, 1)));
        EXPECT_LT(m.live_bytes(), int64_t(64 * 1024));   // the pax header's bytes given back
        EXPECT_GE(collector::get_retained(&state_of(w)).bytes, name.size());
        ASSERT_TRUE(w.write(std::string("x")));
        ASSERT_TRUE(w.close());
    }
    // the same name as GNU writes it ('L', then the entry)
    std::string gnu;
    {
        compress::tar::entry e = tar_file("././@LongLink", name.size() + 1);
        io::buffer b;
        compress::tar::writer w(b);
        ASSERT_TRUE(w.write_header(e));
        ASSERT_TRUE(w.write(name + '\0'));
        ASSERT_TRUE(w.close());
        gnu = contents(b);
        gnu.resize(gnu.size() - 1024);    // the end blocks off
        set_flag(gnu, 'L');               // the type flag: a GNU long name
        gnu += tar_of(1).substr(0, 1024);  // the entry it names (its header and data)
        gnu += std::string(1024, '\0');
    }
    for (const std::string* archive : {&gnu}) {
        (void)compress::tar::reader{io::reader(io::buffer(*archive))}.next();   // warmed up, as the writer
        const compress::tar::reader r{io::reader(io::buffer(*archive))};
        memory_meter m;
        auto e = r.next();
        ASSERT_TRUE(e && *e);
        EXPECT_EQ((*e)->name.size(), name.size());
        EXPECT_LT(m.live_bytes(), int64_t(64 * 1024));
        EXPECT_GE(collector::get_retained(&state_of(r)).bytes, name.size());
    }
}

// zip's writer: the handle form, the central records in managed memory and
// let go of at the close with the names written
TEST(CompressStreamHandlesZip_Tests, TheWriterAsAHandle) {
    static_assert(sgcl::req::handle<compress::zip::writer> && sizeof(compress::zip::writer) == 8);
    const std::string m = empty_message("zip::writer");
    const compress::zip::writer empty;
    EXPECT_FALSE(empty);
    EXPECT_EQ(thrown([&] { return empty.create(sgcl::string("a")); }), m);
    EXPECT_EQ(thrown([&] { return empty.add(sgcl::string("a"), span<const byte>()); }), m);
    EXPECT_EQ(thrown([&] { return empty.async_add(sgcl::string("a"), slice<const byte>()); }), m);
    EXPECT_EQ(thrown([&] { return empty.async_create(compress::zip::entry{}); }), m);
    EXPECT_EQ(thrown([&] { return empty.set_comment(sgcl::string("c")); }), m);
    EXPECT_EQ(thrown([&] { return empty.close(); }), m);
    EXPECT_EQ(thrown([&] { return empty.async_close(); }), m);
    EXPECT_EQ(thrown([&] { return empty.is_closed(); }), m);
    EXPECT_EQ(thrown([&] { return empty.last_error(); }), m);

    io::buffer out;
    const compress::zip::writer w(out);
    const auto copy = w;
    constexpr size_t N = 2000;
    for (size_t i = 0; i < N; ++i) {
        ASSERT_TRUE((i % 2 ? w : copy).add(sgcl::string("entry-" + std::to_string(i)), span<const byte>()));
    }
    // the central records: 46 bytes and the name an entry, managed
    EXPECT_GE(collector::get_retained(&state_of(w)).bytes, N * 46);
    EXPECT_GE(state_of(w).central.size(), N * 46);
    auto c = copy.async_create(compress::zip::entry{.name = "last"}).wait();
    ASSERT_TRUE(c);
    ASSERT_TRUE(c->write(std::string("data")));
    ASSERT_TRUE(w.async_close().wait());   // ends "last"
    EXPECT_TRUE(copy.is_closed());
    EXPECT_EQ(state_of(w).central.size(), 0u);   // let go of with the names
    auto a = compress::zip::archive::from(out.data());
    ASSERT_TRUE(a);
    EXPECT_EQ(a->entries().size(), N + 1);
    EXPECT_EQ(text(*a->read("last")), "data");
    sgcl::async::scheduler::stop();
}

namespace {
    // A sink that takes `left` bytes and fails every write past them
    struct ShortSink {
        using families = sgcl::families<io::family::writer>;

        size_t left = 0;

        expected<size_t, io::error> write(span<const byte> d) {
            if (d.size() > left) {
                left = 0;
                return unexpected<io::error>(broken());
            }
            left -= d.size();
            return d.size();
        }
    };
}

// The options' password of a zip::writer is zeroed when the writer keeps
// its first error, as its close zeroes it, not when the collector sweeps
// the state (RULES 3.17, review F6); an entry's AES keys when the entry
// ends, by its close or after its code, and at once when a write under it
// fails (review D1: on 32736a3ec they stayed to the entry's close).
// The collector is parked: no sweep explains a count back at its start (on
// the base both stayed up until the state and the entry were swept)
TEST(CompressStreamHandlesZip_Tests, AWriterWhoseStreamFailsHoldsNoPasswordAfterwards) {
    namespace cd = compress::detail;
    using Access = compress::zip::detail::WriterAccess;
    const std::string data = noise(size_t(256) << 10);
    const span<const byte> d(reinterpret_cast<const byte*>(data.data()), data.size());
    {
        sgcl::collector::stepper parked(true);
        parked.advance_to(sgcl::collector::stepper::phase::start);
        const long passwords = cd::zip_passwords_live.load(), keys = cd::zip_keys_live.load();
        {
            // the first write, the entry's local header, fails: kept
            sgcl::tracked_ptr<FailingSink> sink(sgcl::make_tracked<FailingSink>());
            const compress::zip::writer w(io::writer(sink), compress::zip::options{.password = "correct horse"});
            EXPECT_TRUE(Access::holds_password(w));
            EXPECT_EQ(cd::zip_passwords_live.load(), passwords + 1);
            auto e = w.create(sgcl::string("a"));
            ASSERT_TRUE(w.last_error());
            EXPECT_FALSE(Access::holds_password(w));
            EXPECT_EQ(cd::zip_passwords_live.load(), passwords);
            EXPECT_EQ(state_of(w).central.size(), 0u);
            EXPECT_FALSE(w.close());
        }
        {
            // the header goes, the data under the encryption fails part-way
            sgcl::tracked_ptr<ShortSink> sink(sgcl::make_tracked<ShortSink>());
            sink->left = 4096;
            const compress::zip::writer w(io::writer(sink), compress::zip::options{.password = "correct horse"});
            auto e = w.create(sgcl::string("a"));
            ASSERT_TRUE(e);
            EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
            EXPECT_FALSE(e->write(d));
            EXPECT_EQ(cd::zip_keys_live.load(), keys) << "the keys go at the failed write (review D1)";
            ASSERT_TRUE(w.last_error());
            EXPECT_FALSE(Access::holds_password(w));
            EXPECT_EQ(cd::zip_passwords_live.load(), passwords);
            const auto later = e->write(d.first(10));
            ASSERT_FALSE(later);
            EXPECT_EQ(later.error(), *state_of(w).error) << "a later write answers the kept failure";
            const auto closed = e->close();
            ASSERT_FALSE(closed);
            EXPECT_EQ(closed.error(), *state_of(w).error);
            EXPECT_EQ(cd::zip_keys_live.load(), keys) << "the entry ended before its code";
            EXPECT_FALSE(w.close());
        }
        {
            // the same through the task form of the entry's write
            sgcl::tracked_ptr<ShortSink> sink(sgcl::make_tracked<ShortSink>());
            sink->left = 4096;
            const compress::zip::writer w(io::writer(sink), compress::zip::options{.password = "correct horse"});
            auto e = w.create(sgcl::string("a"));
            ASSERT_TRUE(e);
            EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
            const sgcl::vector<byte> owned = bytes(data);
            EXPECT_FALSE(e->async_write(owned.as_slice()).wait());
            EXPECT_EQ(cd::zip_keys_live.load(), keys) << "the keys go at the failed write (review D1)";
            ASSERT_TRUE(w.last_error());
            const auto closed = e->async_close().wait();
            ASSERT_FALSE(closed);
            EXPECT_EQ(closed.error(), *state_of(w).error);
            EXPECT_FALSE(w.close());
        }
        {
            // stored: the encryption writes the sink itself, and the
            // entry's close makes the code (the keys zeroed) though its
            // write fails
            sgcl::tracked_ptr<ShortSink> sink(sgcl::make_tracked<ShortSink>());
            sink->left = 600;
            const compress::zip::writer w(io::writer(sink), compress::zip::options{.method = compress::zip::method::store, .password = "correct horse"});
            auto e = w.create(sgcl::string("a"));
            ASSERT_TRUE(e);
            EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
            EXPECT_FALSE(e->write(d.first(1000)));
            EXPECT_EQ(cd::zip_keys_live.load(), keys) << "the keys go at the failed write (review D1)";
            EXPECT_FALSE(e->close());
            EXPECT_EQ(cd::zip_keys_live.load(), keys);
            EXPECT_FALSE(Access::holds_password(w));
            (void)w.close();
        }
        {
            // a writer that succeeds: the entry's keys go at the entry's
            // close, the password at the writer's
            io::buffer out;
            const compress::zip::writer w(out, compress::zip::options{.password = "correct horse"});
            auto e = w.create(sgcl::string("a"));
            ASSERT_TRUE(e);
            ASSERT_TRUE(e->write(d));
            EXPECT_EQ(cd::zip_keys_live.load(), keys + 1);
            ASSERT_TRUE(e->close());
            EXPECT_EQ(cd::zip_keys_live.load(), keys);
            EXPECT_TRUE(Access::holds_password(w));
            ASSERT_TRUE(w.close());
            EXPECT_FALSE(Access::holds_password(w));
            EXPECT_EQ(cd::zip_passwords_live.load(), passwords);
            auto a = compress::zip::archive::from(out.data(), compress::zip::options{.password = "correct horse"});
            ASSERT_TRUE(a);
            auto back = a->read("a");
            ASSERT_TRUE(back);
            EXPECT_EQ(back->size(), data.size());
        }
        parked.finish_cycle();
        parked.finish_cycle();
    }
    sgcl::async::scheduler::stop();
}

// lzma's and xz's window, which grows with the data decoded up to the
// dictionary, is managed memory: the plain memory a read of a stream takes
// does not grow with what it decodes (pitfall 34; on the base the window
// was a plain array, 1 byte a byte and more)
TEST(CompressStreamHandlesMemory_Tests, LzmaAndXzWindowsAreManaged) {
    // the packed text made outside the measure: the gen gives the stream
    auto lzma_gen = [](size_t n) { return text(compress::lzma::compress(bytes(sample(n / 24)), {.level = 1})); };
    auto xz_gen = [](size_t n) { return text(compress::xz::compress(bytes(sample(n / 24)), {.level = 1})); };
    auto lzma_drain = [](const std::string& packed) {
        compress::lzma::reader r{io::reader(io::buffer(packed))};
        byte b[4096];
        size_t total = 0;
        while (auto n = r.read(span<byte>(b, sizeof b))) {
            if (*n == 0) {
                break;
            }
            total += *n;
        }
        return total;
    };
    auto xz_drain = [](const std::string& packed) {
        compress::xz::reader r{io::reader(io::buffer(packed))};
        byte b[4096];
        size_t total = 0;
        while (auto n = r.read(span<byte>(b, sizeof b))) {
            if (*n == 0) {
                break;
            }
            total += *n;
        }
        return total;
    };
    // per byte of output (24 bytes a line): the window plain was at least 1
    // byte a byte; managed, the plain memory is the engine's and the
    // stream's fixed parts
    EXPECT_MEMORY_LINEAR(lzma_gen, lzma_drain,
                         memory_linearity::Options{.n = 64 * 1024, .peak_per_unit = 0.05, .allocated_per_unit = 0.05,
                                                   .which = memory_linearity::memory::unmanaged});
    EXPECT_MEMORY_LINEAR(xz_gen, xz_drain,
                         memory_linearity::Options{.n = 64 * 1024, .peak_per_unit = 0.05, .allocated_per_unit = 0.05,
                                                   .which = memory_linearity::memory::unmanaged});
}

// xz's records of the blocks it has read (one a block, held against the
// stream's index) are counted plain memory (DESIGN 1417; managed before,
// each doubling leaving the old block to the sweep): 16 bytes a block, a
// doubling's room at most as much again, so at most 48 bytes a block while
// one grows (the old block and the new, 16 x 1.5 x 2) and 64 allocated in
// all (16 x 2 x 2); the trigger counts them and the stream's end gives
// them back
TEST(CompressStreamHandlesMemory_Tests, XzRecordsAreCounted) {
#if !SGCL_TEST_LIBLZMA
    GTEST_SKIP() << "liblzma not found (SGCL_XZ_ROOT)";
#else
    auto gen = [](size_t blocks) {
        const std::string plain = sample(blocks * 1024 / 24 + 1).substr(0, blocks * 1024);
        lzma_mt mt{};
        mt.threads = 1;
        mt.block_size = 1024;   // a block a KiB of the data
        mt.preset = 0;
        mt.check = LZMA_CHECK_CRC32;
        lzma_stream s = LZMA_STREAM_INIT;
        EXPECT_EQ(lzma_stream_encoder_mt(&s, &mt), LZMA_OK);
        std::string out;
        std::string buf(1 << 16, 0);
        s.next_in = reinterpret_cast<const uint8_t*>(plain.data());
        s.avail_in = plain.size();
        lzma_ret r;
        do {
            s.next_out = reinterpret_cast<uint8_t*>(buf.data());
            s.avail_out = buf.size();
            r = lzma_code(&s, LZMA_FINISH);
            out.append(buf.data(), buf.size() - s.avail_out);
        } while (r == LZMA_OK);
        EXPECT_EQ(r, LZMA_STREAM_END);
        lzma_end(&s);
        return out;
    };
    auto drain = [](const std::string& packed) {
        compress::xz::reader r{io::reader(io::buffer(packed))};
        byte b[4096];
        size_t total = 0;
        while (auto n = r.read(span<byte>(b, sizeof b))) {
            if (*n == 0) {
                break;
            }
            total += *n;
        }
        EXPECT_FALSE(r.last_error());
        return total;
    };
    EXPECT_MEMORY_LINEAR(gen, drain,
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 48, .allocated_per_unit = 64,
                                                   .which = memory_linearity::memory::unmanaged});
#endif
}

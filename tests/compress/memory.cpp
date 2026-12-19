//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory of the coders by what arrived (DESIGN 548 a, 554, 560): a
// stream's encoder sizes its window and its tables by the data it was
// given until the data passes the window, and a decoder's window grows
// with what it decodes, so that a short stream costs what it holds, not the
// level's window (LZMA's 8 MiB, brotli's 4 MiB) nor the one a header names.
// Each bound below is far under what the coder took before: the numbers in
// the comments were measured on the code before the change (unmanaged peak,
// macOS, Release).
#include <tests/compress/common.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <cstring>
#include <random>

using namespace compress_test;

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // n bytes of words, the same for a seed
    std::string words(size_t n, unsigned seed = 1) {
        std::mt19937 rng(seed);
        static const char* w[] = {"the ", "window ", "of ", "a ", "stream ", "and ", "its ", "tables\n", "memory ", "grows, "};
        std::string s;
        while (s.size() < n) {
            s += w[rng() % 10];
            if (rng() % 50 == 0) {
                s += std::to_string(rng());
            }
        }
        s.resize(n);
        return s;
    }

    // The collector made before a meter starts (quality-1 Q13): the first
    // managed allocation of the process makes the managed heap's tables,
    // sized by the machine's memory (page and chunk tables by calloc,
    // untouched zero pages until used), once, whatever the call; under ASan
    // the meter counts calloc (its malloc hooks), elsewhere only operator
    // new, so the first call measured in an ASan program was charged 64 MiB
    // of them (lzma -6's 69 128 504 bytes, run alone: allocation-size-too-big
    // with max_allocation_size_mb=16 points at Heap::Heap's calloc)
    void collector_made() {
        static const bool made = [] {
            auto first = sgcl::make_tracked<int>();
            return first != nullptr;
        }();
        (void)made;
    }

    // The unmanaged peak of f(), the most the call held at once
    template<class F>
    size_t peak_of(F&& f) {
        collector_made();
        memory_meter m;
        f();
        m.stop();
        return m.unmanaged().peak_bytes;
    }

    // A stream written whole by a writer of type W, closed
    template<class W, class O>
    std::string written(const std::string& data, const O& o, bool flush = false) {
        io::buffer sink;
        W w(sink, o);
        EXPECT_TRUE(w.write(bytes(data)));
        if constexpr (requires { w.flush(); }) {
            if (flush) {
                EXPECT_TRUE(w.flush());
            }
        }
        EXPECT_TRUE(w.close());
        return contents(sink);
    }

    // What a reader of type R reads from the stream, a few bytes at a time
    template<class R>
    std::string read_back(const std::string& stream) {
        R r(dribble{stream, 777});
        auto all = r.read_all();
        EXPECT_TRUE(all);
        return all ? text(*all) : std::string();
    }

    // The least of three runs' peaks: what falls on one run only (the
    // collector's work done on this thread when a managed allocation of the
    // call starts it, after tests that left garbage) is not the call's
    template<class F>
    size_t least_peak_of(F&& f) {
        size_t least = SIZE_MAX;
        for (int i = 0; i < 3; ++i) {
            least = std::min(least, peak_of(f));
        }
        return least;
    }

    // What a stream holds above the thread's one-time setup (RULES §7
    // "Memory per unit": warm up first): f() run once unmetered, then
    // `then()`, then f() measured — its unmanaged peak and, where they are
    // counted (Debug), its managed bytes. A thread's first managed object
    // of a size class makes that object pool's page metadata, a header slab
    // of 64 KiB of plain memory (ObjectPoolAllocatorBase::_next_page,
    // HeaderSlab::alloc), kept for the thread; the meter charged those slabs
    // to the first stream that needed them, so a bound on a cold stream
    // depended on the tests before it: it failed alone and passed in the
    // whole program (DESIGN 942 has the figures). `then` is for flate, zlib and
    // gzip, whose thread keeps the encoder of the level last closed
    // (src/compress/detail/stream.cpp, give_stream_deflater): a stream of
    // another level takes that place, so that the stream measured makes its
    // own encoder instead of resetting the kept one
    template<class F, class G>
    size_t held_above_setup(const char* what, F&& f, G&& then) {
        collector_made();
        f();
        then();
        memory_meter m;
        f();
        m.stop();
        const size_t held = m.unmanaged().peak_bytes + m.managed().allocated_bytes;
        std::printf("%s after its warm-up: unmanaged peak %zu B, managed %zu B%s\n", what, m.unmanaged().peak_bytes,
                    m.managed().allocated_bytes, memory_meter::managed_counted ? "" : " (not counted in Release)");
        return held;
    }

    template<class F>
    size_t held_above_setup(const char* what, F&& f) {
        return held_above_setup(what, f, [] {});
    }

#define SGCL_NEEDS_UNMANAGED_METER()                                                        \
    if (!memory_meter::unmanaged_counted()) {                                               \
        GTEST_SKIP() << "the unmanaged memory is not counted in this program";              \
    }
}

// A kilobyte through each stream encoder at its default (or largest) level:
// before, the level's whole window and tables were set aside at the start.
// Each stream measured after one like it (held_above_setup); the figures
// are the test's own lines (unmanaged peak, macOS, Release; flate's tables
// are managed, counted in Debug)
TEST(CompressMemory_Tests, AShortStreamsEncoderHoldsWhatItWasGiven) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(1000);
    // lzma -6: 8 MiB dictionary, a binary tree (was 95 MB): 141 792 B
    EXPECT_LT(held_above_setup("lzma -6", [&] { written<compress::lzma::writer>(data, compress::lzma::options{.level = 6}); }), size_t(1) << 20);
    // xz -9: 64 MiB dictionary (was 689 MB): 143 008 B
    EXPECT_LT(held_above_setup("xz -9", [&] { written<compress::xz::writer>(data, compress::xz::options{.level = 9}); }), size_t(1) << 20);
    // zstd 19: an 8 MiB window, the optimal parser (was 103 MB): 200 384 B
    EXPECT_LT(held_above_setup("zstd 19", [&] { written<compress::zstd::writer>(data, compress::zstd::options{.level = 19}); }), size_t(1) << 20);
    // brotli 11: a 4 MiB window, two match finders (was 129 MB): 394 304 B
    EXPECT_LT(held_above_setup("brotli 11", [&] { written<compress::brotli::writer>(data, compress::brotli::options{.level = 11}); }), size_t(2) << 20);
    // bzip2 -9: a 900 kB block (was 1.8 MB): 36 064 B
    EXPECT_LT(held_above_setup("bzip2 -9", [&] { written<compress::bzip2::writer>(data, compress::bzip2::options{.level = 9}); }), size_t(512) << 10);
    // lz4: 4 MiB blocks (was 8.6 MB): 122 880 B
    EXPECT_LT(held_above_setup("lz4", [&] { written<compress::lz4::writer>(data, compress::lz4::options{}); }), size_t(512) << 10);
    // deflate -6: tables of 2^16 and 2 x 2^16 entries (was 1 MB): its own
    // encoder, a level-1 stream having taken the thread's kept place: 1 536 B
    // plain and 46 360 B managed (Debug)
    EXPECT_LT(held_above_setup(
                  "deflate -6", [&] { written<compress::flate::writer>(data, compress::flate::options{.level = 6}); },
                  [&] { written<compress::flate::writer>(data, compress::flate::options{.level = 1}); }),
              size_t(400) << 10);
}

// What the encoders made reads back, and a stream that passes the window
// is coded with the whole of it: the matches reach as far as before
TEST(CompressMemory_Tests, AStreamPastTheWindowStillReachesAllOfIt) {
    // 600 kB written at once, its second half the first again: the second
    // half's matches lie 300 kB back
    std::string half = words(300000, 7);
    const std::string data = half + half;
    {
        auto s = written<compress::lzma::writer>(data, compress::lzma::options{.level = 0});   // a 256 KiB dictionary: passed
        EXPECT_EQ(read_back<compress::lzma::reader>(s), data);
    }
    {
        auto s = written<compress::xz::writer>(data, compress::xz::options{.level = 1});   // 1 MiB: the stream ends within it
        EXPECT_EQ(read_back<compress::xz::reader>(s), data);
        EXPECT_LT(s.size(), data.size() / 4);
    }
    {
        auto s = written<compress::zstd::writer>(data, compress::zstd::options{.level = 1, .window_log = 18});   // passed
        EXPECT_EQ(read_back<compress::zstd::reader>(s), data);
    }
    {
        auto s = written<compress::brotli::writer>(data, compress::brotli::options{.level = 5, .window_log = 18});   // passed
        EXPECT_EQ(read_back<compress::brotli::reader>(s), data);
    }
    {
        auto s = written<compress::bzip2::writer>(data, compress::bzip2::options{.level = 1});   // blocks of 100 kB
        EXPECT_EQ(read_back<compress::bzip2::reader>(s), data);
    }
    {
        auto s = written<compress::lz4::writer>(data, compress::lz4::options{.block_size = compress::lz4::block_size::kb64, .linked_blocks = true});
        EXPECT_EQ(read_back<compress::lz4::reader>(s), data);
    }
    // deflate: a stream that ends within the first window is coded as
    // compress codes it, however it is written: also after a run of noise,
    // which the parse skips through, with a match among its last bytes
    // (fuzzing found such a stream coded otherwise than compress codes it,
    // whose Deflater has its tables before the data)
    std::mt19937 rng(14);
    std::string noise(3000, '\0');
    for (auto& c : noise) {
        c = char(rng());
    }
    const std::string text = words(3000, 1);
    for (const std::string& small : {data.substr(0, 50000), text + noise + text.substr(100, 27)}) {
        for (int level : {1, 3, 6, 9}) {
            (void)compress::flate::compress(bytes(small), {.level = 9 - level});   // the thread's Deflater at another level first
            auto c = compress::flate::compress(bytes(small), {.level = level});
            const std::string whole(reinterpret_cast<const char*>(c.data()), c.size());
            EXPECT_EQ(written<compress::flate::writer>(small, compress::flate::options{.level = level}), whole) << level;
            io::buffer sink;
            compress::flate::writer w(sink, {.level = level});
            for (size_t at = 0; at < small.size(); at += 179) {
                EXPECT_TRUE(w.write(bytes(small.substr(at, 179))));
            }
            EXPECT_TRUE(w.close());
            EXPECT_EQ(contents(sink), whole) << level;
            EXPECT_EQ(read_back<compress::flate::reader>(whole), small);
        }
    }
}

// Streams that flush before their data reaches the window (a message at a
// time): the match finders made for twice the data, grown as it comes, the
// output read back whole; a short one holds little (deflate -9 was 1.15 MB,
// zstd 19 103 MB, brotli 11 127 MB)
TEST(CompressMemory_Tests, AFlushedStreamsTablesGrowWithIt) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string message = words(1000, 12);
    auto flushed = [&](auto tag, const auto& o, const std::string& data, size_t piece) {
        using W = typename decltype(tag)::type;
        io::buffer sink;
        W w(sink, o);
        for (size_t at = 0; at < data.size(); at += piece) {
            EXPECT_TRUE(w.write(bytes(data.substr(at, piece))));
            EXPECT_TRUE(w.flush());
        }
        EXPECT_TRUE(w.close());
        return contents(sink);
    };
    struct flate_t { using type = compress::flate::writer; };
    struct zstd_t { using type = compress::zstd::writer; };
    struct brotli_t { using type = compress::brotli::writer; };
    // each after one like it (held_above_setup), flate with its own
    // encoder (a level-1 stream took the thread's kept place): 2 048 B plain
    // and 211 128 B managed (Debug); zstd 19: 244 064 B; brotli 11: 469 664 B
    EXPECT_LT(held_above_setup(
                  "deflate -9 flushed", [&] { flushed(flate_t{}, compress::flate::options{.level = 9}, message, 500); },
                  [&] { flushed(flate_t{}, compress::flate::options{.level = 1}, message, 500); }),
              size_t(512) << 10);
    EXPECT_LT(held_above_setup("zstd 19 flushed", [&] { flushed(zstd_t{}, compress::zstd::options{.level = 19}, message, 500); }), size_t(1) << 20);
    EXPECT_LT(held_above_setup("brotli 11 flushed", [&] { flushed(brotli_t{}, compress::brotli::options{.level = 11}, message, 500); }), size_t(2) << 20);
    // 400 kB a few kilobytes at a time, its second half the first again:
    // the tables grow past the first ones and the matches reach back
    std::string half = words(200000, 13);
    const std::string data = half + half;
    for (int level : {1, 6, 9}) {
        auto s = flushed(flate_t{}, compress::flate::options{.level = level}, data, 3000);
        EXPECT_EQ(read_back<compress::flate::reader>(s), data) << level;
        EXPECT_LT(s.size(), data.size() / 2) << level;
    }
    {
        auto s = flushed(zstd_t{}, compress::zstd::options{.level = 3}, data, 3000);
        EXPECT_EQ(read_back<compress::zstd::reader>(s), data);
        EXPECT_LT(s.size(), data.size() / 2);
    }
    for (int q : {5, 11}) {
        auto s = flushed(brotli_t{}, compress::brotli::options{.level = q}, data, 30000);
        EXPECT_EQ(read_back<compress::brotli::reader>(s), data) << q;
        EXPECT_LT(s.size(), data.size() / 2) << q;
    }
}

// The chain levels (7 to 9) keep nothing per byte of input but their
// output (DESIGN 1172): the window, the heads and the ring of links are
// the level's once the data passes the window, the symbols a block's, so
// from n = 256 KB (past the window: the tables of 4n are those of n) to 4n
// what grows is the output, a std::vector doubling to it: at most three
// times its bytes held at a growth's copy and four allocated in all; the
// output is under half the input here (asserted), so 1.5 bytes of peak and
// 2 allocated a byte of input. The inputs: text, and the three bytes that
// recur every four with a fourth from noise (every chain as long as the
// window: TheChainSearchIsBoundedPerByte)
TEST(CompressMemory_Tests, TheChainLevelsBytesPerByte) {
    SGCL_NEEDS_UNMANAGED_METER();
    auto recurring = [](size_t n) {
        std::mt19937 rng(23);
        std::string t(n, '\0');
        for (size_t i = 0; i < n; ++i) {
            t[i] = i % 4 == 3 ? char(rng()) : "abc"[i % 4];
        }
        return t;
    };
    for (int level : {7, 8, 9}) {
        for (bool text_input : {true, false}) {
            SCOPED_TRACE("level " + std::to_string(level) + (text_input ? " text" : " recurring"));
            auto gen = [&](size_t n) { return text_input ? words(n, 41) : recurring(n); };
            auto f = [level](const std::string& t) {
                compress::detail::Deflater d(level);
                std::vector<uint8_t> out;
                d.write(reinterpret_cast<const uint8_t*>(t.data()), t.size(), out);
                d.finish(out);
                EXPECT_LT(out.size(), t.size() / 2);
                return out.size();
            };
            EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.n = size_t(256) << 10, .peak_per_unit = 1.5, .allocated_per_unit = 2});
        }
    }
}

// A closed deflate stream gives its encoder back to the thread: the next
// stream of the level takes it (reset) instead of making a window and
// tables again, and codes the same bytes to the same stream (reg-netcodec:
// before, every stream made its own, ~0.5 MB here, left to the collector
// with the writer)
TEST(CompressMemory_Tests, AClosedDeflateStreamsEncoderGoesBackToTheThread) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(10000, 21);
    const std::string first = written<compress::gzip::writer>(data, compress::gzip::options{.level = 6});
    std::string again;
    collector_made();
    memory_meter m;
    again = written<compress::gzip::writer>(data, compress::gzip::options{.level = 6});
    m.stop();
    EXPECT_EQ(again, first);
    EXPECT_EQ(read_back<compress::gzip::reader>(again), data);
    std::printf("gzip -6 stream after one closed on the thread: unmanaged allocated %zu\n", size_t(m.unmanaged().allocated_bytes));
    EXPECT_LT(m.unmanaged().allocated_bytes, size_t(64) << 10);
    // another level: one of its own, kept in its place at the close; both read back
    const std::string fast = written<compress::gzip::writer>(data, compress::gzip::options{.level = 1});
    EXPECT_EQ(read_back<compress::gzip::reader>(fast), data);
    EXPECT_EQ(written<compress::gzip::writer>(data, compress::gzip::options{.level = 6}), first);
}

// The thread keeps the encoder of the level last closed: a first stream of
// another level (here 0, as the flate tests' loops over the levels begin)
// does not hold the place for good. Before, the first one kept stayed, and
// every later gzip -6 stream on the thread made its encoder anew: 424 960 B
// measured here (this test's 64 KB bound; 2 560 B after)
TEST(CompressMemory_Tests, AKeptDeflateEncoderOfAnotherLevelGivesWay) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(10000, 22);
    const std::string stored = written<compress::gzip::writer>(data, compress::gzip::options{.level = 0});
    EXPECT_EQ(read_back<compress::gzip::reader>(stored), data);
    const std::string first = written<compress::gzip::writer>(data, compress::gzip::options{.level = 6});
    std::string again;
    collector_made();
    memory_meter m;
    again = written<compress::gzip::writer>(data, compress::gzip::options{.level = 6});
    m.stop();
    EXPECT_EQ(again, first);
    EXPECT_EQ(read_back<compress::gzip::reader>(again), data);
    std::printf("gzip -6 stream after a level-0 one and a level-6 one closed: unmanaged allocated %zu\n",
                size_t(m.unmanaged().allocated_bytes));
    EXPECT_LT(m.unmanaged().allocated_bytes, size_t(64) << 10);
}

// A one-shot zstd compress without the size in the header still sizes its
// window and tables by the data (was 2.5 MB for 5 bytes)
TEST(CompressMemory_Tests, ZstdCompressSizesItsEngineByTheData) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = "hello";
    std::string made;
    EXPECT_LT(peak_of([&] {
                  auto c = compress::zstd::compress(bytes(data), compress::zstd::options{.content_size = false});
                  made = std::string(reinterpret_cast<const char*>(c.data()), c.size());
              }),
              size_t(256) << 10);
    auto back = compress::zstd::decompress(bytes(made));
    ASSERT_TRUE(back);
    EXPECT_EQ(text(*back), data);
}

// The zstd encoder's plain memory per byte of input under a window of 2^10
// and of 2^17 bytes, in memory and through the writer (DESIGN 1345: the
// window measured from each position keeps the history across a block's
// start, and holds nothing more for it). From n = 512 KiB on the input is
// past the window: the tables are the window's, the rooms of a block (its
// sequences, literals and output) a block's, the writer's buffer two windows
// and two blocks, all of them the same at 4n; what grows with the input is
// the frame (a managed vector, or the io::buffer the writer writes into),
// not counted here. So one more byte adds nothing:
// the bound, 1/16 of a byte, is the meter's resolution over 3n. Levels of
// every strategy
TEST(CompressMemory_Tests, ZstdEncoderBytesPerByteUnderASmallWindow) {
    SGCL_NEEDS_UNMANAGED_METER();
    for (uint8_t window_log : {uint8_t(10), uint8_t(17)}) {
        for (int level : {1, -1, 3, 5, 8, 13, 19}) {
            SCOPED_TRACE("window_log " + std::to_string(window_log) + ", level " + std::to_string(level));
            const compress::zstd::options o {.level = level, .window_log = window_log};
            auto gen = [](size_t n) { return words(n, 43); };
            auto in_memory = [&](const std::string& t) { return compress::zstd::compress(bytes(t), o).size(); };
            auto streamed = [&](const std::string& t) {
                io::buffer sink;   // managed: the frame is not counted
                compress::zstd::writer w(sink, o);
                EXPECT_TRUE(w.write(bytes(t)));
                EXPECT_TRUE(w.close());
                return sink.size();
            };
            const memory_linearity::Options m {.n = size_t(512) << 10, .peak_per_unit = 0.0625, .allocated_per_unit = 0.0625,
                                               .which = memory_linearity::memory::unmanaged};
            EXPECT_MEMORY_LINEAR(gen, in_memory, m);
            EXPECT_MEMORY_LINEAR(gen, streamed, m);
        }
    }
}

// A one-shot zstd decompress takes its work (a block's literals and the
// tables, 153 676 B) from the thread's lent scratch (package 1313): a loop
// of small frames allocates no state after the thread's first call. Before,
// every call made its work anew: 163 840 B a call counted here (a 160 KiB
// block), 16 384 000 B over these 100 frames of a few dozen bytes each,
// what an Arrow column of compressed buffers paid per buffer (office's K2)
TEST(CompressMemory_Tests, ZstdDecompressOfSmallFramesTakesNoStateEachCall) {
    SGCL_NEEDS_UNMANAGED_METER();
    // a compressed block (literals by Huffman, sequences), a raw one, an RLE one
    const std::string texts[] = {words(200, 31), "x", std::string(64, 'z')};
    std::vector<std::string> frames;
    for (const auto& t : texts) {
        auto c = compress::zstd::compress(bytes(t));
        frames.emplace_back(reinterpret_cast<const char*>(c.data()), c.size());
    }
    ASSERT_LT(frames[0].size(), texts[0].size());   // compressed, its tables used
    collector_made();
    for (const auto& f : frames) {   // the thread's first call: its scratch made
        ASSERT_TRUE(compress::zstd::decompress(bytes(f)));
    }
    memory_meter m;
    size_t made = 0;
    for (int i = 0; i < 100; ++i) {
        const size_t k = size_t(i) % 3;
        auto r = compress::zstd::decompress(bytes(frames[k]));
        ASSERT_TRUE(r);
        EXPECT_EQ(text(*r), texts[k]);
        made += r->size();
    }
    m.stop();
    std::printf("zstd decompress of 100 small frames (%zu bytes made): unmanaged allocated %zu\n", made,
                size_t(m.unmanaged().allocated_bytes));
    EXPECT_LT(m.unmanaged().allocated_bytes, size_t(64) << 10);
}

// The decoders of streams whose headers name a large window (the encoder
// flushed before its data reached it) over a kilobyte of data: the window
// grows with what is decoded; before, the header's whole window was set
// aside at the first read
TEST(CompressMemory_Tests, ADecodersWindowGrowsWithTheData) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(1000, 3);
    // the LZMA header's dictionary: 64 MiB, its size unknown (was 67 MB)
    {
        auto s = written<compress::lzma::writer>(data, compress::lzma::options{.level = 9});
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::lzma::reader>(s); }), size_t(512) << 10);
        EXPECT_EQ(got, data);
    }
    // xz's block: LZMA2 with a 64 MiB dictionary (was 67 MB)
    {
        auto s = written<compress::xz::writer>(data, compress::xz::options{.level = 9});
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::xz::reader>(s); }), size_t(512) << 10);
        EXPECT_EQ(got, data);
    }
    // a zstd frame with a 16 MiB window (was 67 MB)
    {
        auto s = written<compress::zstd::writer>(data, compress::zstd::options{.window_log = 24}, true);
        ASSERT_GT(s.size(), 5u);
        EXPECT_EQ(uint8_t(s[5]), uint8_t((24 - 10) << 3));
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::zstd::reader>(s); }), size_t(1) << 20);
        EXPECT_EQ(got, data);
    }
    // a brotli stream with a 16 MiB window (was 17 MB)
    {
        auto s = written<compress::brotli::writer>(data, compress::brotli::options{.level = 5, .window_log = 24}, true);
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::brotli::reader>(s); }), size_t(1) << 20);
        EXPECT_EQ(got, data);
    }
    // an LZ4 frame of 4 MiB blocks (was 8.6 MB)
    {
        auto s = written<compress::lz4::writer>(data, compress::lz4::options{});
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::lz4::reader>(s); }), size_t(512) << 10);
        EXPECT_EQ(got, data);
    }
    // a bzip2 stream of 900 kB blocks (was 4.3 MB)
    {
        auto s = written<compress::bzip2::writer>(data, compress::bzip2::options{.level = 9});
        std::string got;
        EXPECT_LT(peak_of([&] { got = read_back<compress::bzip2::reader>(s); }), size_t(512) << 10);
        EXPECT_EQ(got, data);
    }
}

// 7z's PPMd: a folder shorter than a sixteenth of the level's model gets a
// model of its own size, as 7-Zip sizes one for a short input, and reads
// back (was 16.8 MB for a kilobyte at the default level)
TEST(CompressMemory_Tests, ASevenZipPpmdModelIsSizedByTheFolder) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(1000, 9);
    std::string made;
    EXPECT_LT(peak_of([&] {
                  io::buffer out;
                  compress::sevenzip::writer w(out, compress::sevenzip::options{.method = compress::sevenzip::method::ppmd});
                  w.add(sgcl::string("a.txt"), bytes(data));
                  ASSERT_TRUE(w.close());
                  made = contents(out);
              }),
              size_t(1) << 20);
    auto a = compress::sevenzip::archive::from(bytes(made));
    ASSERT_TRUE(a);
    ASSERT_EQ(a->entries().size(), 1u);
    auto back = a->read(a->entries()[0]);
    ASSERT_TRUE(back);
    EXPECT_EQ(text(*back), data);
    // a folder past the sixteenth: the level's model, read back too
    const std::string big = words(1200000, 10);
    io::buffer out;
    compress::sevenzip::writer w(out, compress::sevenzip::options{.method = compress::sevenzip::method::ppmd, .level = 1});
    w.add(sgcl::string("b.txt"), bytes(big));
    ASSERT_TRUE(w.close());
    const std::string archive = contents(out);
    auto b = compress::sevenzip::archive::from(bytes(archive));
    ASSERT_TRUE(b);
    auto again = b->read(b->entries()[0]);
    ASSERT_TRUE(again);
    EXPECT_EQ(text(*again), big);
}

// The entries of a solid folder read one after another with archive::read
// decode the folder once: each read went on from the folder's start with a
// decoder of its own (a PPMd model, made again: the fuzzing's memory mode
// had 983 bytes make 32 models, 168 MB in all). 64 entries of 1 KB in one
// PPMd folder: the reads in their order, and the first read again after
// them (out of order: from the start, a model of its own, as before), give
// back every byte and allocate under three times what the first read alone
// does (two models; 65 before)
TEST(CompressMemory_Tests, ASolidFolderReadEntryByEntryDecodesOnce) {
    SGCL_NEEDS_UNMANAGED_METER();
    io::buffer out;
    std::vector<std::string> parts;
    {
        compress::sevenzip::writer w(out, compress::sevenzip::options{.method = compress::sevenzip::method::ppmd, .level = 1});
        for (int i = 0; i < 64; ++i) {
            parts.push_back(words(1024, unsigned(100 + i)));
            w.add(sgcl::string("f" + std::to_string(i)), bytes(parts.back()));
        }
        ASSERT_TRUE(w.close());
    }
    const std::string made = contents(out);
    auto first = [&] {
        auto a = compress::sevenzip::archive::from(bytes(made));
        ASSERT_TRUE(a);
        auto d = a->read(a->entries()[0]);
        ASSERT_TRUE(d);
    };
    first();
    collector_made();
    memory_meter one;
    first();
    one.stop();
    memory_meter all;
    {
        auto a = compress::sevenzip::archive::from(bytes(made));
        ASSERT_TRUE(a);
        ASSERT_EQ(a->entries().size(), 64u);
        for (size_t i = 0; i < 64; ++i) {
            auto d = a->read(a->entries()[i]);
            ASSERT_TRUE(d) << i;
            EXPECT_EQ(text(*d), parts[i]) << i;
        }
        auto again = a->read(a->entries()[0]);
        ASSERT_TRUE(again);
        EXPECT_EQ(text(*again), parts[0]);
    }
    all.stop();
    std::printf("7z 64 entries read in order: unmanaged allocated %zu, the first alone %zu\n", size_t(all.unmanaged().allocated_bytes),
                size_t(one.unmanaged().allocated_bytes));
    EXPECT_LT(all.unmanaged().allocated_bytes, 3 * one.unmanaged().allocated_bytes);
}

// A zip writer lets an entry's coder go when the entry ends: three LZMA
// entries hold no more at once than one (before, every entry's encoder lived
// until the collector freed the entry: 31 MB for three, 15 MB for one)
TEST(CompressMemory_Tests, AZipWriterLetsAnEntrysCoderGoAtItsEnd) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(1100000, 5);   // past the 1 MiB dictionary of lzma -1
    auto archive = [&](int entries) {
        io::buffer sink;
        compress::zip::writer w(sink, compress::zip::options{.method = compress::zip::method::lzma, .level = compress::level(1)});
        for (int i = 0; i < entries; ++i) {
            auto e = w.create(sgcl::string("f" + std::to_string(i)));
            ASSERT_TRUE(e);
            ASSERT_TRUE(e->write(bytes(data)));
        }
        ASSERT_TRUE(w.close());
    };
    const size_t one = peak_of([&] { archive(1); });
    const size_t three = peak_of([&] { archive(3); });
    EXPECT_LT(double(three), 1.5 * double(one)) << "one entry " << one << ", three " << three;
}

// quality-1 Q6: a zip writer's deflated entry made a Deflater whose window
// (96 KB, zeroed) and symbol buffers (64 KB) were set aside whatever the
// entry held: 32 entries of a few bytes allocated 9 MB in all. The window
// and the symbols now grow with the data: 32 entries of 40 bytes allocate
// under 32 KiB an entry (the window's first 4 KB, the entry's tables made
// for its size, the writer's buffers), the whole under 1 MiB
TEST(CompressMemory_Tests, AZipWritersSmallEntriesAllocateTheirSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(40, 3);
    auto archive = [&](int entries) {
        io::buffer sink;
        compress::zip::writer w(sink, compress::zip::options{.method = compress::zip::method::deflate});
        for (int i = 0; i < entries; ++i) {
            auto e = w.create(sgcl::string("f" + std::to_string(i)));
            ASSERT_TRUE(e);
            ASSERT_TRUE(e->write(bytes(data)));
        }
        ASSERT_TRUE(w.close());
    };
    archive(1);   // what a first call makes once
    collector_made();
    memory_meter m;
    archive(32);
    m.stop();
    const size_t all = m.unmanaged().allocated_bytes;
    std::printf("zip 32 entries of 40 bytes: unmanaged allocated %zu, peak %zu\n", all, size_t(m.unmanaged().peak_bytes));
    EXPECT_LT(all, size_t(1) << 20);
    EXPECT_LT(all / 32, size_t(32) << 10);
}

// close-codec2 (fuzzing, writers): an encoder's output block in a writer
// was 32 KB from its first byte, so 32 empty deflated zip entries (2 bytes
// each) took 1 MB of managed memory; the block is 1, 8, 32 KB, then
// doubled. Under 4 KiB an entry now (Debug's managed counter: Release
// counts none)
TEST(CompressMemory_Tests, AZipWritersEmptyEntriesTakeLittleManagedMemory) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    auto archive = [&](int entries) {
        io::buffer sink;
        compress::zip::writer w(sink, compress::zip::options{.method = compress::zip::method::deflate});
        for (int i = 0; i < entries; ++i) {
            auto e = w.create(sgcl::string("f" + std::to_string(i)));
            ASSERT_TRUE(e);
            ASSERT_TRUE(e->close());
        }
        ASSERT_TRUE(w.close());
    };
    archive(1);   // what a first call makes once
    collector_made();
    memory_meter m;
    archive(32);
    m.stop();
    EXPECT_LT(m.managed().allocated_bytes / 32, size_t(4) << 10) << m.managed().allocated_bytes;
}

// close-codec2 (fuzzing, zip): a zstd reader set aside two blocks of room
// (262 KB) and a block for input split over reads (128 KB) at a frame's
// start, so a zip entry of 444 bytes cost 0.6 MB. The room starts at 16
// KiB (no more than the content a frame names) and grows with what the
// blocks make; the split block's buffer is made when a block is split, of
// its size. A frame of 400 bytes: the reader's input (64 KiB), its tables
// and literals (150 KiB) and the room: 251 and 231 KB measured, without
// and with its size in the header (640 and 362 KB before); under 320 and
// 256 KiB
TEST(CompressMemory_Tests, AZstdReadersRoomIsTheFramesFirstBlock) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(400, 7);
    const auto streamed = written<compress::zstd::writer>(data, compress::zstd::options{.window_log = 20}, true);   // flushed: no size in its header
    const auto sized = compress::zstd::compress(bytes(data));
    const std::string whole(reinterpret_cast<const char*>(sized.data()), sized.size());
    std::string got;
    const size_t a = least_peak_of([&] { got = read_back<compress::zstd::reader>(streamed); });
    EXPECT_EQ(got, data);
    const size_t b = least_peak_of([&] { got = read_back<compress::zstd::reader>(whole); });
    EXPECT_EQ(got, data);
    std::printf("zstd reader of 400 bytes: peak %zu streamed, %zu sized\n", a, b);
    EXPECT_LT(a, size_t(320) << 10);
    EXPECT_LT(b, size_t(256) << 10);
}

// close-codec2 (fuzzing, zstd_train): a decompress through the stream
// decoder (a frame with a dictionary, LZ4's frames) started its result at
// 64 KiB whatever it held: 40 samples of a few bytes took 5 MB of managed
// memory. It starts at the guess, 1 KiB at least, and doubles. A sample of
// 50 bytes under 4 KiB managed (Debug's counter: Release counts none)
TEST(CompressMemory_Tests, ADictionaryDecompressOfASampleTakesItsSize) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    std::vector<std::string> texts;
    sgcl::vector<sgcl::slice<const byte>> samples;
    for (unsigned i = 0; i < 64; ++i) {
        texts.push_back(words(200, i + 1));
    }
    for (const auto& t : texts) {
        samples.push_back(bytes(t));
    }
    auto dict = compress::zstd::dictionary::train(samples, 2048);
    ASSERT_TRUE(dict);
    const std::string sample = words(50, 99);
    auto frame = compress::zstd::compress(bytes(sample), {.dictionary = *dict});
    collector_made();
    memory_meter m;
    auto back = compress::zstd::decompress(frame.as_slice(), {.dictionary = *dict});
    m.stop();
    ASSERT_TRUE(back);
    EXPECT_EQ(text(*back), sample);
    EXPECT_LT(m.managed().allocated_bytes, size_t(4) << 10);
}

// close-codec2 (fuzzing, brotli): each meta-block's encoder made its
// counts and literal codes anew (the command, distance and literal counts,
// a code a tree: some 7 KB), so a stream flushed every 200 bytes allocated
// 38 bytes a byte for them alone. They are kept from one meta-block to the
// next: a writer of 40 flushes of 200 bytes allocates 495 KB in all, its
// engine's tables included (805 KB before); under 600 KiB
TEST(CompressMemory_Tests, ABrotliWriterFlushedOftenKeepsItsCounts) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(8000, 17);
    auto run = [&] {
        io::buffer sink;
        compress::brotli::writer w(sink, compress::brotli::options{.level = 5});
        for (size_t at = 0; at < data.size(); at += 200) {
            ASSERT_TRUE(w.write(bytes(data.substr(at, 200))));
            ASSERT_TRUE(w.flush());
        }
        ASSERT_TRUE(w.close());
        EXPECT_EQ(read_back<compress::brotli::reader>(contents(sink)), data);
    };
    run();   // what a first call makes once
    collector_made();
    memory_meter m;
    {
        io::buffer sink;
        compress::brotli::writer w(sink, compress::brotli::options{.level = 5});
        for (size_t at = 0; at < data.size(); at += 200) {
            ASSERT_TRUE(w.write(bytes(data.substr(at, 200))));
            ASSERT_TRUE(w.flush());
        }
        ASSERT_TRUE(w.close());
    }
    m.stop();
    const size_t all = m.unmanaged().allocated_bytes;
    std::printf("brotli writer, 40 flushes of 200 bytes: unmanaged allocated %zu\n", all);
    EXPECT_LT(all, size_t(600) << 10);
}

// quality-1 Q4b: LZ4's middle level made two tables of 2^17 entries (1 MiB,
// zeroed) for every writer, whatever its data: a writer of 1 KB held 1.16
// MB. The tables are sized to the positions a block can reach (twice as
// many entries, 2^12 at least): a 1 KB writer holds its window (64 KB of
// history in front of its first 16 KB), the block's bound (16.5 KB) and
// tables of 2 x 2^12 x 4 B = 32 KB: 129 KB, 156 KB measured with the
// frame's own; under 192 KiB. A writer of 1 MB in pieces of 1 KB reaches the full tables and
// codes within 1% of one compress of the same bytes (the history put in
// again when the tables grow), and reads back
TEST(CompressMemory_Tests, AnLz4MiddleLevelWritersTablesAreItsSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const compress::lz4::options o{.level = 2};
    const std::string small = words(1000, 4);
    const size_t peak = least_peak_of([&] { written<compress::lz4::writer>(small, o); });
    std::printf("lz4 level 2 writer of 1 KB: peak %zu\n", peak);
    EXPECT_LT(peak, size_t(192) << 10);
    const std::string big = words(size_t(1) << 20, 6);
    io::buffer sink;
    {
        compress::lz4::writer w(sink, o);
        for (size_t at = 0; at < big.size(); at += 1000) {
            ASSERT_TRUE(w.write(bytes(big.substr(at, 1000))));
        }
        ASSERT_TRUE(w.close());
    }
    EXPECT_EQ(read_back<compress::lz4::reader>(contents(sink)), big);
    const size_t once = compress::lz4::compress(bytes(big), o).size();
    EXPECT_LT(double(sink.size()), 1.01 * double(once)) << sink.size() << " vs " << once;
}

// quality-1 Q5: brotli's quality 11 with a window of 2^23 set aside 3.6 MB
// of encoder tables for 8 KB of data. compress knows the data's size and
// sizes the match finders by it (brotli_params, as zstd's levels shrink for
// small inputs): 8 KB at quality 11 and window 23 under 1 MiB, also through
// a writer, which makes its engine at the end for the size it gathered
TEST(CompressMemory_Tests, ABrotliCompressOfLittleDataHasTablesOfItsSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(8192, 8);
    const compress::brotli::options o{.level = 11, .window_log = 23};
    const size_t once = least_peak_of([&] { (void)compress::brotli::compress(bytes(data), o); });
    const size_t stream = least_peak_of([&] { written<compress::brotli::writer>(data, o); });
    std::printf("brotli q11 w23 of 8 KB: compress peak %zu, writer peak %zu\n", once, stream);
    // flushed every 200 bytes (the fuzz seed's way: pending-seeds/brotli)
    collector_made();
    memory_meter m;
    {
        io::buffer sink;
        compress::brotli::writer w(sink, o);
        for (size_t at = 0; at < data.size(); at += 200) {
            ASSERT_TRUE(w.write(bytes(data.substr(at, 200))));
            ASSERT_TRUE(w.flush());
        }
        ASSERT_TRUE(w.close());
    }
    m.stop();
    std::printf("brotli q11 w23 of 8 KB flushed every 200 B: peak %zu, allocated %zu\n", size_t(m.unmanaged().peak_bytes), size_t(m.unmanaged().allocated_bytes));
    EXPECT_LT(once, size_t(1) << 20);
    EXPECT_LT(stream, size_t(1) << 20);
    EXPECT_EQ(text(*compress::brotli::decompress(compress::brotli::compress(bytes(data), o))), data);
}

// gzip's trailer names the content's size: believed at once only as far as
// sixteen times the input (and 64 KB), so that a trailer that lies costs
// little (before, 1032 times the input: 3 MB here). Managed memory: counted
// in Debug only
TEST(CompressMemory_Tests, AGzipTrailerThatLiesCostsLittle) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    std::mt19937 rng(11);
    std::string data;
    while (data.size() < 12000) {
        data += char('a' + rng() % 26);
    }
    auto c = compress::gzip::compress(bytes(data));
    std::string lying(reinterpret_cast<const char*>(c.data()), c.size());
    for (size_t i = lying.size() - 4; i < lying.size(); ++i) {
        lying[i] = char(0xFF);   // ISIZE: 4 GiB - 1
    }
    memory_meter m;
    auto r = compress::gzip::decompress(bytes(lying));
    m.stop();
    EXPECT_FALSE(r);   // the length does not match
    EXPECT_LT(m.managed().allocated_bytes, size_t(512) << 10);
}

// lz4::decompress in memory: a coded block's room starts at 4 bytes a byte
// of it and grows where a sequence does not fit (DESIGN 564 (11)), not at
// 255 a byte up to the block size: 16 KiB of noise in a frame of 4 MiB
// blocks set aside 4 MiB (16 K x 255) for the 16 KiB it makes; now the
// result's first 64 KiB. And 1 MiB of one byte (a ratio near 255, the room
// grown from 4 bytes a byte to the block) makes 1 MiB with the result
// doubled to it: under 4 MiB allocated in all. Managed memory: Debug only
TEST(CompressMemory_Tests, AnLz4BlockInMemorySetsAsideWhatItMakes) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    std::mt19937 rng(5);
    std::string noise(16384, '\0');
    for (auto& ch : noise) {
        ch = char(rng());
    }
    const std::string same(size_t(1) << 20, 'z');
    for (const auto& [data, bound] : {std::pair<const std::string&, size_t>{noise, size_t(256) << 10}, {same, size_t(4) << 20}}) {
        auto c = compress::lz4::compress(bytes(data));
        memory_meter m;
        auto r = compress::lz4::decompress(c);
        m.stop();
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->size(), data.size());
        EXPECT_LT(m.managed().allocated_bytes, bound) << data.size();
    }
}

// Bytes that are no stream are refused at their first bytes with nothing
// set aside: decompress made its room (or its work tables) before it read
// the header: zlib 4 x the input, gzip up to 16 x the input + 64 KiB from
// the last four bytes taken as its length, xz 8 x, bzip2 6 x, zstd its
// 150 KB of tables: 0.5, 2.1, 1.0, 0.8 and 0.15 MiB for the 128 KiB here
// (DESIGN 562: inflate_fuzz over a large seed, 138 KB that were neither
// held 0.6 MB and 2.3 MB managed). Each room is now made after the first
// header (zlib, gzip, zstd; bzip2's decoder too) or at the first block (xz,
// bzip2's output): quality-1 Q3. The input is made before the meter starts:
// bytes() is a managed copy since 7cb00b4a2 (DESIGN 829), 128 KiB in a large
// object of three 64 KiB pages, which made in the measured call counted
// 196 608 B of the 196 640-196 676 every format showed (the rest the error)
TEST(CompressMemory_Tests, NoStreamSetsNothingAside) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    std::string junk(128 << 10, '\0');
    for (size_t i = junk.size() - 4; i < junk.size(); ++i) {
        junk[i] = char(0xFF);   // as gzip's ISIZE: 4 GiB - 1
    }
    memory_meter copy;
    const auto input = bytes(junk);
    copy.stop();
    std::printf("the input's managed copy: %zu B\n", copy.managed().allocated_bytes);
    auto refused = [&](const char* name, auto&& decompress, size_t bound) {
        collector_made();
        // once before: what the process makes at a first call (the error's
        // first managed page) is not the call's (tests/fuzz/memory.cpp
        // runs an input over its bound again alike)
        (void)decompress(input);
        memory_meter m;
        auto r = decompress(input);
        m.stop();
        ASSERT_FALSE(r) << name;
        std::printf("%s refused: peak %zu B\n", name, m.peak_bytes());
        EXPECT_EQ(r.error().offset(), 0u) << name;   // refused at the header
        EXPECT_LT(m.peak_bytes(), bound) << name;
    };
    refused("zlib", [](const auto& d) { return compress::zlib::decompress(d); }, size_t(16) << 10);
    refused("gzip", [](const auto& d) { return compress::gzip::decompress(d); }, size_t(16) << 10);
    refused("xz", [](const auto& d) { return compress::xz::decompress(d); }, size_t(16) << 10);
    refused("zstd", [](const auto& d) { return compress::zstd::decompress(d); }, size_t(16) << 10);
    refused("bzip2", [](const auto& d) { return compress::bzip2::decompress(d); }, size_t(16) << 10);
    // streams that are one are still decoded, into their room at once
    const std::string data = words(100000);
    auto g = compress::gzip::decompress(compress::gzip::compress(bytes(data)));
    auto x = compress::xz::decompress(compress::xz::compress(bytes(data)));
    auto z = compress::zstd::decompress(compress::zstd::compress(bytes(data)));
    auto b = compress::bzip2::decompress(compress::bzip2::compress(bytes(data)));
    for (auto* r : {&g, &x, &z, &b}) {
        ASSERT_TRUE(*r);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>((*r)->data()), (*r)->size()), data);
    }
    // and an empty one of each
    EXPECT_TRUE(compress::bzip2::decompress(compress::bzip2::compress(bytes(std::string())))->empty());
    EXPECT_TRUE(compress::xz::decompress(compress::xz::compress(bytes(std::string())))->empty());
}

namespace {
    // A reader over a string it does not copy: the stream is the test's
    // input, not the call's memory
    struct over {
    public:
        using families = sgcl::families<io::family::reader>;

        const std::string* data;
        size_t at = 0;

        sgcl::expected<size_t, io::error> read(sgcl::span<std::byte> b) {
            const size_t n = std::min({b.size(), data->size() - at, size_t(64) << 10});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };

    // Everything a reader of type R decodes from the stream, read into a
    // buffer on the stack (the output is not kept: what is measured is the
    // decoder's own memory); the bytes read
    template<class R>
    size_t drained(const std::string& stream) {
        R r(over{&stream});
        byte b[16384];
        size_t total = 0;
        for (;;) {
            auto n = r.read(b);
            if (!n || *n == 0) {
                EXPECT_TRUE(n);
                return total;
            }
            total += *n;
        }
    }

    std::string noise(size_t n, unsigned seed) {
        std::mt19937 rng(seed);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        return s;
    }
}

// An LZ4 frame's block room is capped at its block size: a stored block a
// little under 256 KB, then a coded one of the full 256 KB (the most a block
// of the frame makes) grew the room, doubling, to 500 KB (a legacy frame's
// 8 MB blocks the same way to 16 MB). Now a room never passes the block
// size: the most held at once is the room before and the one after (both at
// most the block) and the gathered input
TEST(CompressMemory_Tests, AnLz4RoomStopsAtTheBlockSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    constexpr size_t window = size_t(64) << 10;   // the history before a block (Lz4Window)
    {
        const std::string data = noise(255000, 21) + words(size_t(256) << 10, 22);
        io::buffer sink;
        compress::lz4::writer w(sink, compress::lz4::options{.block_size = compress::lz4::block_size::kb256});
        ASSERT_TRUE(w.write(bytes(data.substr(0, 255000))));
        ASSERT_TRUE(w.flush());   // the first block: stored, 255000 bytes
        ASSERT_TRUE(w.write(bytes(data.substr(255000))));
        ASSERT_TRUE(w.close());
        const std::string frame = contents(sink);
        size_t got = 0;
        const size_t peak = least_peak_of([&] { got = drained<compress::lz4::reader>(frame); });
        EXPECT_EQ(got, data.size());
        // the room for 255000 bytes and the one for 256 KiB (each with the
        // window and 32 bytes of slack), the stored block gathered (255000),
        // the reader's 64 KiB of input, its 64 KiB portion of output and 128
        // KiB for the rest (measured: about 1 000 KB; before: 1 311 KB, the second
        // room 510000)
        const size_t bound = (window + 255000 + 32) + (window + (size_t(256) << 10) + 32) + 255000 + (size_t(256) << 10);
        EXPECT_LT(peak, bound);
    }
    {
        // a legacy frame: blocks of 32000 and 40000 random bytes, each coded
        // a little larger than itself: the first's bound 255 x 32 KB is a
        // little under 8 MiB, the second's past it, so the room grows from
        // the first's to the block size (it went to 16 MiB). Read back only:
        // its peak was left unmeasured when the meter counted the whole block
        // malloc gave, and macOS gave a request of 8 MB a block kept from an
        // earlier free, larger by as much as half (21.1 MB after the LZMA
        // tests against 16.7 MB in a fresh process). Since DESIGN 1109 the
        // meter cuts a plain new block of 32 KiB or more to its request's size
        // class (memory_meter_new.cpp, to_size_class); the peak stays
        // unmeasured here until it is measured again under that count
        auto block1 = compress::lz4::compress_block(bytes(noise(32000, 23)));
        auto block2 = compress::lz4::compress_block(bytes(noise(40000, 24)));
        std::string legacy;
        auto le32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                legacy += char(uint8_t(v >> (8 * i)));
            }
        };
        le32(0x184C2102);
        for (auto* b : {&block1, &block2}) {
            le32(uint32_t(b->size()));
            legacy += text(*b);
        }
        ASSERT_LT(255 * block1.size() + 64, size_t(8) << 20);
        ASSERT_GT(255 * block2.size() + 64, size_t(8) << 20);
        EXPECT_EQ(drained<compress::lz4::reader>(legacy), 72000u);
    }
}

// The brotli reader's window starts at 16 KiB and doubles when the output
// fills it (DESIGN 560); it took a portion of 256 KiB at once whatever the
// stream held. Streams whose headers name a 4 MiB window (flushed before
// their data reached it), read a few bytes at a time: the bound is the
// reader's 64 KiB of input, the window the output needs (16 KiB at first;
// past it, at a copy, the old and the new together: 3 bytes a byte of
// output), its 64 bytes of slack, the text read back (n), and 64 KiB for
// the decoder's tables and the input it keeps (measured: 91, 117 and 231
// KiB; before: 340 KiB and more)
TEST(CompressMemory_Tests, ABrotliReadersWindowStartsSmall) {
    SGCL_NEEDS_UNMANAGED_METER();
    constexpr size_t input = size_t(64) << 10;
    for (size_t n : {size_t(100), size_t(10000), size_t(40000)}) {
        SCOPED_TRACE(n);
        const std::string data = words(n, 41);
        auto s = written<compress::brotli::writer>(data, compress::brotli::options{.level = 5, .window_log = 22}, true);
        std::string got;
        const size_t peak = least_peak_of([&] { got = read_back<compress::brotli::reader>(s); });
        EXPECT_EQ(got, data);
        const size_t window = std::max(size_t(16) << 10, 3 * n);
        EXPECT_LT(peak, input + window + 64 + n + (size_t(64) << 10));
    }
}

// LZ4 frames of up to 64 KiB of text in 4 MiB blocks, read back: a coded
// block's room was min(block size, 255 x its bytes), the whole 4 MiB for
// 64 KiB of text; now it starts at 16 KiB and doubles where a sequence
// does not fit (DESIGN 560). The bound: the reader's 64 KiB of input, the
// 64 KiB of history before the block twice and the room at a copy (the old
// and the new, at most twice the output and its half: 3 bytes a byte),
// with 64 KiB for the rest (measured: 160, 272 and 320 KiB; before: 352
// KiB, 2.2 MB and 4.2 MB)
TEST(CompressMemory_Tests, AnLz4TextFramesRoomGrowsWithTheOutput) {
    SGCL_NEEDS_UNMANAGED_METER();
    constexpr size_t window = size_t(64) << 10;   // the history before a block (Lz4Window)
    for (size_t n : {size_t(1000), size_t(20000), size_t(64) << 10}) {
        SCOPED_TRACE(n);
        const std::string data = words(n, 42);
        auto frame = written<compress::lz4::writer>(data, compress::lz4::options{});
        ASSERT_LT(frame.size(), n / 2 + 100);   // coded, not stored
        size_t got = 0;
        const size_t peak = least_peak_of([&] { got = drained<compress::lz4::reader>(frame); });
        EXPECT_EQ(got, n);
        const size_t room = std::max(size_t(16) << 10, 2 * n);
        EXPECT_LT(peak, (size_t(64) << 10) + 2 * window + room + room / 2 + (size_t(64) << 10));
    }
}

// Bytes per byte of output of the decoders whose window grows with what
// they decode (DESIGN 554, 560), measured at 64 KiB against 256 KiB and at
// 256 KiB against 1 MiB of output (bzip2: 50 000 against 200 000 and
// 200 000 against 800 000, within one 900 kB block), each stream's window
// or block larger than its data. The unmanaged memory (the windows are
// plain arrays), read through a reader into a buffer on the stack.
//
// The bounds come from the window rule: a window that doubles up to what
// is decoded holds at most twice the output, and at the copy into the next
// one the old and the new are held together, at most 3 bytes a byte; the
// windows allocated one after another add to less than twice the last, at
// most 4 bytes a byte. Measured between n and 4n, what the larger size
// adds is at most (3 x 4n - n) / 3n = 3.7 bytes of peak and (4 x 4n - n)
// / 3n = 5 bytes allocated per byte (zstd's buffer and brotli's window
// grow the same way, with what is decoded and a block or a portion past
// it). bzip2's block keeps a 4-byte word a symbol: 4 times those (14.7
// and 20). LZ4's room (stored blocks: random bytes) is the block's size,
// 1 byte a byte, and the block's bytes are gathered into a buffer that
// doubles as a window does: 1 + 3.7 of peak and 1 + 5 allocated.
namespace {
    template<class R, class Make>
    void decoder_per_byte(Make make, size_t first, double peak, double allocated) {
        for (size_t n : {first, 4 * first}) {
            SCOPED_TRACE("n = " + std::to_string(n));
            EXPECT_MEMORY_LINEAR(make, [](const std::string& s) { return drained<R>(s); },
                                 memory_linearity::Options{.n = n, .peak_per_unit = peak, .allocated_per_unit = allocated,
                                                           .which = memory_linearity::memory::unmanaged});
        }
    }

    constexpr size_t K64 = size_t(64) << 10;
    constexpr double Peak = (3.0 * 4 - 1) / 3;        // 3.7 bytes a byte
    constexpr double Allocated = (4.0 * 4 - 1) / 3;   // 5
}

TEST(CompressMemory_Tests, LzmaReaderBytesPerByte) {
    decoder_per_byte<compress::lzma::reader>(
        [](size_t n) { return text(compress::lzma::compress(bytes(words(n, 31)), {.level = 9})); }, K64, Peak, Allocated);
}

TEST(CompressMemory_Tests, XzReaderBytesPerByte) {
    decoder_per_byte<compress::xz::reader>(
        [](size_t n) { return text(compress::xz::compress(bytes(words(n, 32)), {.level = 9})); }, K64, Peak, Allocated);
}

TEST(CompressMemory_Tests, SevenZipLzmaEntryBytesPerByte) {
    auto make = [](size_t n) {
        io::buffer out;
        compress::sevenzip::writer w(out, compress::sevenzip::options{.method = compress::sevenzip::method::lzma, .level = 9});
        w.add(sgcl::string("a.txt"), bytes(words(n, 33)));
        EXPECT_TRUE(w.close());
        return contents(out);
    };
    auto read = [](const std::string& archive) {
        auto a = compress::sevenzip::archive::from(bytes(archive));
        EXPECT_TRUE(a);
        auto r = a->reader(a->entries()[0]);
        EXPECT_TRUE(r);
        byte b[16384];
        size_t total = 0;
        for (;;) {
            auto n = r->read(b);
            if (!n || *n == 0) {
                return total;
            }
            total += *n;
        }
    };
    for (size_t n : {K64, 4 * K64}) {
        SCOPED_TRACE("n = " + std::to_string(n));
        EXPECT_MEMORY_LINEAR(make, read,
                             memory_linearity::Options{.n = n, .peak_per_unit = Peak, .allocated_per_unit = Allocated,
                                                       .which = memory_linearity::memory::unmanaged});
    }
}

TEST(CompressMemory_Tests, ZstdReaderBytesPerByte) {
    decoder_per_byte<compress::zstd::reader>(
        [](size_t n) { return text(compress::zstd::compress(bytes(words(n, 34)), {.level = 3})); }, K64, Peak, Allocated);
}

TEST(CompressMemory_Tests, BrotliReaderBytesPerByte) {
    decoder_per_byte<compress::brotli::reader>(
        [](size_t n) { return text(compress::brotli::compress(bytes(words(n, 35)), {.level = 5, .window_log = 24})); }, K64, Peak, Allocated);
}

TEST(CompressMemory_Tests, Bzip2ReaderBytesPerByte) {
    decoder_per_byte<compress::bzip2::reader>(
        [](size_t n) { return text(compress::bzip2::compress(bytes(words(n, 36)), {.level = 9})); }, 50000, 4 * Peak, 4 * Allocated);
}

// Coded blocks (text) in 4 MiB blocks: the room doubles with the output
// as a window does
TEST(CompressMemory_Tests, Lz4TextReaderBytesPerByte) {
    decoder_per_byte<compress::lz4::reader>(
        [](size_t n) { return text(compress::lz4::compress(bytes(words(n, 38)))); }, K64, Peak, Allocated);
}

TEST(CompressMemory_Tests, Lz4ReaderBytesPerByte) {
    decoder_per_byte<compress::lz4::reader>(
        [](size_t n) { return text(compress::lz4::compress(bytes(noise(n, 37)))); }, K64, 1 + Peak, 1 + Allocated);
}

// close-lzma (fuzzing, zip seed memory-lzma-entries: 14 LZMA entries in
// 836 bytes allocated 2.67 MB): an LZMA entry's reader set aside 64 KB of
// input and a first window of 64 KB whatever the entry held, and its writer
// a window of 64 KB and match finder tables for a 4 KiB dictionary (57 KB)
// for 60 bytes. The reader's input and window now start at 1 KB and grow
// with the stream; the writer's window starts at 4 KB and its tables reach
// as far as the data. 16 entries of 60 bytes, written, then each read whole
// and through a reader: unmanaged allocated per entry
TEST(CompressMemory_Tests, ZipLzmaSmallEntriesAllocateTheirSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(60, 9);
    constexpr int Entries = 16;
    auto archive = [&](int entries) {
        io::buffer sink;
        compress::zip::writer w(sink, compress::zip::options{.method = compress::zip::method::lzma});
        for (int i = 0; i < entries; ++i) {
            auto e = w.create(sgcl::string("f" + std::to_string(i)));
            EXPECT_TRUE(e);
            EXPECT_TRUE(e && e->write(bytes(data)));
        }
        EXPECT_TRUE(w.close());
        return contents(sink);
    };
    auto read = [&](const std::string& zip) {
        auto a = compress::zip::archive::from(bytes(zip));
        ASSERT_TRUE(a);
        for (auto& e : a->entries()) {
            auto whole = a->read(e);
            ASSERT_TRUE(whole);
            EXPECT_EQ(text(*whole), data);
            auto r = a->reader(e);
            ASSERT_TRUE(r);
            byte b[1024];
            while (true) {
                auto n = r->read(b);
                ASSERT_TRUE(n);
                if (*n == 0) {
                    break;
                }
            }
        }
    };
    read(archive(1));   // what a first call makes once
    collector_made();
    memory_meter mw;
    const std::string zip = archive(Entries);
    mw.stop();
    memory_meter mr;
    read(zip);
    mr.stop();
    const size_t written = mw.unmanaged().allocated_bytes / Entries, reading = mr.unmanaged().allocated_bytes / Entries;
    std::printf("zip lzma entries of 60 bytes: allocated per entry %zu written, %zu read twice\n", written, reading);
    EXPECT_LT(written, size_t(96) << 10);
    EXPECT_LT(reading, size_t(64) << 10);
    // the shortest streams: tables of a reach of 1 and 2 bytes (a reach
    // of 1 once took the largest, 64 MB: fuzzing, zip, one byte); the least
    // of three runs, a first call's one-time allocations left out
    for (size_t n : {0, 1, 2}) {
        const std::string tiny = words(n, 10);
        std::string got;
        const size_t peak = least_peak_of([&] { got = read_back<compress::lzma::reader>(::written<compress::lzma::writer>(tiny, compress::lzma::options{})); });
        EXPECT_EQ(got, tiny);
        EXPECT_LT(peak, size_t(96) << 10) << n;
    }
}

// close-bzip2 (fuzzing, zip seed close-lzma-bzip2-entry: a bzip2 entry of 73
// bytes, cut short, took 1.06 MB): a run of RUNA and RUNB names up to the
// whole block in a few bits, and the block's room was grown for it before the
// block's end arrived. The run is now set aside until the block ends; the
// room grows only with the symbols written. 200000 bytes of "ab" (two runs
// of 99999 in the transform) in 500 bytes, cut short of the block's end:
// unmanaged peak of the failing decompress, a first call's one-time
// allocations left out (bzip2-room: the failure's message is the first
// managed string of its size class in a program run alone, and the engine
// makes that class's metadata and a 64 KB block of page headers once,
// 65984 B; the decoder itself holds 20-25 KB)
TEST(CompressMemory_Tests, Bzip2RunPastTheRoomCutShort) {
    SGCL_NEEDS_UNMANAGED_METER();
    std::string ab;
    for (int i = 0; i < 100000; ++i) {
        ab += "ab";
    }
    const auto z = compress::bzip2::compress(bytes(ab), {.level = 9});
    ASSERT_LT(z.size(), 1000u);
    collector_made();
    EXPECT_FALSE(compress::bzip2::decompress(sgcl::span<const std::byte>(z.data(), z.size() - 12)));   // what a first call makes once
    size_t peak = 0;
    for (size_t cut : {12, 16, 20, 24}) {
        memory_meter m;
        auto r = compress::bzip2::decompress(sgcl::span<const std::byte>(z.data(), z.size() - cut));
        m.stop();
        EXPECT_FALSE(r) << cut;
        peak = std::max(peak, size_t(m.unmanaged().peak_bytes));
    }
    std::printf("bzip2 of 200000 bytes of ab cut short: unmanaged peak %zu\n", peak);
    EXPECT_LT(peak, size_t(64) << 10);
}

// close-bzip2 (fuzzing, zip seed close-lzma-bzip2-writers: two bzip2 entries
// among six of 683 bytes took 1.35 MB in all): a bzip2 entry's writer set
// aside a block and its last column of 64 KB each and its reader a block of
// 16 Ki symbols (64 KB), room for 32767 selectors and 64 KB of input
// whatever the entry held. They now start at 4 KB (the selectors at 256)
// and grow with the data. 16 entries of 60 bytes, written, then each read whole
// and through a reader: unmanaged allocated per entry
TEST(CompressMemory_Tests, ZipBzip2SmallEntriesAllocateTheirSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(60, 9);
    constexpr int Entries = 16;
    auto archive = [&](int entries) {
        io::buffer sink;
        compress::zip::writer w(sink, compress::zip::options{.method = compress::zip::method::bzip2});
        for (int i = 0; i < entries; ++i) {
            auto e = w.create(sgcl::string("f" + std::to_string(i)));
            EXPECT_TRUE(e);
            EXPECT_TRUE(e && e->write(bytes(data)));
        }
        EXPECT_TRUE(w.close());
        return contents(sink);
    };
    auto read = [&](const std::string& zip) {
        auto a = compress::zip::archive::from(bytes(zip));
        ASSERT_TRUE(a);
        for (auto& e : a->entries()) {
            auto whole = a->read(e);
            ASSERT_TRUE(whole);
            EXPECT_EQ(text(*whole), data);
            auto r = a->reader(e);
            ASSERT_TRUE(r);
            byte b[1024];
            while (true) {
                auto n = r->read(b);
                ASSERT_TRUE(n);
                if (*n == 0) {
                    break;
                }
            }
        }
    };
    read(archive(1));   // what a first call makes once
    collector_made();
    memory_meter mw;
    const std::string zip = archive(Entries);
    mw.stop();
    memory_meter mr;
    read(zip);
    mr.stop();
    const size_t written = mw.unmanaged().allocated_bytes / Entries, reading = mr.unmanaged().allocated_bytes / Entries;
    std::printf("zip bzip2 entries of 60 bytes: allocated per entry %zu written, %zu read twice\n", written, reading);
    EXPECT_LT(written, size_t(64) << 10);
    EXPECT_LT(reading, size_t(128) << 10);
}

// close-zipcodecs (fuzzing, zip seed close-bzip2-xz-entries: three xz
// entries among others of 2244 bytes took 1.26 MB in all): every codec a
// zip or 7z entry can use, 16 entries of 60 bytes written, then each read
// whole and through a reader: unmanaged allocated per entry. Before (written
// / read twice, KB): zip deflate 28 / 195 (an inflating reader's window of
// 66 KB from the start), zstd 117 / 462 (the writer's buffer of 64 KB, the
// reader's input of 64 KB and literals of 128 KB), xz 74 / 295 (the
// reader's input and first window of 64 KB each); 7z deflate 8 / 195.
// After: deflate 28 / 41, zstd 56 / 61, xz 74 / 50, 7z deflate 8 / 42. What
// is left is the coders' own state: LZMA's price tables (44 KB) in an lzma
// or xz entry's writer, zstd's FSE and Huffman tables (28 KB), the inflater's
// tables (14 KB); and PPMd's model in 7z, as large as the folder's
// properties say (64 KiB at least as 7-Zip writes it), read twice
namespace {
    struct PerEntry {
        size_t written, read;
    };

    template<class Make, class Read>
    PerEntry per_entry(Make&& make, Read&& read) {
        constexpr int Entries = 16;
        read(make(1));   // what a first call makes once
        collector_made();
        memory_meter mw;
        const std::string archive = make(Entries);
        mw.stop();
        memory_meter mr;
        read(archive);
        mr.stop();
        return {mw.unmanaged().allocated_bytes / Entries, mr.unmanaged().allocated_bytes / Entries};
    }

    template<class Archive>
    void read_entries(const std::string& made, const std::string& data) {
        auto a = Archive::from(bytes(made));
        ASSERT_TRUE(a);
        for (auto& e : a->entries()) {
            auto whole = a->read(e);
            ASSERT_TRUE(whole);
            EXPECT_EQ(text(*whole), data);
            auto r = a->reader(e);
            ASSERT_TRUE(r);
            byte b[1024];
            while (true) {
                auto n = r->read(b);
                ASSERT_TRUE(n);
                if (*n == 0) {
                    break;
                }
            }
        }
    }
}

TEST(CompressMemory_Tests, ZipEntryCodecsSmallEntriesAllocateTheirSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(60, 9);
    using compress::zip::method;
    for (method m : {method::store, method::deflate, method::bzip2, method::lzma, method::zstd, method::xz}) {
        auto make = [&](int entries) {
            io::buffer sink;
            compress::zip::writer w(sink, compress::zip::options{.method = m});
            for (int i = 0; i < entries; ++i) {
                auto e = w.create(sgcl::string("f" + std::to_string(i)));
                EXPECT_TRUE(e);
                EXPECT_TRUE(e && e->write(bytes(data)));
            }
            EXPECT_TRUE(w.close());
            return contents(sink);
        };
        const auto p = per_entry(make, [&](const std::string& z) { read_entries<compress::zip::archive>(z, data); });
        std::printf("zip method %d, entries of 60 bytes: allocated per entry %zu written, %zu read twice\n", int(m), p.written, p.read);
        EXPECT_LT(p.written, size_t(80) << 10) << int(m);
        EXPECT_LT(p.read, size_t(80) << 10) << int(m);
    }
}

TEST(CompressMemory_Tests, SevenZipEntryCodecsSmallEntriesAllocateTheirSize) {
    SGCL_NEEDS_UNMANAGED_METER();
    const std::string data = words(60, 9);
    using compress::sevenzip::method;
    for (method m : {method::copy, method::deflate, method::lzma, method::lzma2, method::ppmd, method::bzip2}) {
        auto make = [&](int entries) {
            io::buffer out;
            compress::sevenzip::writer w(out, compress::sevenzip::options{.method = m, .solid = false});
            for (int i = 0; i < entries; ++i) {
                w.add(sgcl::string("f" + std::to_string(i)), bytes(data));
            }
            EXPECT_TRUE(w.close());
            return contents(out);
        };
        const auto p = per_entry(make, [&](const std::string& z) { read_entries<compress::sevenzip::archive>(z, data); });
        std::printf("7z method %d, entries of 60 bytes: allocated per entry %zu written, %zu read twice\n", int(m), p.written, p.read);
        EXPECT_LT(p.written, size_t(32) << 10) << int(m);
        EXPECT_LT(p.read, m == method::ppmd ? size_t(256) << 10 : size_t(64) << 10) << int(m);
    }
}

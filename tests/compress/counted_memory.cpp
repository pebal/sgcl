//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory compress's holders keep, on the counted form (DESIGN
// 1417, RULES 3.6 e): a stream's engine, an archive reader's records, an
// archive writer's coders, output, records and names. Each holder counts
// what it holds while it holds it (the collector's trigger weighs it as it
// weighs managed pages, so that holders let go of mid-work bring their
// cycle) and gives it back at the end of its work (a close, the end of the
// data, the first error). The tests read the holder's own figure (the
// state's counted_bytes()), the shared count around it
// (tests/common/plain_bytes.h), and the malloc heap against the count:
// - while a holder is held, what the heap grew by in a window on the
//   test's thread against what the count rose by (HeldWindow): a member
//   the figure leaves out shows as heap the count did not see, a figure
//   that counts more than is held as count the heap did not take;
// - for holders let go of mid-work, what a loop of them leaves the heap
//   with the collector parked at a cycle's start, against what the count
//   rose by (tests/common/let_go_plain.h: no cycle of the loop takes a
//   holder before it is measured, DESIGN 1417 round 1).
// Each holder's bound is the allocator's rounding of its own blocks,
// measured (Slack below): what lies under it is what these tests cannot
// see.
#include <tests/compress/common.h>
#include <tests/common/held_window.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/plain_bytes.h>
#include <tests/expected_access.h>
#include <sgcl/async.h>
#include <sgcl/compress/brotli.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/gzip.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/tar.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/zlib.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/stream.h>
#include <src/compress/bzip2_state.h>   // the states, to read their counted figures (the library's, DESIGN 571)
#include <src/compress/detail/codec_stream_state.h>
#include <src/compress/detail/stream_state.h>
#include <src/compress/lzma_state.h>
#include <src/compress/lzw_state.h>
#include <src/compress/sevenzip_state.h>
#include <src/compress/tar_state.h>
#include <src/compress/xz_state.h>
#include <src/compress/zip_state.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <string>

using namespace compress_test;
using sgcl::byte;
using sgcl::collector;
using sgcl::span;

namespace {
    // The shared count's noise in a window of a test: what another thread's
    // word has not brought to it yet (at most a step, 64 KB, a thread:
    // plain_bytes.h), for the collector's threads that run a cycle meanwhile
    constexpr size_t CountNoise = size_t(64) << 10;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // Lines of text with numbers in them: compressible, but not to nothing
    std::string sample(size_t bytes) {
        std::string s;
        s.reserve(bytes + 64);
        for (size_t i = 0; s.size() < bytes; ++i) {
            s += "line " + std::to_string(i * 7919 % 100003) + " of the sample " + std::to_string(i) + "\n";
        }
        s.resize(bytes);
        return s;
    }

    span<const byte> as_bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    template<class H>
    auto& state_of(const H& h) {
        return *sgcl::detail::HandleWord::word(h);
    }

    // A sink whose every write fails
    struct FailingSink {
        using families = sgcl::families<io::family::writer>;

        sgcl::expected<size_t, io::error> write(span<const byte>) {
            return sgcl::unexpected<io::error>(io::error(sgcl::error_code(EIO, std::system_category()), "write", "disk"));
        }
    };
}

namespace {
    // The kinds by their handle types
    template<class W, class R>
    struct Format;

    // writer_slack, reader_slack: the heap a holder takes that its figure
    // does not hold, at most: the allocator's rounding of the holder's
    // blocks (a large block rounded to 16 KB) and its small blocks the
    // figure leaves out, measured on this machine (the review's probe of
    // round 0 and this test's own lines, DESIGN 1417 round 1), with 4 to
    // 8 KB to spare. A member the figure leaves out shows when it is larger
    // than what is to spare; one smaller than that is not seen
#define SGCL_FORMAT(F, ENGINE, WS, RS)                                                          \
    template<>                                                                                  \
    struct Format<compress::F::writer, compress::F::reader> {                                   \
        using writer = compress::F::writer;                                                     \
        using reader = compress::F::reader;                                                     \
        static constexpr const char* name = #F;                                                 \
        static constexpr bool writer_counts = ENGINE;                                           \
        static constexpr long long writer_slack = WS;                                           \
        static constexpr long long reader_slack = RS;                                           \
        static writer make_writer(const io::writer& out) {                                      \
            return writer(out);                                                                 \
        }                                                                                       \
        static reader make_reader(const io::reader& in) {                                       \
            return reader(in);                                                                  \
        }                                                                                       \
    };

    // flate, zlib and gzip write through the Deflater, whose tables are
    // managed already and whose object goes to the thread's cache (the
    // probe's row K): their writers count nothing, and their object (about
    // 1.5 KB) is under the writers' bound
    SGCL_FORMAT(flate, false, 8192, 8192)
    SGCL_FORMAT(zlib, false, 8192, 8192)
    SGCL_FORMAT(gzip, false, 8192, 8192)
    SGCL_FORMAT(brotli, true, 24576, 24576)
    SGCL_FORMAT(lz4, true, 24576, 24576)
    SGCL_FORMAT(snappy, true, 12288, 28672)
    SGCL_FORMAT(zstd, true, 24576, 28672)
    SGCL_FORMAT(bzip2, true, 32768, 12288)   // the writer past a block: 25.0 KB measured, its output left out 156 KB
    SGCL_FORMAT(lzma, true, 12288, 8192)
    SGCL_FORMAT(xz, true, 12288, 8192)
#undef SGCL_FORMAT

    template<>
    struct Format<compress::lzw::writer, compress::lzw::reader> {
        using writer = compress::lzw::writer;
        using reader = compress::lzw::reader;
        static constexpr const char* name = "lzw";
        static constexpr bool writer_counts = true;
        static constexpr long long writer_slack = 8192;
        static constexpr long long reader_slack = 10240;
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
        EXPECT_TRUE(w.write(as_bytes(plain)));
        EXPECT_TRUE(w.close());
        return contents(b);
    }

    // The least an engine holds: every reader's decoder, and every writer's
    // encoder that counts, has tables past 4 KB (the smallest, inflate's
    // and LZMA's literal probabilities at lc 3, are 13 KB and 12 KB)
    constexpr size_t EngineFloor = 4096;
}

template<class F>
class CompressCounted_Tests : public ::testing::Test {};

using Formats = ::testing::Types<Format<compress::flate::writer, compress::flate::reader>, Format<compress::zlib::writer, compress::zlib::reader>,
                                 Format<compress::gzip::writer, compress::gzip::reader>, Format<compress::brotli::writer, compress::brotli::reader>,
                                 Format<compress::lz4::writer, compress::lz4::reader>, Format<compress::snappy::writer, compress::snappy::reader>,
                                 Format<compress::zstd::writer, compress::zstd::reader>, Format<compress::bzip2::writer, compress::bzip2::reader>,
                                 Format<compress::lzma::writer, compress::lzma::reader>, Format<compress::xz::writer, compress::xz::reader>,
                                 Format<compress::lzw::writer, compress::lzw::reader>>;
TYPED_TEST_SUITE(CompressCounted_Tests, Formats);

// A writer counts its encoder while it holds it, the shared count moving by
// as much, and gives it back at the close and at the first error
TYPED_TEST(CompressCounted_Tests, AWritersEngineIsCountedUntilTheEndOfItsWork) {
    const std::string plain = sample(size_t(128) << 10);
    collector::force_collect(true);
    collector::force_collect(true);
    {
        io::buffer out;
        const size_t base = counted_plain_bytes();   // before the making: an engine may be made with its writer
        auto w = TypeParam::make_writer(io::writer(out));
        ASSERT_TRUE(w.write(as_bytes(plain)));
        const size_t held = state_of(w).counted_bytes();
        if (TypeParam::writer_counts) {
            EXPECT_GE(held, EngineFloor) << TypeParam::name;
            EXPECT_GE(counted_plain_bytes() + CountNoise, base + held) << TypeParam::name;
        } else {
            EXPECT_EQ(held, size_t(0)) << TypeParam::name;
        }
        ASSERT_TRUE(w.close());
        EXPECT_EQ(state_of(w).counted_bytes(), size_t(0)) << TypeParam::name;
        EXPECT_LE(counted_plain_bytes(), base + CountNoise) << TypeParam::name;
    }
    {
        sgcl::tracked_ptr<FailingSink> sink(sgcl::make_tracked<FailingSink>());
        auto w = TypeParam::make_writer(io::writer(sink));
        // the first error lets the engine go: at the write that meets it, or
        // at the close, for a format that has not written out by then
        if (w.write(as_bytes(plain))) {
            EXPECT_FALSE(w.close()) << TypeParam::name;
        }
        EXPECT_EQ(state_of(w).counted_bytes(), size_t(0)) << TypeParam::name;
    }
}

// A reader counts its decoder while it reads, and gives it back at the end
// of the data, at the first error and at the close
TYPED_TEST(CompressCounted_Tests, AReadersEngineIsCountedUntilTheEndOfItsWork) {
    const std::string packed = pack<TypeParam>(sample(size_t(1) << 20));
    collector::force_collect(true);
    collector::force_collect(true);
    {
        const size_t base = counted_plain_bytes();   // before the making, as the writer's
        auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
        std::string some(size_t(64) << 10, 0);
        ASSERT_TRUE(r.read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
        const size_t held = state_of(r).counted_bytes();
        EXPECT_GE(held, EngineFloor) << TypeParam::name;
        EXPECT_GE(counted_plain_bytes() + CountNoise, base + held) << TypeParam::name;
        ASSERT_TRUE(r.read_all());   // the end of the data
        EXPECT_EQ(state_of(r).counted_bytes(), size_t(0)) << TypeParam::name;
        EXPECT_LE(counted_plain_bytes(), base + CountNoise) << TypeParam::name;
    }
    {
        // the stream cut in half: the reading ends, in an error or (a format
        // with no end of its own) at the cut, and the engine goes either way
        auto r = TypeParam::make_reader(io::reader(io::buffer(packed.substr(0, packed.size() / 2))));
        (void)r.read_all();
        EXPECT_EQ(state_of(r).counted_bytes(), size_t(0)) << TypeParam::name;
    }
    {
        auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
        std::string some(size_t(4) << 10, 0);
        ASSERT_TRUE(r.read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
        EXPECT_GE(state_of(r).counted_bytes(), EngineFloor) << TypeParam::name;
        ASSERT_TRUE(r.close());
        EXPECT_EQ(state_of(r).counted_bytes(), size_t(0)) << TypeParam::name;
    }
}

// While a writer or a reader holds its engine, the heap it took is what
// its figure says, within the allocator's rounding of its blocks (the
// format's slack): a member the figure leaves out, larger than that, fails
// here (the review's mutants M6, M7, M17, M18, M8: the bzip2 encoder's
// output, the zstd decoder's literals, the LZW writer's pending codes, the
// snappy decoder's bound, the lz4 encoder's room); a figure that counts
// more than is held fails the other way
TYPED_TEST(CompressCounted_Tests, AHoldersHeapIsWhatItsFigureSaysWhileHeld) {
    // past a bzip2 block of the default level (900 000 bytes), so that the
    // encoder's output holds a block's bytes (M6)
    const std::string plain = sample(size_t(3) << 19);
    const std::string packed = pack<TypeParam>(sample(size_t(1) << 20));
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        io::buffer out;
        out.reserve(size_t(8) << 20);   // the sink's growth out of the window
        m.open();
        auto wr = TypeParam::make_writer(io::writer(out));
        EXPECT_TRUE(wr.write(as_bytes(plain)));
        m.read();
    });
    expect_counted_while_held(w, TypeParam::writer_slack, TypeParam::name, "writer");
    std::string some(size_t(64) << 10, 0);
    const HeldWindow r = held_window([&](HeldWindowMeter& m) {
        io::buffer src(packed);
        m.open();
        auto rd = TypeParam::make_reader(io::reader(src));
        EXPECT_TRUE(rd.read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
        m.read();
    });
    expect_counted_while_held(r, TypeParam::reader_slack, TypeParam::name, "reader");
}

// Writers and readers let go of mid-stream leave for the sweep no more heap
// than their figures counted, within the format's slack a holder and the
// engine's page headers (let_go_plain.h's engine_slack; what lies under
// them is not seen), the collector parked through the loop. The old code
// left each engine to the sweep unseen: 70 KB (an LZW writer's tables and
// codes) to megabytes (an LZMA writer's match finder) a holder
TYPED_TEST(CompressCounted_Tests, StreamsLetGoOfMidWorkLeaveNothingUncounted) {
    constexpr size_t N = 16;
    const std::string plain = sample(size_t(128) << 10);
    const std::string packed = pack<TypeParam>(sample(size_t(1) << 20));
    io::buffer sink;   // shared: the writers' output is not what is measured
    sink.reserve(size_t(4) << 20);
    const std::string wname = std::string(TypeParam::name) + " writers";
    const LetGoPlain writers = let_go_plain(wname.c_str(), N, [&](size_t) {
        auto w = TypeParam::make_writer(io::writer(sink));
        EXPECT_TRUE(w.write(as_bytes(plain)));
    });
    EXPECT_LE(writers.uncounted(), double(TypeParam::writer_slack) + engine_slack(writers)) << TypeParam::name;
    if (TypeParam::writer_counts) {
        EXPECT_GE(writers.counted, double(EngineFloor)) << TypeParam::name;   // each writer let go of with its engine counted
    }
    std::string some(size_t(64) << 10, 0);
    const std::string rname = std::string(TypeParam::name) + " readers";
    const LetGoPlain readers = let_go_plain(rname.c_str(), N, [&](size_t) {
        auto r = TypeParam::make_reader(io::reader(io::buffer(packed)));
        EXPECT_TRUE(r.read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
    });
    EXPECT_LE(readers.uncounted(), double(TypeParam::reader_slack) + engine_slack(readers)) << TypeParam::name;
    EXPECT_GE(readers.counted, double(EngineFloor)) << TypeParam::name;
    sgcl::async::scheduler::stop();
}

namespace {
    compress::tar::entry tar_file(std::string name, uint64_t size) {
        compress::tar::entry e;
        e.name = sgcl::string(name);
        e.size = size;
        return e;
    }

    // A pax global header ('g') of records of about `bytes`, as tar writes
    // one: "%d %s=%s\n", the length counting itself
    std::string pax_records(size_t bytes) {
        std::string body;
        for (size_t i = 0; body.size() < bytes; ++i) {
            const std::string kv = "SGCL.key" + std::to_string(i) + "=" + std::string(100, char('a' + i % 26)) + "\n";
            size_t len = kv.size() + 1;
            while (std::to_string(len).size() + 1 + kv.size() != len) {
                len = std::to_string(len).size() + 1 + kv.size();
            }
            body += std::to_string(len) + " " + kv;
        }
        return body;
    }

    // A ustar header block of `name`, `size` and type `flag`, its checksum made
    std::string tar_header(const std::string& name, uint64_t size, char flag) {
        std::string h(512, '\0');
        std::copy(name.begin(), name.end(), h.begin());
        std::snprintf(h.data() + 100, 8, "%07o", 0644u);
        std::snprintf(h.data() + 108, 8, "%07o", 0u);
        std::snprintf(h.data() + 116, 8, "%07o", 0u);
        std::snprintf(h.data() + 124, 12, "%011llo", static_cast<unsigned long long>(size));
        std::snprintf(h.data() + 136, 12, "%011o", 0u);
        h[156] = flag;
        std::copy_n("ustar", 6, h.begin() + 257);
        h[263] = '0';
        h[264] = '0';
        std::fill(h.begin() + 148, h.begin() + 156, ' ');
        unsigned sum = 0;
        for (unsigned char c : h) {
            sum += c;
        }
        std::snprintf(h.data() + 148, 8, "%06o", sum);
        h[155] = ' ';
        return h;
    }

    std::string padded(std::string s) {
        s.resize((s.size() + 511) / 512 * 512, '\0');
        return s;
    }
}

// A tar reader counts the global records it keeps while it reads the
// archive, and gives them back at its end
TEST(CompressCountedArchives_Tests, ATarReadersRecordsAreCountedUntilItsEnd) {
    const std::string records = pax_records(size_t(256) << 10);
    std::string tar = tar_header("pax_global_header", records.size(), 'g') + padded(records);
    for (int i = 0; i < 4; ++i) {
        tar += tar_header("f" + std::to_string(i), 3, '0') + padded("abc");
    }
    tar += std::string(1024, '\0');
    const compress::tar::reader r{io::reader(io::buffer(tar))};
    auto first = r.next();
    ASSERT_TRUE(first && *first);
    // the records' keys and values at least, kept in the list
    EXPECT_GE(state_of(r).counted_bytes(), records.size() / 2);
    for (;;) {
        auto e = r.next();
        ASSERT_TRUE(e);
        if (!*e) {
            break;
        }
    }
    EXPECT_EQ(state_of(r).counted_bytes(), size_t(0));
}

namespace {
    // A tar of a global record set of `global` bytes, then an extended
    // header of `local` bytes before the first of four small entries
    std::string tar_with_records(size_t global, size_t local) {
        const std::string records = pax_records(global);
        std::string tar = tar_header("pax_global_header", records.size(), 'g') + padded(records);
        const std::string own = pax_records(local);
        tar += tar_header("PaxHeaders/f0", own.size(), 'x') + padded(own);
        for (int i = 0; i < 4; ++i) {
            tar += tar_header("f" + std::to_string(i), 3, '0') + padded("abc");
        }
        return tar + std::string(1024, '\0');
    }
}

namespace {
    // A source that gives `step` bytes a read and calls `before` ahead of
    // each: a look at the reader's state between the reads it makes inside
    // one call (a test's program reader, made with make_tracked)
    struct SteppedSource {
        using families = sgcl::families<io::family::reader>;

        std::string bytes;
        size_t at = 0;
        size_t step = 512;
        sgcl::function<void()> before;

        sgcl::expected<size_t, io::error> read(span<byte> out) {
            if (before) {
                before();
            }
            const size_t n = std::min({out.size(), step, bytes.size() - at});
            std::copy_n(bytes.data() + at, n, reinterpret_cast<char*>(out.data()));
            at += n;
            return n;
        }
    };
}

// While a tar reader holds its global records and an entry's extended
// records (between the extended header and the entry it applies to, inside
// one next(): seen from the source's reads), the heap they took is what its
// figure says, both ways: the local records left out fail it (the review's
// M11), and so does a figure that counts the global records' values twice
// (the review's 1c: 875 996 B counted against 631 392 B held). The bound:
// the allocator's rounding of the three large blocks, the global list, the
// index's buckets and the local list, to its 16 KB pages (25.4 KB measured
// on this machine); the local records left out are about 108 KB here
TEST(CompressCountedArchives_Tests, ATarReadersHeapIsWhatItsFigureSaysWhileHeld) {
    const std::string tar = tar_with_records(size_t(256) << 10, size_t(64) << 10);
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        sgcl::tracked_ptr<SteppedSource> src(sgcl::make_tracked<SteppedSource>());
        src->bytes = tar;
        HeldWindow most;
        m.open();
        src->before = [&] {
            m.read();
            if (m.window().heap > most.heap) {
                most = m.window();
            }
        };
        const compress::tar::reader r{io::reader(src)};
        auto first = r.next();
        EXPECT_TRUE(first && *first);
        src->before = nullptr;
        // the window the meter keeps: the one where the heap stood highest
        // (the holder's most; at the count's highest a figure that leaves
        // the local records out has not seen them yet)
        m.set(most);
    });
    std::printf("[ tar reader ] the records' window at the heap's highest\n");
    expect_counted_while_held(w, 32768, "tar", "reader");
    EXPECT_GE(w.counted, (long long)((size_t(256) << 10) + (size_t(64) << 10)) / 2);   // the global and the local records held
}

// An archive writer counts the names it keeps against the archive's links,
// and gives them back at its close; a 7z writer counts its coders and its
// records too
TEST(CompressCountedArchives_Tests, AnArchiveWritersNamesAreCountedUntilItsClose) {
    constexpr int Entries = 2000;
    {
        io::buffer out;
        const compress::tar::writer w(out);
        for (int i = 0; i < Entries; ++i) {
            ASSERT_TRUE(w.write_header(tar_file("dir" + std::to_string(i % 50) + "/sub" + std::to_string(i) + "/f", 0)));
        }
        // a node each directory the names go through: 50 + 2000 of them
        EXPECT_GE(state_of(w).counted_bytes(), size_t(Entries) * 32);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(state_of(w).counted_bytes(), size_t(0));
    }
    {
        io::buffer out;
        compress::zip::writer w{io::writer(out)};
        for (int i = 0; i < Entries; ++i) {
            ASSERT_TRUE(w.add(sgcl::string("dir" + std::to_string(i % 50) + "/sub" + std::to_string(i) + "/f"), span<const byte>()));
        }
        EXPECT_GE(state_of(w).names.noted(), size_t(Entries) * 32);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(state_of(w).names.noted(), size_t(0));
        EXPECT_EQ(state_of(w).head_counted.noted(), size_t(0));
    }
    {
        io::buffer out;
        compress::sevenzip::writer w(out);
        const std::string data = sample(size_t(64) << 10);
        for (int i = 0; i < Entries; ++i) {
            ASSERT_TRUE(w.add(sgcl::string("dir" + std::to_string(i % 50) + "/sub" + std::to_string(i) + "/f"), as_bytes(i % 100 ? std::string("x") : data)));
        }
        // the coder's tables, the output and 2000 records of names
        EXPECT_GE(compress::sevenzip::detail::WriterAccess::held(w).counted, size_t(Entries) * 32 + EngineFloor);
        ASSERT_TRUE(w.close());
        EXPECT_EQ(compress::sevenzip::detail::WriterAccess::held(w).counted, size_t(0));
    }
}

// While an archive writer holds its names (and a 7z writer its coder,
// output and records), the heap they took is what its figure says: the 7z
// writer's record names left out fail it (the review's M10, about 64 KB at
// 2000 entries), and the names' nodes left out (M9). The bounds: the
// allocator's rounding of the trees, lists and blocks, measured (the
// review's probe: tar and zip names 3.0 KB, the 7z writer 11.9 KB)
TEST(CompressCountedArchives_Tests, AnArchiveWritersHeapIsWhatItsFigureSaysWhileHeld) {
    constexpr int Entries = 2000;
    auto name = [](int i) {
        return "dir" + std::to_string(i % 50) + "/sub" + std::to_string(i) + "/f";
    };
    const HeldWindow t = held_window([&](HeldWindowMeter& m) {
        io::buffer out;
        out.reserve(size_t(4) << 20);
        m.open();
        const compress::tar::writer w(out);
        for (int i = 0; i < Entries; ++i) {
            EXPECT_TRUE(w.write_header(tar_file(name(i), 0)));
        }
        m.read();
    });
    expect_counted_while_held(t, 8192, "tar", "writer");
    const HeldWindow z = held_window([&](HeldWindowMeter& m) {
        io::buffer out;
        out.reserve(size_t(4) << 20);
        m.open();
        compress::zip::writer w{io::writer(out)};
        for (int i = 0; i < Entries; ++i) {
            EXPECT_TRUE(w.add(sgcl::string(name(i)), span<const byte>()));
        }
        m.read();
    });
    expect_counted_while_held(z, 8192, "zip", "writer");
    const std::string data = sample(size_t(64) << 10);
    const std::string x("x");
    const HeldWindow v = held_window([&](HeldWindowMeter& m) {
        io::buffer out;
        out.reserve(size_t(16) << 20);
        m.open();
        compress::sevenzip::writer w(out);
        for (int i = 0; i < Entries; ++i) {
            EXPECT_TRUE(w.add(sgcl::string(name(i)), as_bytes(i % 100 ? x : data)));
        }
        m.read();
    });
    expect_counted_while_held(v, 20480, "7z", "writer");
}

// 7z writers let go of open leave for the sweep no more heap than their
// figures counted, within the writer's bound and the engine's page headers,
// the collector parked through the loop (the old code: the folder's coder,
// 20 MB and more at the default level, unseen)
TEST(CompressCountedArchives_Tests, SevenzipWritersLetGoOfOpenLeaveNothingUncounted) {
    constexpr size_t N = 8;
    const std::string data = sample(size_t(256) << 10);
    const LetGoPlain writers = let_go_plain("7z writers", N, [&](size_t) {
        io::buffer out;
        compress::sevenzip::writer w(out);
        EXPECT_TRUE(w.add(sgcl::string("a.txt"), as_bytes(data)));
    });
    EXPECT_LE(writers.uncounted(), 20480.0 + engine_slack(writers));
    EXPECT_GE(writers.counted, double(EngineFloor));   // each writer let go of with its coder counted
}

// A 7z entry's reader counts the folder's decoder while it reads and gives
// it back at the entry's end. Its own figure is read (the shared count's
// noise, a step a thread, could hide a decoder under 64 KB), and the
// shared count from a settled base (DESIGN 1417, round 1: read after the
// typed suite's loops without settling, frees of their holders reached the
// count in the window)
TEST(CompressCountedArchives_Tests, ASevenzipEntryReadersDecoderIsCounted) {
    io::buffer out;
    const std::string data = sample(size_t(1) << 20);
    {
        compress::sevenzip::writer w(out);
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), as_bytes(data)));
        ASSERT_TRUE(w.close());
    }
    auto a = compress::sevenzip::archive::from(out.data());
    ASSERT_TRUE(a);
    const auto& entries = a->entries();
    ASSERT_EQ(entries.size(), size_t(1));
    collector::force_collect(true);
    collector::force_collect(true);
    const size_t base = counted_plain_bytes();
    sgcl::tracked_ptr<compress::sevenzip::detail::EntryReader> r =
        sgcl::make_tracked<compress::sevenzip::detail::EntryReader>(sgcl::detail::HandleWord::word(*a), entries[0], compress::limits{});
    std::string some(size_t(64) << 10, 0);
    ASSERT_TRUE(r->read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
    EXPECT_GE(r->counted_bytes(), EngineFloor);
    EXPECT_GE(counted_plain_bytes() + CountNoise, base + r->counted_bytes());
    ASSERT_TRUE(r->read_all());
    EXPECT_EQ(r->counted_bytes(), size_t(0));
    EXPECT_LE(counted_plain_bytes(), base + CountNoise);
}

// While a 7z entry's reader holds the folder's decoder, the heap it took is
// what its figure says (the review's probe: 48 B over the figure)
TEST(CompressCountedArchives_Tests, ASevenzipEntryReadersHeapIsWhatItsFigureSaysWhileHeld) {
    io::buffer out;
    const std::string data = sample(size_t(1) << 20);
    {
        compress::sevenzip::writer w(out);
        ASSERT_TRUE(w.add(sgcl::string("a.txt"), as_bytes(data)));
        ASSERT_TRUE(w.close());
    }
    auto a = compress::sevenzip::archive::from(out.data());
    ASSERT_TRUE(a);
    std::string some(size_t(64) << 10, 0);
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        m.open();
        auto r = a->reader(a->entries()[0]);
        EXPECT_TRUE(r && r->read_full(span<byte>(reinterpret_cast<byte*>(some.data()), some.size())));
        m.read();
    });
    expect_counted_while_held(w, 8192, "7z", "entry reader");
}

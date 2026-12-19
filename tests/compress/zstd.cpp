//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zstd: frames both ways at every kind of level (negative, fast, the lazy
// rows, the tree, the optimal parsers) and with every option, against
// libzstd (when the build found it) and on their own; frames written by
// hand from RFC 8878 (raw, RLE and compressed blocks, the single segment,
// skippable frames, frames one after another); dictionaries of zstd's
// format (trained by libzstd) and of raw content; every kind of damage; the
// limits; the streams in pieces, flushed, in a task.
#include <tests/compress/common.h>
#include <tests/compress/period_tables.h>
#include <tests/source_root.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/zstd_params.h>     // zstd_params: the bound of the tree's walks
#include <src/compress/detail/zstd_tree_work.h>   // the tree's work counted (the library's own test hook)

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <vector>

#if SGCL_TEST_ZSTD
#define ZDICT_STATIC_LINKING_ONLY
#include <zdict.h>
#include <zstd.h>
#endif

using namespace compress_test;

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;
    using zstd = compress::zstd;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // Text with repeats at every distance, some of them far
    std::string prose(size_t n, unsigned seed = 1) {
        std::mt19937 rng(seed);
        static const char* words[] = {"the ", "frame ", "block ", "of ", "zstd ", "and ", "a ", "sequence\n", "literal ", "offset, ", "FSE ", "Huffman "};
        std::string s;
        while (s.size() < n) {
            s += words[rng() % 12];
            if (rng() % 40 == 0 && s.size() > 1000) {
                s += s.substr(rng() % (s.size() - 500), 200 + rng() % 300);   // a long repeat
            }
            if (rng() % 300 == 0) {
                s += std::to_string(rng());
            }
        }
        s.resize(n);
        return s;
    }

    void le32(std::string& o, uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            o += char(uint8_t(v >> (8 * i)));
        }
    }

    void le24(std::string& o, uint32_t v) {
        for (int i = 0; i < 3; ++i) {
            o += char(uint8_t(v >> (8 * i)));
        }
    }

    // The low 32 bits of XXH64, little-endian: a frame's content checksum
    std::string checksum_of(const std::string& s) {
        std::string o;
        le32(o, uint32_t(sgcl::hash::xxh64::of(bytes(s))));
        return o;
    }

    compress::errc code_of(const std::string& s, const compress::limits& l = {}) {
        auto r = zstd::decompress(bytes(s), l);
        return r ? compress::errc{} : r.error().code();
    }

    std::string tag(int level) {
        return "level " + std::to_string(level);
    }
}

// Frames by hand: the magic, the frame header descriptor (single segment
// with a 1-byte content size, a window descriptor, the checksum flag), a
// raw block, an RLE block, a compressed block of raw literals and no
// sequences, the checksum
TEST(Zstd_Tests, FramesByHand) {
    // single segment (0x20), checksum (0x04): FCS of 1 byte; a raw last block
    std::string f;
    le32(f, 0xFD2FB528);
    f += char(0x24);
    f += char(5);
    le24(f, (5u << 3) | 1u);
    f += "hello";
    f += checksum_of("hello");
    auto r = zstd::decompress(bytes(f));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hello");
    EXPECT_EQ(zstd::content_size(bytes(f)), 5u);
    EXPECT_EQ(zstd::dictionary_id(bytes(f)), 0u);
    // a window descriptor (no single segment, no size): exponent 0 = 1 KB;
    // an RLE block of 7 'z', then a compressed block: raw literals "ab" and
    // no sequences
    std::string g;
    le32(g, 0xFD2FB528);
    g += char(0x00);
    g += char(0x00);
    le24(g, (7u << 3) | (1u << 1));
    g += 'z';
    std::string body;
    body += char(2 << 3);   // raw literals, 1-byte header, size 2
    body += "ab";
    body += char(0);        // no sequences
    le24(g, uint32_t(body.size() << 3) | (2u << 1) | 1u);
    g += body;
    r = zstd::decompress(bytes(g));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "zzzzzzzab");
    EXPECT_FALSE(zstd::content_size(bytes(g)));
    // the same frames one after another, a skippable frame between and after
    std::string skip;
    le32(skip, 0x184D2A53);
    le32(skip, 4);
    skip += "skip";
    r = zstd::decompress(bytes(f + skip + g + skip));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hellozzzzzzzab");
    zstd::reader rd(dribble{f + skip + g + skip, 3});
    auto all = rd.read_all();
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(text(*all), "hellozzzzzzzab");
    // a skippable frame alone is no data
    r = zstd::decompress(bytes(skip));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), 0u);
    // the empty frame: single segment, size 0, an empty raw last block
    std::string e;
    le32(e, 0xFD2FB528);
    e += char(0x20);
    e += char(0);
    le24(e, 1u);
    r = zstd::decompress(bytes(e));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->size(), 0u);
    // ours of nothing reads back as nothing, and says its size
    auto ours = zstd::compress(bytes(std::string()));
    EXPECT_EQ(zstd::content_size(ours), 0u);
    EXPECT_EQ(zstd::decompress(ours)->size(), 0u);
}

// Sequences by hand, every code of the block in RLE mode (no state bits):
// raw literals "abcd", then one sequence of 4 literals and a match of 3
// from a new offset of 2 (code 2, extra bits 01); and a sequence of no
// literals whose repeat (value 3, shifted by the length of 0) is the last
// offset less one: 1 - 1, an offset of 0, which no frame may have
TEST(Zstd_Tests, SequencesByHand) {
    auto frame = [](const std::string& body) {
        std::string f;
        le32(f, 0xFD2FB528);
        f += char(0x00);   // a window descriptor: 1 KB (a single segment's window would be smaller than the block)
        f += char(0x00);
        le24(f, uint32_t(body.size() << 3) | (2u << 1) | 1u);
        return f + body;
    };
    std::string body;
    body += char(4 << 3);   // raw literals, 1-byte header, size 4
    body += "abcd";
    body += char(1);        // one sequence
    body += char(0x54);     // literal lengths, offsets, match lengths: RLE
    body += char(4);        // literal length code 4: 4
    body += char(2);        // offset code 2: 4 + 2 extra bits
    body += char(0);        // match length code 0: 3
    body += char(0x05);     // the closing bit, then 01
    auto r = zstd::decompress(bytes(frame(body)));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "abcdcdc");
    zstd::reader rd(dribble{frame(body), 2});
    auto all = rd.read_all();
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(text(*all), "abcdcdc");
    std::string zero;
    zero += char(0);        // no literals
    zero += char(1);
    zero += char(0x54);
    zero += char(0);        // literal length 0
    zero += char(1);        // offset code 1: 2 + 1 extra bit
    zero += char(0);
    zero += char(0x03);     // the closing bit, then 1: the value 3
    r = zstd::decompress(bytes(frame(zero)));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::corrupt);
    EXPECT_EQ(r.error().message().find("a repeated offset of 0") == std::string::npos, false) << r.error().message();
}

// Every kind of level and the options, both ways through ourselves, over
// the corpus (text, random bytes that go raw, runs, lengths about a block)
TEST(Zstd_Tests, EveryLevelAndOptionRoundTrips) {
    auto corp = corpus();
    corp.push_back({"prose", prose(400000)});
    corp.push_back({"block and one", prose((128 << 10) + 1, 2)});
    corp.push_back({"runs", std::string(300000, 'a') + std::string(1000, 'b') + std::string(200000, 'a')});
    corp.push_back({"tiny", "abcabcabcabcabca"});
    for (auto& [name, plain] : corp) {
        for (int level : {1, 2, 3, 4, 5, 6, 8, 9, 12, 13, 15, 16, 18, 19, 22, -1, -7, -131072}) {
            if (level >= 13 && plain.size() > 150000) {
                continue;   // the slowest levels over the smaller inputs
            }
            SCOPED_TRACE(name + " " + tag(level));
            for (bool checksum : {false, true}) {
                zstd::options o {.level = level, .checksum = checksum, .content_size = !checksum};
                auto c = zstd::compress(bytes(plain), o);
                auto d = zstd::decompress(c);
                ASSERT_TRUE(d) << d.error().message();
                ASSERT_EQ(text(*d), plain);
                EXPECT_EQ(zstd::content_size(c).has_value(), !checksum);
            }
        }
        // the window's size given
        for (uint8_t w : {uint8_t(10), uint8_t(17), uint8_t(27)}) {
            SCOPED_TRACE(name + " window_log " + std::to_string(w));
            auto c = zstd::compress(bytes(plain), {.level = 5, .window_log = w});
            auto d = zstd::decompress(c);
            ASSERT_TRUE(d) << d.error().message();
            ASSERT_EQ(text(*d), plain);
        }
    }
}

// The levels order the sizes as their scale says, on text
TEST(Zstd_Tests, LevelsTradeSpeedForSize) {
    const std::string plain = prose(1 << 20, 3);
    auto size = [&](int level) { return zstd::compress(bytes(plain), {.level = level}).size(); };
    const size_t fastest = size(-50), one = size(1), three = size(3), nine = size(9), sixteen = size(16), nineteen = size(19);
    EXPECT_GT(fastest, one);
    EXPECT_GT(one, three);
    EXPECT_GT(three, nine);
    EXPECT_GT(nine, sixteen);
    EXPECT_GE(sixteen, nineteen);
    EXPECT_LT(one, plain.size() / 2);
}

#if SGCL_TEST_ZSTD
namespace {
    std::string theirs_compress(const std::string& plain, int level, bool checksum, bool size, const std::string& dict = "") {
        ZSTD_CCtx* c = ZSTD_createCCtx();
        ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
        ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, checksum);
        ZSTD_CCtx_setParameter(c, ZSTD_c_contentSizeFlag, size);
        if (!dict.empty()) {
            ZSTD_CCtx_loadDictionary(c, dict.data(), dict.size());
        }
        std::string out(ZSTD_compressBound(plain.size()), 0);
        if (size) {
            out.resize(ZSTD_compress2(c, out.data(), out.size(), plain.data(), plain.size()));
        } else {
            // a stream: the size not known to the header
            ZSTD_inBuffer in {plain.data(), plain.size(), 0};
            ZSTD_outBuffer o {out.data(), out.size(), 0};
            size_t left;
            do {
                left = ZSTD_compressStream2(c, &o, &in, ZSTD_e_end);
            } while (left != 0 && !ZSTD_isError(left));
            out.resize(o.pos);
        }
        ZSTD_freeCCtx(c);
        return out;
    }

    bool theirs_decompress(const std::string& frame, const std::string& dict, std::string& out) {
        ZSTD_DCtx* d = ZSTD_createDCtx();
        if (!dict.empty()) {
            ZSTD_DCtx_loadDictionary(d, dict.data(), dict.size());
        }
        out.clear();
        std::string buf(1 << 17, 0);
        ZSTD_inBuffer in {frame.data(), frame.size(), 0};
        bool ok = true;
        size_t r = 0;
        for (;;) {
            ZSTD_outBuffer o {buf.data(), buf.size(), 0};
            r = ZSTD_decompressStream(d, &o, &in);
            if (ZSTD_isError(r)) {
                ok = false;
                break;
            }
            out.append(buf.data(), o.pos);
            if (r == 0 ? in.pos == in.size : (in.pos == in.size && o.pos == 0)) {
                break;   // the last frame done, or no input and no progress
            }
        }
        ZSTD_freeDCtx(d);
        return ok && r == 0;
    }

    // A dictionary trained by libzstd on pieces of text like the data
    std::string trained(unsigned seed, size_t capacity = 16384) {
        std::string samples;
        std::vector<size_t> sizes;
        std::mt19937 rng(seed);
        for (int i = 0; i < 400; ++i) {
            std::string s = prose(300 + rng() % 700, seed * 1000 + unsigned(i));
            samples += s;
            sizes.push_back(s.size());
        }
        std::string dict(capacity, 0);
        size_t n = ZDICT_trainFromBuffer(dict.data(), dict.size(), samples.data(), sizes.data(), unsigned(sizes.size()));
        if (ZDICT_isError(n)) {
            return std::string();
        }
        dict.resize(n);
        return dict;
    }
}

// Ours read by libzstd and libzstd's by ours: every kind of level, with and
// without the checksum and the size, frames and streams
TEST(Zstd_Tests, BothWaysWithLibzstd) {
    auto corp = corpus();
    corp.push_back({"prose", prose(1 << 20, 4)});
    for (auto& [name, plain] : corp) {
        for (int level : {-5, 1, 3, 5, 7, 9, 12, 13, 16, 19}) {
            if (level >= 13 && plain.size() > 300000) {
                continue;
            }
            SCOPED_TRACE(name + " " + tag(level));
            for (bool checksum : {false, true}) {
                auto ours = text(zstd::compress(bytes(plain), {.level = level, .checksum = checksum, .content_size = checksum}));
                std::string back;
                EXPECT_TRUE(theirs_decompress(ours, "", back));
                EXPECT_EQ(back, plain);
                auto theirs = theirs_compress(plain, level, checksum, !checksum);
                auto d = zstd::decompress(bytes(theirs));
                ASSERT_TRUE(d) << d.error().message();
                EXPECT_EQ(text(*d), plain);
                zstd::reader r(dribble{theirs, 4099});
                auto all = r.read_all();
                ASSERT_TRUE(all) << all.error().message();
                EXPECT_EQ(text(*all), plain);
            }
        }
    }
}

// Every shape of copy the decoder takes apart: runs of literals of 0 to
// 100 bytes (about the 16 and 32 a copy moves at once) and matches of 3 to
// 300 bytes from 1 to 80 back (the patterns of 1, 2, 4 bytes, the other
// near ones, 16 to 31, 32 and more), made by libzstd at fast and optimal
// levels and read back whole and in pieces
TEST(Zstd_Tests, EveryCopyShapeFromLibzstd) {
    std::mt19937 rng(17);
    std::string plain;
    auto noise = [&](size_t n) {
        for (size_t i = 0; i < n; ++i) {
            plain += char('A' + rng() % 52);
        }
    };
    noise(100);
    for (size_t back = 1; back <= 80; ++back) {
        for (size_t length : {3, 4, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 64, 65, 100, 300}) {
            noise(std::array<size_t, 10> {0, 1, 5, 15, 16, 17, 31, 32, 33, 100}[rng() % 10]);
            for (size_t i = 0; i < length; ++i) {
                plain += plain[plain.size() - back];
            }
        }
    }
    for (int level : {1, 3, 19}) {
        SCOPED_TRACE(tag(level));
        auto theirs = theirs_compress(plain, level, true, true);
        auto d = zstd::decompress(bytes(theirs));
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_EQ(text(*d), plain);
        zstd::reader r(dribble{theirs, 777});
        auto all = r.read_all();
        ASSERT_TRUE(all) << all.error().message();
        EXPECT_EQ(text(*all), plain);
    }
}

// Our sizes beside libzstd's at the same levels, on the 2 MiB of the fixed
// pages sample (tests/compress/data/pages.txt, DESIGN 1527): levels 3 to 19
// within 3 %, level 1 within 6 %. On page text (markdown tables and code
// blocks) level 1 stands 2.2 to 7.2 % above libzstd on each 256 KiB piece, a
// gap left to compress's later list (DESIGN 1527). Measured, ours against
// theirs: 1 1.0554, 3 0.9821, 5 0.9959, 9 0.9970, 12 0.9990, 16 1.0002, 19
// 1.0050
TEST(Zstd_Tests, SizesBesideLibzstd) {
    const std::string plain = pages_sample();
    ASSERT_EQ(plain.size(), PagesSampleSize) << pages_sample_path();
    for (int level : {1, 3, 5, 9, 12, 16, 19}) {
        const size_t ours = zstd::compress(bytes(plain), {.level = level}).size();
        const size_t theirs = theirs_compress(plain, level, true, true).size();
        std::printf("zstd %d: ours %zu theirs %zu ratio %.4f\n", level, ours, theirs, double(ours) / double(theirs));
        EXPECT_LE(ours, theirs + theirs * (level == 1 ? 6 : 3) / 100) << level;
    }
}

// Records of one shape (a JSON array of 64 KB whose items differ in a few
// digits) at the greedy level: right after a match the last offset again a
// byte on is taken before a search; without it the parse took longer
// matches farther back and twice libzstd's size
TEST(Zstd_Tests, GreedyKeepsTheRepeatOnRecords) {
    std::string json = "[";
    for (size_t i = 0; json.size() < 65536; ++i) {
        json += "{\"id\":" + std::to_string(i) + ",\"name\":\"item " + std::to_string(i) + "\",\"ok\":true},";
    }
    json.resize(65536);
    const auto ours = zstd::compress(bytes(json), {.level = 5});
    const size_t theirs = theirs_compress(json, 5, true, true).size();
    EXPECT_LE(ours.size(), theirs + theirs * 5 / 100);
    auto back = zstd::decompress(ours);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(text(*back), json);
    EXPECT_LE(zstd::compress(bytes(json), {.level = 5}).size(), zstd::compress(bytes(json), {.level = 3}).size());
}

namespace {
    // A frame both decoders read back as the plain text
    void reads_back(const std::string& frame, const std::string& plain, const std::string& what) {
        auto back = zstd::decompress(bytes(frame));
        ASSERT_TRUE(back) << what << ": " << back.error().message();
        EXPECT_TRUE(text(*back) == plain) << what;
        std::string theirs;
        ASSERT_TRUE(theirs_decompress(frame, "", theirs)) << what;
        EXPECT_TRUE(theirs == plain) << what;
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

// Records of one shape at the optimal levels (DESIGN 1232): the counts a
// frame's first block starts from weigh eight times a sequence the parse
// adds, so the block's own choices refine the prices and cannot lock them.
// Counted at the weight of one sequence, the parse kept a literal before
// every repeat: on the tip the
// 64 KB of JSON items above came out at 4551 bytes at 16 to 18 and 4381 at
// 19 and 22, and 1 MiB of log records at 53055 at 18 and 52815 at 19 (the
// old-code run: 4551 against a bound of 3758 at 16, 52815 against 19856 at
// 19). Each frame within a quarter of libzstd's at the same level, read back
// by both decoders (measured without the checksum, with the statistics of
// DESIGN 1488: the items 2916 to 3147 bytes, libzstd's zstd 1.5.7 CLI 3003
// and 2898; the log 16218 and 15923 at 18 and 19, libzstd's 16349 and
// 15881)
TEST(Zstd_Tests, RecordsAtTheOptimalLevels) {
    std::string json = "[";
    for (size_t i = 0; json.size() < 65536; ++i) {
        json += "{\"id\":" + std::to_string(i) + ",\"name\":\"item " + std::to_string(i) + "\",\"ok\":true},";
    }
    json.resize(65536);
    std::string log;
    for (size_t i = 0; log.size() < (size_t(1) << 20); ++i) {
        log += "record " + std::to_string(i) + " of the log: " + (i % 7 ? "served" : "failed") + "\n";
    }
    log.resize(size_t(1) << 20);
    for (int level : {16, 17, 18, 19, 22}) {
        const std::string ours = text(zstd::compress(bytes(json), {.level = level}));
        const size_t theirs = theirs_compress(json, level, true, true).size();
        EXPECT_LE(ours.size(), theirs + theirs / 4) << "items at " << level;
        reads_back(ours, json, "items");
    }
    for (int level : {18, 19}) {
        const std::string ours = text(zstd::compress(bytes(log), {.level = level}));
        const size_t theirs = theirs_compress(log, level, true, true).size();
        EXPECT_LE(ours.size(), theirs + theirs / 4) << "log at " << level;
        reads_back(ours, log, "log");
    }
}

namespace {
    // libzstd's frame with the checksum and the content's size, as ours
    // writes it, at a window of 2^window_log bytes (0: the level's)
    std::string theirs_at_window(const std::string& plain, int level, int window_log) {
        ZSTD_CCtx* c = ZSTD_createCCtx();
        ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, level);
        ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);
        if (window_log) {
            ZSTD_CCtx_setParameter(c, ZSTD_c_windowLog, window_log);
        }
        std::string out(ZSTD_compressBound(plain.size()), 0);
        out.resize(ZSTD_compress2(c, out.data(), out.size(), plain.data(), plain.size()));
        ZSTD_freeCCtx(c);
        return out;
    }

    // n bytes of 8-byte records, as an archive's symbol table lays them: a
    // 32-bit value constant over runs of about 40 records (a member's
    // offset), then one rising by 24 to 151 a record (a name's), both
    // little-endian; the generator's own numbers (a 64-bit LCG)
    std::string record_table(size_t n) {
        uint64_t s = 12345;
        auto next = [&] {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return uint32_t(s >> 33);
        };
        std::string out;
        uint32_t member = 0x1000, name = 0x40000;
        while (out.size() < n) {
            if (next() % 40 == 0) {
                member += 0x800 + next() % 0x8000;
            }
            name += 24 + next() % 128;
            le32(out, member);
            le32(out, name);
        }
        out.resize(n);
        return out;
    }
}

// Tables of records and log lines at the optimal levels (DESIGN 1488): a
// block passes on to the next a quarter of the counts before it and each
// sequence it took once over them, a code's price from the counts is at
// most 5 bits, and a sequence costs its codes alone, so a block's first
// choices do not hold the next block's, nor the rest of its own. Counted
// twice, with no cap and two bits more a sequence, the parse kept them: 512
// KiB of an archive's symbol table (record_table) came out at 1.194, 1.281
// and 1.287 times libzstd's frame in the cases below, and the log lines of
// RecordsAtTheOptimalLevels at 19 at 1.116 (the old-code run). Each frame
// within 5 % of libzstd's at the same level and window (printed: 0.999,
// 1.009, 1.009 and 1.003), read back by both decoders
TEST(Zstd_Tests, TablesOfRecordsAtTheOptimalLevels) {
    const std::string table = record_table(size_t(512) << 10);
    std::string log;
    for (size_t i = 0; log.size() < (size_t(1) << 20); ++i) {
        log += "record " + std::to_string(i) + " of the log: " + (i % 7 ? "served" : "failed") + "\n";
    }
    log.resize(size_t(1) << 20);
    struct Case {
        const std::string* plain;
        const char* name;
        int level;
        uint8_t window_log;
    };
    for (const Case c : {Case{&table, "table", 16, 0}, Case{&table, "table", 18, 10}, Case{&table, "table", 19, 10}, Case{&log, "log", 19, 0}}) {
        const std::string what = std::string(c.name) + " at " + std::to_string(c.level) + ", window_log " + std::to_string(c.window_log);
        const std::string ours = text(zstd::compress(bytes(*c.plain), {.level = c.level, .window_log = c.window_log}));
        const size_t theirs = theirs_at_window(*c.plain, c.level, c.window_log).size();
        EXPECT_LE(ours.size(), theirs + theirs / 20) << what << ": " << ours.size() << " against " << theirs;
        reads_back(ours, *c.plain, what);
        std::printf("%s: %zu against libzstd's %zu, %.3f\n", what.c_str(), ours.size(), theirs, double(ours.size()) / double(theirs));
    }
}

// The negative levels at their limits: -127, -128 and -129 around the place
// where the stride's growth was once a shift by 6 - floor(log2 a), which
// wrapped below -127 (an undefined shift; here every level from -128 down
// did level -1's work: this text 182714 bytes at -128 against 185505 at
// -127), then down to level::fastest. From -1 down the frame does not get
// smaller but for a 1 % slack (-129 is 0.14 % below -128 here: a level's
// probes are no superset of the next one's), and fastest leaves the text
// almost raw. Each frame reads back through both decoders
TEST(Zstd_Tests, NegativeLevelsAtTheirLimits) {
    const std::string plain = prose(1 << 20, 5);
    size_t before = 0;
    int previous = 0;
    for (int level : {-1, -5, -32, -63, -64, -127, -128, -129, -256, -1024, -8192, -65536, zstd::level::fastest}) {
        const std::string frame = text(zstd::compress(bytes(plain), {.level = level}));
        reads_back(frame, plain, std::to_string(level));
        EXPECT_GE(frame.size() * 101 / 100, before) << level << " against " << previous;
        before = frame.size();
        previous = level;
    }
    EXPECT_GT(before, plain.size() * 99 / 100);
}

// Incompressible data stored again is found: the copy is one match. The
// stride after a miss grows with the probes since the last match, so a copy
// meets enough of the source's probes; when it grew with the bytes since the
// last match, a block of noise held one position in 245 and the copy went
// raw at levels 1, 2 and the negative ones (200 000 bytes twice: 400025
// bytes, against 200056 before the package and from libzstd). The bound:
// the noise once, a few bytes of sequences, frame and block headers
// (2 %)
TEST(Zstd_Tests, RepeatedNoiseIsFound) {
    const std::string block = noise(200000, 11);
    const std::string twice = block + block;
    for (int level : {1, 2, 3, 4, -1, -2, -5, -8}) {
        const std::string frame = text(zstd::compress(bytes(twice), {.level = level}));
        reads_back(frame, twice, std::to_string(level));
        EXPECT_LE(frame.size(), block.size() * 102 / 100) << level;
    }
    // the block repeated to 1 MiB, and 1 MiB of noise twice at the levels
    // whose window holds it
    std::string repeated;
    while (repeated.size() < (1u << 20)) {
        repeated += block;
    }
    repeated.resize(1u << 20);
    for (int level : {1, -1, -5}) {
        const std::string frame = text(zstd::compress(bytes(repeated), {.level = level}));
        reads_back(frame, repeated, "repeated " + std::to_string(level));
        EXPECT_LE(frame.size(), block.size() * 102 / 100) << level;
    }
    const std::string mib = noise(1u << 20, 12);
    const std::string mib2 = mib + mib;
    for (int level : {3, 4}) {
        const std::string frame = text(zstd::compress(bytes(mib2), {.level = level}));
        reads_back(frame, mib2, "1 MiB twice " + std::to_string(level));
        EXPECT_LE(frame.size(), mib.size() * 102 / 100) << level;
    }
}

// The window measured from each position (DESIGN 1345). Under a window of
// 2^17 bytes or less a block is as long as the window, and while the window
// was measured from a block's end a block reached nothing of the blocks
// before it: every level wrote each block as if the frame began there (on
// the code before the package, 1 MiB of a 65 000-byte period of noise at a
// window of 2^17 bytes took about the period once a block). The bound: the
// period's bytes once as literals, then for each block its header, its
// sections' headers and the few sequences of a copy (64 bytes), and the
// frame's header and checksum (64); the frame and the writer's, written in
// pieces of 10 000 bytes, read back by both decoders
TEST(Zstd_Tests, TheHistoryCrossesBlocksUnderASmallWindow) {
    struct Case {
        uint8_t window_log;
        size_t period;
    };
    for (const Case c : {Case{17, 65000}, Case{16, 65000}, Case{13, 5000}, Case{10, 600}}) {
        const std::string unit = noise(c.period, c.window_log);
        std::string plain;
        while (plain.size() < (size_t(1) << 20)) {
            plain += unit;
        }
        plain.resize(size_t(1) << 20);
        const size_t block = std::min(size_t(1) << c.window_log, size_t(128) << 10);
        const size_t bound = c.period + 64 * (plain.size() / block) + 64;
        // every strategy: fast (1, 2, -1, -2), dfast, greedy, lazy, lazy2,
        // the tree's lazy parse, btopt, btultra, btultra2
        for (int level : {1, 2, -1, -2, 3, 5, 6, 8, 13, 16, 18, 19}) {
            SCOPED_TRACE(tag(level) + ", window_log " + std::to_string(c.window_log));
            const zstd::options o {.level = level, .window_log = c.window_log};
            const std::string frame = text(zstd::compress(bytes(plain), o));
            reads_back(frame, plain, "compress");
            EXPECT_LE(frame.size(), bound);
            const std::string streamed = written_in_pieces<zstd::writer>(plain, o);
            reads_back(streamed, plain, "writer");
            EXPECT_LE(streamed.size(), bound);
        }
    }
}

// The optimal parser (levels 16 to 22) priced a position by the length code
// of the literals pending there in its literal step and without it in its
// matches: the literal step took a price below 0, and where it wrapped to
// UINT32_MAX a node of an earlier stretch stayed on the path, a match one
// byte longer than its bytes agreed (DESIGN 1497). The cause is held by the
// parser's assertions in builds with assertions (the literal step's price
// holds the code it takes out and stays below its bound; every match it
// emits agrees with its source), which this test and every other at 16 to
// 22 meet. These tables of records (tests/compress/period_tables.h, the
// inputs a scan of 1500 seeds found) are the end-to-end check: they came
// out wrong at the window logs named only with the matcher of package
// 1345's first round, the frames' checksum the only sign (the tip before it,
// with the same prices, wrote them right). Each level is read back by both
// decoders, and without the checksum compared byte for byte. The
// generator's bytes are held by their FNV-1a, printed by the scan's own
// generator in Python
TEST(Zstd_Tests, TheOptimalLevelsWriteOnlyMatchesTheBytesHold) {
    auto fnv1a = [](const std::string& s) {
        uint64_t h = 14695981039346656037ull;
        for (unsigned char c : s) {
            h = (h ^ c) * 1099511628211ull;
        }
        return h;
    };
    struct Case {
        uint64_t seed;
        size_t size;
        uint64_t hash;
        uint8_t window_log;   // where the old prices wrote the wrong frame
    };
    for (const Case c : {Case{711, 16384, 0x515a513b28f5f53dull, 11}, Case{238, 65536, 0xcb2d40389a4ab935ull, 10},
                         Case{560, 131072, 0xc6bba745275a3ee7ull, 13}}) {
        const std::string plain = PeriodTables(c.seed).make();
        ASSERT_EQ(plain.size(), c.size);
        EXPECT_EQ(fnv1a(plain), c.hash);
        for (int level = 16; level <= 22; ++level) {
            for (uint8_t window_log : {c.window_log, uint8_t(0)}) {
                SCOPED_TRACE("seed " + std::to_string(c.seed) + ", level " + std::to_string(level) + ", window_log " + std::to_string(window_log));
                reads_back(text(zstd::compress(bytes(plain), {.level = level, .window_log = window_log})), plain, "checksum");
                const std::string bare = text(zstd::compress(bytes(plain), {.level = level, .checksum = false, .window_log = window_log}));
                auto back = zstd::decompress(bytes(bare));
                ASSERT_TRUE(back) << back.error().message();
                EXPECT_TRUE(text(*back) == plain) << "no checksum";
            }
        }
    }
}

namespace {
    // Prose (Newton's Opticks, from the bzip2 oracle's files) and C++
    // source (the library's own, frozen in tests/compress/data/source.txt,
    // DESIGN 1527), cut to the sizes a program compresses
    std::vector<std::pair<std::string, std::string>> fresh_texts() {
        std::vector<std::pair<std::string, std::string>> out;
        auto bz = read_oracle("bzip2/Isaac.Newton-Opticks.txt.bz2");
        if (!bz.empty()) {
            auto opticks = compress::bzip2::decompress(bytes(bz));
            if (opticks) {
                const std::string all = text(*opticks);
                for (size_t n : {size_t(4096), size_t(65536), size_t(262144), all.size()}) {
                    out.push_back({"prose " + std::to_string(n), all.substr(0, n)});
                }
            }
        }
        const std::string source = source_sample();
        if (source.size() != SourceSampleSize) {
            return out;   // the callers' count names the file
        }
        for (size_t n : {size_t(4096), size_t(65536), size_t(262144), SourceSampleSize}) {
            if (source.size() >= n) {
                out.push_back({"source " + std::to_string(n), source.substr(0, n)});
            }
        }
        return out;
    }
}

// The fast levels on text with no dictionary and no earlier blocks, 4 KB to
// 1 MiB. As the level falls the frame does not get smaller, but for a 2 %
// slack: a level's probes are no superset of the next one's (on these texts
// it never got smaller; over 72 slices of 4 KB to 256 KB of other prose,
// source and headers once, by 1.9 %, 4 KB of source from -5 to -8). From 64
// KB up no level writes the text raw, and down to -16 each keeps it under
// 0.9 of its size. When the stride grew with the bytes since the last
// match, a fresh table starved: 64 KB of this prose went raw from -4 down
// (65550 bytes; 33986 before the package at -4, 33946 now)
TEST(Zstd_Tests, FastLevelsOnFreshText) {
    const auto texts = fresh_texts();
    ASSERT_EQ(texts.size(), 8u) << "Newton's Opticks from the bzip2 oracle's files, or " << source_sample_path();
    for (auto& [name, plain] : texts) {
        size_t before = 0;
        int previous = 0;
        double fall = 0;    // the most a frame got smaller as the level fell
        double share = 0;   // the largest frame of -16 and above against the text
        for (int level : {2, 1, -1, -2, -4, -8, -16, -32, -64}) {
            const std::string frame = text(zstd::compress(bytes(plain), {.level = level}));
            const std::string what = name + " at " + std::to_string(level);
            reads_back(frame, plain, what);
            EXPECT_GE(frame.size() * 102 / 100, before) << what << " against " << previous;
            if (plain.size() >= 65536) {
                EXPECT_LT(frame.size(), plain.size()) << what;
                if (level >= -16) {
                    EXPECT_LT(frame.size(), plain.size() * 9 / 10) << what;
                    share = std::max(share, double(frame.size()) / double(plain.size()));
                }
            }
            if (before) {
                fall = std::max(fall, double(before) / double(frame.size()) - 1);
            }
            before = frame.size();
            previous = level;
        }
        std::printf("fast levels, %s: the most a frame fell %.2f %%, the largest of -16 and above %.4f of the text\n",
                    name.c_str(), fall * 100, share);
    }
}

// Levels 1 to 19 on prose and source (DESIGN 1232): the frame shrinks as the
// level grows, a level's frame at most 1 % above the level below's (the
// levels are parameter sets, no superset of one another: the row levels
// stop where the tree's start, the optimal parser of 16 prices with a
// flat start). 4 KB to 1 MiB; the worst step printed
TEST(Zstd_Tests, AdjacentLevelsOnProseAndSource) {
    const auto texts = fresh_texts();
    ASSERT_EQ(texts.size(), 8u) << "Newton's Opticks from the bzip2 oracle's files, or " << source_sample_path();
    double worst = 0;
    std::string where;
    for (auto& [name, plain] : texts) {
        if (plain.size() > (size_t(1) << 20)) {
            continue;
        }
        size_t below = 0;
        size_t first = 0;
        for (int level = 1; level <= 19; ++level) {
            const size_t size = zstd::compress(bytes(plain), {.level = level}).size();
            const std::string what = name + " at " + std::to_string(level);
            if (below) {
                EXPECT_LE(size * 100, below * 101) << what << ": " << size << " against " << below;
                if (double(size) / double(below) - 1 > worst) {
                    worst = double(size) / double(below) - 1;
                    where = what;
                }
            } else {
                first = size;
            }
            below = size;
        }
        EXPECT_LT(below, first) << name;
    }
    std::printf("adjacent levels: the worst step %+.2f %% (%s)\n", worst * 100, where.c_str());
}

// Dictionaries of zstd's format (trained by libzstd) and of raw content,
// both ways, in memory and in streams; the id written or left out
TEST(Zstd_Tests, DictionariesWithLibzstd) {
    const std::string dict = trained(5);
    ASSERT_FALSE(dict.empty());
    auto parsed = zstd::dictionary::parse(bytes(dict));
    ASSERT_TRUE(parsed) << parsed.error().message();
    const zstd::dictionary d = *parsed;
    EXPECT_EQ(d.id(), ZDICT_getDictID(dict.data(), dict.size()));
    EXPECT_GT(d.size(), 0u);
    EXPECT_LT(d.size(), dict.size());
    const std::string plain = prose(3000, 77);
    for (int level : {1, 3, 9, 19, -2}) {
        SCOPED_TRACE(tag(level));
        auto ours = text(zstd::compress(bytes(plain), {.level = level, .dictionary = d}));
        auto without = zstd::compress(bytes(plain), {.level = level});
        EXPECT_LT(ours.size(), without.size());
        EXPECT_EQ(zstd::dictionary_id(bytes(ours)), d.id());
        std::string back;
        EXPECT_TRUE(theirs_decompress(ours, dict, back));
        EXPECT_EQ(back, plain);
        auto mine = zstd::decompress(bytes(ours), {.dictionary = d});
        ASSERT_TRUE(mine) << mine.error().message();
        EXPECT_EQ(text(*mine), plain);
        for (bool size : {false, true}) {
            auto theirs = theirs_compress(plain, level, true, size, dict);
            auto r = zstd::decompress(bytes(theirs), {.dictionary = d});
            ASSERT_TRUE(r) << r.error().message();
            EXPECT_EQ(text(*r), plain);
            zstd::reader rd(dribble{theirs, 100}, {.dictionary = d});
            auto all = rd.read_all();
            ASSERT_TRUE(all) << all.error().message();
            EXPECT_EQ(text(*all), plain);
        }
    }
    // the id left out: the frame names none, the dictionary still needed
    auto anonymous = text(zstd::compress(bytes(plain), {.dictionary = d, .write_dictionary_id = false}));
    EXPECT_EQ(zstd::dictionary_id(bytes(anonymous)), 0u);
    std::string back;
    EXPECT_TRUE(theirs_decompress(anonymous, dict, back));
    EXPECT_EQ(back, plain);
    EXPECT_EQ(text(*zstd::decompress(bytes(anonymous), {.dictionary = d})), plain);
    // raw content: any bytes not of the format, id 0
    const std::string content = prose(20000, 77);
    zstd::dictionary raw(bytes(content));
    EXPECT_EQ(raw.id(), 0u);
    EXPECT_EQ(raw.size(), content.size());
    auto ours = text(zstd::compress(bytes(plain), {.dictionary = raw}));
    EXPECT_LT(ours.size(), plain.size() / 4);
    EXPECT_TRUE(theirs_decompress(ours, content, back));
    EXPECT_EQ(back, plain);
    auto theirs = theirs_compress(plain, 3, true, true, content);
    EXPECT_EQ(text(*zstd::decompress(bytes(theirs), {.dictionary = raw})), plain);
    // a writer with a dictionary, in pieces
    io::buffer sink;
    zstd::writer w(sink, {.level = 6, .dictionary = d});
    for (size_t i = 0; i < plain.size(); i += 333) {
        ASSERT_TRUE(w.write(bytes(plain.substr(i, 333))));
    }
    ASSERT_TRUE(w.close());
    EXPECT_TRUE(theirs_decompress(contents(sink), dict, back));
    EXPECT_EQ(back, plain);
}

// zstd's own command reads what ours writes, with checksums and sizes
TEST(Zstd_Tests, LibzstdSimpleCalls) {
    const std::string plain = prose(500000, 12);
    auto ours = text(zstd::compress(bytes(plain), {.level = 19}));
    EXPECT_EQ(ZSTD_getFrameContentSize(ours.data(), ours.size()), plain.size());
    std::string back(plain.size(), 0);
    EXPECT_EQ(ZSTD_decompress(back.data(), back.size(), ours.data(), ours.size()), plain.size());
    EXPECT_EQ(back, plain);
    EXPECT_EQ(ZSTD_findFrameCompressedSize(ours.data(), ours.size()), ours.size());
}
#endif

// Noise next to text at every kind of level, in memory and through the
// writer, read by ours and by libzstd (RULES pitfall 13: blocks of
// near-uniform literals that are still coded, the Huffman and FSE tables
// of equal lengths, are never made by inputs of fuzzing's size)
TEST(Zstd_Tests, NoiseNextToTextAtEveryLevel) {
    for (auto& [name, plain] : mixed_inputs()) {
        for (int level : {-5, 1, 3, 5, 9, 13, 16, 19, 22}) {
            SCOPED_TRACE(name + " " + tag(level));
            const std::string one_shot = text(zstd::compress(bytes(plain), {.level = level}));
            const std::string streamed = written_in_pieces<zstd::writer>(plain, zstd::options{.level = level});
            ASSERT_FALSE(streamed.empty());
            for (const std::string* c : {&one_shot, &streamed}) {
                auto back = zstd::decompress(bytes(*c));
                ASSERT_TRUE(back) << back.error().message();
                EXPECT_EQ(text(*back), plain);
#if SGCL_TEST_ZSTD
                std::string theirs;
                EXPECT_TRUE(theirs_decompress(*c, "", theirs));
                EXPECT_EQ(theirs, plain);
#endif
            }
        }
    }
}

// A writer with a dictionary flushed before its data reaches the window:
// its match finder is made for twice the data and the dictionary, made
// again (larger) each time the data passes it, and every time the history
// put back in it starts with the dictionary at the buffer's front. The
// data after the first growths repeats pieces of the dictionary not seen
// in the stream before: read back by ours and by libzstd, and the matches
// into the dictionary still found (the stream is smaller than the same
// writes without it by most of what those pieces cost)
TEST(Zstd_Tests, AFlushedWriterWithADictionaryGrowsPastIt) {
    // the dictionary: 30 KB of random lower-case letters, which no coder
    // writes in less than log2(26) = 4.7 bits a byte without it
    std::mt19937 rng(91);
    std::string content(30000, ' ');
    for (auto& c : content) {
        c = char('a' + rng() % 26);
    }
    const zstd::dictionary raw(bytes(content));
    // a message, then filler of other words and, after every 40 KB, 2 KB
    // of the dictionary's content in order: 400 KB
    std::string plain = prose(500, 92);
    const std::string filler = prose(400000, 93);
    size_t from_dictionary = 0;
    for (size_t at = 0; plain.size() < 400000; at += 40000) {
        plain += filler.substr(at, 40000);
        plain += content.substr(from_dictionary, 2000);
        from_dictionary += 2000;
    }
    auto write = [&](int level, const zstd::dictionary& d) {
        io::buffer sink;
        zstd::writer w(sink, {.level = level, .dictionary = d});
        EXPECT_TRUE(w.write(bytes(plain.substr(0, 500))));
        EXPECT_TRUE(w.flush());   // before the window: the match finder for twice the data
        for (size_t at = 500; at < plain.size(); at += 3000) {
            EXPECT_TRUE(w.write(bytes(plain.substr(at, 3000))));
            if (at % 30000 == 500) {
                EXPECT_TRUE(w.flush());
            }
        }
        EXPECT_TRUE(w.close());
        return contents(sink);
    };
    for (int level : {1, 3, 6, 12, 19}) {
        SCOPED_TRACE(tag(level));
        const std::string with = write(level, raw);
        auto back = zstd::decompress(bytes(with), {.dictionary = raw});
        ASSERT_TRUE(back) << back.error().message();
        EXPECT_EQ(text(*back), plain);
        zstd::reader r(dribble{with, 4099}, {.dictionary = raw});
        auto all = r.read_all();
        ASSERT_TRUE(all) << all.error().message();
        EXPECT_EQ(text(*all), plain);
#if SGCL_TEST_ZSTD
        std::string theirs;
        EXPECT_TRUE(theirs_decompress(with, content, theirs));
        EXPECT_EQ(theirs, plain);
#endif
        // the 20 KB of the dictionary's pieces cost at least 20000 x 4.7 /
        // 8 = 11.7 KB without it, ten matches with it; the filler costs
        // about the same in both (8 KB left for the difference)
        const std::string without = write(level, zstd::dictionary());
        EXPECT_LT(with.size() + 8000, without.size()) << with.size() << " with, " << without.size() << " without";
    }
}

// A dictionary on our own: the frame names one, and the one given must be it
TEST(Zstd_Tests, DictionaryRequired) {
    // a dictionary of zstd's format written by hand: the magic, an id, then
    // no valid tables: damaged
    std::string bad;
    le32(bad, 0xEC30A437);
    le32(bad, 1234);
    bad += std::string(40, '\x07');
    auto p = zstd::dictionary::parse(bytes(bad));
    ASSERT_FALSE(p);
    EXPECT_EQ(p.error().code(), compress::errc::corrupt);
    EXPECT_THROW(zstd::dictionary{bytes(bad)}, sgcl::bad_expected_access<compress::error>);
    // a raw dictionary: frames with no id, read with it and not without
    const std::string content = prose(30000, 8);
    const std::string plain = prose(60000, 8);
    zstd::dictionary raw(bytes(content));
    auto c = zstd::compress(bytes(plain), {.dictionary = raw});
    EXPECT_EQ(zstd::dictionary_id(c), 0u);
    auto r = zstd::decompress(c, {.dictionary = raw});
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), plain);
    // without it, the matches reach before the data
    auto none = zstd::decompress(c);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), compress::errc::corrupt);
    // the empty handle is none; a copy shares the dictionary
    zstd::dictionary empty;
    EXPECT_TRUE(empty.empty());
    EXPECT_EQ(empty.id(), 0u);
    EXPECT_EQ(empty.size(), 0u);
    EXPECT_TRUE(zstd::dictionary::parse(bytes(std::string()))->empty());
    zstd::dictionary copy = raw;
    EXPECT_EQ(copy.size(), raw.size());
    zstd::dictionary moved = std::move(copy);
    EXPECT_EQ(moved.size(), raw.size());
    EXPECT_EQ(text(*zstd::decompress(c, {.dictionary = moved})), plain);
#if SGCL_TEST_ZSTD
    // a frame naming an id: read without a dictionary, or with another one
    const std::string dict = trained(6);
    zstd::dictionary d(bytes(dict));
    auto named = zstd::compress(bytes(plain), {.dictionary = d});
    EXPECT_EQ(zstd::dictionary_id(named), d.id());
    auto without = zstd::decompress(named);
    ASSERT_FALSE(without);
    EXPECT_EQ(without.error().code(), compress::errc::dictionary_required);
    zstd::dictionary other(bytes(trained(7)));
    ASSERT_NE(other.id(), d.id());
    auto wrong = zstd::decompress(named, {.dictionary = other});
    ASSERT_FALSE(wrong);
    EXPECT_EQ(wrong.error().code(), compress::errc::dictionary_required);
    zstd::reader rd(dribble{text(named), 1000});
    EXPECT_FALSE(rd.read_all());
    ASSERT_TRUE(rd.last_error());
    EXPECT_EQ(rd.last_error()->code(), compress::errc::dictionary_required);
#endif
}

// Damage: the header's bits, a reserved block type, a block past the
// window, the checksum, the size, bytes after the frame; every prefix of a
// frame ends early, cleanly, in memory and in a stream
TEST(Zstd_Tests, DamageIsFound) {
    const std::string plain = prose(300000, 5);
    const std::string c = text(zstd::compress(bytes(plain), {.level = 3}));
    std::string bad = c;
    bad[0] = 'X';
    EXPECT_EQ(code_of(bad), compress::errc::invalid_header);
    bad = c;
    bad[4] |= 0x08;   // the reserved bit of the descriptor
    EXPECT_EQ(code_of(bad), compress::errc::invalid_header);
    bad = c;
    bad[bad.size() - 1] ^= 0x01;   // the checksum
    EXPECT_EQ(code_of(bad), compress::errc::checksum);
    // damage inside the blocks: found as corrupt or as a wrong checksum,
    // never a crash and never data passed as good
    std::mt19937 rng(11);
    for (int i = 0; i < 300; ++i) {
        bad = c;
        const size_t at = 10 + rng() % (bad.size() - 14);
        bad[at] = char(bad[at] ^ (1 << (rng() % 8)));
        EXPECT_FALSE(zstd::decompress(bytes(bad))) << at;
    }
    // a block of the reserved type, and a block larger than the window
    std::string f;
    le32(f, 0xFD2FB528);
    f += char(0x00);
    f += char(0x00);   // window 1 KB
    le24(f, (3u << 1) | 1u);
    EXPECT_EQ(code_of(f), compress::errc::corrupt);
    std::string big;
    le32(big, 0xFD2FB528);
    big += char(0x00);
    big += char(0x00);
    le24(big, (2000u << 3) | 1u);
    big += std::string(2000, 'x');
    EXPECT_EQ(code_of(big), compress::errc::corrupt);
    // the content size in the header differs from the content
    std::string sized;
    le32(sized, 0xFD2FB528);
    sized += char(0x20);
    sized += char(6);
    le24(sized, (5u << 3) | 1u);
    sized += "hello";
    EXPECT_EQ(code_of(sized), compress::errc::corrupt);
    // and the other way: a header of 4 for a block of 5 (a room of 4 made,
    // the block past it; package 1313), and of 6 for a compressed block
    sized[5] = char(4);
    EXPECT_EQ(code_of(sized), compress::errc::corrupt);
    {
        const std::string words = prose(200, 7);
        std::string packed = text(zstd::compress(bytes(words)));
        ASSERT_EQ(uint8_t(packed[4]) & 0xE0, 0x20);   // a single segment, a 1-byte size (200)
        for (int lie : {-1, 1}) {
            std::string bad = packed;
            bad[5] = char(uint8_t(bad[5]) + lie);
            EXPECT_EQ(code_of(bad), compress::errc::corrupt) << lie;
        }
    }
    // after the frame, bytes that are no frame
    EXPECT_EQ(code_of(c + "garbage"), compress::errc::invalid_header);
    // every prefix fails as an early end, never anything else
    for (size_t n = 0; n < c.size(); n += (n < 100 ? 1 : 997)) {
        EXPECT_EQ(code_of(c.substr(0, n)), compress::errc::unexpected_end) << n;
        zstd::reader rd(dribble{c.substr(0, n), 4096});
        auto all = rd.read_all();
        ASSERT_FALSE(all) << n;
        ASSERT_TRUE(rd.last_error());
        EXPECT_EQ(rd.last_error()->code(), compress::errc::unexpected_end) << n;
    }
}

// Frames one after another in one input, each with its own room (package
// 1313: a frame whose header's size is believed takes that room, no more;
// one without a size, 64 KiB at least): a skippable frame first, a frame
// of declared size 0, a sized one, an unsized one, a sized one again; the
// result their contents in order, its capacity within the doubling's bound
TEST(Zstd_Tests, SizedAndUnsizedFramesOneAfterAnother) {
    const std::string a = prose(1000, 8), b = prose(3000, 9), c = prose(70000, 10);
    std::string all;
    le32(all, 0x184D2A50);   // a skippable frame of 3 bytes
    le32(all, 3);
    all += "xyz";
    all += text(zstd::compress(bytes(std::string())));
    ASSERT_EQ(uint8_t(all[15]) & 0x20, 0x20);   // the empty frame: a single segment, its size 0
    all += text(zstd::compress(bytes(a)));
    all += text(zstd::compress(bytes(b), {.content_size = false}));
    all += text(zstd::compress(bytes(c)));
    auto r = zstd::decompress(bytes(all));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_TRUE(text(*r) == a + b + c);
    EXPECT_LE(r->capacity(), 2 * r->size() + 32);
    // the same with max_size the whole: taken; one byte less: too large
    EXPECT_TRUE(zstd::decompress(bytes(all), compress::limits{.max_size = a.size() + b.size() + c.size()}));
    EXPECT_EQ(zstd::decompress(bytes(all), compress::limits{.max_size = a.size() + b.size() + c.size() - 1}).error().code(),
              compress::errc::too_large);
}

// The limits: the size, and the memory a frame's window asks for
TEST(Zstd_Tests, TheLimits) {
    const std::string plain = prose(600000, 6);
    auto c = zstd::compress(bytes(plain), {.level = 19});
    EXPECT_EQ(zstd::decompress(c, compress::limits{.max_size = plain.size() - 1}).error().code(), compress::errc::too_large);
    EXPECT_TRUE(zstd::decompress(c, compress::limits{.max_size = plain.size()}));
    // a window of 8 MB (a writer's at level 19) past a memory limit of 1 MB
    io::buffer sink;
    zstd::writer w(sink, {.level = 19});
    ASSERT_TRUE(w.write(bytes(plain)));
    ASSERT_TRUE(w.close());
    const std::string unsized = contents(sink);
    EXPECT_FALSE(zstd::content_size(bytes(unsized)));
    EXPECT_EQ(text(*zstd::decompress(bytes(unsized))), plain);
    // in memory no window is made (the result is the history): taken, as
    // libzstd's one-shot decoding takes it (quality-1 Q9); a reader holds
    // the window and refuses it
    auto r = zstd::decompress(bytes(unsized), compress::limits{.max_memory = 1 << 20});
    ASSERT_TRUE(r);
    EXPECT_EQ(text(*r), plain);
    zstd::reader rd(dribble{unsized, 1000}, compress::limits{.max_memory = 1 << 20});
    EXPECT_FALSE(rd.read_all());
    EXPECT_EQ(rd.last_error()->code(), compress::errc::too_large);
    // a smaller window passes the same limit
    io::buffer small;
    zstd::writer ws(small, {.level = 3, .window_log = 18});
    ASSERT_TRUE(ws.write(bytes(plain)));
    ASSERT_TRUE(ws.close());
    EXPECT_EQ(text(*zstd::decompress(bytes(contents(small)), compress::limits{.max_memory = 1 << 20})), plain);
    // the largest window descriptor (2^41 and more) is no frame
    std::string huge;
    le32(huge, 0xFD2FB528);
    huge += char(0x00);
    huge += char(0xFF);
    le24(huge, 1u);
    EXPECT_NE(code_of(huge), compress::errc{});
}

// The level's range and the options' checks
TEST(Zstd_Tests, OptionsAtTheirEnds) {
    for (int v : {1, 3, 19, 22, -1, -131072}) {
        EXPECT_EQ(zstd::level(v).value(), v);
    }
    for (int v : {0, 23, -131073, INT_MIN, INT_MAX}) {
        EXPECT_THROW(zstd::level{v}, std::invalid_argument);
    }
    EXPECT_EQ(zstd::level().value(), zstd::level::standard);
    EXPECT_EQ(zstd::level(zstd::level::fastest).value(), -131072);
    EXPECT_EQ(zstd::level(zstd::level::ultra).value(), 22);
    for (uint8_t w : {uint8_t(9), uint8_t(32), uint8_t(255)}) {
        EXPECT_THROW(zstd::compress(bytes(std::string("x")), {.window_log = w}), std::invalid_argument);
        io::buffer out;
        zstd::writer wr(out, {.window_log = w});
        auto r = wr.write(std::string("x"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), make_error_code(compress::errc::invalid_argument));
        EXPECT_EQ(out.size(), 0u);
    }
    for (uint8_t w : {uint8_t(10), uint8_t(31)}) {
        auto c = zstd::compress(bytes(std::string("abcabcabc")), {.window_log = w});
        EXPECT_EQ(text(*zstd::decompress(c)), "abcabcabc");
    }
    io::buffer out;
    zstd::writer wr(out, {.window_log = 10});
    ASSERT_TRUE(wr.write(bytes(prose(5000))));
    ASSERT_TRUE(wr.close());
    EXPECT_EQ(text(*zstd::decompress(bytes(contents(out)))), prose(5000));
    // the text overloads
    EXPECT_EQ(text(*zstd::decompress(zstd::compress("hello, hello, hello", {.level = 19}))), "hello, hello, hello");
    EXPECT_EQ(text(*zstd::decompress(zstd::compress(sgcl::string("twice twice")))), "twice twice");
}

// The writer in pieces of every size, flushed now and then: each flush
// makes everything so far decodable
TEST(Zstd_Tests, StreamsInPieces) {
    const std::string plain = prose(900000, 7);
    for (int level : {-3, 1, 3, 7, 12, 16}) {
        SCOPED_TRACE(tag(level));
        io::buffer sink;
        zstd::writer w(sink, {.level = level});
        std::mt19937 rng(unsigned(level + 100));
        size_t at = 0;
        while (at < plain.size()) {
            size_t k = std::min<size_t>(rng() % 150000, plain.size() - at);
            ASSERT_TRUE(w.write(bytes(plain.substr(at, k))));
            at += k;
            if (rng() % 4 == 0) {
                ASSERT_TRUE(w.flush());
                zstd::reader partial(dribble{contents(sink), 5000});
                std::string got;
                byte b[4096];
                for (;;) {
                    auto n = partial.read(b);
                    if (!n || *n == 0) {
                        break;
                    }
                    got.append(reinterpret_cast<const char*>(b), *n);
                }
                EXPECT_EQ(got, plain.substr(0, at));
            }
        }
        ASSERT_TRUE(w.close());
        zstd::reader r(dribble{contents(sink), 777});
        auto all = r.read_all();
        ASSERT_TRUE(all) << all.error().message();
        EXPECT_EQ(text(*all), plain);
        EXPECT_EQ(text(*zstd::decompress(bytes(contents(sink)))), plain);
    }
}

TEST(Zstd_Tests, TheAsyncForms) {
    const std::string plain = prose(500000, 8);
    auto task = sgcl::async::spawn([](std::string t) -> sgcl::async::task<std::string> {
        io::buffer sink;
        zstd::writer w(sink, {.level = 5});
        for (size_t i = 0; i < t.size(); i += 70000) {
            if (!co_await w.async_write(bytes(t.substr(i, 70000)))) {
                co_return "write failed";
            }
            if (!co_await w.async_flush()) {
                co_return "flush failed";
            }
        }
        if (!co_await w.async_close()) {
            co_return "close failed";
        }
        zstd::reader r(dribble{contents(sink), 1000});
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("read failed");
    }(plain));
    EXPECT_EQ(task.wait(), plain);
    sgcl::async::scheduler::stop();
}

// The engine's indexes near 2^31: the tables shifted down, the frame the same
TEST(Zstd_Tests, IndexesRebasedPastTwoToThe31) {
    const std::string plain = prose(700000, 10);
    for (int level : {1, 3, 6, 13, 17}) {
        SCOPED_TRACE(tag(level));
        namespace d = sgcl::compress::detail;
        d::ZstdSettings s;
        s.level = level;
        s.checksum = false;
        const d::ZstdParams params = d::zstd_params(level, UINT64_MAX, 17);
        std::vector<uint8_t> out;
        d::zstd_frame_header(out, s, params.window_log, nullptr, 0);
        auto e = std::make_unique<d::ZstdEngine>();
        e->matcher.configure(params);
        e->next = (uint32_t(1) << 31) - 300000;
        const uint8_t* p = reinterpret_cast<const uint8_t*>(plain.data());
        const size_t window = size_t(1) << params.window_log;
        size_t at = 0;
        do {
            const size_t k = std::min(d::ZstdBlockMax, plain.size() - at);
            const size_t keep = std::min(at, window);
            const uint32_t start = e->room(k, keep);
            EXPECT_LT(uint64_t(start) + k, uint64_t(1) << 31);
            const uint8_t* src = p + at;
            // the history from p, or from the position 0 once the shift put
            // p's position below it, as zstd_compress_frame passes it
            e->compress(out, d::MatchOrigin::history(p, src, start), src, k, at + k == plain.size());
            at += k;
        } while (at < plain.size());
        auto back = zstd::decompress(sgcl::span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
        ASSERT_TRUE(back) << back.error().message();
        EXPECT_EQ(text(*back), plain);
    }
}

// fuzz-fix-a 2 (fuzz 2026-10-15, zstd_decode): a block makes at most its
// frame's Block_Maximum_Size, the smaller of the window and 128 KiB (RFC
// 8878 3.1.1.2.3), an RLE block's repeats too; libzstd 1.5.7 decodes an
// RLE block past it, the library refuses it (the harness now tells the
// two apart). Built by hand: a window of 576 MiB (descriptor 0x99), a
// compressed block of 8 raw literals and no sequences, then a last RLE
// block of 0x05 repeated 128 KiB (taken) or one byte more (refused)
TEST(Zstd_Tests, AnRleBlockPastTheBlockMaximumIsRefused) {
    auto frame = [](uint32_t repeats) {
        std::string f("\x28\xb5\x2f\xfd\x00\x99", 6);   // magic, FHD 0, window 2^29 + 2^26
        f += std::string("\x54\x00\x00", 3);                  // a compressed block of 10 bytes
        f += "\x40\x8b\x8b\x8b\x8b\x8b\x8b\x8b\x41";      // raw literals of 8 (one-byte header)
        f += std::string(1, '\0');                              // no sequences
        const uint32_t bh = 1 | 1 << 1 | repeats << 3;          // last, RLE
        f += char(bh & 0xFF);
        f += char(bh >> 8 & 0xFF);
        f += char(bh >> 16 & 0xFF);
        f += '\x05';
        return f;
    };
    const std::string taken = frame(131072);
    auto ok = zstd::decompress(bytes(taken));
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_EQ(text(*ok), std::string("\x8b\x8b\x8b\x8b\x8b\x8b\x8b\x41") + std::string(131072, '\x05'));
    const std::string refused = frame(131073);
    auto bad = zstd::decompress(bytes(refused));
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), compress::errc::corrupt);
    EXPECT_EQ(bad.error().offset(), 19u);   // the RLE block's header
}

// fix-zstd-tree (DESIGN 865; the zstd harness's libFuzzer timeout of
// compress-span, 2026-10-30): the binary tree of levels 13 to 22 compared
// every candidate of a walk to the end of a repetition, so a position in a
// run of a short period, or in a long repeat, cost the rest of it: 212 KB of
// a fuzz input ran for minutes in the harness, the input's quarter against
// all of it 25x the time at level 22. A walk now compares at most 1024 bytes
// of a candidate and 16 KB in all; the parsers extend the match they take.
// The walks of the tree (zstd_tree_work: a step a node, one per eight bytes
// compared) on n and on 4n of each repetitive input at every tree level held
// to what the code guarantees of one walk and of their count, the frame read
// back (by libzstd where the tests link it)
namespace {
    namespace zd = sgcl::compress::detail;

    // n bytes of a kind of repetition: one byte repeated (another byte every
    // 64 KB), a period of three ("abc"), a period of 4099 bytes of noise, a
    // block of noise twice (a repeat at its own length), text with a
    // period-3 run of half of it
    std::string repetitive(int kind, size_t n) {
        std::string s(n, '\0');
        std::mt19937 rng(7);
        switch (kind) {
            case 0:
                for (size_t i = 0; i < n; ++i) {
                    s[i] = i % 65536 ? 'z' : char(rng());   // not a block of one byte (RLE)
                }
                break;
            case 1:
                for (size_t i = 0; i < n; ++i) {
                    s[i] = "abc"[i % 3];
                }
                break;
            case 2: {
                std::string noise(4099, '\0');
                for (auto& c : noise) {
                    c = char(rng());
                }
                for (size_t i = 0; i < n; ++i) {
                    s[i] = noise[i % noise.size()];
                }
                break;
            }
            case 3:
                for (size_t i = 0; i < n / 2; ++i) {
                    s[i] = char(rng());
                }
                for (size_t i = n / 2; i < n; ++i) {
                    s[i] = s[i - n / 2];
                }
                break;
            default: {
                const std::string p = prose(n / 2, 3);
                std::copy(p.begin(), p.end(), s.begin());
                for (size_t i = n / 2; i < n; ++i) {
                    s[i] = "abc"[i % 3];
                }
                break;
            }
        }
        return s;
    }

    // A period of p bytes of noise after k bytes of noise, n bytes
    std::string period_after_noise(size_t p, size_t k, size_t n) {
        std::mt19937 rng(unsigned(p * 31 + k));
        std::string s(n, '\0');
        for (size_t i = 0; i < k + p && i < n; ++i) {
            s[i] = char(rng());
        }
        for (size_t i = k + p; i < n; ++i) {
            s[i] = s[i - p];
        }
        return s;
    }

    // The tree's walks compressing s at the level (a raw dictionary of its
    // first third when asked), the frame read back
    zd::ZstdTreeWork zstd_tree_work_of(const std::string& s, int level, bool with_dictionary) {
        zd::ZstdTreeWork work;
        zstd::options o {.level = level, .checksum = false};
        const std::string dict = with_dictionary ? s.substr(0, s.size() / 3) : std::string();
        if (with_dictionary) {
            o.dictionary = zstd::dictionary(bytes(dict));
        }
        zd::zstd_tree_work.store(&work, std::memory_order_relaxed);
        auto packed = zstd::compress(bytes(s), o);
        zd::zstd_tree_work.store(nullptr, std::memory_order_relaxed);
        const std::string frame = text(packed);
#if SGCL_TEST_ZSTD
        std::string back;
        EXPECT_TRUE(theirs_decompress(frame, dict, back));
        EXPECT_TRUE(back == s);
#else
        auto back = zstd::decompress(bytes(frame), o);
        EXPECT_TRUE(back && text(*back) == s);
#endif
        EXPECT_GT(work.work, 0u);   // every input here reaches the tree
        return work;
    }

    // What the code guarantees of the walks over s at the level
    // (zstd_opt.cpp, DESIGN 865, 877, 1232): a walk takes at most
    // 2^search_log steps and compares at most 16 KB and then one
    // candidate's 1024 bytes more (it stops before a step past 16 KB, and
    // at 1024 bytes of a candidate), and past a candidate equal on those
    // 1024 bytes up to 256 bytes more (the run compared on as far as it
    // leaves the most positions out), one count each eight bytes; a walk a
    // position put into the tree, once in a tree's life: the input's and
    // the dictionary's and, at levels 19 to 22 (btultra2), whose pass to
    // learn from fills a tree that is then made again, once more the
    // dictionary's and those of the first block (128 KB at most). So the
    // work is linear: at most the positions times one walk's most, at
    // every size
    void expect_walks_bounded(const zd::ZstdTreeWork& w, int level, size_t size, size_t dictionary) {
        const zd::ZstdParams p = zd::zstd_params(level, size, 0);
        const uint64_t walk_most = (uint64_t(1) << p.search_log) + (16384 + 1024 + 256) / 8;
        const uint64_t positions = size + dictionary + (p.strategy == zd::ZstdStrategy::btultra2 ? dictionary + std::min<size_t>(size, 128 << 10) : 0);
        EXPECT_LE(w.most, walk_most);
        EXPECT_LE(w.walks, positions);
        EXPECT_LE(w.work, positions * walk_most);
    }
}

TEST(Zstd_Tests, TreeWorkLinearOnRepetitiveInput) {
    const size_t n = 256 << 10;
    for (int kind = 0; kind < 5; ++kind) {
        const std::string small = repetitive(kind, n);
        const std::string large = repetitive(kind, 4 * n);
        for (int level = 13; level <= 22; ++level) {
            for (bool with_dictionary : {false, true}) {
                SCOPED_TRACE("kind " + std::to_string(kind) + " " + tag(level) + (with_dictionary ? " dictionary" : ""));
                // n and 4n held to the same bound a position. Not a ratio of
                // the two: the input's last block, taken by one match, puts
                // nothing into the tree, so the work a byte of a long repeat
                // grows towards its bound with n (a block of noise twice at
                // level 13: 0.06 a byte at 256 KiB, 49 at 1 MiB, 57 at 2 MiB).
                // The walk of DESIGN 865's base past its bound in every row and
                // size: one walk compared up to the end of the repetition, its
                // dearest 8192 to 1.76 M counts against 2224 to 2720 (DESIGN
                // 865, 877, 1232)
                expect_walks_bounded(zstd_tree_work_of(small, level, with_dictionary), level, small.size(), with_dictionary ? small.size() / 3 : 0);
                expect_walks_bounded(zstd_tree_work_of(large, level, with_dictionary), level, large.size(), with_dictionary ? large.size() / 3 : 0);
            }
        }
    }
}

// The input of the timeout (a seed of the harness): every tree level, with
// the dictionary of its first third as the harness made it and without,
// held to the bound of the walks (DESIGN 865, 877, 1232; the walk of DESIGN
// 865's base 9921 to 100898)
TEST(Zstd_Tests, TreeWorkOnTheTimeoutInput) {
    std::ifstream is(std::string(source_root_text()) + "/tests/compress/fuzz/seeds/zstd/regression_tree_period_three", std::ios::binary);
    std::stringstream ss;
    ss << is.rdbuf();
    const std::string input = ss.str();
    ASSERT_GT(input.size(), 200000u);
    const std::string s = input.substr(2);   // the harness's two bytes of options
    for (int level = 13; level <= 22; ++level) {
        for (bool with_dictionary : {false, true}) {
            SCOPED_TRACE(tag(level) + (with_dictionary ? " dictionary" : ""));
            expect_walks_bounded(zstd_tree_work_of(s, level, with_dictionary), level, s.size(), with_dictionary ? s.size() / 3 : 0);
        }
    }
}

// Periods of noise of 4099, 639, 16 KB and 40000 bytes, 1 MiB, at every
// tree level, with the dictionary of its first third and without: a
// candidate equal on 1024 bytes lies a period back, the walk compares the
// run at that distance on, from where the last such compare stopped, and the
// positions after it whose copies agree on all 1024 bytes the tree orders
// by (or, inside a period shorter than what the walk proved, those more
// than 192 bytes before its end) get no node, up to 256 after each: past
// the first period, one walk in 16 positions at most, at every distance
// the window holds, and
// the repeat's bytes compared about once. At most 2 counts a byte of input
// and dictionary. Before DESIGN 1232 the periods of 639 bytes (a tie left
// one position out), 16 KB and 40000 bytes (past the 16 KB a walk compared
// on) put every position into the tree, 917 507 walks a MiB; the walks of
// DESIGN 865 put every position in at each period, 112 counts a byte at
// level 13
TEST(Zstd_Tests, TreeWorkOnALongPeriod) {
    const size_t n = 1 << 20;
    for (size_t p : {4099, 639, 16384, 40000}) {
        const std::string s = p == 4099 ? repetitive(2, n) : period_after_noise(p, 0, n);
        for (int level = 13; level <= 22; ++level) {
            for (bool with_dictionary : {false, true}) {
                SCOPED_TRACE("period " + std::to_string(p) + " " + tag(level) + (with_dictionary ? " dictionary" : ""));
                const size_t dictionary = with_dictionary ? s.size() / 3 : 0;
                const zd::ZstdTreeWork w = zstd_tree_work_of(s, level, with_dictionary);
                expect_walks_bounded(w, level, s.size(), dictionary);
                // the first period is noise, a walk a position, twice where
                // btultra2 learns from the first block first
                const size_t passes = zd::zstd_params(level, s.size(), 0).strategy == zd::ZstdStrategy::btultra2 ? 2 : 1;
                EXPECT_LE(w.walks, (s.size() + dictionary) / 16 + passes * p);
                EXPECT_LE(w.work, 2 * (s.size() + dictionary));
            }
        }
    }
}

#if SGCL_TEST_ZSTD
// Records of a padded field (a fixed-width export, a log, a template): the
// same 900 bytes of text or of noise, a field padded to a width that grows
// with the record's number, a tag. A candidate that agrees on 1024 bytes
// here lies a record or more back, and the positions after it, whose copies
// agree on fewer bytes, are sources later records need: a skip counted
// from the position for such a candidate left them out of the tree, and the
// frames of levels 19 and 22 grew to 4x to 9x those of libzstd (DESIGN 865;
// since DESIGN 1232 a position is left out only where its copy agrees on
// all 1024 bytes, or inside a run).
// Each level's frame no larger than libzstd's at the same level, read back
// by libzstd (measured 2026-10-30: 3.2 to 9.5 % smaller; the levels' own
// order is no property here, libzstd's 19 being 0.4 to 2.2 % above its 13)
TEST(Zstd_Tests, RecordsOfAPaddedFieldAtTheTreeLevels) {
    for (bool noise : {false, true}) {
        std::string head;
        if (noise) {
            std::mt19937 rng(11);
            head.resize(900);
            for (auto& c : head) {
                c = char(rng());
            }
        } else {
            head = prose(900, 9);
        }
        std::string s;
        for (size_t k = 0; s.size() < (1 << 20); ++k) {
            s += head;
            s.append(k % 120, noise ? 'x' : ' ');
            s += char('a' + k % 26);
            s += '\n';
        }
        s.resize(1 << 20);
        for (int level : {13, 16, 19, 22}) {
            SCOPED_TRACE(std::string(noise ? "noise " : "text ") + tag(level));
            const std::string frame = text(zstd::compress(bytes(s), {.level = level, .checksum = false}));
            const std::string theirs = theirs_compress(s, level, false, true);
            EXPECT_LE(frame.size(), theirs.size());
            std::string back;
            EXPECT_TRUE(theirs_decompress(frame, "", back));
            EXPECT_TRUE(back == s);
        }
    }
}

namespace {
    // Stretches of 4 to 40 KB, each a period of its own fresh noise, 640 B
    // to 16 KB long (shared: one noise source, each stretch copying it from
    // a distance of 640 B to 16 KB, 2 to 20 KB long)
    std::string changing_periods(bool shared, size_t n) {
        std::mt19937 rng(5);
        std::string s;
        if (shared) {
            for (size_t i = 0; i < 20000; ++i) {
                s += char(rng());
            }
        }
        while (s.size() < n) {
            const size_t d = 640 + rng() % 15361;
            const size_t length = shared ? 2048 + rng() % 18432 : 4096 + rng() % 36864;
            if (!shared) {
                for (size_t i = 0; i < d; ++i) {
                    s += char(rng());
                }
            }
            for (size_t i = shared ? 0 : d; i < length; ++i) {
                s += s[s.size() - d];
            }
        }
        s.resize(n);
        return s;
    }
}

// A period of incompressible bytes 640 B to 15.8 KB long, after noise and
// changing: the tree compares a candidate equal on 1024 bytes that far back
// on and leaves the positions inside the match out; a search there gets the
// match the compare proved. Without that the lazy parser of levels 13 to 15,
// whose step grows with the literals behind it, stepped over the positions
// that still went in, and the optimal parser of 16 to 22 found no match at
// a block's start: a period of 2048 bytes at level 13 6247 B against
// libzstd's 2159, changing periods +25 %, with a dictionary of the first
// third 3x (DESIGN 877, review F1). Each level's frame no larger than
// libzstd's at the same level, with the same dictionary, by more than 1 %
// and 16 bytes (measured 2026-10-31: at most 60 B, 0.03 %, above it; 332 of
// 340 frames no larger), read back by libzstd. Not held to it: the one
// source at the lazy levels 13 and 15, where libzstd's parser of those
// levels finds more (ours 20969 B and with the dictionary 759 B, libzstd's
// 20696 and 559 at 13, 20597 and 461 at 15), as it did before the compare
// past a tie (5079bd86e: 20984 and 771 B)
TEST(Zstd_Tests, PeriodsOfNoiseAtTheTreeLevels) {
    const size_t n = 1 << 20;
    std::vector<std::pair<std::string, std::string>> inputs;
    for (size_t p : {1024, 2048, 3000, 4096, 6000, 8192, 12000, 15808}) {
        for (size_t k : {0, 7, 100, 1000}) {
            inputs.emplace_back("period " + std::to_string(p) + " after " + std::to_string(k), period_after_noise(p, k, n));
        }
    }
    inputs.emplace_back("changing periods", changing_periods(false, n));
    inputs.emplace_back("one source, changing distances", changing_periods(true, n));
    for (const auto& [name, s] : inputs) {
        for (bool with_dictionary : {false, true}) {
            const std::string dict = with_dictionary ? s.substr(0, s.size() / 3) : std::string();
            zstd::options o {.checksum = false};
            if (with_dictionary) {
                o.dictionary = zstd::dictionary(bytes(dict));
            }
            for (int level : {13, 15, 16, 19, 22}) {
                SCOPED_TRACE(name + (with_dictionary ? ", dictionary, " : ", ") + tag(level));
                o.level = level;
                const std::string frame = text(zstd::compress(bytes(s), o));
                const std::string theirs = theirs_compress(s, level, false, true, dict);
                if (name != "one source, changing distances" || level >= 16) {
                    EXPECT_LE(frame.size(), theirs.size() + theirs.size() / 100 + 16);
                }
                std::string back;
                EXPECT_TRUE(theirs_decompress(frame, dict, back));
                EXPECT_TRUE(back == s);
            }
        }
    }
}
#endif

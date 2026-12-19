//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// brotli: streams both ways at every quality and window, against libbrotli
// (when the build found it) and on their own; streams written by hand from
// RFC 7932 (the empty stream, stored and metadata meta-blocks, the window
// descriptors); the static dictionary's words and transforms through
// libbrotli's streams; damage, every prefix, the limits; the streams in
// pieces, flushed, in a task.
#include <tests/compress/common.h>
#include <tests/compress/period_tables.h>
#include <sgcl/compress/detail/brotli_decode.h>   // brotli_reverse, brotli_reverse32
#include <sgcl/compress/detail/brotli_encode.h>   // brotli_params: the bound of the tree's walks
#include <src/compress/detail/zstd_tree_work.h>     // the tree's work counted (the library's own test hook)

#if SGCL_TEST_BROTLI
#include <brotli/decode.h>
#include <brotli/encode.h>
#endif

using namespace compress_test;

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;
    using brotli = compress::brotli;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    std::string prose(size_t n, unsigned seed = 1) {
        std::mt19937 rng(seed);
        static const char* words[] = {"the ", "window ", "block ", "of ", "brotli ", "and ", "a ", "context\n", "literal ", "distance, ", "Huffman ",
                                      "dictionary "};
        std::string s;
        while (s.size() < n) {
            s += words[rng() % 12];
            if (rng() % 40 == 0 && s.size() > 1000) {
                s += s.substr(rng() % (s.size() - 500), 200 + rng() % 300);
            }
            if (rng() % 300 == 0) {
                s += std::to_string(rng());
            }
        }
        s.resize(n);
        return s;
    }

    // Bits least significant first, as a stream is written
    struct bits {
        std::string out;
        uint64_t acc = 0;
        unsigned n = 0;

        void put(uint64_t v, unsigned k) {
            acc |= v << n;
            n += k;
            while (n >= 8) {
                out += char(uint8_t(acc));
                acc >>= 8;
                n -= 8;
            }
        }

        void align() {
            put(0, (8 - n % 8) % 8);
        }
    };

    compress::errc code_of(const std::string& s, const compress::limits& l = {}) {
        auto r = brotli::decompress(bytes(s), l);
        return r ? compress::errc{} : r.error().code();
    }

    std::string tag(int q) {
        return "quality " + std::to_string(q);
    }
}

// Streams by hand (RFC 7932, 9): the empty stream; a stored meta-block and
// a metadata meta-block before the empty last one; every window descriptor
TEST(Brotli_Tests, StreamsByHand) {
    // WBITS 16 (a 0 bit), ISLAST, ISLASTEMPTY
    auto r = brotli::decompress(bytes(std::string("\x06", 1)));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->size(), 0u);
    // a metadata meta-block of 3 bytes, a stored one of "hello", the end
    bits b;
    b.put(0, 1);        // WBITS 16
    b.put(0, 1);        // ISLAST 0
    b.put(3, 2);        // MNIBBLES 0: metadata
    b.put(0, 1);        // reserved
    b.put(1, 2);        // MSKIPBYTES 1
    b.put(2, 8);        // MSKIPLEN - 1
    b.align();
    b.out += "xyz";
    b.put(0, 1);        // ISLAST 0
    b.put(0, 2);        // MNIBBLES 4
    b.put(4, 16);       // MLEN - 1
    b.put(1, 1);        // ISUNCOMPRESSED
    b.align();
    b.out += "hello";
    b.put(1, 1);        // ISLAST
    b.put(1, 1);        // ISLASTEMPTY
    b.align();
    r = brotli::decompress(bytes(b.out));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hello");
    brotli::reader rd(dribble{b.out, 1});
    auto all = rd.read_all();
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(text(*all), "hello");
    // every window: 16, 18..24 (1 and three bits), 10..15 and 17 (1, 000 and three bits)
    for (unsigned wbits : {10u, 11u, 12u, 13u, 14u, 15u, 16u, 17u, 18u, 19u, 20u, 21u, 22u, 23u, 24u}) {
        bits e;
        if (wbits == 16) {
            e.put(0, 1);
        } else if (wbits >= 18) {
            e.put(1, 1);
            e.put(wbits - 17, 3);
        } else {
            e.put(1, 1);
            e.put(0, 3);
            e.put(wbits == 17 ? 0 : wbits - 8, 3);
        }
        e.put(3, 2);   // ISLAST, ISLASTEMPTY
        e.align();
        EXPECT_TRUE(brotli::decompress(bytes(e.out))) << wbits;
    }
    // the large-window escape (1, 000, 001) is not RFC 7932
    bits large;
    large.put(1, 1);
    large.put(0, 3);
    large.put(1, 3);
    large.put(3, 2);
    large.align();
    EXPECT_EQ(code_of(large.out), compress::errc::invalid_header);
    // ours of nothing reads back as nothing
    EXPECT_EQ(brotli::decompress(brotli::compress(bytes(std::string())))->size(), 0u);
}

// Every quality, the windows at their ends, both ways through ourselves
TEST(Brotli_Tests, EveryQualityAndWindowRoundTrips) {
    auto corp = corpus();
    corp.push_back({"prose", prose(400000)});
    corp.push_back({"runs", std::string(300000, 'a') + std::string(1000, 'b') + std::string(200000, 'a')});
    corp.push_back({"tiny", "abcabcabcabcabca"});
    for (auto& [name, plain] : corp) {
        for (int q = 0; q <= 11; ++q) {
            if (q >= 10 && plain.size() > 150000) {
                continue;
            }
            for (uint8_t w : {uint8_t(10), uint8_t(16), uint8_t(24)}) {
                SCOPED_TRACE(name + " " + tag(q) + " window_log " + std::to_string(w));
                auto c = brotli::compress(bytes(plain), {.level = q, .window_log = w});
                auto d = brotli::decompress(c);
                ASSERT_TRUE(d) << d.error().message();
                ASSERT_EQ(text(*d), plain);
            }
        }
    }
}

// The qualities order the sizes, on text
TEST(Brotli_Tests, QualitiesTradeSpeedForSize) {
    const std::string plain = prose(1 << 20, 3);
    auto size = [&](int q) { return brotli::compress(bytes(plain), {.level = q}).size(); };
    const size_t one = size(1), three = size(3), five = size(5), nine = size(9), eleven = size(11);
    EXPECT_GT(one, three);
    EXPECT_GT(three, five);
    EXPECT_GT(five, nine);
    EXPECT_GE(nine, eleven);
    EXPECT_LT(one, plain.size() / 2);
}

// Records of one shape (a JSON array of 64 KB whose items differ in a few
// digits): qualities 4 and 5 not past 3, as when quality 4's greedy parse
// lost the last distance to a longer match farther back. Five against four
// is not ordered here: the lazy parse of 5 takes a match of no literals
// whose distance then changes with every record (3160 bytes), where the
// greedy one of 4 keeps a repeat with a literal (3113)
TEST(Brotli_Tests, QualitiesInOrderOnRecords) {
    std::string json = "[";
    for (size_t i = 0; json.size() < 65536; ++i) {
        json += "{\"id\":" + std::to_string(i) + ",\"name\":\"item " + std::to_string(i) + "\",\"ok\":true},";
    }
    json.resize(65536);
    auto size = [&](int q) { return brotli::compress(bytes(json), {.level = q}).size(); };
    const size_t three = size(3), four = size(4), five = size(5);
    EXPECT_LE(four, three);
    EXPECT_LE(five, three);
    auto back = brotli::decompress(brotli::compress(bytes(json), {.level = 4}));
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(text(*back), json);
}

#if SGCL_TEST_BROTLI
namespace {
    std::string theirs_compress(const std::string& plain, int q, int lgwin) {
        std::string out(BrotliEncoderMaxCompressedSize(plain.size()) + 64, 0);
        size_t n = out.size();
        BrotliEncoderCompress(q, lgwin, BROTLI_MODE_GENERIC, plain.size(), reinterpret_cast<const uint8_t*>(plain.data()), &n,
                              reinterpret_cast<uint8_t*>(out.data()));
        out.resize(n);
        return out;
    }

    bool theirs_decompress(const std::string& c, std::string& out) {
        BrotliDecoderState* s = BrotliDecoderCreateInstance(nullptr, nullptr, nullptr);
        out.clear();
        std::string buf(1 << 16, 0);
        const uint8_t* in = reinterpret_cast<const uint8_t*>(c.data());
        size_t in_left = c.size();
        BrotliDecoderResult r;
        do {
            uint8_t* o = reinterpret_cast<uint8_t*>(buf.data());
            size_t o_left = buf.size();
            r = BrotliDecoderDecompressStream(s, &in_left, &in, &o_left, &o, nullptr);
            out.append(buf.data(), buf.size() - o_left);
        } while (r == BROTLI_DECODER_RESULT_NEEDS_MORE_OUTPUT);
        BrotliDecoderDestroyInstance(s);
        return r == BROTLI_DECODER_RESULT_SUCCESS && in_left == 0;
    }
}

// Ours read by libbrotli and libbrotli's by ours: every quality, several
// windows, in memory and through the reader in pieces
TEST(Brotli_Tests, BothWaysWithLibbrotli) {
    auto corp = corpus();
    corp.push_back({"prose", prose(1 << 20, 4)});
    for (auto& [name, plain] : corp) {
        for (int q : {0, 1, 2, 4, 5, 7, 9, 10, 11}) {
            if (q >= 10 && plain.size() > 200000) {
                continue;
            }
            for (int w : {10, 16, 22}) {
                SCOPED_TRACE(name + " " + tag(q) + " lgwin " + std::to_string(w));
                auto ours = text(brotli::compress(bytes(plain), {.level = q, .window_log = uint8_t(w)}));
                std::string back;
                EXPECT_TRUE(theirs_decompress(ours, back));
                EXPECT_EQ(back, plain);
                auto theirs = theirs_compress(plain, q, w);
                auto d = brotli::decompress(bytes(theirs));
                ASSERT_TRUE(d) << d.error().message();
                EXPECT_EQ(text(*d), plain);
                brotli::reader r(dribble{theirs, 4099});
                auto all = r.read_all();
                ASSERT_TRUE(all) << all.error().message();
                EXPECT_EQ(text(*all), plain);
            }
        }
    }
}

// libbrotli's streams of English, which use the static dictionary's words
// and their transforms (upper case, cut, with spaces and punctuation), read
// back; a text made of the dictionary's own words
TEST(Brotli_Tests, TheDictionaryThroughLibbrotli) {
    std::string english;
    std::mt19937 rng(21);
    static const char* words[] = {"Information", "the ", "Government", "international ", "however,", "available.", "COMMUNITY ", "management ",
                                  "experience ", "Development", "the following ", "University ", "<div class=\"", "\" />", "http://"};
    while (english.size() < 200000) {
        english += words[rng() % 15];
        if (rng() % 7 == 0) {
            english += ". ";
        }
    }
    for (int q : {2, 5, 9, 11}) {
        SCOPED_TRACE(tag(q));
        auto theirs = theirs_compress(q >= 10 ? english.substr(0, 50000) : english, q, 22);
        auto d = brotli::decompress(bytes(theirs));
        ASSERT_TRUE(d) << d.error().message();
        EXPECT_EQ(text(*d), q >= 10 ? english.substr(0, 50000) : english);
    }
}

// Our sizes beside libbrotli's at the same quality, on the first 1 MiB of
// the fixed pages sample (tests/compress/data/pages.txt, DESIGN 1527): 2..9
// within 4 %; 1 within 8 %, 10 and 11 within 6 %, their known gaps
// (libbrotli's own fast compressors, its optimal parser with block
// splitting). Measured, ours against theirs: q1 1.0211, q2 0.9996, q3
// 0.9457, q4 0.9760, q5 0.9958, q7 0.9933, q9 0.9962, q10 1.0095, q11 1.0318
TEST(Brotli_Tests, SizesBesideLibbrotli) {
    const std::string sample = pages_sample();
    ASSERT_EQ(sample.size(), PagesSampleSize) << pages_sample_path();
    const std::string plain = sample.substr(0, 1 << 20);
    for (int q : {1, 2, 3, 4, 5, 7, 9, 10, 11}) {
        const size_t ours = brotli::compress(bytes(plain), {.level = q}).size();
        const size_t theirs = theirs_compress(plain, q, 22).size();
        const size_t slack = q <= 1 ? theirs * 8 / 100 : q >= 10 ? theirs * 6 / 100 : theirs * 4 / 100;
        std::printf("brotli q%d: ours %zu theirs %zu ratio %.4f\n", q, ours, theirs, double(ours) / double(theirs));
        EXPECT_LE(ours, theirs + slack) << q;
    }
}
#endif

// Noise next to text at every quality, in memory and through the writer,
// read by ours and by libbrotli (RULES pitfall 13). A meta-block that
// compresses with near-uniform literals has a literal code whose lengths
// are all 8, written by the repeat code 16 alone: a code-length code of
// one symbol, whose 18 lengths must all be written (RFC 7932, 3.5: the
// reader stops only when the code space fills, which one symbol never
// does). The encoder wrote them only up to the last that was not zero, and
// both decoders read the bits after as lengths: "a meta-block header that
// is not valid", libbrotli's corrupt input
TEST(Brotli_Tests, NoiseNextToTextAtEveryQuality) {
    for (auto& [name, plain] : mixed_inputs()) {
        for (int q = 0; q <= 11; ++q) {
            SCOPED_TRACE(name + " " + tag(q));
            const std::string one_shot = text(brotli::compress(bytes(plain), {.level = q}));
            const std::string streamed = written_in_pieces<brotli::writer>(plain, brotli::options{.level = q});
            ASSERT_FALSE(streamed.empty());
            for (const std::string* c : {&one_shot, &streamed}) {
                auto back = brotli::decompress(bytes(*c));
                ASSERT_TRUE(back) << back.error().message();
                EXPECT_EQ(text(*back), plain);
#if SGCL_TEST_BROTLI
                std::string theirs;
                EXPECT_TRUE(theirs_decompress(*c, theirs));
                EXPECT_EQ(theirs, plain);
#endif
            }
        }
    }
}

// Noise stored again is one copy at qualities 0 to 2 (the zstd finders of
// levels 1 and 2): the stride after a miss grows with the probes since the
// last copy. When it grew with the bytes, the copy went raw (200 000 bytes
// twice: 400008 bytes, against 200037 before the package). The bound: the
// noise once, a few bytes of commands and headers (2 %)
TEST(Brotli_Tests, RepeatedNoiseIsFound) {
    std::mt19937 rng(11);
    std::string block(200000, '\0');
    for (auto& c : block) {
        c = char(rng());
    }
    const std::string twice = block + block;
    for (int q = 0; q <= 2; ++q) {
        const std::string c = text(brotli::compress(bytes(twice), {.level = q}));
        auto back = brotli::decompress(bytes(c));
        ASSERT_TRUE(back) << q << ": " << back.error().message();
        EXPECT_TRUE(text(*back) == twice) << q;
#if SGCL_TEST_BROTLI
        std::string theirs;
        EXPECT_TRUE(theirs_decompress(c, theirs)) << q;
        EXPECT_TRUE(theirs == twice) << q;
#endif
        EXPECT_LE(c.size(), block.size() * 102 / 100) << q;
    }
}

// Qualities 10 and 11 parse with zstd's optimal parser (levels 16 and 22),
// whose prices wrapped below 0 and wrote a match longer than its bytes
// (DESIGN 1497). The cause is held by the parser's assertions in builds with
// assertions; this is the end-to-end check over the tables of
// tests/compress/period_tables.h, the inputs of zstd's
// TheOptimalLevelsWriteOnlyMatchesTheBytesHold (wrong zstd frames only with
// the matcher of package 1345's first round): a brotli stream has no
// checksum, so each is read back and compared byte for byte
TEST(Brotli_Tests, TheOptimalQualitiesWriteOnlyMatchesTheBytesHold) {
    for (uint64_t seed : {711u, 238u, 560u}) {
        const std::string plain = PeriodTables(seed).make();
        for (int q : {10, 11}) {
            for (uint8_t window_log : {uint8_t(10), uint8_t(11), uint8_t(13), uint8_t(22)}) {
                SCOPED_TRACE("seed " + std::to_string(seed) + ", " + tag(q) + ", window_log " + std::to_string(window_log));
                const std::string packed = text(brotli::compress(bytes(plain), {.level = q, .window_log = window_log}));
                auto back = brotli::decompress(bytes(packed));
                ASSERT_TRUE(back) << back.error().message();
                EXPECT_TRUE(text(*back) == plain);
#if SGCL_TEST_BROTLI
                std::string theirs;
                EXPECT_TRUE(theirs_decompress(packed, theirs));
                EXPECT_TRUE(theirs == plain);
#endif
            }
        }
    }
}

// The window measured from each position (DESIGN 1345), as zstd's: a parse
// no longer than the window reached, measured from its end, nothing before
// it, and every quality coded each piece as the stream's start (a 600-byte
// period of noise under a window of 2^10 - 16 bytes, a 65 000-byte one under
// 2^17 - 16). The bound: the period once as literals, for each piece of the
// parse (the window or 128 KiB) a meta-block's header, its prefix codes and
// a command or two (128 bytes), and the stream's header (64)
TEST(Brotli_Tests, TheHistoryCrossesMetaBlocksUnderASmallWindow) {
    struct Case {
        uint8_t window_log;
        size_t period;
    };
    for (const Case c : {Case{17, 65000}, Case{10, 600}}) {
        std::mt19937 rng(c.window_log);
        std::string unit(c.period, '\0');
        for (auto& b : unit) {
            b = char(rng());
        }
        std::string plain;
        while (plain.size() < (size_t(1) << 20)) {
            plain += unit;
        }
        plain.resize(size_t(1) << 20);
        const size_t piece = std::min((size_t(1) << c.window_log) - 16, size_t(128) << 10);
        const size_t bound = c.period + 128 * (plain.size() / piece + 1) + 64;
        for (int q = 0; q <= 11; ++q) {
            SCOPED_TRACE(tag(q) + ", window_log " + std::to_string(c.window_log));
            const std::string packed = text(brotli::compress(bytes(plain), {.level = q, .window_log = c.window_log}));
            auto back = brotli::decompress(bytes(packed));
            ASSERT_TRUE(back) << back.error().message();
            EXPECT_TRUE(text(*back) == plain);
#if SGCL_TEST_BROTLI
            std::string theirs;
            EXPECT_TRUE(theirs_decompress(packed, theirs));
            EXPECT_TRUE(theirs == plain);
#endif
            EXPECT_LE(packed.size(), bound);
        }
    }
}

// Damage: trailing bytes, padding that is not zero, a cut stream; every
// prefix ends early, cleanly, in memory and through the reader
TEST(Brotli_Tests, DamageIsFound) {
    const std::string plain = prose(300000, 5);
    const std::string c = text(brotli::compress(bytes(plain), {.level = 5}));
    EXPECT_EQ(code_of(c + "x"), compress::errc::corrupt);
    // the empty stream with a padding bit set: 0x06 | 0x80
    EXPECT_EQ(code_of(std::string("\x86", 1)), compress::errc::corrupt);
    // every prefix fails as an early end, never anything else
    for (size_t n = 0; n < c.size(); n += (n < 100 ? 1 : 997)) {
        EXPECT_EQ(code_of(c.substr(0, n)), compress::errc::unexpected_end) << n;
        brotli::reader rd(dribble{c.substr(0, n), 4096});
        auto all = rd.read_all();
        ASSERT_FALSE(all) << n;
        ASSERT_TRUE(rd.last_error());
        EXPECT_EQ(rd.last_error()->code(), compress::errc::unexpected_end) << n;
    }
    // bits flipped: a failure or some output, never a crash
    std::mt19937 rng(11);
    for (int i = 0; i < 300; ++i) {
        std::string bad = c;
        const size_t at = rng() % bad.size();
        bad[at] = char(bad[at] ^ (1 << (rng() % 8)));
        (void)brotli::decompress(bytes(bad));
    }
}

// The limits: the size, and the memory a stream's window asks for
TEST(Brotli_Tests, TheLimits) {
    const std::string plain = prose(600000, 6);
    auto c = brotli::compress(bytes(plain), {.level = 5, .window_log = 24});
    EXPECT_EQ(brotli::decompress(c, compress::limits{.max_size = plain.size() - 1}).error().code(), compress::errc::too_large);
    EXPECT_TRUE(brotli::decompress(c, compress::limits{.max_size = plain.size()}));
    // compress() makes the window no larger than the data needs, and so
    // does a writer whose data ends within the options' window; one that
    // flushes before it (or whose data passes it) names the options' window
    io::buffer sink;
    brotli::writer w(sink, {.level = 2, .window_log = 24});
    ASSERT_TRUE(w.write(bytes(plain)));
    ASSERT_TRUE(w.flush());
    ASSERT_TRUE(w.close());
    auto r = brotli::decompress(bytes(contents(sink)), compress::limits{.max_memory = 1 << 20});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::too_large);
    brotli::reader rd(dribble{contents(sink), 1000}, compress::limits{.max_memory = 1 << 20});
    EXPECT_FALSE(rd.read_all());
    EXPECT_EQ(rd.last_error()->code(), compress::errc::too_large);
    EXPECT_EQ(text(*brotli::decompress(bytes(contents(sink)))), plain);
}

// The level's range and the options' checks
TEST(Brotli_Tests, OptionsAtTheirEnds) {
    for (int v : {0, 1, 5, 11}) {
        EXPECT_EQ(brotli::level(v).value(), v);
    }
    for (int v : {-1, 12, INT_MIN, INT_MAX}) {
        EXPECT_THROW(brotli::level{v}, std::invalid_argument);
    }
    EXPECT_EQ(brotli::level().value(), brotli::level::standard);
    EXPECT_EQ(brotli::level(brotli::level::fastest).value(), 0);
    for (uint8_t w : {uint8_t(9), uint8_t(25), uint8_t(255)}) {
        EXPECT_THROW(brotli::compress(bytes(std::string("x")), {.window_log = w}), std::invalid_argument);
        io::buffer out;
        brotli::writer wr(out, {.window_log = w});
        auto r = wr.write(std::string("x"));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), make_error_code(compress::errc::invalid_argument));
        EXPECT_EQ(out.size(), 0u);
    }
    for (uint8_t w : {uint8_t(10), uint8_t(24)}) {
        auto c = brotli::compress(bytes(prose(5000)), {.level = 4, .window_log = w});
        EXPECT_EQ(text(*brotli::decompress(c)), prose(5000));
    }
    EXPECT_EQ(text(*brotli::decompress(brotli::compress("hello, hello, hello", {.level = 5}))), "hello, hello, hello");
    EXPECT_EQ(text(*brotli::decompress(brotli::compress(sgcl::string("twice twice")))), "twice twice");
}

// The writer in pieces of every size, flushed now and then: each flush
// makes everything so far decodable
TEST(Brotli_Tests, StreamsInPieces) {
    const std::string plain = prose(700000, 7);
    for (int q : {0, 2, 5, 9}) {
        SCOPED_TRACE(tag(q));
        io::buffer sink;
        brotli::writer w(sink, {.level = q, .window_log = 20});
        std::mt19937 rng(unsigned(q + 100));
        size_t at = 0;
        while (at < plain.size()) {
            size_t k = std::min<size_t>(rng() % 150000, plain.size() - at);
            ASSERT_TRUE(w.write(bytes(plain.substr(at, k))));
            at += k;
            if (rng() % 4 == 0) {
                ASSERT_TRUE(w.flush());
                brotli::reader partial(dribble{contents(sink), 5000});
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
        brotli::reader r(dribble{contents(sink), 777});
        auto all = r.read_all();
        ASSERT_TRUE(all) << all.error().message();
        EXPECT_EQ(text(*all), plain);
        EXPECT_EQ(text(*brotli::decompress(bytes(contents(sink)))), plain);
    }
}

#if SGCL_TEST_BROTLI
namespace {
    // What a reader reads from the stream, given its input `in` bytes and
    // reading `out` bytes at a time
    std::string read_in_steps(const std::string& stream, size_t in, size_t out) {
        brotli::reader r(dribble{stream, in});
        std::vector<byte> b(out);
        std::string got;
        for (;;) {
            auto n = r.read(sgcl::span<byte>(b.data(), b.size()));
            if (!n) {
                ADD_FAILURE() << n.error().message();
                return got;
            }
            if (*n == 0) {
                return got;
            }
            got.append(reinterpret_cast<const char*>(b.data()), *n);
        }
    }
}

// The reader's window starts at 16 KiB and doubles with the output up to
// the stream's window and a portion, then slides (DESIGN 560): libbrotli's
// streams of the lengths around each doubling (16 KiB - 1 to 512 KiB + 1),
// each ending with a copy of its start (a distance across every growth
// where the window reaches that far), with windows of 1 KiB (sliding
// early), 64 KiB and 4 MiB; read with the input and the output 1 byte, 4 KB
// and 1 MB at a time (1 byte only up to 64 KiB + 1: a call a byte)
TEST(Brotli_Tests, TheReadersWindowGrowsWithTheOutput) {
    for (size_t step = size_t(16) << 10; step <= size_t(512) << 10; step *= 2) {
        for (size_t n : {step - 1, step, step + 1}) {
            std::string plain = prose(n - n / 8, unsigned(n));
            plain += plain.substr(0, n - plain.size());
            ASSERT_EQ(plain.size(), n);
            for (auto [q, w] : {std::pair{5, 22}, std::pair{9, 16}, std::pair{1, 10}}) {
                const auto stream = theirs_compress(plain, q, w);
                SCOPED_TRACE(std::to_string(n) + " " + tag(q) + " lgwin " + std::to_string(w));
                for (auto [in, out] : {std::pair<size_t, size_t>{1, 1 << 20}, {1 << 20, 1}, {4096, 4096}, {1 << 20, 1 << 20}}) {
                    if ((in == 1 || out == 1) && n > (size_t(64) << 10) + 1) {
                        continue;
                    }
                    EXPECT_EQ(read_in_steps(stream, in, out), plain) << in << " in, " << out << " out";
                }
            }
        }
    }
}
#endif

TEST(Brotli_Tests, TheAsyncForms) {
    const std::string plain = prose(500000, 8);
    auto task = sgcl::async::spawn([](std::string t) -> sgcl::async::task<std::string> {
        io::buffer sink;
        brotli::writer w(sink, {.level = 5});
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
        brotli::reader r(dribble{contents(sink), 1000});
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("read failed");
    }(plain));
    EXPECT_EQ(task.wait(), plain);
    sgcl::async::scheduler::stop();
}

// The code tables' bit reverse without the compiler's builtin (GCC has
// none, DESIGN 740): the five-operation reverse against a bit loop and,
// where the compiler has it, against __builtin_bitreverse32, at the ends
// and on a hundred random words; the low-bit form over every code of every
// length a brotli code has; and the streams of the corpus read back with
// the same bytes, ours and (when the build found it) libbrotli's
TEST(Brotli_Tests, TheReverseWithoutTheBuiltin) {
    using sgcl::compress::detail::brotli_reverse;
    using sgcl::compress::detail::brotli_reverse32;
    static_assert(brotli_reverse32(0) == 0);
    static_assert(brotli_reverse32(1) == 0x80000000u);
    static_assert(brotli_reverse32(0x80000000u) == 1);
    static_assert(brotli_reverse32(0xFFFFFFFFu) == 0xFFFFFFFFu);
    static_assert(brotli_reverse32(0x12345678u) == 0x1E6A2C48u);   // by hand: 0001 0010 0011 0100 0101 0110 0111 1000 read backwards
    const auto by_bits = [](unsigned v) {
        unsigned r = 0;
        for (int i = 0; i < 32; ++i) {
            r = (r << 1) | (v & 1);
            v >>= 1;
        }
        return r;
    };
    std::vector<unsigned> words = {0, 1, 0x80000000u, 0xFFFFFFFFu, 0x12345678u, 0x0000FFFFu, 0xFFFF0000u, 0xAAAAAAAAu, 0x55555555u, 0x00FF00FFu};
    std::mt19937 rng(740);
    for (int i = 0; i < 100; ++i) {
        words.push_back(unsigned(rng()));
    }
    for (unsigned v : words) {
        EXPECT_EQ(brotli_reverse32(v), by_bits(v)) << v;
#if defined(SGCL_COMPRESS_BITREVERSE)
        EXPECT_EQ(brotli_reverse32(v), unsigned(__builtin_bitreverse32(v))) << v;
#endif
    }
    // every code of every length (1..15): the form the tables are built
    // with against the own reverse (the builtin's under clang, itself under GCC)
    for (unsigned bits = 1; bits <= 15; ++bits) {
        for (unsigned code = 0; code < (1u << bits); ++code) {
            ASSERT_EQ(brotli_reverse(code, bits), by_bits(code) >> (32 - bits)) << bits << ' ' << code;
            ASSERT_EQ(brotli_reverse(code, bits), brotli_reverse32(code) >> (32 - bits)) << bits << ' ' << code;
        }
    }
    for (auto& [name, plain] : corpus()) {
        SCOPED_TRACE(name);
        auto ours = brotli::decompress(brotli::compress(bytes(plain), {.level = 5}));
        ASSERT_TRUE(ours) << ours.error().message();
        EXPECT_EQ(text(*ours), plain);
#if SGCL_TEST_BROTLI
        auto theirs = brotli::decompress(bytes(theirs_compress(plain, 5, 22)));
        ASSERT_TRUE(theirs) << theirs.error().message();
        EXPECT_EQ(text(*theirs), plain);
#endif
    }
}

// fix-zstd-tree (DESIGN 865): qualities 10 and 11 parse with zstd's levels
// 16 and 22, over the same binary tree, whose walk compared every candidate
// to the end of a repetition. The tree's walks (zstd_tree_work) on n and on
// 4n of repetitive input held to what the code guarantees, the stream read
// back (by libbrotli where the tests link it)
namespace {
    namespace zd = sgcl::compress::detail;

    // n bytes: a period of three ("abc"), a block of noise twice, text
    // with a period-3 run of half of it
    std::string brotli_repetitive(int kind, size_t n) {
        std::string s(n, '\0');
        std::mt19937 rng(7);
        for (size_t i = 0; i < n; ++i) {
            s[i] = "abc"[i % 3];
        }
        if (kind == 1) {
            for (size_t i = 0; i < n / 2; ++i) {
                s[i] = char(rng());
            }
            for (size_t i = n / 2; i < n; ++i) {
                s[i] = s[i - n / 2];
            }
        } else if (kind == 2) {
            const std::string p = prose(n / 2, 3);
            std::copy(p.begin(), p.end(), s.begin());
        }
        return s;
    }

    // As zstd's (expect_walks_bounded, zstd.cpp): a walk at most
    // 2^search_log steps and 16 KB and 1024 bytes compared, and 256 bytes
    // more past a candidate equal on 1024 bytes, one count each eight; a walk a
    // position, and once more those of the first chunk (128 KB at most) at
    // quality 11 (zstd's btultra2 learns from it first)
    void brotli_walks_bounded(const std::string& s, int quality) {
        zd::ZstdTreeWork work;
        zd::zstd_tree_work.store(&work, std::memory_order_relaxed);
        auto packed = brotli::compress(bytes(s), {.level = quality});
        zd::zstd_tree_work.store(nullptr, std::memory_order_relaxed);
#if SGCL_TEST_BROTLI
        std::string back;
        EXPECT_TRUE(theirs_decompress(text(packed), back));
        EXPECT_TRUE(back == s);
#else
        auto back = brotli::decompress(bytes(text(packed)));
        EXPECT_TRUE(back && text(*back) == s);
#endif
        EXPECT_GT(work.work, 0u);
        const zd::ZstdParams p = zd::brotli_params(quality, s.size(), 0);
        const uint64_t walk_most = (uint64_t(1) << p.search_log) + (16384 + 1024 + 256) / 8;
        const uint64_t positions = s.size() + (p.strategy == zd::ZstdStrategy::btultra2 ? std::min<size_t>(s.size(), 128 << 10) : 0);
        EXPECT_LE(work.most, walk_most);
        EXPECT_LE(work.walks, positions);
        EXPECT_LE(work.work, positions * walk_most);
    }
}

TEST(Brotli_Tests, TreeWorkLinearOnRepetitiveInput) {
    const size_t n = 256 << 10;
    for (int kind = 0; kind < 3; ++kind) {
        const std::string small = brotli_repetitive(kind, n);
        const std::string large = brotli_repetitive(kind, 4 * n);
        for (int quality : {10, 11}) {
            SCOPED_TRACE("kind " + std::to_string(kind) + " " + tag(quality));
            // n and 4n to the same bound a position (Zstd_Tests.
            // TreeWorkLinearOnRepetitiveInput says why not a ratio); the old
            // walk past it in every row and size, its dearest 16383 to 32770
            // counts against 2224 and 2720 (DESIGN 865, 877, 1232)
            brotli_walks_bounded(small, quality);
            brotli_walks_bounded(large, quality);
        }
    }
}

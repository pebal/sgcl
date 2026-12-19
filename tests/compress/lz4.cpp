//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// LZ4: frames and raw blocks both ways, at every level and with every frame
// option, against liblz4 (when the build found it) and on their own; the
// frames written by hand from the specification (the empty frame, stored
// blocks, skippable and legacy frames); every kind of damage the format can
// show; the limits; the streams in pieces, in a task, with a dictionary.
#include <tests/compress/common.h>
#include <sgcl/compress/detail/lz4_block.h>
#include <src/compress/detail/lz4_block_hc.h>   // Lz4HcCounted: the searches counted, instantiated here (the library has no counted copy)
#include <tests/source_root.h>

#if SGCL_TEST_LZ4
#include <lz4.h>
#include <lz4frame.h>
#include <lz4hc.h>
#endif

using namespace compress_test;

namespace {
    using sgcl::byte;
    namespace io = sgcl::io;
    using lz4 = compress::lz4;

    std::string contents(const io::buffer& b) {
        auto d = b.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // Text with repeats at every distance up to the window and past it
    std::string prose(size_t n, unsigned seed = 1) {
        std::mt19937 rng(seed);
        static const char* words[] = {"the ", "frame ", "block ", "of ", "LZ4 ", "and ", "a ", "match\n", "literal ", "offset, "};
        std::string s;
        while (s.size() < n) {
            s += words[rng() % 10];
            if (rng() % 50 == 0 && s.size() > 1000) {
                s += s.substr(rng() % (s.size() - 500), 300);   // a long repeat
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

    // A frame header written by hand: FLG, BD and the fields, its checksum
    std::string header(uint8_t flg, uint8_t bd, const std::string& fields = "") {
        std::string h;
        le32(h, 0x184D2204);
        std::string d;
        d += char(flg);
        d += char(bd);
        d += fields;
        h += d;
        h += char(uint8_t(sgcl::hash::xxh32::of(bytes(d)) >> 8));
        return h;
    }

    // The block format for a run of literals alone: the token, the length
    std::string literals_block(const std::string& s) {
        std::string b;
        size_t n = s.size();
        b += char(uint8_t(std::min<size_t>(n, 15) << 4));
        if (n >= 15) {
            n -= 15;
            while (n >= 255) {
                b += char(255);
                n -= 255;
            }
            b += char(uint8_t(n));
        }
        return b + s;
    }

    std::string all_levels_tag(int level) {
        return "level " + std::to_string(level);
    }
}

// The empty frame as the specification lays it out, byte for byte: the
// magic, FLG 0x64 (version 01, independent, content checksum), BD 0x40
// (64 KB), the header's checksum, the end mark, XXH32 of nothing
TEST(Lz4_Tests, TheEmptyFrameByHand) {
    const std::string frame("\x04\x22\x4d\x18\x64\x40\xa7\x00\x00\x00\x00\x05\x5d\xcc\x02", 15);
    auto r = lz4::decompress(bytes(frame));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->size(), 0u);
    auto ours = lz4::compress(bytes(std::string()), {.block_size = lz4::block_size::kb64});
    // ours carries the content size (0): FLG 0x6C and 8 more bytes
    EXPECT_EQ(uint8_t(ours[4]), 0x6Cu);
    EXPECT_EQ(ours.size(), 15u + 8u);
    EXPECT_EQ(lz4::decompress(ours)->size(), 0u);
}

// Frames made by hand from the specification: a stored block, a block of
// literals, a match reaching back into the block before (linked), the
// block checksum, the content size, a skippable frame between two frames
TEST(Lz4_Tests, FramesByHand) {
    // a stored block in an independent frame with a block checksum
    std::string f = header(0x40 | 0x20 | 0x10, 0x40);
    le32(f, 5 | 0x80000000u);
    f += "hello";
    le32(f, sgcl::hash::xxh32::of("hello"));
    le32(f, 0);
    auto r = lz4::decompress(bytes(f));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hello");
    // linked: the second block's match copies the first block's bytes
    std::string g = header(0x40 | 0x08, 0x40, std::string("\x0a\0\0\0\0\0\0\0", 8));
    std::string b1 = literals_block("abcde");
    le32(g, uint32_t(b1.size()));
    g += b1;
    std::string b2;
    b2 += char(0x01);   // no literals, a match of 5
    b2 += "\x05";
    b2 += '\0';
    b2 += char(0x00);   // the last sequence: no literals
    le32(g, uint32_t(b2.size()));
    g += b2;
    le32(g, 0);
    r = lz4::decompress(bytes(g));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "abcdeabcde");
    // the same blocks in an independent frame: the match reaches before its block
    std::string h = header(0x40 | 0x20, 0x40);
    le32(h, uint32_t(b1.size()));
    h += b1;
    le32(h, uint32_t(b2.size()));
    h += b2;
    le32(h, 0);
    r = lz4::decompress(bytes(h));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::corrupt);
    // a skippable frame between two frames, and one at the end
    std::string skip;
    le32(skip, 0x184D2A5F);
    le32(skip, 3);
    skip += "xyz";
    r = lz4::decompress(bytes(f + skip + f + skip));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), "hellohello");
    // a skippable frame alone is no data, and that is fine
    r = lz4::decompress(bytes(skip));
    ASSERT_TRUE(r);
    EXPECT_EQ(r->size(), 0u);
}

// The legacy frame (lz4 -l): blocks of 8 MB with their compressed size
// alone, until the input ends or another frame begins
TEST(Lz4_Tests, LegacyFrames) {
    const std::string plain = prose(100000);
    auto block = lz4::compress_block(bytes(plain));
    std::string legacy;
    le32(legacy, 0x184C2102);
    le32(legacy, uint32_t(block.size()));
    legacy += text(block);
    auto r = lz4::decompress(bytes(legacy));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), plain);
    // followed by a frame, and read by the stream in pieces
    std::string both = legacy + text(lz4::compress(bytes(std::string("tail"))));
    r = lz4::decompress(bytes(both));
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(text(*r), plain + "tail");
    lz4::reader rd(dribble{both, 333});
    auto all = rd.read_all();
    ASSERT_TRUE(all) << all.error().message();
    EXPECT_EQ(text(*all), plain + "tail");
    // a legacy block's size past the bound of 8 MB
    std::string bad;
    le32(bad, 0x184C2102);
    le32(bad, 0x7FFFFFFF);
    EXPECT_EQ(lz4::decompress(bytes(bad)).error().code(), compress::errc::corrupt);
}

// Every level and every frame option, both ways through ourselves, over
// the corpus (text, random bytes that go stored, runs, the lengths about
// the window and the block)
TEST(Lz4_Tests, EveryLevelAndOptionRoundTrips) {
    auto corp = corpus();
    corp.push_back({"prose", prose(300000)});
    corp.push_back({"twelve", "abcdefghijkl"});
    corp.push_back({"thirteen", "abcabcabcabca"});
    for (auto& [name, plain] : corp) {
        for (int level : {1, 2, 3, 6, 9, 10, 11, 12, -1, -7, -65537}) {
            if (level >= 10 && plain.size() > 100000) {
                continue;   // the slowest levels over the smaller inputs
            }
            for (auto bs : {lz4::block_size::kb64, lz4::block_size::mb4}) {
                for (bool linked : {false, true}) {
                    SCOPED_TRACE(name + " " + all_levels_tag(level) + (linked ? " linked" : ""));
                    lz4::options o {.level = level, .block_size = bs, .linked_blocks = linked, .block_checksum = linked};
                    auto c = lz4::compress(bytes(plain), o);
                    auto d = lz4::decompress(c);
                    ASSERT_TRUE(d) << d.error().message();
                    ASSERT_EQ(text(*d), plain);
                }
            }
            auto raw = lz4::compress_block(bytes(plain), {.level = level});
            auto back = lz4::decompress_block(raw, plain.size());
            ASSERT_TRUE(back) << back.error().message();
            ASSERT_EQ(text(*back), plain);
        }
    }
}

// The levels order the sizes as their names say, on text
TEST(Lz4_Tests, LevelsTradeSpeedForSize) {
    const std::string plain = prose(200000);
    size_t fast = lz4::compress(bytes(plain), {.level = 1}).size();
    size_t accelerated = lz4::compress(bytes(plain), {.level = -50}).size();
    size_t high = lz4::compress(bytes(plain), {.level = 9}).size();
    size_t smallest = lz4::compress(bytes(plain), {.level = 12}).size();
    EXPECT_LT(high, fast);
    EXPECT_LE(smallest, high);
    EXPECT_GE(accelerated, fast);
    EXPECT_LT(fast, plain.size() / 2);
}

#if SGCL_TEST_LZ4
namespace {
    std::string lz4f_decompress(const std::string& frame, const std::string& dictionary, bool& ok) {
        LZ4F_dctx* d = nullptr;
        LZ4F_createDecompressionContext(&d, LZ4F_VERSION);
        std::string out;
        std::string buf(1 << 16, 0);
        size_t at = 0;
        ok = true;
        size_t r = 1;
        while (at < frame.size()) {
            size_t dst = buf.size(), src = frame.size() - at;
            r = dictionary.empty() ? LZ4F_decompress(d, buf.data(), &dst, frame.data() + at, &src, nullptr)
                                   : LZ4F_decompress_usingDict(d, buf.data(), &dst, frame.data() + at, &src, dictionary.data(), dictionary.size(), nullptr);
            if (LZ4F_isError(r)) {
                ok = false;
                break;
            }
            out.append(buf.data(), dst);
            at += src;
            if (src == 0 && dst == 0) {
                break;
            }
        }
        ok = ok && r == 0;
        LZ4F_freeDecompressionContext(d);
        return out;
    }

    std::string lz4f_compress(const std::string& plain, int level, int block_id, bool linked, bool block_checksum, bool content_checksum, bool size) {
        LZ4F_preferences_t p {};
        p.frameInfo.blockMode = linked ? LZ4F_blockLinked : LZ4F_blockIndependent;
        p.frameInfo.blockSizeID = LZ4F_blockSizeID_t(block_id);
        p.frameInfo.contentChecksumFlag = LZ4F_contentChecksum_t(content_checksum);
        p.frameInfo.blockChecksumFlag = LZ4F_blockChecksum_t(block_checksum);
        p.frameInfo.contentSize = size ? plain.size() : 0;
        p.compressionLevel = level;
        std::string out(LZ4F_compressFrameBound(plain.size(), &p), 0);
        out.resize(LZ4F_compressFrame(out.data(), out.size(), plain.data(), plain.size(), &p));
        return out;
    }
}

// Ours read by liblz4 and liblz4's by ours, every option of the frame,
// frames and raw blocks, with the levels both sides have
TEST(Lz4_Tests, BothWaysWithLiblz4) {
    auto corp = corpus();
    corp.push_back({"prose", prose(1 << 20)});
    for (auto& [name, plain] : corp) {
        SCOPED_TRACE(name);
        for (int level : {1, 3, 9, 12, -3}) {
            if (level == 12 && plain.size() > 200000) {
                continue;
            }
            for (int bid : {4, 5, 7}) {
                for (bool linked : {false, true}) {
                    for (bool bc : {false, true}) {
                        lz4::options o {.level = level, .block_size = lz4::block_size(bid), .linked_blocks = linked, .block_checksum = bc,
                                        .content_checksum = !bc};
                        bool ok = false;
                        auto ours = text(lz4::compress(bytes(plain), o));
                        EXPECT_EQ(lz4f_decompress(ours, "", ok), plain);
                        EXPECT_TRUE(ok);
                        auto theirs = lz4f_compress(plain, level, bid, linked, bc, !bc, bc);
                        auto d = lz4::decompress(bytes(theirs));
                        ASSERT_TRUE(d) << d.error().message();
                        EXPECT_EQ(text(*d), plain);
                    }
                }
            }
            // raw blocks: LZ4_compress_default and LZ4_compress_HC, LZ4_decompress_safe
            auto raw = text(lz4::compress_block(bytes(plain), {.level = level}));
            std::string back(plain.size() + 1, 0);
            int n = LZ4_decompress_safe(raw.data(), back.data(), int(raw.size()), int(plain.size()));
            ASSERT_EQ(n, int(plain.size()));
            EXPECT_EQ(back.substr(0, plain.size()), plain);
            std::string theirs(LZ4_compressBound(int(plain.size())), 0);
            int size = level == 1 ? LZ4_compress_default(plain.data(), theirs.data(), int(plain.size()), int(theirs.size()))
                     : level < 0  ? LZ4_compress_fast(plain.data(), theirs.data(), int(plain.size()), int(theirs.size()), -level)
                                  : LZ4_compress_HC(plain.data(), theirs.data(), int(plain.size()), int(theirs.size()), level);
            theirs.resize(size_t(size));
            auto d = lz4::decompress_block(bytes(theirs), plain.size());
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(text(*d), plain);
        }
    }
}

// The fast level is the method of liblz4's default (one hash table of 4096
// entries, a single probe), not its bytes: liblz4 1.11.1 compresses this
// megabyte of prose into 367 784 bytes, ours into 381 488 or 381 490 (the
// first fast call of a thread differs), 3.7 % more; the bound is a
// twentieth. The other levels no larger than a fiftieth more
TEST(Lz4_Tests, SizesBesideLiblz4) {
    const std::string plain = prose(1 << 20, 9);
    std::string theirs(LZ4_compressBound(int(plain.size())), 0);
    int fast = LZ4_compress_default(plain.data(), theirs.data(), int(plain.size()), int(theirs.size()));
    EXPECT_LE(lz4::compress_block(bytes(plain)).size(), size_t(fast) + size_t(fast) / 20);
    for (int level : {3, 9, 12}) {
        int hc = LZ4_compress_HC(plain.data(), theirs.data(), int(plain.size()), int(theirs.size()), level);
        EXPECT_LE(lz4::compress_block(bytes(plain), {.level = level}).size(), size_t(hc) + size_t(hc) / 50) << level;
    }
}

// A dictionary both ways: liblz4's frames made with it read by ours, ours
// read by liblz4, raw blocks the same
TEST(Lz4_Tests, DictionariesWithLiblz4) {
    const std::string dict = prose(100000, 3);   // its last 64 KB count
    const std::string plain = prose(300000, 3).substr(50000);
    for (bool linked : {false, true}) {
        for (int level : {1, 9}) {
            lz4::options o {.level = level, .block_size = lz4::block_size::kb64, .linked_blocks = linked, .dictionary = bytes(dict), .dictionary_id = 42};
            auto ours = text(lz4::compress(bytes(plain), o));
            auto without = lz4::compress(bytes(plain), {.level = level, .block_size = lz4::block_size::kb64, .linked_blocks = linked});
            EXPECT_LT(ours.size(), without.size());
            bool ok = false;
            EXPECT_EQ(lz4f_decompress(ours, dict, ok), plain);
            EXPECT_TRUE(ok);
            // liblz4's frame with the dictionary
            LZ4F_preferences_t p {};
            p.frameInfo.blockMode = linked ? LZ4F_blockLinked : LZ4F_blockIndependent;
            p.frameInfo.blockSizeID = LZ4F_max64KB;
            p.frameInfo.dictID = 42;
            p.compressionLevel = level;
            LZ4F_CDict* cd = LZ4F_createCDict(dict.data(), dict.size());
            LZ4F_cctx* cc = nullptr;
            LZ4F_createCompressionContext(&cc, LZ4F_VERSION);
            std::string theirs(LZ4F_compressFrameBound(plain.size(), &p), 0);
            theirs.resize(LZ4F_compressFrame_usingCDict(cc, theirs.data(), theirs.size(), plain.data(), plain.size(), cd, &p));
            LZ4F_freeCompressionContext(cc);
            LZ4F_freeCDict(cd);
            auto d = lz4::decompress(bytes(theirs), {.dictionary = bytes(dict)});
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(text(*d), plain);
            lz4::reader r(dribble{theirs, 1000}, {.dictionary = bytes(dict), .dictionary_id = 42});
            auto all = r.read_all();
            ASSERT_TRUE(all) << all.error().message();
            EXPECT_EQ(text(*all), plain);
        }
    }
    // raw: a block against the dictionary
    const std::string small = plain.substr(0, 60000);
    auto raw = text(lz4::compress_block(bytes(small), {.dictionary = bytes(dict)}));
    std::string back(small.size(), 0);
    const std::string tail = dict.substr(dict.size() - 65536);
    int n = LZ4_decompress_safe_usingDict(raw.data(), back.data(), int(raw.size()), int(back.size()), tail.data(), int(tail.size()));
    ASSERT_EQ(n, int(small.size()));
    EXPECT_EQ(back, small);
    auto d = lz4::decompress_block(bytes(raw), small.size(), {.dictionary = bytes(dict)});
    ASSERT_TRUE(d) << d.error().message();
    EXPECT_EQ(text(*d), small);
}

// The block of no bytes from an empty span, whose data() is null: at every
// level, with a dictionary and without, the one token of 0 (the last
// sequence, no literals: the block format) that liblz4 makes of nothing, and
// nothing back, by ours and by liblz4; the frame of it too. Before the fix
// the undefined-behaviour sanitizer stopped at lz4_compress_raw's base, the
// null pointer less the start's index (fix-ubsan-compress, DESIGN 942)
TEST(Lz4_Tests, TheBlockOfNothingFromANullSpan) {
    const sgcl::span<const byte> nothing;
    ASSERT_EQ(nothing.data(), nullptr);
    char theirs[16] = {1};
    ASSERT_EQ(LZ4_compress_default("", theirs, 0, int(sizeof(theirs))), 1);
    ASSERT_EQ(theirs[0], 0);
    const std::string dict = prose(5000, 6);
    // a block first, so that the thread's engine starts its next stretch
    // past index 0, as it does in a program that compressed before (the
    // base was then the null pointer less a start above 0)
    ASSERT_FALSE(lz4::compress_block(bytes(dict)).empty());
    for (bool with_dictionary : {false, true}) {
        for (int level : {1, 2, 3, 6, 9, 10, 11, 12, -1, -7, -65537}) {
            SCOPED_TRACE(all_levels_tag(level) + (with_dictionary ? " with a dictionary" : ""));
            lz4::options o {.level = level};
            if (with_dictionary) {
                o.dictionary = bytes(dict);
            }
            auto raw = lz4::compress_block(nothing, o);
            ASSERT_EQ(raw.size(), 1u);
            EXPECT_EQ(uint8_t(raw[0]), uint8_t(theirs[0]));
            char back[1];
            EXPECT_EQ(LZ4_decompress_safe(reinterpret_cast<const char*>(raw.data()), back, 1, 0), 0);
            auto d = lz4::decompress_block(raw, 0, o);
            ASSERT_TRUE(d) << d.error().message();
            EXPECT_EQ(d->size(), 0u);
            auto frame = lz4::compress(nothing, o);
            auto f = lz4::decompress(frame, o);
            ASSERT_TRUE(f) << f.error().message();
            EXPECT_EQ(f->size(), 0u);
        }
    }
}
#endif

// Noise next to text at every kind of level, in frames of every block
// size, in memory and through the writer, read by ours and by liblz4 (RULES
// pitfall 13: large inputs of high-entropy bytes, stored blocks between
// coded ones)
TEST(Lz4_Tests, NoiseNextToTextAtEveryLevel) {
    for (auto& [name, plain] : mixed_inputs()) {
        for (int level : {-50, 1, 3, 9, 12}) {
            for (auto bs : {lz4::block_size::kb64, lz4::block_size::mb4}) {
                if (level >= 9 && bs == lz4::block_size::kb64) {
                    continue;   // the slow levels once, with their own block size
                }
                SCOPED_TRACE(name + " level " + std::to_string(level) + (bs == lz4::block_size::kb64 ? " 64 KB blocks" : " 4 MB blocks"));
                const lz4::options o {.level = level, .block_size = bs, .linked_blocks = bs == lz4::block_size::kb64};
                const std::string one_shot = text(lz4::compress(bytes(plain), o));
                const std::string streamed = written_in_pieces<lz4::writer>(plain, o);
                ASSERT_FALSE(streamed.empty());
                for (const std::string* c : {&one_shot, &streamed}) {
                    auto back = lz4::decompress(bytes(*c));
                    ASSERT_TRUE(back) << back.error().message();
                    EXPECT_EQ(text(*back), plain);
#if SGCL_TEST_LZ4
                    bool ok;
                    EXPECT_EQ(lz4f_decompress(*c, "", ok), plain);
                    EXPECT_TRUE(ok);
#endif
                }
            }
        }
    }
}

// A dictionary on our own: the frame says it needs one, and the id given
// must be the frame's
TEST(Lz4_Tests, DictionaryRequired) {
    const std::string dict = prose(20000, 4);
    const std::string plain = prose(50000, 4);
    auto c = lz4::compress(bytes(plain), {.dictionary = bytes(dict), .dictionary_id = 9});
    auto none = lz4::decompress(c);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), compress::errc::dictionary_required);
    auto other = lz4::decompress(c, {.dictionary = bytes(dict), .dictionary_id = 10});
    ASSERT_FALSE(other);
    EXPECT_EQ(other.error().code(), compress::errc::dictionary_required);
    auto right = lz4::decompress(c, {.dictionary = bytes(dict), .dictionary_id = 9});
    ASSERT_TRUE(right) << right.error().message();
    EXPECT_EQ(text(*right), plain);
    auto any_id = lz4::decompress(c, {.dictionary = bytes(dict)});   // no id given: the frame's is taken on trust
    ASSERT_TRUE(any_id);
    lz4::reader r(dribble{text(c), 100});
    auto all = r.read_all();
    ASSERT_FALSE(all);
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), compress::errc::dictionary_required);
    // a dictionary of no bytes is none
    auto empty = lz4::compress(bytes(plain), {.dictionary = bytes(std::string())});
    EXPECT_EQ(text(*lz4::decompress(empty)), plain);
}

// Damage: every byte of the header, a bad block, the checksums, the sizes;
// and every prefix of a frame ends early, cleanly
TEST(Lz4_Tests, DamageIsFound) {
    const std::string plain = prose(200000, 5);
    const std::string c = text(lz4::compress(bytes(plain), {.block_size = lz4::block_size::kb64, .linked_blocks = true, .block_checksum = true}));
    auto code = [](const std::string& s) {
        auto r = lz4::decompress(bytes(s));
        return r ? compress::errc{} : r.error().code();
    };
    std::string bad = c;
    bad[0] = 'X';
    EXPECT_EQ(code(bad), compress::errc::invalid_header);
    bad = c;
    bad[4] = char(0x80 | (bad[4] & 0x3F));   // version 10
    EXPECT_EQ(code(bad), compress::errc::invalid_header);
    bad = c;
    bad[4] ^= 0x02;                          // a reserved bit
    EXPECT_EQ(code(bad), compress::errc::invalid_header);
    bad = c;
    bad[5] = char(0x30);                     // a block size id of 3
    EXPECT_EQ(code(bad), compress::errc::invalid_header);
    bad = c;
    bad[5] |= 0x01;                          // a reserved bit of BD
    EXPECT_EQ(code(bad), compress::errc::invalid_header);
    bad = c;
    bad[14] ^= 0x55;                         // the header's checksum (FLG BD and 8 bytes of size before it)
    EXPECT_EQ(code(bad), compress::errc::checksum);
    bad = c;
    bad[30] ^= 0x01;                         // inside the first block: its checksum
    EXPECT_EQ(code(bad), compress::errc::checksum);
    bad = c;
    bad[bad.size() - 1] ^= 0x01;             // the content checksum
    EXPECT_EQ(code(bad), compress::errc::checksum);
    // a block larger than the frame's block size
    std::string big = header(0x60, 0x40);
    le32(big, 70000);
    big += std::string(70000, 'x');
    EXPECT_EQ(code(big), compress::errc::corrupt);
    // an offset of 0 and one before the data
    for (std::string seq : {std::string("\x10" "a\x00\x00\x00", 5), std::string("\x10" "a\x05\x00\x00", 5)}) {
        std::string f = header(0x60, 0x40);
        le32(f, uint32_t(seq.size()));
        f += seq;
        le32(f, 0);
        EXPECT_EQ(code(f), compress::errc::corrupt);
        auto raw = lz4::decompress_block(bytes(seq), 100);
        ASSERT_FALSE(raw);
        EXPECT_EQ(raw.error().code(), compress::errc::corrupt);
    }
    // the content size in the header differs from the content
    std::string sized = text(lz4::compress(bytes(std::string("abc"))));
    sized[6] = 4;   // 3 -> 4
    sized[4 + 2 + 8] = char(uint8_t(sgcl::hash::xxh32::of(bytes(sized.substr(4, 10))) >> 8));
    EXPECT_EQ(code(sized), compress::errc::corrupt);
    // after the frame, bytes that are no frame
    EXPECT_EQ(code(c + "garbage"), compress::errc::invalid_header);
    // every prefix fails as an early end, never anything else
    for (size_t n = 0; n < c.size(); n += (n < 100 ? 1 : 997)) {
        auto r = lz4::decompress(bytes(c.substr(0, n)));
        ASSERT_FALSE(r) << n;
        EXPECT_EQ(r.error().code(), compress::errc::unexpected_end) << n;
        lz4::reader rd(dribble{c.substr(0, n), 4096});
        auto all = rd.read_all();
        ASSERT_FALSE(all) << n;
        ASSERT_TRUE(rd.last_error());
        EXPECT_EQ(rd.last_error()->code(), compress::errc::unexpected_end) << n;
    }
    // a raw block cut short: refused, or, where the cut falls right after
    // a sequence's literals (the block format lets a block end there, and
    // where it falls depends on the encoder's choices), a shorter block that
    // makes a strict prefix of the content
    auto raw = text(lz4::compress_block(bytes(plain)));
    for (size_t n : {size_t(0), size_t(1), raw.size() / 2, raw.size() - 1}) {
        auto r = lz4::decompress_block(bytes(raw.substr(0, n)), plain.size());
        if (r) {
            EXPECT_LT(r->size(), plain.size()) << n;
            EXPECT_TRUE(text(*r) == plain.substr(0, r->size())) << n;
        }
    }
    EXPECT_FALSE(lz4::decompress_block(bytes(raw.substr(0, raw.size() - 1)), plain.size()));
}

// The limits: the size, the memory a frame's block size asks for
TEST(Lz4_Tests, TheLimits) {
    const std::string plain = prose(300000, 6);
    auto c = lz4::compress(bytes(plain));
    EXPECT_EQ(lz4::decompress(c, compress::limits{.max_size = plain.size() - 1}).error().code(), compress::errc::too_large);
    EXPECT_TRUE(lz4::decompress(c, compress::limits{.max_size = plain.size()}));
    // a block size of 4 MB past a memory limit of 1 MB, in memory and in a stream
    auto r = lz4::decompress(c, compress::limits{.max_memory = 1 << 20});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), compress::errc::too_large);
    lz4::reader rd(dribble{text(c), 1000}, compress::limits{.max_memory = 1 << 20});
    EXPECT_FALSE(rd.read_all());
    EXPECT_EQ(rd.last_error()->code(), compress::errc::too_large);
    auto small = lz4::compress(bytes(plain), {.block_size = lz4::block_size::kb64});
    EXPECT_TRUE(lz4::decompress(small, compress::limits{.max_memory = 1 << 20}));
    // decompress_block: exactly the size, and one byte less
    auto raw = lz4::compress_block(bytes(plain));
    EXPECT_TRUE(lz4::decompress_block(raw, plain.size()));
    EXPECT_EQ(lz4::decompress_block(raw, plain.size() - 1).error().code(), compress::errc::too_large);
    EXPECT_EQ(lz4::decompress_block(raw, 0).error().code(), compress::errc::too_large);
    EXPECT_EQ(lz4::decompress_block(lz4::compress_block(bytes(std::string())), 0)->size(), 0u);
}

// The level's range and the options' checks
TEST(Lz4_Tests, OptionsAtTheirEnds) {
    for (int v : {1, 12, -1, -65537, 9, 2}) {
        EXPECT_EQ(lz4::level(v).value(), v);
    }
    for (int v : {0, 13, -65538, INT_MIN, INT_MAX}) {
        EXPECT_THROW(lz4::level{v}, std::invalid_argument);
    }
    EXPECT_EQ(lz4::level().value(), lz4::level::standard);
    EXPECT_EQ(lz4::level(lz4::level::fastest).value(), -65537);
    EXPECT_THROW(lz4::compress(bytes(std::string("x")), {.block_size = lz4::block_size(3)}), std::invalid_argument);
    io::buffer out;
    lz4::writer w(out, {.block_size = lz4::block_size(8)});
    auto r = w.write(std::string("x"));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), make_error_code(compress::errc::invalid_argument));
    EXPECT_EQ(out.size(), 0u);
}

// The writer in pieces of every size, flushed now and then: each flush
// makes everything so far decodable; liblz4-free, through our reader
TEST(Lz4_Tests, StreamsInPieces) {
    const std::string plain = prose(700000, 7);
    for (int level : {1, 4, 10}) {
        for (bool linked : {false, true}) {
            SCOPED_TRACE(all_levels_tag(level) + (linked ? " linked" : ""));
            io::buffer sink;
            lz4::writer w(sink, {.level = level, .block_size = lz4::block_size::kb64, .linked_blocks = linked, .block_checksum = true});
            std::mt19937 rng(level);
            size_t at = 0;
            while (at < plain.size()) {
                size_t k = std::min<size_t>(rng() % 100000, plain.size() - at);
                ASSERT_TRUE(w.write(bytes(plain.substr(at, k))));
                at += k;
                if (rng() % 4 == 0) {
                    ASSERT_TRUE(w.flush());
                    // what is in the sink decodes to everything written so far
                    lz4::reader partial(dribble{contents(sink), 5000});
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
            lz4::reader r(dribble{contents(sink), 777});
            auto all = r.read_all();
            ASSERT_TRUE(all) << all.error().message();
            EXPECT_EQ(text(*all), plain);
        }
    }
}

#if SGCL_TEST_LZ4
namespace {
    // What a reader reads from the stream, given its input `in` bytes and
    // reading `out` bytes at a time
    std::string read_in_steps(const std::string& stream, size_t in, size_t out) {
        lz4::reader r(dribble{stream, in});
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

    std::string random_bytes(size_t n, unsigned seed) {
        std::mt19937 rng(seed);
        std::string s(n, '\0');
        for (auto& c : s) {
            c = char(rng());
        }
        return s;
    }
}

// A coded block is decoded into a room that starts at 16 KiB and doubles
// where a sequence does not fit, the block going on from that sequence,
// never past the block size (DESIGN 560): liblz4's frames of 64 KB, 256 KB
// and 4 MB blocks, independent and linked, of the lengths around each
// doubling of the room and each block boundary (16 KiB - 1 to 512 KiB + 1),
// each ending with a copy of its start; read with the input and the output
// 1 byte, 4 KB and 1 MB at a time (1 byte only up to 64 KiB + 1: a call a
// byte)
TEST(Lz4_Tests, TheReadersBlockRoomGrowsWithTheOutput) {
    for (size_t step = size_t(16) << 10; step <= size_t(512) << 10; step *= 2) {
        for (size_t n : {step - 1, step, step + 1}) {
            std::string plain = prose(n - n / 8, unsigned(n));
            plain += plain.substr(0, n - plain.size());
            ASSERT_EQ(plain.size(), n);
            for (int bid : {4, 5, 7}) {
                for (bool linked : {false, true}) {
                    const auto frame = lz4f_compress(plain, 1, bid, linked, false, true, false);
                    SCOPED_TRACE(std::to_string(n) + " block " + std::to_string(bid) + (linked ? " linked" : ""));
                    for (auto [in, out] : {std::pair<size_t, size_t>{1, 1 << 20}, {1 << 20, 1}, {4096, 4096}, {1 << 20, 1 << 20}}) {
                        if ((in == 1 || out == 1) && n > (size_t(64) << 10) + 1) {
                            continue;
                        }
                        EXPECT_EQ(read_in_steps(frame, in, out), plain) << in << " in, " << out << " out";
                    }
                }
            }
        }
    }
}

// Sequences longer than several doublings of the room: a match of a
// megabyte (one sequence, its room grown from 16 KiB to past it, the
// sequence decoded again from its token each time), a run of 200 000
// literals in a coded block of 256 KB, and a block of 4 MiB of text whose
// room grows to the block size and no further, then a byte in a second
// block; liblz4's frames, read 4 KB and 1 MB at a time
TEST(Lz4_Tests, LongSequencesGrowTheRoom) {
    const std::string run = prose(1000, 5) + std::string(size_t(1) << 20, 'a') + prose(1000, 6);
    const std::string literals = random_bytes(200000, 7) + prose(50000, 8);
    const std::string full = prose((size_t(4) << 20) + 1, 9);
    for (auto& [plain, bid] : {std::pair<const std::string&, int>{run, 7}, {literals, 5}, {full, 7}}) {
        for (bool linked : {false, true}) {
            const auto frame = lz4f_compress(plain, 1, bid, linked, true, true, true);
            SCOPED_TRACE(std::to_string(plain.size()) + " block " + std::to_string(bid) + (linked ? " linked" : ""));
            EXPECT_EQ(read_in_steps(frame, 4096, 4096), plain);
            EXPECT_EQ(read_in_steps(frame, 1 << 20, 1 << 20), plain);
        }
    }
    // the literals' block is coded, not stored: its size field's high bit clear
    const auto frame = lz4f_compress(literals, 1, 5, false, false, false, false);
    ASSERT_GT(frame.size(), 11u);
    EXPECT_EQ(uint8_t(frame[10]) & 0x80, 0) << "the block was stored";
}
// A room grown in a linked block that is not the frame's first: the first
// block 3000 random bytes (flushed, stored), the second text with a
// thousand of those bytes at 17, 35 and 53 KB (after the room's growths at
// 16 and 32 KiB), their only source the block before: matches into the
// history across each growth. Written by ours, read by ours and by liblz4
TEST(Lz4_Tests, AGrowingRoomKeepsTheHistory) {
    const std::string a = random_bytes(3000, 11);
    const std::string second = prose(17000, 12) + a.substr(0, 1000) + prose(17000, 13) + a.substr(1000, 1000) + prose(17000, 14) + a.substr(2000);
    for (int level : {1, 9}) {
        io::buffer sink;
        lz4::writer w(sink, {.level = level, .linked_blocks = true});
        ASSERT_TRUE(w.write(bytes(a)));
        ASSERT_TRUE(w.flush());
        const size_t first = contents(sink).size();
        ASSERT_TRUE(w.write(bytes(second)));
        ASSERT_TRUE(w.close());
        const std::string frame = contents(sink);
        // the random parts were matched, not written as literals: the
        // second block 2500 bytes smaller than the text coded alone
        const auto alone = lz4::compress(bytes(second), {.level = level, .linked_blocks = true});
        EXPECT_LT(frame.size() - first + 2500, alone.size()) << level;
        bool ok = false;
        EXPECT_EQ(lz4f_decompress(frame, "", ok), a + second);
        EXPECT_TRUE(ok);
        EXPECT_EQ(read_in_steps(frame, 4096, 4096), a + second) << level;
        EXPECT_EQ(read_in_steps(frame, 1, 1 << 20), a + second) << level;
    }
}

// lz4::decompress in memory: a coded block's room starts at 4 bytes a byte
// of it (or what the result already holds) and grows where a sequence does
// not fit, the block going on from it (DESIGN 564 (11)): liblz4's frames of
// a megabyte's match, of 200 000 literals, of 4 MiB of text (64 KB, 256 KB
// and 4 MB blocks, independent and linked, with and without the content
// size) and of lengths around the doublings, read as they were written;
// max_size at the content's size and a byte under it
TEST(Lz4_Tests, InMemoryRoomGrowsWithTheOutput) {
    std::vector<std::string> plains = {prose(1000, 5) + std::string(size_t(1) << 20, 'a') + prose(1000, 6), random_bytes(200000, 7) + prose(50000, 8),
                                       prose((size_t(4) << 20) + 1, 9)};
    for (size_t n : {size_t(65535), size_t(65537), size_t(262145)}) {
        std::string p = prose(n / 2, unsigned(n));
        p += std::string(n - p.size(), 'b');
        plains.push_back(p);
    }
    for (const std::string& plain : plains) {
        for (int bid : {4, 5, 7}) {
            for (bool linked : {false, true}) {
                for (bool size : {false, true}) {
                    const auto frame = lz4f_compress(plain, 1, bid, linked, false, true, size);
                    SCOPED_TRACE(std::to_string(plain.size()) + " block " + std::to_string(bid) + (linked ? " linked" : "") + (size ? " sized" : ""));
                    auto d = lz4::decompress(bytes(frame));
                    ASSERT_TRUE(d) << d.error().message();
                    EXPECT_TRUE(text(*d) == plain);
                    EXPECT_TRUE(lz4::decompress(bytes(frame), compress::limits{.max_size = plain.size()}));
                    auto under = lz4::decompress(bytes(frame), compress::limits{.max_size = plain.size() - 1});
                    ASSERT_FALSE(under);
                    EXPECT_EQ(under.error().code(), compress::errc::too_large);
                }
            }
        }
    }
}
#endif

TEST(Lz4_Tests, TheAsyncForms) {
    const std::string plain = prose(500000, 8);
    auto task = sgcl::async::spawn([](std::string t) -> sgcl::async::task<std::string> {
        io::buffer sink;
        lz4::writer w(sink, {.level = 3, .block_size = lz4::block_size::kb256, .linked_blocks = true});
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
        lz4::reader r(dribble{contents(sink), 1000});
        auto all = co_await r.async_read_all();
        co_return all ? text(*all) : std::string("read failed");
    }(plain));
    EXPECT_EQ(task.wait(), plain);
    sgcl::async::scheduler::stop();
}

// review 2026-10-14 finding 3 (CodecReader): a reader first read by a task
// holds a managed input block of at most 32 KiB (ManagedInputBytes); a
// synchronous read after it grew that block to 64 KiB (InputBytes). The
// source records the largest room it is given; it fills every room, so the
// block doubles at each read up to its cap
TEST(Lz4_Tests, ASyncReadAfterATaskKeepsTheManagedInputCap) {
    struct widest {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t* most;
        size_t at = 0;

        sgcl::expected<size_t, io::error> read(sgcl::span<std::byte> b) {
            *most = std::max(*most, b.size());
            size_t n = std::min(b.size(), data.size() - at);
            std::memcpy(b.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };
    std::mt19937 rng(11);
    std::string plain(size_t(1) << 20, '\0');
    for (auto& c : plain) {
        c = char(rng());
    }
    // blocks of 64 KiB: the task's read takes only the first, the
    // synchronous reads the rest
    const std::string z = text(lz4::compress(bytes(plain), {.block_size = lz4::block_size::kb64}));
    size_t most = 0;
    auto task = sgcl::async::spawn([](std::string z, size_t* most) -> sgcl::async::task<std::string> {
        lz4::reader r(widest{z, most});
        sgcl::vector<std::byte> buf(1000);   // the async read keeps its buffer: a managed one
        std::string got;
        auto first = co_await r.async_read(buf.as_slice());
        if (!first) {
            co_return "async read failed";
        }
        got.append(reinterpret_cast<const char*>(buf.data()), *first);
        auto rest = r.read_all();
        if (!rest) {
            co_return "read failed";
        }
        co_return got + text(*rest);
    }(z, &most));
    EXPECT_TRUE(task.wait() == plain);
    sgcl::async::scheduler::stop();
    EXPECT_GE(most, size_t(32) << 10);   // it did grow to the cap
    EXPECT_LE(most, size_t(32) << 10);   // and not past it (64 KiB before)
}

// The engine's indexes near 2^31: the tables shifted down, the output the same
TEST(Lz4_Tests, IndexesRebasedPastTwoToThe31) {
    const std::string plain = prose(300000, 10);
    for (int level : {1, 9}) {
        sgcl::compress::detail::Lz4Engine e;
        e.set_level(level);
        e.next = (uint32_t(1) << 31) - 100000;
        std::vector<uint8_t> out(sgcl::compress::detail::lz4_bound(plain.size()));
        const uint8_t* p = reinterpret_cast<const uint8_t*>(plain.data());
        size_t at = 0;
        std::string blocks;
        std::string back;
        while (at < plain.size()) {
            size_t k = std::min<size_t>(65536, plain.size() - at);
            size_t keep = std::min<size_t>(at, 65536);
            uint32_t start = e.room(k, keep);
            EXPECT_LT(uint64_t(start) + k, uint64_t(1) << 31);
            const uint8_t* src = p + at;
            uint8_t* end = e.compress({src - keep, start - uint32_t(keep)}, src, k, out.data());
            std::string block(reinterpret_cast<char*>(out.data()), size_t(end - out.data()));
            // decoded against the plain history before it
            std::string history = plain.substr(at - keep, keep);
            auto d = lz4::decompress_block(bytes(block), k, {.dictionary = bytes(history)});
            ASSERT_TRUE(d) << d.error().message();
            back += text(*d);
            at += k;
        }
        EXPECT_EQ(back, plain);
    }
}

// fuzz-fix-a 1 (fuzz 2026-10-15, ASan: a 16-byte write past the result in
// lz4_copy_match): in the decoder's fast loop, literals of up to 14 bytes
// may take the output past the fast loop's end (64 bytes before the room's
// end); a long match then measured its room as an unsigned difference,
// which wrapped, and was copied in full past the room and its 32 bytes of
// slack. Built by hand from the block format: a room of 100 bytes (the fast
// loop ends at 36); 14 literals and a match of 18 at offset 8 (to 32); 14
// literals (to 46, past 36) and a match of 4 + 15 + 200 = 219 at offset 8,
// past the room; 5 last literals. The old decoder wrote to 270 and said ok.
TEST(Lz4_Tests, ALongMatchAfterShortLiteralsNearTheRoomsEndIsAnOverflow) {
    namespace d = compress::detail;
    std::vector<uint8_t> block;
    block.push_back(0xEE);                      // 14 literals, a match of 4 + 14
    for (int i = 0; i < 14; ++i) block.push_back(uint8_t('a' + i));
    block.push_back(8); block.push_back(0);     // offset 8
    block.push_back(0xEF);                      // 14 literals, a match of 4 + 15 + ...
    for (int i = 0; i < 14; ++i) block.push_back(uint8_t('A' + i));
    block.push_back(8); block.push_back(0);     // offset 8
    block.push_back(200);                       // ... + 200
    block.push_back(0x50);                      // 5 last literals
    for (int i = 0; i < 5; ++i) block.push_back(uint8_t('0' + i));
    ASSERT_EQ(block.size(), 41u);
    constexpr size_t Room = 100;
    std::vector<uint8_t> out(4096, 0xA5);       // far more than the room: the old decoder's writes stay inside it
    const auto r = d::lz4_decode_block(block.data(), block.size(), out.data(), out.data() + Room, out.data());
    ASSERT_EQ(r.status, d::Lz4Decoded::overflow);   // ASSERT: the old decoder's result must not reach the public form below
    for (size_t i = Room + d::Lz4OutSlack; i < out.size(); ++i) {
        ASSERT_EQ(out[i], 0xA5) << "written past the room and its slack at " << i;
    }
    // with room enough, the same block decodes: 14 + 18 + 14 + 219 + 5 bytes
    std::vector<uint8_t> big(270 + d::Lz4OutSlack);
    const auto ok = d::lz4_decode_block(block.data(), block.size(), big.data(), big.data() + 270, big.data());
    EXPECT_EQ(ok.status, d::Lz4Decoded::ok);
    EXPECT_EQ(ok.written, 270u);
    // the public block form refuses it at a size of 100
    auto refused = lz4::decompress_block(sgcl::span<const byte>(reinterpret_cast<const byte*>(block.data()), block.size()), Room);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), compress::errc::too_large);
}

// lz4-hc-time (fuzz 2026-10-16: a writer at level 12 took 70 s on 61 KB under
// ASan, Lz4Hc::_longest<true> in Lz4Hc::_optimal). The chains link each
// position to the last of its hash; an empty head reads 0, so the position
// at index 0 (the first of a fresh engine) linked to itself by 0, and every
// search whose chain reached it, which on a fresh engine is nearly every
// search of the first 64 KB, stayed there for the level's whole budget:
// 16384 steps a search at level 12, 4 at level 3. The searches' own count
// (Lz4HcCounted::compress and Lz4Hc::work(): every candidate, eight bytes compared
// a step, bytes walked over a run or a match, lengths priced) bounds it per
// byte of input.
namespace {
    namespace lz4d = sgcl::compress::detail;

    std::string lz4_timeout_input() {
        std::ifstream is(std::string(source_root_text()) + "/tests/compress/fuzz/seeds/lz4/regression_hc_chain_self_link", std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    // A raw block decoded back to s (by liblz4 where the tests link it)
    void lz4_expect_block(const uint8_t* block, size_t n, const std::string& s, int level) {
#if SGCL_TEST_LZ4
        std::string back(s.size(), '\0');
        const int k = LZ4_decompress_safe(reinterpret_cast<const char*>(block), back.data(), int(n), int(s.size()));
        EXPECT_EQ(k, int(s.size())) << "level " << level;
        EXPECT_TRUE(back == s) << "level " << level;
#else
        auto back = lz4::decompress_block(sgcl::span<const byte>(reinterpret_cast<const byte*>(block), n), s.size());
        EXPECT_TRUE(back && text(*back) == s) << "level " << level;
#endif
    }

    // A fresh chain compressor over s at the level: its work, the block
    // decoded back
    uint64_t lz4_hc_work(const std::string& s, int level) {
        lz4d::Lz4Hc hc;
        std::vector<uint8_t> out(lz4d::lz4_bound(s.size()) + lz4d::Lz4OutSlack);
        const uint8_t* p = reinterpret_cast<const uint8_t*>(s.data());
        const uint8_t* end = lz4d::Lz4HcCounted::compress(hc, {p, 0}, p, s.size(), out.data(), level);
        lz4_expect_block(out.data(), size_t(end - out.data()), s, level);
        // the count is the test's own instantiation (Lz4HcCounted): every
        // input here takes candidates from the chains, so none counts 0
        EXPECT_GT(hc.work(), 0u) << "level " << level;
        return hc.work();
    }

    // Inputs that make the chains long or the matches long: one byte, short
    // periods, long repeats with one byte changed, a period of four with a
    // byte changed every 1000, runs between single bytes, noise, the fuzz
    // input repeated with a byte changed in each copy
    std::string lz4_adversarial(int kind, size_t n, const std::string& fuzz) {
        std::mt19937 rng(7);
        std::string s;
        switch (kind) {
            case 0: s.assign(n, 'a'); break;
            case 1: while (s.size() < n) s += "ab"; break;
            case 2: while (s.size() < n) s += "abc"; break;
            case 3: {
                std::string r(1000, '\0');
                for (auto& c : r) c = char(rng());
                while (s.size() < n) {
                    std::string copy = r;
                    copy[rng() % copy.size()] ^= char(1 + rng() % 255);
                    s += copy;
                }
                break;
            }
            case 4:
                while (s.size() < n) s += "abcd";
                for (size_t i = 500; i < n; i += 1000) s[i] = char(rng());
                break;
            case 5:
                while (s.size() < n) {
                    s.append(1 + rng() % 2000, 'a');
                    s += char(rng());
                }
                break;
            case 6:
                s.resize(n);
                for (auto& c : s) c = char(rng());
                break;
            default:
                while (s.size() < n) {
                    std::string copy = fuzz;
                    copy[rng() % copy.size()] ^= 1;
                    s += copy;
                }
                break;
        }
        s.resize(n);
        return s;
    }
}

// The work a byte on input that gives the chains little to find: noise (64 KB
// of positions over 32768 heads: a search takes one candidate on average,
// its compare of four bytes counts 0 (eight bytes a step) and an empty head
// ends the walk before a candidate; measured 0.99 a byte at level 3, 1.00 at
// 4 to 12) and the fuzz input (0.80 to 1.10 at levels 3 to 9, 1.54 and 1.66
// at 10 and 11, 2.97 at 12: its runs of 0xFF are walked). The bounds 3 and 8
// leave a margin of 2.7 and more over deterministic counts and stay below the
// old code's least: it spent each search's whole budget, 4.00, 8.00, 16.0 ...
// 16381 a byte on the noise from level 3 to 12, 3.39 ... 14513 on the fuzz
// input (8 is passed from level 5 on, 3 at every level).
TEST(Lz4_Tests, TheChainSearchEndsAtTheFirstPosition) {
    std::string noise(size_t(64) << 10, '\0');
    std::mt19937 rng(7);
    for (auto& c : noise) c = char(rng());
    const std::string fuzz = lz4_timeout_input();
    ASSERT_EQ(fuzz.size(), 61723u);
    for (int level = 3; level <= 12; ++level) {
        EXPECT_LE(double(lz4_hc_work(noise, level)) / double(noise.size()), 3.0) << "noise, level " << level;
        EXPECT_LE(double(lz4_hc_work(fuzz, level)) / double(fuzz.size()), 8.0) << "the fuzz input, level " << level;
    }
}

// The same after the indexes were shifted down (Lz4Engine::room near 2^31):
// a block of 64 KB that ends at index 2^31 - 2^16, then the tables shifted
// by that much and an independent block at index 0. The old shift lowered the
// heads it passed to 0, and the new block's first position linked to itself
// as on a fresh engine (16381 a byte at level 12, 256 at 9; now 1.00 at both,
// so the bound 3 holds a margin of 3).
TEST(Lz4_Tests, TheChainSearchAfterAShiftEndsAtTheFirstPosition) {
    std::mt19937 rng(11);
    std::string first(size_t(64) << 10, '\0'), second(size_t(64) << 10, '\0');
    for (auto& c : first) c = char(rng());
    for (auto& c : second) c = char(rng());
    constexpr uint32_t Delta = (uint32_t(1) << 31) - (uint32_t(1) << 16);
    for (int level : {9, 12}) {
        lz4d::Lz4Hc hc;
        std::vector<uint8_t> out(lz4d::lz4_bound(first.size()) + lz4d::Lz4OutSlack);
        const uint8_t* a = reinterpret_cast<const uint8_t*>(first.data());
        // a's first index, as Lz4Engine::room gives it
        lz4d::Lz4HcCounted::compress(hc, {a, uint32_t(Delta - first.size())}, a, first.size(), out.data(), level);
        hc.shift(Delta);
        const uint64_t before = hc.work();
        const uint8_t* b = reinterpret_cast<const uint8_t*>(second.data());
        const uint8_t* end = lz4d::Lz4HcCounted::compress(hc, {b, 0}, b, second.size(), out.data(), level);
        // the count is the test's own instantiation (Lz4HcCounted), as in
        // lz4_hc_work: the bound below holds only if the second block's
        // searches were counted at all
        EXPECT_GT(hc.work(), before) << "level " << level;
        EXPECT_LE(double(hc.work() - before) / double(second.size()), 3.0) << "level " << level;
        lz4_expect_block(out.data(), size_t(end - out.data()), second, level);
    }
}

// The work a byte at every level on inputs made to lengthen the searches,
// at 64 KB and at 4 MB (512 KB in Debug and under sanitizers): one byte
// (kind 0), periods of two and three (1, 2), long repeats with a byte changed
// (3), a period of four with a byte changed every 1000 (4), runs between
// single bytes (5), noise (6), the fuzz input repeated with a byte changed
// (7). Each kind and level has its cap: the fixed code's larger count of the
// two sizes (the table; the counts are deterministic: fixed seeds, no
// clock), times 1.5 plus 0.5; at 512 KB every count falls under the same
// caps (checked). What the table holds: a match to the input's end counts a
// step per eight bytes (1/8 a byte for the periods; the one byte adds its
// run walked once a match, 2.13); noise takes one candidate a search over
// the first 64 KB and two once the window's 64 KB share 32768 heads (1.91
// to 1.99); a byte changed every 1000 cuts every match short, so a search
// walks its chain to the budget (kind 4: 0.48 at level 3, doubling with the
// budget to 14.5 at 8 and 9, 419 at 12); runs are walked a byte at a time,
// at most the window's 64 KB a search (268 at level 12). The old code is
// over the caps in 31 of the 160 cells (80 a size): at 64 KB kinds 6 and 7
// at every level (noise 4.00 > 3.37 at level 3 ... 16381 > 3.49 at 12; the
// repeated fuzz input 3.21 > 1.66 ... 13674 > 7.00) and kind 3 at levels 8,
// 9, 11 and 12 (400.5 > 41.4 at 12); at 4 MB kind 6 at 8, 9, 11, 12 and
// kind 7 at 9, 11, 12 (its first 64 KB); elsewhere its walk ended before
// index 0. And the
// large input's work is at most 8 times the small one's scaled by the
// sizes: past the first 64 KB the window is full and the work a byte flat,
// so only work that grows faster than the input passes the factor.
TEST(Lz4_Tests, TheChainSearchWorkIsBoundedPerByte) {
#if defined(NDEBUG) && !SGCL_ASAN && !SGCL_TSAN
    constexpr size_t Large = size_t(4) << 20;
#else
    constexpr size_t Large = size_t(512) << 10;
#endif
    constexpr size_t Small = size_t(64) << 10;
    // the fixed code's work a byte, the larger of 64 KB and 4 MB, by kind
    // (rows) and level 3 to 12 (columns), rounded up
    static constexpr double Measured[8][10] = {
        {2.13, 2.13, 2.13, 2.13, 2.13, 2.13, 2.13, 2.13, 2.13, 2.13},
        {0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13},
        {0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13, 0.13},
        {0.38, 0.55, 0.75, 0.96, 1.22, 1.23, 1.23, 2.87, 2.88, 27.26},
        {0.48, 0.94, 1.84, 3.66, 7.29, 14.54, 14.33, 19.27, 125.56, 419.12},
        {4.55, 7.71, 14.26, 27.59, 53.01, 56.02, 57.94, 59.97, 66.08, 268.85},
        {1.91, 1.99, 1.99, 1.99, 1.99, 1.99, 1.99, 1.99, 1.99, 1.99},
        {0.77, 0.89, 0.98, 1.03, 1.06, 1.11, 1.14, 1.52, 1.68, 4.33},
    };
    const std::string fuzz = lz4_timeout_input();
    ASSERT_FALSE(fuzz.empty());
    for (int kind = 0; kind <= 7; ++kind) {
        const std::string small = lz4_adversarial(kind, Small, fuzz);
        const std::string large = lz4_adversarial(kind, Large, fuzz);
        for (int level = 3; level <= 12; ++level) {
            const double cap = 1.5 * Measured[kind][level - 3] + 0.5;
            const uint64_t ws = lz4_hc_work(small, level);
            const uint64_t wl = lz4_hc_work(large, level);
            EXPECT_LE(double(ws) / double(Small), cap) << "kind " << kind << ", level " << level;
            EXPECT_LE(double(wl) / double(Large), cap) << "kind " << kind << ", level " << level;
            EXPECT_LE(double(wl), 8.0 * double(Large / Small) * double(ws) + double(Large)) << "kind " << kind << ", level " << level;
        }
    }
}

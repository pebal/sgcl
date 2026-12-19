//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// MurmurHash3 x86_32 and x64_128: SMHasher's verification values (keys of
// 0..255 bytes {0, 1, ...} hashed with seeds 256 - n, those hashes hashed),
// the vectors published with the reference and repeated by Guava and
// Python's mmh3, the vectors of libavutil for x64_128
// (tools/murmur3_oracle.c), in one call and in pieces of every size about a
// block; the seed at its limits; the tail of every length 0..15.
#include <tests/hash/common.h>
#include <tests/hash/murmur3_vectors.h>

#include <random>

namespace {
    using namespace hash_test;

    template<class H>
    auto in_pieces(uint32_t seed, const unsigned char* p, size_t n, size_t piece) {
        H h(seed);
        for (size_t at = 0; at < n; at += piece) {
            h.update(bytes(p + at, std::min(piece, n - at)));
        }
        return h.value();
    }

    std::string text(std::pair<uint64_t, uint64_t> v) {
        return hash_test::text(v.first) + ":" + hash_test::text(v.second);
    }

    using hash_test::text;
}

// SMHasher's VerificationTest: the hashes of {}, {0}, {0, 1}, ... {0..254}
// with the seeds 256, 255, ... 1, written one after another (little-endian
// for x86_32, the 16 output bytes for x64_128) and hashed with the seed 0:
// the first four bytes of that, as a little-endian number
TEST(Hash_Murmur3, SmhasherVerification) {
    unsigned char key[256], hashes32[256 * 4], hashes128[256 * 16];
    for (int i = 0; i < 256; ++i) {
        key[i] = (unsigned char)i;
        const uint32_t h = hash::murmur3_32::of(bytes(key, size_t(i)), uint32_t(256 - i));
        for (int b = 0; b < 4; ++b) {
            hashes32[4 * i + b] = (unsigned char)(h >> (8 * b));
        }
        hash::murmur3_128 m(uint32_t(256 - i));
        m.update(bytes(key, size_t(i)));
        auto d = m.digest();
        std::memcpy(hashes128 + 16 * i, d.data(), 16);
    }
    EXPECT_EQ(hash::murmur3_32::of(bytes(hashes32, sizeof hashes32)), 0xB0F57EE3u);
    EXPECT_EQ(uint32_t(hash::murmur3_128::of(bytes(hashes128, sizeof hashes128)).first), 0x6384BA69u);
}

// The vectors published with the reference and checked by its ports
TEST(Hash_Murmur3, PublishedVectors) {
    struct V {
        const char* text;
        size_t length;
        uint32_t seed;
        uint32_t want;
    };
    for (const V& v : {V{"", 0, 0, 0}, V{"", 0, 1, 0x514E28B7}, V{"", 0, 0xffffffff, 0x81F16F39}, V{"\xff\xff\xff\xff", 4, 0, 0x76293B50},
                       V{"\x21\x43\x65\x87", 4, 0, 0xF55B516B}, V{"\x21\x43\x65\x87", 4, 0x5082EDEE, 0x2362F9DE}, V{"\x21\x43\x65", 3, 0, 0x7E4A8634},
                       V{"\x21\x43", 2, 0, 0xA0F7B07A}, V{"\x21", 1, 0, 0x72661CF4}, V{"\0\0\0\0", 4, 0, 0x2362F9DE}, V{"\0\0\0", 3, 0, 0x85F0B427},
                       V{"\0\0", 2, 0, 0x30F4C306}, V{"\0", 1, 0, 0x514E28B7}, V{"Hello, world!", 13, 1234, 0xFAF6CDB3},
                       V{"The quick brown fox jumps over the lazy dog", 43, 0x9747b28c, 0x2FA826CD}}) {
        auto data = sgcl::span<const byte>(reinterpret_cast<const byte*>(v.text), v.length);
        EXPECT_EQ(text(hash::murmur3_32::of(data, v.seed)), text(v.want)) << v.text << " " << v.seed;
    }
    // x64_128 of "The quick brown fox jumps over the lazy dog", seed 0, as
    // Guava's murmur3_128().hashString(...).asBytes() and mmh3.hash_bytes give it
    auto fox = hash::murmur3_128::of("The quick brown fox jumps over the lazy dog");
    EXPECT_EQ(fox.first, 0xe34bbc7bbc071b6cull);
    EXPECT_EQ(fox.second, 0x7a433ca9c49a9347ull);
    hash::murmur3_128 m;
    m.update("The quick brown fox jumps over the lazy dog");
    EXPECT_EQ(text(m.digest()), "6c1b07bc7bbc4be347939ac4a93c437a");
    EXPECT_EQ(hash::murmur3_128::of("").first, 0u);
    EXPECT_EQ(hash::murmur3_128::of("").second, 0u);
}

// libavutil's x64_128 over the four patterns, in one call and in pieces
TEST(Hash_Murmur3, LibavutilVectors) {
    size_t rows = 0;
    for (const auto& r : murmur3_vectors::rows) {
        auto data = pattern(r.pattern, r.length);
        const uint32_t seed = murmur3_vectors::seeds[r.seed];
        const auto want = std::pair<uint64_t, uint64_t>(r.h1, r.h2);
        EXPECT_EQ(text(hash::murmur3_128::of(bytes(data), seed)), text(want)) << r.pattern << " " << r.length << " " << seed;
        for (size_t piece : {1, 3, 15, 16, 17, 31, 32, 33, 4096}) {
            if (piece > data.size() && piece != 1) {
                continue;
            }
            EXPECT_EQ(text(in_pieces<hash::murmur3_128>(seed, data.data(), data.size(), piece)), text(want)) << r.length << " pieces of " << piece;
        }
        ++rows;
    }
    EXPECT_EQ(rows, std::size(murmur3_vectors::rows));
}

// x86_32 in pieces against itself whole, every length to 300 and every
// split of a block's tail; the seed's limits
TEST(Hash_Murmur3, PiecesAndSeeds) {
    auto data = pattern(0, 300);
    for (size_t n = 0; n <= data.size(); ++n) {
        for (uint32_t seed : {0u, 1u, 0x9747b28cu, 0xffffffffu}) {
            const uint32_t whole = hash::murmur3_32::of(bytes(data.data(), n), seed);
            for (size_t piece : {1, 2, 3, 4, 5, 7, 64}) {
                EXPECT_EQ(in_pieces<hash::murmur3_32>(seed, data.data(), n, piece), whole) << n << " " << piece;
            }
            hash::murmur3_32 h(seed);
            h.update(bytes(data.data(), n));
            EXPECT_EQ(h.value(), whole);
            EXPECT_EQ(h.value(), whole);   // value() ends nothing
        }
        EXPECT_EQ(hash::murmur3_32::of(bytes(data.data(), n)), hash::murmur3_32::of(bytes(data.data(), n), 0));
    }
    EXPECT_NE(hash::murmur3_32::of("a", 0), hash::murmur3_32::of("a", 1));
    EXPECT_NE(hash::murmur3_128::of("a", 0), hash::murmur3_128::of("a", 0xffffffff));
}

// digest(): x86_32's value big-endian; x64_128's the reference's bytes,
// h1 then h2 little-endian; reset() as new with the seed; a copy branches
TEST(Hash_Murmur3, DigestResetAndCopies) {
    static_assert(hash::murmur3_32::digest_size == 4 && hash::murmur3_32::block_size == 4);
    static_assert(hash::murmur3_128::digest_size == 16 && hash::murmur3_128::block_size == 16);
    static_assert(std::is_trivially_copyable_v<hash::murmur3_32> && std::is_trivially_copyable_v<hash::murmur3_128>);
    static_assert(sizeof(hash::murmur3_32) == 24 && sizeof(hash::murmur3_128) == 48);
    static_assert(sgcl::req::declares<hash::murmur3_32, hash::family::hasher> && sgcl::req::declares<hash::murmur3_128, hash::family::hasher>);
    hash::murmur3_32 a(5);
    a.update("abcdefg");
    const uint32_t v = a.value();
    auto d = a.digest();
    EXPECT_EQ(uint32_t(d[0]) << 24 | uint32_t(d[1]) << 16 | uint32_t(d[2]) << 8 | uint32_t(d[3]), v);
    hash::murmur3_32 branch = a;
    branch.update("h");
    a.update("i");
    EXPECT_EQ(branch.value(), hash::murmur3_32::of("abcdefgh", 5));
    EXPECT_EQ(a.value(), hash::murmur3_32::of("abcdefgi", 5));
    a.reset();
    EXPECT_EQ(a.value(), hash::murmur3_32::of("", 5));
    hash::murmur3_128 b(9);
    b.update("0123456789abcdefXYZ");
    auto [h1, h2] = b.value();
    auto bd = b.digest();
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(uint8_t(bd[size_t(i)]), uint8_t(h1 >> (8 * i)));
        EXPECT_EQ(uint8_t(bd[size_t(8 + i)]), uint8_t(h2 >> (8 * i)));
    }
    hash::murmur3_128 b2 = b;
    b2.update("!");
    EXPECT_EQ(b2.value(), hash::murmur3_128::of("0123456789abcdefXYZ!", 9));
    b.reset();
    EXPECT_EQ(b.value(), hash::murmur3_128::of("", 9));
    // text goes in as its bytes, an empty update changes nothing
    hash::murmur3_128 c;
    c.update(sgcl::slice<const byte>());
    c.update(sgcl::string("xyz"));
    EXPECT_EQ(c.value(), hash::murmur3_128::of("xyz"));
}

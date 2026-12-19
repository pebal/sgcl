//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The ciphers' paths against each other in one program: the one this
// processor takes (AESE/PMULL on arm64, AES-NI/PCLMULQDQ and SSE2 or AVX2 on
// x86-64) beside the portable one, on random keys, counters and texts of
// every length around the paths' block groups. tests_crypto_portable runs
// the vectors on the portable path alone; this is where the two meet, and
// where an x86 kernel is held to the plain C++ on a machine without the
// oracle.
#include <tests/crypto/cipher_test.h>
#include <tests/crypto/stack_search.h>

#include <sgcl/crypto/detail/chacha_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/gcm_core.h>
#include <sgcl/crypto/detail/poly1305.h>
#include <src/crypto/detail/aes_cbc.h>   // CBC encryption's kernel (the library's, DESIGN 571)

#include <array>
#include <cstring>
#include <random>
#include <set>

using namespace sgcl;
using namespace cipher_test;
namespace d = crypto::detail;

namespace {
    std::vector<size_t> sizes() {
        std::vector<size_t> n;
        for (size_t i = 0; i <= 300; ++i) {
            n.push_back(i);
        }
        for (size_t base : {size_t(511), size_t(512), size_t(575), size_t(576), size_t(577), size_t(1023), size_t(1024), size_t(4096)}) {
            for (size_t e = 0; e < 3; ++e) {
                n.push_back(base + e * 16);
            }
        }
        return n;
    }

    // A GCM key on the portable path whatever the processor has
    d::GcmKey portable_gcm(const bytes& key) {
        d::GcmKey k;
        k.aes.path = d::AesPath::portable;
        k.aes.portable = d::AesPortableKey{};
        d::aes_setup_portable(k.aes.portable, u8(key), key.size());
        k.aes.rounds = k.aes.portable.rounds;
        unsigned char h[16] = {};
        d::aes_encrypt_block(k.aes, h, h);
        d::ghash_init(k.ghash, h, d::AesPath::portable);
        return k;
    }

    d::Counter random_counter(std::mt19937_64& rng, bool near_carry) {
        d::Counter c{rng(), rng()};
        if (near_carry) {
            c.lo = ~uint64_t(0) - (rng() % 12);   // the 64-bit half about to carry
        }
        return c;
    }
}

TEST(CryptoPaths_Tests, WhichPath) {
    std::printf("[ path     ] %s\n", path_name());
    SUCCEED();
}

TEST(CryptoPaths_Tests, AesCounterModesAndBlocks) {
    std::mt19937_64 rng(31);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        d::AesEncryptKey fast;
        d::aes_setup(fast, u8(key), key_size);
        d::AesDecryptKey fast_d;
        d::aes_setup_decrypt(fast_d, fast);
        d::AesPortableKey plain{};
        d::aes_setup_portable(plain, u8(key), key_size);
        for (size_t blocks = 0; blocks <= 40; ++blocks) {
            SCOPED_TRACE(blocks);
            const bytes in = random_bytes(rng, blocks * 16);
            for (bool near_carry : {false, true}) {
                const d::Counter start = random_counter(rng, near_carry);
                bytes a(in.size()), b(in.size());
                d::Counter ca = start, cb = start;
                d::aes_ctr_blocks<false>(fast, ca, u8(in), u8(a), blocks);
                d::aes_ctr_blocks_portable<false>(plain, cb, u8(in), u8(b), blocks);
                ASSERT_EQ(to_hex(a), to_hex(b)) << "CTR " << key_size;
                ASSERT_TRUE(ca.hi == cb.hi && ca.lo == cb.lo);
                ca = cb = start;
                d::aes_ctr_blocks<true>(fast, ca, u8(in), u8(a), blocks);
                d::aes_ctr_blocks_portable<true>(plain, cb, u8(in), u8(b), blocks);
                ASSERT_EQ(to_hex(a), to_hex(b)) << "GCM's counter " << key_size;
            }
            // CBC's decryption, and single blocks both ways
            unsigned char iv_a[16], iv_b[16];
            const bytes iv = random_bytes(rng, 16);
            std::memcpy(iv_a, iv.data(), 16);
            std::memcpy(iv_b, iv.data(), 16);
            bytes a(in.size()), b(in.size());
            d::aes_cbc_decrypt(fast, fast_d, iv_a, u8(in), u8(a), blocks);
            d::aes_cbc_decrypt_portable(plain, iv_b, u8(in), u8(b), blocks);
            ASSERT_EQ(to_hex(a), to_hex(b)) << "CBC " << key_size;
            ASSERT_EQ(std::memcmp(iv_a, iv_b, 16), 0);
            if (blocks >= 1) {
                unsigned char e1[16], e2[16], x1[16], x2[16];
                d::aes_encrypt_block(fast, u8(in), e1);
                d::aes_encrypt_block_portable(plain, u8(in), e2);
                ASSERT_EQ(std::memcmp(e1, e2, 16), 0);
                d::aes_decrypt_block(fast, fast_d, u8(in), x1);
                d::aes_decrypt_block_portable(plain, u8(in), x2);
                ASSERT_EQ(std::memcmp(x1, x2, 16), 0);
            }
        }
    }
}

TEST(CryptoPaths_Tests, GcmSealAndOpen) {
    std::mt19937_64 rng(32);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        d::GcmKey fast;
        d::gcm_setup(fast, u8(key), key_size);
        const d::GcmKey plain = portable_gcm(key);
        for (size_t n : sizes()) {
            SCOPED_TRACE(n);
            const bytes nonce = random_bytes(rng, 12), in = random_bytes(rng, n), aad = random_bytes(rng, rng() % 70);
            bytes a(n + 16), b(n + 16);
            d::gcm_seal(fast, u8(nonce), u8(in), n, u8(aad), aad.size(), u8(a));
            d::gcm_seal(plain, u8(nonce), u8(in), n, u8(aad), aad.size(), u8(b));
            ASSERT_EQ(to_hex(a), to_hex(b)) << key_size;
            bytes back(n);
            ASSERT_TRUE(d::gcm_open(fast, u8(nonce), u8(a), n, u8(a) + n, u8(aad), aad.size(), u8(back)));
            ASSERT_EQ(to_hex(back), to_hex(in));
            if (n > 0) {
                a[rng() % n] ^= std::byte(1);
                ASSERT_FALSE(d::gcm_open(fast, u8(nonce), u8(a), n, u8(a) + n, u8(aad), aad.size(), u8(back)));
            }
        }
    }
}

TEST(CryptoPaths_Tests, GcmShortSealAtEveryLengthAndAad) {
    // the one-pass seal of up to 64 bytes with up to 16 of AAD (arm64), on both sides of
    // both bounds, in place and apart, against the portable path
    std::mt19937_64 rng(34);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        d::GcmKey fast;
        d::gcm_setup(fast, u8(key), key_size);
        const d::GcmKey plain = portable_gcm(key);
        for (size_t n = 0; n <= 66; ++n) {
            for (size_t aad_size : {size_t(0), size_t(1), size_t(13), size_t(15), size_t(16), size_t(17), size_t(33)}) {
                SCOPED_TRACE(testing::Message() << key_size << " " << n << " " << aad_size);
                const bytes nonce = random_bytes(rng, 12), in = random_bytes(rng, n), aad = random_bytes(rng, aad_size);
                bytes a(n + 16), b(n + 16);
                d::gcm_seal(fast, u8(nonce), u8(in), n, u8(aad), aad.size(), u8(a));
                d::gcm_seal(plain, u8(nonce), u8(in), n, u8(aad), aad.size(), u8(b));
                ASSERT_EQ(to_hex(a), to_hex(b));
                bytes c(n + 16);
                std::copy(in.begin(), in.end(), c.begin());
                d::gcm_seal(fast, u8(nonce), u8(c), n, u8(aad), aad.size(), u8(c));   // in place
                ASSERT_EQ(to_hex(c), to_hex(b));
                bytes text(n), tag(16);
                d::gcm_seal_detached(fast, u8(nonce), u8(in), n, u8(aad), aad.size(), u8(text), u8(tag));
                text.insert(text.end(), tag.begin(), tag.end());
                ASSERT_EQ(to_hex(text), to_hex(b));
            }
        }
    }
}

TEST(CryptoPaths_Tests, GhashOnRandomBlocks) {
    std::mt19937_64 rng(33);
    for (int round = 0; round < 40; ++round) {
        const bytes h = random_bytes(rng, 16), data = random_bytes(rng, 16 * (rng() % 40));
        d::GhashKey plain, fast;
        d::ghash_init(plain, u8(h), d::AesPath::portable);
        d::AesEncryptKey probe;
        const bytes key = random_bytes(rng, 16);
        d::aes_setup(probe, u8(key), 16);   // the path this processor takes
        d::ghash_init(fast, u8(h), probe.path);
        d::GhashState sa, sb;
        d::ghash_start(sa);
        d::ghash_start(sb);
        d::ghash_blocks(plain, sa, u8(data), data.size() / 16);
        d::ghash_blocks(fast, sb, u8(data), data.size() / 16);
        unsigned char ta[16], tb[16];
        d::ghash_finish(sa, ta);
        d::ghash_finish(sb, tb);
        ASSERT_EQ(std::memcmp(ta, tb, 16), 0) << round;
    }
}

TEST(CryptoPaths_Tests, ChachaKeystream) {
    std::mt19937_64 rng(34);
    for (size_t n : sizes()) {
        SCOPED_TRACE(n);
        const bytes key = random_bytes(rng, 32), nonce = random_bytes(rng, 12), in = random_bytes(rng, n);
        d::ChachaState s;
        d::chacha_load(s, u8(key), u8(nonce));
        const uint32_t counter = uint32_t(rng() % 1000);
        bytes fast(n), plain(n);
        d::chacha_xor(s, counter, u8(in), u8(fast), n);
        unsigned char block[64];
        for (size_t at = 0; at < n; at += 64) {
            d::chacha_block(s, counter + uint32_t(at / 64), block);
            for (size_t i = at; i < n && i < at + 64; ++i) {
                plain[i] = std::byte(uint8_t(in[i]) ^ block[i - at]);
            }
        }
        ASSERT_EQ(to_hex(fast), to_hex(plain));
        // the AEAD's first blocks: block 0 and the text's first
        unsigned char ks[576], one[64];
        const size_t made = d::chacha_first_blocks(s, n, ks);
        for (size_t b = 0; b < made / 64; ++b) {
            d::chacha_block(s, uint32_t(b), one);
            ASSERT_EQ(std::memcmp(ks + 64 * b, one, 64), 0) << b;
        }
    }
}

// Poly1305's vector path (NEON's eight blocks a step, AVX2's four, from 16
// blocks) against the block-at-a-time one: every count of blocks from 0 to
// several steps past the path's start, random keys and keys and blocks of
// all ones (the limbs at their bounds, the accumulator near p), the 2^128
// bit on and off, and a message in calls of random counts after a few
// blocks (the powers made at the first group and kept for the next)
TEST(CryptoPaths_Tests, Poly1305VectorAgainstScalar) {
    std::mt19937_64 rng(37);
    const auto tags = [](const bytes& key, const bytes& msg, uint64_t high, const std::vector<size_t>& calls) {
        d::Poly1305 fast, slow;
        fast.init(u8(key));
        slow.init(u8(key));
        size_t at = 0;
        for (size_t k : calls) {
            fast.blocks(u8(msg) + 16 * at, k, high);
            slow.blocks_scalar(u8(msg) + 16 * at, k, high);
            at += k;
        }
        unsigned char a[16], b[16];
        fast.finish(a);
        slow.finish(b);
        return std::memcmp(a, b, 16) == 0;
    };
    for (int round = 0; round < 6; ++round) {
        SCOPED_TRACE(round);
        for (size_t n = 0; n <= 100; ++n) {
            SCOPED_TRACE(n);
            bytes key = random_bytes(rng, 32), msg = random_bytes(rng, 16 * n);
            if (round == 1 || round == 3) {
                std::fill(key.begin(), key.end(), std::byte(0xff));
            }
            if (round == 2 || round == 3) {
                std::fill(msg.begin(), msg.end(), std::byte(0xff));
            }
            const uint64_t high = round == 4 ? 0 : d::Poly1305::whole;
            std::vector<size_t> calls = {n};
            if (round == 5) {
                calls.clear();
                for (size_t left = n; left > 0;) {
                    const size_t k = std::min(left, size_t(rng() % 40));
                    calls.push_back(k);
                    left -= k;
                }
            }
            ASSERT_TRUE(tags(key, msg, high, calls));
        }
    }
    for (size_t n : {size_t(256), size_t(4095), size_t(65536 / 16 + 3)}) {
        bytes key = random_bytes(rng, 32), msg = random_bytes(rng, 16 * n);
        EXPECT_TRUE(tags(key, msg, d::Poly1305::whole, {n})) << n;
        EXPECT_TRUE(tags(key, msg, d::Poly1305::whole, {3, n - 3})) << n;
    }
}

namespace {
    // ChaCha20-Poly1305 (RFC 8439 §2.8) put together here from the portable
    // parts, a ChaCha20 block and Poly1305 a block at a time: block 0's
    // first 32 bytes the one-time key, the text XORed with the blocks from
    // 1, the tag over the aad and the ciphertext each padded to 16 bytes and
    // the two lengths
    bytes reference_seal(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad) {
        d::ChachaState s;
        d::chacha_load(s, u8(key), u8(nonce));
        unsigned char block[64];
        d::chacha_block(s, 0, block);
        d::Poly1305 mac;
        mac.init(block);
        bytes out(pt.size() + 16);
        for (size_t at = 0; at < pt.size(); at += 64) {
            d::chacha_block(s, uint32_t(1 + at / 64), block);
            for (size_t i = at; i < pt.size() && i < at + 64; ++i) {
                out[i] = std::byte(uint8_t(pt[i]) ^ block[i - at]);
            }
        }
        const auto padded = [&](const std::byte* p, size_t n) {
            for (size_t at = 0; at < n; at += 16) {
                unsigned char b[16] = {};
                std::memcpy(b, p + at, std::min<size_t>(16, n - at));
                mac.blocks_scalar(b, 1, d::Poly1305::whole);
            }
        };
        padded(aad.data(), aad.size());
        padded(out.data(), pt.size());
        unsigned char lengths[16];
        d::store_le64(lengths, aad.size());
        d::store_le64(lengths + 8, pt.size());
        mac.blocks_scalar(lengths, 1, d::Poly1305::whole);
        mac.finish(u8(out) + pt.size());
        return out;
    }
}

// The AEAD on this processor's paths (NEON's batches and its seal with
// Poly1305 between ChaCha20's rounds, x86's groups, the vector Poly1305)
// against the portable parts: every length to several steps of the
// stitched seal past the first batch and one more, aad of 0, 13 and 300
// bytes, sealed into another buffer and in place, opened both ways
TEST(CryptoPaths_Tests, ChachaPolyAgainstThePortableParts) {
    std::mt19937_64 rng(38);
    std::vector<size_t> lengths;
    for (size_t n = 0; n <= 2600; ++n) {
        lengths.push_back(n);
    }
    for (size_t n : {size_t(4031), size_t(4032), size_t(4033), size_t(65536 + 13), size_t(200000)}) {
        lengths.push_back(n);
    }
    for (size_t n : lengths) {
        SCOPED_TRACE(n);
        const bytes key = random_bytes(rng, 32), nonce = random_bytes(rng, 12), pt = random_bytes(rng, n);
        const bytes aad = random_bytes(rng, n % 3 == 0 ? 0 : n % 3 == 1 ? 13 : 300);
        const bytes want = reference_seal(key, nonce, pt, aad);
        crypto::chacha20_poly1305 a(key);
        bytes sealed(n + 16);
        ASSERT_EQ(a.seal_to(sealed, nonce, pt, aad), n + 16);
        ASSERT_EQ(to_hex(sealed), to_hex(want));
        bytes in_place = pt;
        in_place.resize(n + 16);
        ASSERT_EQ(a.seal_to(in_place, nonce, span<const byte>(in_place.data(), n), aad), n + 16);
        ASSERT_TRUE(in_place == want);
        bytes opened(n);
        auto m = a.open_to(opened, nonce, want, aad);
        ASSERT_TRUE(m.has_value());
        ASSERT_TRUE(opened == pt);
        auto k = a.open_to(in_place, nonce, in_place, aad);
        ASSERT_TRUE(k.has_value());
        ASSERT_TRUE(std::equal(pt.begin(), pt.end(), in_place.begin()));
        // the text and the result at offsets 1 to 15 of their buffers
        const size_t ia = 1 + n % 15, oa = 1 + (n * 7) % 15;
        bytes src(n + ia), dst(n + 16 + oa), back(n + ia);
        std::copy(pt.begin(), pt.end(), src.begin() + ptrdiff_t(ia));
        ASSERT_EQ(a.seal_to(span<byte>(dst.data() + oa, n + 16), nonce, span<const byte>(src.data() + ia, n), aad), n + 16);
        ASSERT_TRUE(std::equal(want.begin(), want.end(), dst.begin() + ptrdiff_t(oa)));
        ASSERT_TRUE(a.open_to(span<byte>(back.data() + ia, n), nonce, span<const byte>(dst.data() + oa, n + 16), aad).has_value());
        ASSERT_TRUE(std::equal(pt.begin(), pt.end(), back.begin() + ptrdiff_t(ia)));
    }
}

// What the kernels leave on the stack. The NEON kernels keep their round
// keys in registers, with no named memory to wipe (detail/aes_core.h,
// "Round keys in registers"). Here the stack below the caller is searched,
// after the call, for every 16-byte value those registers held, through
// stack_search.h (the call made with the caller's callee-saved registers
// zeroed, DESIGN 753; its conditions: an optimized build without a
// sanitizer), on arm64's NEON path. UBSan stays out (2026-10-15): its
// checks spill the kernels' vector registers (8 to 11 round keys found
// below the caller in every kernel but XTS, the same source clean in the
// plain Release build); sanitizer builds are not a target of this property
// (the release build is).
#if defined(SGCL_TEST_STACK_WORDS) && defined(SGCL_CRYPTO_NEON) && defined(SGCL_CRYPTO_ARM64)
#define SGCL_TEST_STACK_SEARCH 1
#endif

#if defined(SGCL_TEST_STACK_SEARCH)
namespace {
    using Lanes = std::array<uint32_t, 4>;   // a 16-byte window of the stack, 16-byte aligned

    Lanes lanes_of(const void* p) {
        Lanes v;
        std::memcpy(v.data(), p, 16);
        return v;
    }
}

// Every arm64 AES kernel, at each key size: no encryption or decryption
// round key below the caller after the call (the reviewer's probe, kept
// as a test so that a compiler change that spills them shows)
TEST(CryptoPaths_Tests, AesKernelsLeaveNoRoundKeyOnTheStack) {
    std::mt19937_64 rng(36);
    constexpr size_t blocks = 67;   // eight-block groups and single blocks after them
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        SCOPED_TRACE(key_size);
        const bytes key = random_bytes(rng, key_size), key2 = random_bytes(rng, key_size), nonce = random_bytes(rng, 12), aad = random_bytes(rng, 13),
                    in = random_bytes(rng, 16 * blocks);
        d::GcmKey g;
        d::gcm_setup(g, u8(key), key_size);
        if (g.aes.path != d::AesPath::arm64) {
            GTEST_SKIP() << "the processor has no AES instructions: the portable path, whose keys are bitsliced";
        }
        d::AesEncryptKey k;
        d::aes_setup(k, u8(key), key_size);
        d::AesDecryptKey dk;
        d::aes_setup_decrypt(dk, k);
        d::XtsKey x;
        d::aes_setup(x.data, u8(key), key_size);
        d::aes_setup_decrypt(x.data_decrypt, x.data);
        d::aes_setup(x.tweak, u8(key2), key_size);
        std::set<Lanes> values;
        for (unsigned r = 0; r <= k.rounds; ++r) {
            values.insert(lanes_of(&k.arm64.rk[r]));
            values.insert(lanes_of(&dk.arm64.rk[r]));
            values.insert(lanes_of(&x.tweak.arm64.rk[r]));
        }
        bytes out(16 * blocks), tag(16);
        unsigned char chain[16] = {}, iv[16] = {}, tweak[16] = {}, counter[16] = {};
        d::Counter c{1, 2};
        const auto check = [&](const char* kernel, const auto& f) {
            SCOPED_TRACE(kernel);
            EXPECT_EQ(stack_search::left_by(values, f), 0u);
        };
        // the search itself: round keys left in a stack array on purpose are found
        EXPECT_EQ(stack_search::left_by(values, [&] {
            uint8x16_t copy[15];
            for (unsigned r = 0; r <= k.rounds; ++r) {
                copy[r] = k.arm64.rk[r];
            }
            __asm__ __volatile__("" : : "r"(copy) : "memory");
        }), size_t(k.rounds + 1));
        check("gcm seal", [&] { d::gcm_seal_detached(g, u8(nonce), u8(in), in.size(), u8(aad), aad.size(), u8(out), u8(tag)); });
        check("gcm open", [&] { (void)d::gcm_open(g, u8(nonce), u8(out), out.size(), u8(tag), u8(aad), aad.size(), u8(out)); });
        check("ctr", [&] { d::aes_ctr_blocks<false>(k, c, u8(in), u8(out), blocks); });
        check("ctr32le", [&] { d::aes_ctr32le_blocks(k, counter, u8(in), u8(out), blocks); });
        check("cbc-mac", [&] { d::aes_cbc_mac(k, chain, u8(in), blocks); });
        check("ccm seal", [&] { d::aes_ccm_blocks<true>(k, c, chain, u8(in), u8(out), blocks); });
        check("ccm open", [&] { d::aes_ccm_blocks<false>(k, c, chain, u8(in), u8(out), blocks); });
        check("xts encrypt", [&] { d::aes_xts_blocks<true>(x, tweak, u8(in), u8(out), blocks); });
        check("xts decrypt", [&] { d::aes_xts_blocks<false>(x, tweak, u8(in), u8(out), blocks); });
        check("cbc encrypt", [&] { d::aes_cbc_encrypt(k, iv, u8(in), u8(out), blocks); });
        check("cbc decrypt", [&] { d::aes_cbc_decrypt(k, dk, iv, u8(in), u8(out), blocks); });
    }
}
#else
TEST(CryptoPaths_Tests, AesKernelsLeaveNoRoundKeyOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer on arm64's NEON path";
}
#endif

#if defined(SGCL_TEST_STACK_WORDS)
// The bitsliced key setup's words below the caller (crypto-wipes 2): each
// round key goes through bitslice and transpose_bytes8, whose words are the
// round key's bytes, their bits transposed, and its planes. The data path
// keeps those words unwiped; the key setup clears the stack under it once.
// Searched: every such 64-bit word of every round key (the bytes from the
// planes by unbitslice, the inverse), after the round keys' loading and
// after the whole portable key setup, at AES-128/192/256, on every processor
// (the bitsliced road is plain C++)
TEST(CryptoPaths_Tests, PortableKeySetupLeavesNoRoundKeyOnTheStack) {
    std::mt19937_64 rng(197);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        SCOPED_TRACE(key_size);
        const bytes key = random_bytes(rng, key_size);
        d::AesPortableKey k;
        d::aes_setup_portable(k, u8(key), key_size);
        unsigned char round_keys[16 * 15];
        std::set<uint64_t> words;
        for (unsigned r = 0; r <= k.rounds; ++r) {
            unsigned char four[64];
            d::unbitslice(k.rk[r], four);
            std::memcpy(round_keys + 16 * r, four, 16);
            for (int i = 0; i < 8; ++i) {
                words.insert(d::load_le64(four + 8 * i));
                words.insert(d::transpose_bits8(d::load_le64(four + 8 * i)));
                words.insert(k.rk[r][i]);
            }
        }
        // the search itself: the planes left in a stack array on purpose are
        // found, but for the top of the region, where the search's own frame
        // saves its registers (up to 96 bytes)
        const size_t planted = stack_search::left_by(words, [&] {
            std::array<d::Planes, 15> copy = k.rk;
            __asm__ __volatile__("" : : "r"(copy.data()) : "memory");
        });
        EXPECT_GE(planted, 8 * (k.rounds + 1) - 12);
        EXPECT_EQ(stack_search::left_by(words, [&] {
            d::AesPortableKey loaded;
            d::aes_portable_load_round_keys(loaded, round_keys, k.rounds);
            __asm__ __volatile__("" : : "r"(&loaded) : "memory");
            d::secure_zero_object(loaded);
        }), 0u) << "aes_portable_load_round_keys";
        EXPECT_EQ(stack_search::left_by(words, [&] {
            d::AesPortableKey set_up;
            d::aes_setup_portable(set_up, u8(key), key_size);
            __asm__ __volatile__("" : : "r"(&set_up) : "memory");
            d::secure_zero_object(set_up);
        }), 0u) << "aes_setup_portable";
        d::secure_zero_object(k);
    }
}
#else
TEST(CryptoPaths_Tests, PortableKeySetupLeavesNoRoundKeyOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer";
}
#endif

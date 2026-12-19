//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/ghash.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

// GCM (SP 800-38D §7) with a 96-bit IV: J0 = IV || 0^31 || 1; the text
// encrypted in counter mode from inc32(J0); the tag E(K, J0) XOR
// GHASH(A || pad || C || pad || len(A) || len(C)).
//
// Seal on arm64 and on x86-64's AES-NI (the key's path) is one pass: eight counter blocks through AES, XORed with
// the plaintext, stored, and the eight ciphertext blocks fed to GHASH from
// the registers, the AES of one group overlapping the GHASH of the last in
// the core's window. Open is two passes, deliberately: GHASH over the whole
// ciphertext first, the tag compared, and only then the counter mode that
// writes the plaintext. A one-pass open writes plaintext before it knows
// the tag, and a caller that reads the output after an error (or an output
// that is the input, opened in place) would see the text of a forgery.
namespace sgcl::inline v1::crypto::detail {
    struct GcmKey {
        AesEncryptKey aes;
        GhashKey ghash;
    };

    SGCL_INLINE_HOT void gcm_setup(GcmKey& k, const unsigned char* key, size_t key_size) noexcept {
        aes_setup(k.aes, key, key_size);
        unsigned char h[16] = {};
        aes_encrypt_block(k.aes, h, h);   // H = E(K, 0^128)
        ghash_init(k.ghash, h, k.aes.path);
        secure_zero(h, sizeof h);
    }

    SGCL_INLINE_HOT Counter gcm_j0(const unsigned char* nonce) noexcept {
        return {load_be64(nonce), uint64_t(load_be32(nonce + 8)) << 32 | 1};
    }

#if defined(SGCL_CRYPTO_ARM64)
    template<unsigned Rounds>
    SGCL_TARGET_ARM64_CRYPTO
    inline void gcm_seal_groups_r(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept {
        uint8x16_t rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.aes.arm64.rk[r];
        }
        uint64x2_t y = field_vector(s.y);
        for (; groups > 0; --groups) {
            uint8x16_t b[8];
            counter_blocks8<true>(c, b);
            aes_encrypt8<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                b[i] = veorq_u8(vld1q_u8(in + 16 * i), b[i]);
                vst1q_u8(out + 16 * i, b[i]);
            }
            ghash_eight(k.ghash.arm64, y, b);
            c = counter_add<true>(c, 8);
            in += 128;
            out += 128;
        }
        s.y = field_of(y);
        // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
    }

    // Groups of eight blocks encrypted and hashed in one pass
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    void gcm_seal_groups(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept;
#endif

#if defined(SGCL_CRYPTO_X86)
    template<unsigned Rounds>
    SGCL_TARGET_X86_AES
    inline void gcm_seal_groups_x86_r(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept {
        __m128i rk[15];
        for (unsigned r = 0; r <= Rounds; ++r) {
            rk[r] = k.aes.x86.rk[r];
        }
        __m128i y = field_vector_x86(s.y);
        for (; groups > 0; --groups) {
            __m128i b[8];
            counter_blocks8_x86<true>(c, b);
            aes_encrypt8_x86<Rounds>(rk, b);
            for (int i = 0; i < 8; ++i) {
                b[i] = _mm_xor_si128(load128(in + 16 * i), b[i]);
                store128(out + 16 * i, b[i]);
            }
            ghash_eight_x86(k.ghash.x86, y, b);
            c = counter_add<true>(c, 8);
            in += 128;
            out += 128;
        }
        s.y = field_of_x86(y);
        secure_zero_object(rk);
    }

    SGCL_API SGCL_TARGET_X86_AES
    void gcm_seal_groups_x86(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept;
#endif

    // The last bytes that do not fill a block: one block of keystream,
    // as much of it as there is text
    SGCL_INLINE_HOT void gcm_ctr_tail(const GcmKey& k, Counter c, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        unsigned char block[16] = {};
        sgcl::detail::copy_bytes(block, in, n);
        aes_ctr_blocks<true>(k.aes, c, block, block, 1);
        sgcl::detail::copy_bytes(out, block, n);
        secure_zero(block, sizeof block);
    }

#if defined(SGCL_CRYPTO_ARM64)
    // A message of at most 64 bytes with at most 16 bytes of AAD (a record,
    // a packet, a token) sealed in one pass on arm64: the tag mask and the
    // counter blocks through AES side by side, and the AAD, the ciphertext
    // and the lengths summed through GHASH unreduced, H^m..H, with one
    // reduction. The general way below hashes them as four chains, each a
    // call where the compiler leaves ghash_blocks_arm64 and
    // aes_ctr_blocks_arm64_r out of line (aes128gcm-seal.16 9 % slower than
    // the header-only build). Melts into its caller where the target promises
    // the crypto extensions (macOS on Apple silicon); one call elsewhere.
#if defined(__ARM_FEATURE_AES) && defined(__ARM_FEATURE_SHA2) && defined(__ARM_FEATURE_CRC32)
#define SGCL_GCM_SHORT SGCL_INLINE_ARM64_CRYPTO
#else
#define SGCL_GCM_SHORT SGCL_TARGET_ARM64_CRYPTO inline
#endif
    template<unsigned Blocks>
    SGCL_GCM_SHORT void gcm_seal_short_arm64_b(const GcmKey& k, Counter j0, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size,
                                               unsigned char* out, unsigned char* tag_out) noexcept {
        const AesArm64Key& a = k.aes.arm64;
        uint8x16_t b[Blocks + 1];   // b[0] the tag mask E(K, J0), then the keystream
        for (unsigned i = 0; i <= Blocks; ++i) {
            b[i] = counter_vector(counter_add<true>(j0, i));
        }
        const unsigned rounds = a.rounds;
        for (unsigned r = 0; r + 1 < rounds; ++r) {
            const uint8x16_t key = a.rk[r];
            for (unsigned i = 0; i <= Blocks; ++i) {
                b[i] = vaesmcq_u8(vaeseq_u8(b[i], key));
            }
        }
        for (unsigned i = 0; i <= Blocks; ++i) {
            b[i] = veorq_u8(vaeseq_u8(b[i], a.rk[rounds - 1]), a.rk[rounds]);
        }
        uint64x2_t x[Blocks + 2];   // the AAD's block, the ciphertext's, the lengths
        unsigned m = 0;
        if (aad_size > 0) {
            unsigned char t[16] = {};
            sgcl::detail::copy_bytes(t, aad, aad_size);
            x[m++] = to_field(vld1q_u8(t));
        }
        const size_t whole = n / 16;
        for (size_t i = 0; i < whole; ++i) {
            const uint8x16_t c = veorq_u8(vld1q_u8(in + 16 * i), b[i + 1]);
            vst1q_u8(out + 16 * i, c);
            x[m++] = to_field(c);
        }
        if (const size_t rest = n - 16 * whole) {
            unsigned char t[16] = {};
            sgcl::detail::copy_bytes(t, in + 16 * whole, rest);
            const uint8x16_t lanes = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
            const uint8x16_t c = vandq_u8(veorq_u8(vld1q_u8(t), b[whole + 1]), vcltq_u8(lanes, vdupq_n_u8(uint8_t(rest))));   // padded with zeros
            vst1q_u8(t, c);
            sgcl::detail::copy_bytes(out + 16 * whole, t, rest);
            secure_zero(t, sizeof t);
            x[m++] = to_field(c);
        }
        unsigned char lengths[16];
        store_be64(lengths, uint64_t(aad_size) * 8);
        store_be64(lengths + 8, uint64_t(n) * 8);
        x[m++] = to_field(vld1q_u8(lengths));
        const uint64x2_t y = ghash_many(k.ghash.arm64, x, m, vdupq_n_u64(0));   // Y starts at zero
        vst1q_u8(tag_out, veorq_u8(from_field(y), b[0]));
        secure_zero_object(b);   // the tag mask and the keystream, as the general way wipes its mask
    }

#undef SGCL_GCM_SHORT
#endif

    // The whole seal: the tag mask, the AAD, the groups of eight blocks
    // (out of line, Groups) and the blocks and bytes after them, the tag.
    // Inline without the groups for a message shorter than a group, so
    // that a short message is sealed with no call: a call per message and
    // per block made a 16-byte seal 15 % slower (DESIGN 572)
    template<bool Groups>
    SGCL_INLINE_HOT void gcm_seal_body(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size,
                                       unsigned char* out, unsigned char* tag_out) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (n <= 64 && aad_size <= 16 && k.aes.path == AesPath::arm64) {
            if (n <= 16) {
                gcm_seal_short_arm64_b<1>(k, gcm_j0(nonce), in, n, aad, aad_size, out, tag_out);
            } else {
                gcm_seal_short_arm64_b<4>(k, gcm_j0(nonce), in, n, aad, aad_size, out, tag_out);
            }
            return;
        }
#endif
        const Counter j0 = gcm_j0(nonce);
        unsigned char mask[16];
        store_counter(mask, j0);
        aes_encrypt_block(k.aes, mask, mask);
        Counter c = counter_add<true>(j0, 1);
        GhashState s;
        ghash_start(s);
        ghash_padded(k.ghash, s, aad, aad_size);
        size_t blocks = n / 16;
        size_t done = 0;
#if defined(SGCL_CRYPTO_ARM64)
        if (Groups && k.aes.path == AesPath::arm64) {
            size_t groups = blocks / 8;
            gcm_seal_groups(k, c, s, in, out, groups);
            done = groups * 128;
            blocks -= groups * 8;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (Groups && k.aes.path == AesPath::x86) {
            size_t groups = blocks / 8;
            gcm_seal_groups_x86(k, c, s, in, out, groups);
            done = groups * 128;
            blocks -= groups * 8;
        }
#endif
        aes_ctr_blocks<true>(k.aes, c, in + done, out + done, blocks);
        ghash_blocks(k.ghash, s, out + done, blocks);
        done += blocks * 16;
        if (done < n) {
            gcm_ctr_tail(k, c, in + done, out + done, n - done);
            ghash_padded(k.ghash, s, out + done, n - done);
        }
        ghash_lengths(k.ghash, s, aad_size, n);
        ghash_finish_masked(s, mask, tag_out);
        secure_zero(mask, sizeof mask);
        secure_zero_object(s);
    }

    // n bytes of in sealed into out (n bytes, which may be in) and their
    // tag into tag (16 bytes, apart from out's n): CMS's
    // AuthEnvelopedData and JWE keep the tag apart from the ciphertext
    SGCL_API void gcm_seal_detached(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size,
                                    unsigned char* out, unsigned char* tag) noexcept;

    // n bytes of in sealed into out (n + 16 bytes: the text, then the
    // tag); out may be in
    SGCL_INLINE_HOT void gcm_seal(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept {
        if (n < 128) {
            gcm_seal_body<false>(k, nonce, in, n, aad, aad_size, out, out + n);
        } else {
            gcm_seal_detached(k, nonce, in, n, aad, aad_size, out, out + n);
        }
    }

    // n bytes of ciphertext and their tag checked, then opened into out
    // (which may be in); false, with out's n bytes zeroed, when the tag
    // does not match
    SGCL_API bool gcm_open(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept;
}

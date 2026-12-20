//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-OCB (sgcl/crypto/ocb.h), written from RFC 7253 §4
#include <sgcl/crypto/ocb.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstdint>
#include <cstring>
#include <string>

namespace sgcl::inline v1::crypto {
    namespace {
        using detail::AesDecryptKey;
        using detail::AesEncryptKey;
        using detail::AesPath;
        using Table = const unsigned char (*)[16];

        // What a run of whole blocks does: encrypt (the checksum of the
        // plaintext in acc), decrypt (the checksum of what it writes) or
        // HASH of the additional data (the XOR of the cipher's outputs in
        // acc, nothing written)
        enum Mode { encrypt, decrypt, hash };

        // double(S) of RFC 7253 §2: S·x in GF(2^128), the block read
        // big-endian, 0x87 XORed in when a bit leaves the top
        void twice(const unsigned char* in, unsigned char* out) noexcept {
            uint64_t hi = detail::load_be64(in), lo = detail::load_be64(in + 8);
            const uint64_t carry = hi >> 63;
            hi = hi << 1 | lo >> 63;
            lo = lo << 1 ^ (uint64_t(0x87) & (uint64_t(0) - carry));
            detail::store_be64(out, hi);
            detail::store_be64(out + 8, lo);
        }

        SGCL_INLINE_HOT void xor16(unsigned char* a, const unsigned char* b) noexcept {
            detail::store_le64(a, detail::load_le64(a) ^ detail::load_le64(b));
            detail::store_le64(a + 8, detail::load_le64(a + 8) ^ detail::load_le64(b + 8));
        }

        // L_ntz(i): the table holds L_* and L_$ first
        SGCL_INLINE_HOT const unsigned char* l_of(Table l, uint64_t i) noexcept {
            return l[2 + __builtin_ctzll(i)];
        }

#if defined(SGCL_CRYPTO_ARM64)
        // n whole blocks from block index i: eight through the rounds
        // together, the offsets XORed on the vector unit beside them
        template<unsigned Rounds, Mode M>
        SGCL_TARGET_ARM64_CRYPTO
        void blocks_arm64_r(const uint8x16_t* keys, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            uint8x16_t rk[15];
            for (unsigned r = 0; r <= Rounds; ++r) {
                rk[r] = keys[r];
            }
            uint8x16_t off = vld1q_u8(offset), sum = vld1q_u8(acc);
            while (n >= 8) {
                uint8x16_t b[8], o[8];
                for (int j = 0; j < 8; ++j) {
                    off = veorq_u8(off, vld1q_u8(l_of(l, i + j)));
                    o[j] = off;
                    const uint8x16_t x = vld1q_u8(in + 16 * j);
                    if constexpr (M == encrypt) {
                        sum = veorq_u8(sum, x);
                    }
                    b[j] = veorq_u8(x, off);
                }
                if constexpr (M == decrypt) {
                    detail::aes_decrypt8<Rounds>(rk, b);
                } else {
                    detail::aes_encrypt8<Rounds>(rk, b);
                }
                for (int j = 0; j < 8; ++j) {
                    if constexpr (M == hash) {
                        sum = veorq_u8(sum, b[j]);
                    } else {
                        const uint8x16_t r = veorq_u8(b[j], o[j]);
                        if constexpr (M == decrypt) {
                            sum = veorq_u8(sum, r);
                        }
                        vst1q_u8(out + 16 * j, r);
                    }
                }
                in += 128;
                if constexpr (M != hash) {
                    out += 128;
                }
                i += 8;
                n -= 8;
            }
            for (; n > 0; --n, ++i) {
                off = veorq_u8(off, vld1q_u8(l_of(l, i)));
                const uint8x16_t x = vld1q_u8(in);
                if constexpr (M == encrypt) {
                    sum = veorq_u8(sum, x);
                }
                uint8x16_t s = veorq_u8(x, off);
                for (unsigned r = 0; r + 1 < Rounds; ++r) {
                    s = M == decrypt ? vaesimcq_u8(vaesdq_u8(s, rk[r])) : vaesmcq_u8(vaeseq_u8(s, rk[r]));
                }
                s = veorq_u8(M == decrypt ? vaesdq_u8(s, rk[Rounds - 1]) : vaeseq_u8(s, rk[Rounds - 1]), rk[Rounds]);
                if constexpr (M == hash) {
                    sum = veorq_u8(sum, s);
                } else {
                    const uint8x16_t r = veorq_u8(s, off);
                    if constexpr (M == decrypt) {
                        sum = veorq_u8(sum, r);
                    }
                    vst1q_u8(out, r);
                    out += 16;
                }
                in += 16;
            }
            vst1q_u8(offset, off);
            vst1q_u8(acc, sum);
            // rk in registers: nothing to wipe (aes_core.h, "Round keys in registers")
        }

        template<Mode M>
        SGCL_TARGET_ARM64_CRYPTO
        void blocks_arm64(const uint8x16_t* keys, unsigned rounds, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            switch (rounds) {
                case 10: blocks_arm64_r<10, M>(keys, l, offset, acc, i, in, out, n); break;
                case 12: blocks_arm64_r<12, M>(keys, l, offset, acc, i, in, out, n); break;
                default: blocks_arm64_r<14, M>(keys, l, offset, acc, i, in, out, n); break;
            }
        }
#endif

#if defined(SGCL_CRYPTO_X86)
        // The arm64 road on AES-NI (written from it; compiled and measured
        // on an x86-64 machine)
        template<unsigned Rounds, Mode M>
        SGCL_TARGET_X86_AES
        void blocks_x86_r(const __m128i* keys, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            __m128i rk[15];
            for (unsigned r = 0; r <= Rounds; ++r) {
                rk[r] = keys[r];
            }
            __m128i off = detail::load128(offset), sum = detail::load128(acc);
            while (n >= 8) {
                __m128i b[8], o[8];
                for (int j = 0; j < 8; ++j) {
                    off = _mm_xor_si128(off, detail::load128(l_of(l, i + j)));
                    o[j] = off;
                    const __m128i x = detail::load128(in + 16 * j);
                    if constexpr (M == encrypt) {
                        sum = _mm_xor_si128(sum, x);
                    }
                    b[j] = _mm_xor_si128(x, off);
                }
                if constexpr (M == decrypt) {
                    detail::aes_decrypt8_x86<Rounds>(rk, b);
                } else {
                    detail::aes_encrypt8_x86<Rounds>(rk, b);
                }
                for (int j = 0; j < 8; ++j) {
                    if constexpr (M == hash) {
                        sum = _mm_xor_si128(sum, b[j]);
                    } else {
                        const __m128i r = _mm_xor_si128(b[j], o[j]);
                        if constexpr (M == decrypt) {
                            sum = _mm_xor_si128(sum, r);
                        }
                        detail::store128(out + 16 * j, r);
                    }
                }
                in += 128;
                if constexpr (M != hash) {
                    out += 128;
                }
                i += 8;
                n -= 8;
            }
            for (; n > 0; --n, ++i) {
                off = _mm_xor_si128(off, detail::load128(l_of(l, i)));
                const __m128i x = detail::load128(in);
                if constexpr (M == encrypt) {
                    sum = _mm_xor_si128(sum, x);
                }
                __m128i s = _mm_xor_si128(_mm_xor_si128(x, off), rk[0]);
                for (unsigned r = 1; r < Rounds; ++r) {
                    s = M == decrypt ? _mm_aesdec_si128(s, rk[r]) : _mm_aesenc_si128(s, rk[r]);
                }
                s = M == decrypt ? _mm_aesdeclast_si128(s, rk[Rounds]) : _mm_aesenclast_si128(s, rk[Rounds]);
                if constexpr (M == hash) {
                    sum = _mm_xor_si128(sum, s);
                } else {
                    const __m128i r = _mm_xor_si128(s, off);
                    if constexpr (M == decrypt) {
                        sum = _mm_xor_si128(sum, r);
                    }
                    detail::store128(out, r);
                    out += 16;
                }
                in += 16;
            }
            detail::store128(offset, off);
            detail::store128(acc, sum);
            detail::secure_zero(rk, sizeof rk);
        }

        template<Mode M>
        SGCL_TARGET_X86_AES
        void blocks_x86(const __m128i* keys, unsigned rounds, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            switch (rounds) {
                case 10: blocks_x86_r<10, M>(keys, l, offset, acc, i, in, out, n); break;
                case 12: blocks_x86_r<12, M>(keys, l, offset, acc, i, in, out, n); break;
                default: blocks_x86_r<14, M>(keys, l, offset, acc, i, in, out, n); break;
            }
        }
#endif

#if defined(SGCL_CRYPTO_ARM64)
        SGCL_TARGET_ARM64_CRYPTO
        void encrypt2_arm64(const detail::AesArm64Key& k, unsigned char* a, unsigned char* b) noexcept {
            uint8x16_t x = vld1q_u8(a), y = vld1q_u8(b);
            const unsigned n = k.rounds;
            for (unsigned r = 0; r + 1 < n; ++r) {
                x = vaesmcq_u8(vaeseq_u8(x, k.rk[r]));
                y = vaesmcq_u8(vaeseq_u8(y, k.rk[r]));
            }
            vst1q_u8(a, veorq_u8(vaeseq_u8(x, k.rk[n - 1]), k.rk[n]));
            vst1q_u8(b, veorq_u8(vaeseq_u8(y, k.rk[n - 1]), k.rk[n]));
        }
#endif

#if defined(SGCL_CRYPTO_ARM64)
        // A short message on the vector unit (arm64): the same steps as
        // short_message below, every block a register from its load to its
        // store (a block written in pieces and read whole stalls the load),
        // the round count a template parameter so that the rounds unroll
        template<unsigned Rounds, Mode M>
        SGCL_TARGET_ARM64_CRYPTO
        void short_arm64_r(const detail::AesArm64Key& k, const detail::AesArm64DecryptKey& d, Table l, const unsigned char* nb_bytes, unsigned bottom,
                           const unsigned char* ad_bytes, bool has_ad, const unsigned char* in, size_t n, unsigned char* out, unsigned char* full_tag) noexcept {
            auto enc2 = [&](uint8x16_t& a, uint8x16_t& b) SGCL_INLINE_ARM64_CRYPTO {
                for (unsigned r = 0; r + 1 < Rounds; ++r) {
                    a = vaesmcq_u8(vaeseq_u8(a, k.rk[r]));
                    b = vaesmcq_u8(vaeseq_u8(b, k.rk[r]));
                }
                a = veorq_u8(vaeseq_u8(a, k.rk[Rounds - 1]), k.rk[Rounds]);
                b = veorq_u8(vaeseq_u8(b, k.rk[Rounds - 1]), k.rk[Rounds]);
            };
            auto enc1 = [&](uint8x16_t a) SGCL_INLINE_ARM64_CRYPTO {
                for (unsigned r = 0; r + 1 < Rounds; ++r) {
                    a = vaesmcq_u8(vaeseq_u8(a, k.rk[r]));
                }
                return veorq_u8(vaeseq_u8(a, k.rk[Rounds - 1]), k.rk[Rounds]);
            };
            uint8x16_t ktop = vld1q_u8(nb_bytes), hash = vdupq_n_u8(0);
            if (has_ad) {
                hash = vld1q_u8(ad_bytes);
                enc2(ktop, hash);
            } else {
                ktop = enc1(ktop);
            }
            // Offset_0: Stretch's 128 bits from bit bottom, the words big-endian
            const uint64x2_t w = vreinterpretq_u64_u8(vrev64q_u8(ktop));
            const uint64_t s0 = vgetq_lane_u64(w, 0), s1 = vgetq_lane_u64(w, 1);
            const uint64_t s2 = s0 ^ (s0 << 8 | s1 >> 56);
            uint64_t o0 = s0, o1 = s1;
            if (bottom != 0) {   // the nonce's: public
                o0 = s0 << bottom | s1 >> (64 - bottom);
                o1 = s1 << bottom | s2 >> (64 - bottom);
            }
            uint8x16_t offset = vrev64q_u8(vreinterpretq_u8_u64(vcombine_u64(vcreate_u64(o0), vcreate_u64(o1))));
            const uint8x16_t l_star = vld1q_u8(l[0]), l_dollar = vld1q_u8(l[1]);
            uint8x16_t tag;
            if (n == 16) {
                offset = veorq_u8(offset, vld1q_u8(l[2]));   // Offset_1
                const uint8x16_t x = veorq_u8(vld1q_u8(in), offset);
                if constexpr (M == encrypt) {
                    uint8x16_t c = x;
                    tag = veorq_u8(x, l_dollar);   // P ⊕ O ⊕ L_$
                    enc2(c, tag);
                    vst1q_u8(out, veorq_u8(c, offset));
                } else {
                    uint8x16_t p = x;
                    for (unsigned r = 0; r + 1 < Rounds; ++r) {
                        p = vaesimcq_u8(vaesdq_u8(p, d.rk[r]));
                    }
                    p = veorq_u8(veorq_u8(vaesdq_u8(p, d.rk[Rounds - 1]), d.rk[Rounds]), offset);
                    vst1q_u8(out, p);
                    tag = enc1(veorq_u8(veorq_u8(p, offset), l_dollar));
                }
            } else if (n != 0) {
                offset = veorq_u8(offset, l_star);   // Offset_*
                unsigned char buf[16] = {};
                if constexpr (M == encrypt) {
                    sgcl::detail::copy_bytes(buf, in, n);
                    buf[n] = 0x80;
                    uint8x16_t pad = offset;
                    tag = veorq_u8(veorq_u8(vld1q_u8(buf), offset), l_dollar);
                    enc2(pad, tag);
                    vst1q_u8(buf, pad);
                    for (size_t j = 0; j < n; ++j) {
                        out[j] = (unsigned char)(in[j] ^ buf[j]);
                    }
                } else {
                    vst1q_u8(buf, enc1(offset));
                    for (size_t j = 0; j < n; ++j) {
                        buf[j] = (unsigned char)(in[j] ^ buf[j]);
                    }
                    sgcl::detail::copy_bytes(out, buf, n);
                    sgcl::detail::fill_bytes_read_back(buf + n, 0, 16 - n);
                    buf[n] = 0x80;
                    tag = enc1(veorq_u8(veorq_u8(vld1q_u8(buf), offset), l_dollar));
                }
                detail::secure_zero(buf, sizeof buf);
            } else {
                tag = enc1(veorq_u8(offset, l_dollar));   // the checksum zero
            }
            vst1q_u8(full_tag, veorq_u8(tag, hash));
            // the registers die here; the stack held only buf, wiped
        }

        template<Mode M>
        SGCL_TARGET_ARM64_CRYPTO
        void short_arm64(const detail::AesArm64Key& k, const detail::AesArm64DecryptKey& d, Table l, const unsigned char* nb, unsigned bottom,
                         const unsigned char* ad, bool has_ad, const unsigned char* in, size_t n, unsigned char* out, unsigned char* full_tag) noexcept {
            switch (k.rounds) {
                case 10: short_arm64_r<10, M>(k, d, l, nb, bottom, ad, has_ad, in, n, out, full_tag); break;
                case 12: short_arm64_r<12, M>(k, d, l, nb, bottom, ad, has_ad, in, n, out, full_tag); break;
                default: short_arm64_r<14, M>(k, d, l, nb, bottom, ad, has_ad, in, n, out, full_tag); break;
            }
        }
#endif

#if defined(SGCL_CRYPTO_X86)
        SGCL_TARGET_X86_AES
        void encrypt2_x86(const detail::AesX86Key& k, unsigned char* a, unsigned char* b) noexcept {
            const __m128i* rk = k.rk.data();
            __m128i x = _mm_xor_si128(detail::load128(a), rk[0]), y = _mm_xor_si128(detail::load128(b), rk[0]);
            for (unsigned r = 1; r < k.rounds; ++r) {
                x = _mm_aesenc_si128(x, rk[r]);
                y = _mm_aesenc_si128(y, rk[r]);
            }
            detail::store128(a, _mm_aesenclast_si128(x, rk[k.rounds]));
            detail::store128(b, _mm_aesenclast_si128(y, rk[k.rounds]));
        }
#endif

        // The bitsliced cipher, four blocks at a time
        template<Mode M>
        void blocks_portable(const detail::AesPortableKey& k, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            unsigned char b[64] = {}, o[64] = {};
            while (n > 0) {
                const size_t m = n < 4 ? n : 4;
                for (size_t j = 0; j < m; ++j) {
                    xor16(offset, l_of(l, i + j));
                    std::memcpy(o + 16 * j, offset, 16);
                    if constexpr (M == encrypt) {
                        xor16(acc, in + 16 * j);
                    }
                    for (int t = 0; t < 16; ++t) {
                        b[16 * j + t] = (unsigned char)(in[16 * j + t] ^ offset[t]);
                    }
                }
                if constexpr (M == decrypt) {
                    detail::aes_portable_decrypt4(k, b, b);
                } else {
                    detail::aes_portable_encrypt4(k, b, b);
                }
                for (size_t j = 0; j < m; ++j) {
                    if constexpr (M == hash) {
                        xor16(acc, b + 16 * j);
                    } else {
                        for (int t = 0; t < 16; ++t) {
                            out[16 * j + t] = (unsigned char)(b[16 * j + t] ^ o[16 * j + t]);
                        }
                        if constexpr (M == decrypt) {
                            xor16(acc, out + 16 * j);
                        }
                    }
                }
                in += 16 * m;
                if constexpr (M != hash) {
                    out += 16 * m;
                }
                i += m;
                n -= m;
            }
            detail::secure_zero(b, sizeof b);
            detail::secure_zero(o, sizeof o);
        }

        // n whole blocks from block index i (the first of a message is 1)
        // on the key's path; offset and acc carried from block to block
        template<Mode M>
        void blocks(const AesEncryptKey& k, [[maybe_unused]] const AesDecryptKey& d, Table l, unsigned char* offset, unsigned char* acc, uint64_t i, const unsigned char* in, unsigned char* out, size_t n) noexcept {
            if (n == 0) {
                return;
            }
#if defined(SGCL_CRYPTO_ARM64)
            if (k.path == AesPath::arm64) {
                blocks_arm64<M>(M == decrypt ? d.arm64.rk.data() : k.arm64.rk.data(), k.rounds, l, offset, acc, i, in, out, n);
                return;
            }
#endif
#if defined(SGCL_CRYPTO_X86)
            if (k.path == AesPath::x86) {
                blocks_x86<M>(M == decrypt ? d.x86.rk.data() : k.x86.rk.data(), k.rounds, l, offset, acc, i, in, out, n);
                return;
            }
#endif
            blocks_portable<M>(k.portable, l, offset, acc, i, in, out, n);
        }

        // HASH(K, A) of §4.1 into sum
        void hash_of(const AesEncryptKey& k, const AesDecryptKey& d, Table l, const unsigned char* a, size_t n, unsigned char* sum) noexcept {
            unsigned char offset[16] = {};
            const size_t m = n / 16;
            blocks<hash>(k, d, l, offset, sum, 1, a, nullptr, m);
            const size_t rest = n % 16;
            if (rest != 0) {
                xor16(offset, l[0]);
                unsigned char x[16] = {};
                sgcl::detail::copy_bytes(x, a + 16 * m, rest);
                x[rest] = 0x80;
                xor16(x, offset);
                detail::aes_encrypt_block(k, x, x);
                xor16(sum, x);
                detail::secure_zero(x, sizeof x);
            }
            detail::secure_zero(offset, sizeof offset);
        }

        // Offset_0 of §4.2 from the nonce: Ktop = E(the nonce block with
        // its last six bits cleared), Stretch = Ktop || (Ktop[1..64] ⊕
        // Ktop[9..72]), Offset_0 = Stretch[1 + bottom .. 128 + bottom]
        void first_offset(const AesEncryptKey& k, size_t tag, const unsigned char* nonce, size_t nonce_size, unsigned char* offset) noexcept {
            unsigned char nb[16] = {};
            nb[0] = (unsigned char)((tag * 8 % 128) << 1);
            sgcl::detail::copy_bytes(nb + 16 - nonce_size, nonce, nonce_size);
            nb[15 - nonce_size] |= 1;
            const unsigned bottom = nb[15] & 63;
            nb[15] &= 0xc0;
            unsigned char stretch[25];
            detail::aes_encrypt_block(k, nb, stretch);
            for (int j = 0; j < 8; ++j) {
                stretch[16 + j] = (unsigned char)(stretch[j] ^ stretch[j + 1]);
            }
            stretch[24] = 0;
            const unsigned whole = bottom / 8, bits = bottom % 8;
            for (unsigned j = 0; j < 16; ++j) {
                // bits == 0: the second byte shifted out entirely (>> 8 of a byte is 0)
                offset[j] = (unsigned char)(stretch[whole + j] << bits | unsigned(stretch[whole + j + 1]) >> (8 - bits));
            }
            detail::secure_zero(stretch, sizeof stretch);
            detail::secure_zero(nb, sizeof nb);
        }

        // --- messages of one block and additional data of one block ---------------

        // Two blocks through the cipher together, in place: the hardware
        // pipelines them (two of OCB's four calls on a short message are
        // independent of the other two), the bitsliced path takes both in
        // one call of four
        void encrypt2(const AesEncryptKey& k, unsigned char* a, unsigned char* b) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
            if (k.path == AesPath::arm64) {
                encrypt2_arm64(k.arm64, a, b);
                return;
            }
#endif
#if defined(SGCL_CRYPTO_X86)
            if (k.path == AesPath::x86) {
                encrypt2_x86(k.x86, a, b);
                return;
            }
#endif
            unsigned char four[64] = {};
            std::memcpy(four, a, 16);
            std::memcpy(four + 16, b, 16);
            detail::aes_portable_encrypt4(k.portable, four, four);
            std::memcpy(a, four, 16);
            std::memcpy(b, four + 16, 16);
            detail::secure_zero(four, sizeof four);
        }

        // Offset_0 from Ktop (§4.2): the 128 bits of Stretch = Ktop ||
        // (Ktop[1..64] ⊕ Ktop[9..72]) from bit bottom, on 64-bit words
        void offset_of(const unsigned char* ktop, unsigned bottom, unsigned char* offset) noexcept {
            const uint64_t s0 = detail::load_be64(ktop), s1 = detail::load_be64(ktop + 8);
            const uint64_t s2 = s0 ^ (s0 << 8 | s1 >> 56);
            uint64_t o0 = s0, o1 = s1;
            if (bottom != 0) {   // the nonce's: public
                o0 = s0 << bottom | s1 >> (64 - bottom);
                o1 = s1 << bottom | s2 >> (64 - bottom);
            }
            detail::store_be64(offset, o0);
            detail::store_be64(offset + 8, o1);
        }

        // The nonce's block (§4.2: the tag's length, the nonce after a 1
        // bit) with its bottom six bits cleared, and those bits
        unsigned nonce_block(size_t tag, const unsigned char* nonce, size_t nonce_size, unsigned char* nb) noexcept {
            std::memset(nb, 0, 16);
            nb[0] = (unsigned char)((tag * 8 % 128) << 1);
            sgcl::detail::copy_bytes(nb + 16 - nonce_size, nonce, nonce_size);
            nb[15 - nonce_size] |= 1;
            const unsigned bottom = nb[15] & 63;
            nb[15] &= 0xc0;
            return bottom;
        }

        // A message of at most one block and additional data of at most
        // one: Ktop and the data's block through the cipher together, then
        // (seal) the message's block and the tag together, so that two
        // rounds of the cipher's latency do what four did. out: n bytes and
        // the full tag (16)
        template<Mode M>
        void short_message(const AesEncryptKey& k, const AesDecryptKey& d, Table l, size_t tag, const unsigned char* nonce, size_t nonce_size,
                           const unsigned char* aad, size_t aad_size, const unsigned char* in, size_t n, unsigned char* out, unsigned char* full_tag) noexcept {
            unsigned char nb[16], ad[16] = {}, offset[16], x[16], t[16];
            const unsigned bottom = nonce_block(tag, nonce, nonce_size, nb);
            // HASH (§4.1) of one block: Offset_1 = L_0 for a whole one, L_* for a part
            if (aad_size != 0) {
                sgcl::detail::copy_bytes(ad, aad, aad_size);
                if (aad_size < 16) {
                    ad[aad_size] = 0x80;
                }
                xor16(ad, aad_size == 16 ? l[2] : l[0]);
            }
#if defined(SGCL_CRYPTO_ARM64)
            if (k.path == AesPath::arm64) {
                short_arm64<M>(k.arm64, d.arm64, l, nb, bottom, ad, aad_size != 0, in, n, out, full_tag);
                detail::secure_zero(ad, sizeof ad);
                detail::secure_zero(nb, sizeof nb);
                return;
            }
#endif
            if (aad_size != 0) {
                encrypt2(k, nb, ad);
            } else {
                detail::aes_encrypt_block(k, nb, nb);
            }
            offset_of(nb, bottom, offset);
            if (n == 16) {
                xor16(offset, l[2]);   // Offset_1
                std::memcpy(x, in, 16);
                xor16(x, offset);
                if constexpr (M == encrypt) {
                    // C = E(P ⊕ O) ⊕ O beside the tag E(P ⊕ O ⊕ L_$)
                    std::memcpy(t, x, 16);
                    xor16(t, l[1]);
                    encrypt2(k, x, t);
                    xor16(x, offset);
                    std::memcpy(out, x, 16);
                } else {
                    detail::aes_decrypt_block(k, d, x, x);
                    xor16(x, offset);
                    std::memcpy(out, x, 16);
                    xor16(x, offset);
                    xor16(x, l[1]);
                    detail::aes_encrypt_block(k, x, t);
                }
            } else if (n != 0) {
                xor16(offset, l[0]);   // Offset_*
                unsigned char check[16] = {};
                if constexpr (M == encrypt) {
                    // Pad = E(O) beside the tag E(P || 1 0* ⊕ O ⊕ L_$)
                    sgcl::detail::copy_bytes(check, in, n);
                    check[n] = 0x80;
                    std::memcpy(x, offset, 16);
                    std::memcpy(t, check, 16);
                    xor16(t, offset);
                    xor16(t, l[1]);
                    encrypt2(k, x, t);
                    for (size_t j = 0; j < n; ++j) {
                        out[j] = (unsigned char)(in[j] ^ x[j]);
                    }
                } else {
                    detail::aes_encrypt_block(k, offset, x);
                    for (size_t j = 0; j < n; ++j) {
                        check[j] = (unsigned char)(in[j] ^ x[j]);
                    }
                    sgcl::detail::copy_bytes(out, check, n);
                    check[n] = 0x80;
                    xor16(check, offset);
                    xor16(check, l[1]);
                    detail::aes_encrypt_block(k, check, t);
                }
                detail::secure_zero(check, sizeof check);
            } else {
                // no message: E(Offset_0 ⊕ L_$), the checksum zero
                xor16(offset, l[1]);
                detail::aes_encrypt_block(k, offset, t);
            }
            xor16(t, ad);
            std::memcpy(full_tag, t, 16);
            detail::secure_zero(x, sizeof x);
            detail::secure_zero(t, sizeof t);
            detail::secure_zero(ad, sizeof ad);
            detail::secure_zero(nb, sizeof nb);
            detail::secure_zero(offset, sizeof offset);
        }

        // The message's blocks (encrypt or decrypt) and the tag before the
        // HASH of the additional data: E(Checksum ⊕ Offset ⊕ L_$)
        template<Mode M>
        void crypt(const AesEncryptKey& k, const AesDecryptKey& d, Table l, size_t tag, const unsigned char* nonce, size_t nonce_size,
                   const unsigned char* in, size_t n, unsigned char* out, unsigned char* full_tag) noexcept {
            unsigned char offset[16], checksum[16] = {};
            first_offset(k, tag, nonce, nonce_size, offset);
            const size_t m = n / 16;
            blocks<M>(k, d, l, offset, checksum, 1, in, out, m);
            const size_t rest = n % 16;
            if (rest != 0) {
                xor16(offset, l[0]);
                unsigned char pad[16], x[16] = {};
                detail::aes_encrypt_block(k, offset, pad);
                sgcl::detail::copy_bytes(x, in + 16 * m, rest);
                for (size_t j = 0; j < rest; ++j) {
                    out[16 * m + j] = (unsigned char)(x[j] ^ pad[j]);
                }
                if constexpr (M == decrypt) {
                    for (size_t j = 0; j < rest; ++j) {
                        x[j] = (unsigned char)(x[j] ^ pad[j]);
                    }
                }
                x[rest] = 0x80;
                xor16(checksum, x);
                detail::secure_zero(pad, sizeof pad);
                detail::secure_zero(x, sizeof x);
            }
            xor16(checksum, offset);
            xor16(checksum, l[1]);
            detail::aes_encrypt_block(k, checksum, full_tag);
            detail::secure_zero(checksum, sizeof checksum);
            detail::secure_zero(offset, sizeof offset);
        }
    }

    aes_ocb::aes_ocb(span<const byte> key, size_t tag_size) {
        if (!detail::is_aes_key_size(key.size())) {
            throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_ocb", key.size()));
        }
        if (!_tag_fits(tag_size)) {
            throw invalid_argument("sgcl::crypto::aes_ocb: a tag of " + std::to_string(tag_size) + " bytes, not 16, 12 or 8");
        }
        _setup(key, tag_size);
    }

    expected<aes_ocb, error> aes_ocb::from_key(span<const byte> key, size_t tag_size) {
        if (!detail::is_aes_key_size(key.size())) {
            return unexpected(error(errc::invalid_key, 0, string(detail::key_size_message("aes_ocb", key.size()))));
        }
        return aes_ocb(key, tag_size);
    }

    aes_ocb::aes_ocb(aes_ocb&& other) noexcept
    : _key(other._key), _decrypt(other._decrypt), _key_size(other._key_size), _tag(other._tag) {
        std::memcpy(_l, other._l, sizeof _l);
        other._wipe();
    }

    aes_ocb& aes_ocb::operator=(aes_ocb&& other) noexcept {
        if (this != &other) {
            _key = other._key;
            _decrypt = other._decrypt;
            std::memcpy(_l, other._l, sizeof _l);
            _key_size = other._key_size;
            _tag = other._tag;
            other._wipe();
        }
        return *this;
    }

    aes_ocb aes_ocb::clone() const {
        _check();
        aes_ocb c;
        c._key = _key;
        c._decrypt = _decrypt;
        std::memcpy(c._l, _l, sizeof _l);
        c._key_size = _key_size;
        c._tag = _tag;
        return c;
    }

    void aes_ocb::_setup(span<const byte> key, size_t tag_size) noexcept {
        detail::aes_setup(_key, detail::bytes(key.data()), key.size());
        detail::aes_setup_decrypt(_decrypt, _key);
        const unsigned char zero[16] = {};
        detail::aes_encrypt_block(_key, zero, _l[0]);
        for (int i = 1; i < 34; ++i) {
            twice(_l[i - 1], _l[i]);
        }
        _key_size = key.size();
        _tag = tag_size;
    }

    void aes_ocb::_wipe() noexcept {
        detail::secure_zero_object(_key);
        detail::secure_zero_object(_decrypt);
        detail::secure_zero(_l, sizeof _l);
        _key_size = 0;
    }

    void aes_ocb::_seal(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        if (n <= 16 && aad_size <= 16) {
            unsigned char full[16];
            short_message<encrypt>(_key, _decrypt, _l, _tag, nonce, nonce_size, aad, aad_size, in, n, out, full);
            sgcl::detail::copy_bytes(out + n, full, _tag);
            detail::secure_zero(full, sizeof full);
            return;
        }
        unsigned char full[16], sum[16] = {};
        hash_of(_key, _decrypt, _l, aad, aad_size, sum);
        crypt<encrypt>(_key, _decrypt, _l, _tag, nonce, nonce_size, in, n, out, full);
        xor16(full, sum);
        sgcl::detail::copy_bytes(out + n, full, _tag);
        detail::secure_zero(full, sizeof full);
        detail::secure_zero(sum, sizeof sum);
    }

    bool aes_ocb::_open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        unsigned char given[16], full[16], sum[16] = {};
        sgcl::detail::copy_bytes(given, tag, _tag);
        if (n <= 16 && aad_size <= 16) {
            short_message<decrypt>(_key, _decrypt, _l, _tag, nonce, nonce_size, aad, aad_size, in, n, out, full);
        } else {
            hash_of(_key, _decrypt, _l, aad, aad_size, sum);
            crypt<decrypt>(_key, _decrypt, _l, _tag, nonce, nonce_size, in, n, out, full);
            xor16(full, sum);
        }
        const bool ok = constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(full), _tag),
                                             span<const byte>(reinterpret_cast<const byte*>(given), _tag));
        detail::secure_zero(full, sizeof full);
        detail::secure_zero(sum, sizeof sum);
        if (!ok && n != 0) {
            detail::secure_zero(out, n);
        }
        return ok;
    }
}

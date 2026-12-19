//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/mldsa_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/mldsa_core.h>
#include <sgcl/crypto/detail/mldsa_poly.h>
#include <sgcl/crypto/detail/paths.h>   // IWYU pragma: keep (needed by x86-64: the macros its #if lines test there)

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail::mldsa {
    namespace {
        // RejNTTPoly's start: SHAKE128 over ρ‖s‖r, padded, its permutation
        // left to the first squeeze
        void rej_start(Shake128& h, const uint8_t rho[32], uint8_t s, uint8_t r) noexcept {
            h.init();
            h.absorb(rho, 32);
            const uint8_t sr[2] = {s, r};
            h.absorb(sr, 2);
            h.pad_bits(0x1F);
            h.pos = Shake128::rate;
        }

        // The candidates of `have` bytes (a multiple of 3) taken into a from
        // coefficient j on; the count reached
        size_t rej_take(Poly& a, size_t j, const uint8_t* block, size_t have) noexcept {
            for (size_t at = 0; at < have && j < N; at += 3) {
                const int32_t z = int32_t(block[at]) | int32_t(block[at + 1]) << 8 | int32_t(block[at + 2] & 0x7F) << 16;
                a[j] = z;
                j += z < Q;
            }
            return j;
        }
    }

    void rej_ntt_poly(Poly& a, const uint8_t rho[32], uint8_t s, uint8_t r) noexcept {
        Shake128 h;
        rej_start(h, rho, s, r);
        uint8_t block[168 * 5];             // five blocks: about 853 bytes are needed on average
        h.squeeze(block, sizeof block);
        size_t j = rej_take(a, 0, block, sizeof block);
        while (j < N) {
            h.squeeze(block, 168);
            j = rej_take(a, j, block, 168);
        }
    }

    void rej_ntt_poly_many(Poly* a, const uint8_t* s, const uint8_t* r, size_t count, const uint8_t rho[32]) noexcept {
        Shake128 h[4];
        uint8_t blocks[4][168 * 5];         // five blocks first: about 853 bytes are needed on average
        size_t j[4];
        Shake128* all[4];
        unsigned char* to[4];
        for (size_t k = 0; k < count; ++k) {
            rej_start(h[k], rho, s[k], r[k]);
            all[k] = &h[k];
            to[k] = blocks[k];
        }
        Shake128::squeeze_n(all, to, count, sizeof blocks[0]);
        for (size_t k = 0; k < count; ++k) {
            j[k] = rej_take(a[k], 0, blocks[k], sizeof blocks[0]);
        }
        for (;;) {
            // the sponges whose polynomials are not full, a block each
            Shake128* active[4];
            size_t which[4], m = 0;
            for (size_t k = 0; k < count; ++k) {
                if (j[k] < N) {
                    active[m] = &h[k];
                    to[m] = blocks[k];
                    which[m++] = k;
                }
            }
            if (m == 0) {
                return;
            }
            Shake128::squeeze_n(active, to, m, 168);
            for (size_t b = 0; b < m; ++b) {
                j[which[b]] = rej_take(a[which[b]], j[which[b]], blocks[which[b]], 168);
            }
        }
    }

    void message_representative(uint8_t mu[64], const uint8_t tr[64], const uint8_t* context, size_t context_size, const uint8_t* m,
                                       size_t m_size) noexcept {
        Shake256 h;
        h.init();
        h.absorb(tr, 64);
        const uint8_t prefix[2] = {0, uint8_t(context_size)};
        h.absorb(prefix, 2);
        h.absorb(context, context_size);
        h.absorb(m, m_size);
        h.pad(0x1F);
        h.squeeze(mu, 64);
    }

#if defined(SGCL_CRYPTO_X86)
    namespace {
        // Montgomery's product of eight lanes by z (zq = z·q^-1 mod 2^32):
        // a·z − t·q, t = a·zq mod 2^32, in 64 bits for the even lanes and
        // the odd ones apart; its low half is 0, its high half the scalar
        // montgomery()'s value
        SGCL_INLINE_X86_WIDE __m256i montgomery8(__m256i a, __m256i z, __m256i zq) noexcept {
            const __m256i q = _mm256_set1_epi32(Q);
            const __m256i t = _mm256_mullo_epi32(a, zq);
            const __m256i even = _mm256_sub_epi64(_mm256_mul_epi32(a, z), _mm256_mul_epi32(t, q));
            const __m256i odd = _mm256_sub_epi64(_mm256_mul_epi32(_mm256_srli_epi64(a, 32), _mm256_srli_epi64(z, 32)),
                                                 _mm256_mul_epi32(_mm256_srli_epi64(t, 32), q));
            return _mm256_blend_epi32(_mm256_srli_epi64(even, 32), odd, 0xAA);
        }

        // The constants of the last three levels, lane by lane for a block
        // of 16 coefficients in the shapes below (forward: ζ; inverse: −ζ),
        // and each times q^-1
        struct Avx2Tables {
            int32_t f4[16][8], f2[16][8], f1[16][8];
            int32_t i4[16][8], i2[16][8], i1[16][8];
            int32_t f4q[16][8], f2q[16][8], f1q[16][8];
            int32_t i4q[16][8], i2q[16][8], i1q[16][8];

            constexpr Avx2Tables() noexcept
            : f4{}, f2{}, f1{}, i4{}, i2{}, i1{}, f4q{}, f2q{}, f1q{}, i4q{}, i2q{}, i1q{} {
                // which group of its level each lane of a block belongs to:
                // len 4, [c0-3 | c8-11] against [c4-7 | c12-15]: groups 0, 1;
                // len 2, [c0 c1 c4 c5 | c8 c9 c12 c13]: groups 0, 1, 2, 3;
                // len 1, [c0 c4 c2 c6 | c8 c12 c10 c14]: groups 0, 2, 1, 3, 4, 6, 5, 7
                constexpr unsigned g4[8] = {0, 0, 0, 0, 1, 1, 1, 1};
                constexpr unsigned g2[8] = {0, 0, 1, 1, 2, 2, 3, 3};
                constexpr unsigned g1[8] = {0, 2, 1, 3, 4, 6, 5, 7};
                const auto neg = [](int32_t z) { return int32_t(0u - uint32_t(z)); };
                const auto qinv = [](int32_t z) { return int32_t(uint32_t(z) * QInv); };
                for (unsigned b = 0; b < 16; ++b) {
                    for (unsigned l = 0; l < 8; ++l) {
                        // forward: level 4 from m = 32, 2 from 64, 1 from 128;
                        // inverse: group g of a level of G groups takes −ζ[2G − 1 − g]
                        const unsigned a4 = 2 * b + g4[l], a2 = 4 * b + g2[l], a1 = 8 * b + g1[l];
                        f4[b][l] = tables.zetas[32 + a4];
                        f2[b][l] = tables.zetas[64 + a2];
                        f1[b][l] = tables.zetas[128 + a1];
                        i4[b][l] = neg(tables.zetas[63 - a4]);
                        i2[b][l] = neg(tables.zetas[127 - a2]);
                        i1[b][l] = neg(tables.zetas[255 - a1]);
                        f4q[b][l] = qinv(f4[b][l]);
                        f2q[b][l] = qinv(f2[b][l]);
                        f1q[b][l] = qinv(f1[b][l]);
                        i4q[b][l] = qinv(i4[b][l]);
                        i2q[b][l] = qinv(i2[b][l]);
                        i1q[b][l] = qinv(i1[b][l]);
                    }
                }
            }
        };

        constexpr Avx2Tables avx2_tables;

        SGCL_INLINE_X86_WIDE __m256i load8(const int32_t* p) noexcept {
            return _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p));
        }

        SGCL_INLINE_X86_WIDE void store8(int32_t* p, __m256i v) noexcept {
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(p), v);
        }

        // The shapes of a block of 16 coefficients (v0 = c0-7, v1 = c8-15):
        // len 4 pairs [c0-3 | c8-11] with [c4-7 | c12-15]; len 2 pairs
        // [c0 c1 c4 c5 | c8 c9 c12 c13] with [c2 c3 c6 c7 | ...]; len 1
        // pairs [c0 c4 c2 c6 | ...] with [c1 c5 c3 c7 | ...]
        SGCL_INLINE_X86_WIDE void to4(__m256i v0, __m256i v1, __m256i& a, __m256i& b) noexcept {
            a = _mm256_permute2x128_si256(v0, v1, 0x20);
            b = _mm256_permute2x128_si256(v0, v1, 0x31);
        }

        SGCL_INLINE_X86_WIDE void to2(__m256i a, __m256i b, __m256i& x, __m256i& y) noexcept {
            x = _mm256_unpacklo_epi64(a, b);
            y = _mm256_unpackhi_epi64(a, b);
        }

        SGCL_INLINE_X86_WIDE void to1(__m256i x, __m256i y, __m256i& e, __m256i& o) noexcept {
            e = _mm256_castps_si256(_mm256_shuffle_ps(_mm256_castsi256_ps(x), _mm256_castsi256_ps(y), _MM_SHUFFLE(2, 0, 2, 0)));
            o = _mm256_castps_si256(_mm256_shuffle_ps(_mm256_castsi256_ps(x), _mm256_castsi256_ps(y), _MM_SHUFFLE(3, 1, 3, 1)));
        }

        SGCL_INLINE_X86_WIDE void from1(__m256i e, __m256i o, __m256i& x, __m256i& y) noexcept {
            x = _mm256_unpacklo_epi32(e, o);
            y = _mm256_unpackhi_epi32(e, o);
        }

        SGCL_INLINE_X86_WIDE void from2(__m256i x, __m256i y, __m256i& a, __m256i& b) noexcept {
            a = _mm256_unpacklo_epi64(x, y);
            b = _mm256_unpackhi_epi64(x, y);
        }

        SGCL_INLINE_X86_WIDE void from4(__m256i a, __m256i b, __m256i& v0, __m256i& v1) noexcept {
            to4(a, b, v0, v1);
        }

        // Forward butterflies: (a + t, a − t), t = b·ζ
        SGCL_INLINE_X86_WIDE void forward(__m256i& a, __m256i& b, __m256i z, __m256i zq) noexcept {
            const __m256i t = montgomery8(b, z, zq);
            b = _mm256_sub_epi32(a, t);
            a = _mm256_add_epi32(a, t);
        }

        // Inverse ones: (a + b, (a − b)·(−ζ))
        SGCL_INLINE_X86_WIDE void inverse(__m256i& a, __m256i& b, __m256i z, __m256i zq) noexcept {
            const __m256i d = _mm256_sub_epi32(a, b);
            a = _mm256_add_epi32(a, b);
            b = montgomery8(d, z, zq);
        }
    }

    SGCL_TARGET_X86_WIDE void ntt_avx2(Poly& w) noexcept {
        int32_t* f = w.data();
        unsigned m = 0;
        for (unsigned len = 128; len >= 8; len >>= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                ++m;
                const __m256i z = _mm256_set1_epi32(tables.zetas[m]), zq = _mm256_set1_epi32(tables.zetas_qinv[m]);
                for (unsigned j = start; j < start + len; j += 8) {
                    __m256i a = load8(f + j), b = load8(f + j + len);
                    forward(a, b, z, zq);
                    store8(f + j, a);
                    store8(f + j + len, b);
                }
            }
        }
        const Avx2Tables& t = avx2_tables;
        for (unsigned k = 0; k < 16; ++k) {
            __m256i a, b, x, y;
            to4(load8(f + 16 * k), load8(f + 16 * k + 8), a, b);
            forward(a, b, load8(t.f4[k]), load8(t.f4q[k]));
            to2(a, b, x, y);
            forward(x, y, load8(t.f2[k]), load8(t.f2q[k]));
            to1(x, y, a, b);
            forward(a, b, load8(t.f1[k]), load8(t.f1q[k]));
            from1(a, b, x, y);
            from2(x, y, a, b);
            from4(a, b, x, y);
            store8(f + 16 * k, x);
            store8(f + 16 * k + 8, y);
        }
    }

    SGCL_TARGET_X86_WIDE void inverse_ntt_avx2(Poly& w) noexcept {
        int32_t* f = w.data();
        const Avx2Tables& t = avx2_tables;
        for (unsigned k = 0; k < 16; ++k) {
            __m256i a, b, x, y;
            to4(load8(f + 16 * k), load8(f + 16 * k + 8), a, b);
            to2(a, b, x, y);
            to1(x, y, a, b);
            inverse(a, b, load8(t.i1[k]), load8(t.i1q[k]));
            from1(a, b, x, y);
            inverse(x, y, load8(t.i2[k]), load8(t.i2q[k]));
            from2(x, y, a, b);
            inverse(a, b, load8(t.i4[k]), load8(t.i4q[k]));
            from4(a, b, x, y);
            store8(f + 16 * k, x);
            store8(f + 16 * k + 8, y);
        }
        unsigned m = 32;                    // the levels of 1, 2 and 4 took 224 constants
        for (unsigned len = 8; len < N; len <<= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                --m;
                const __m256i z = _mm256_set1_epi32(int32_t(0u - uint32_t(tables.zetas[m])));
                const __m256i zq = _mm256_set1_epi32(int32_t(0u - uint32_t(tables.zetas_qinv[m])));
                for (unsigned j = start; j < start + len; j += 8) {
                    __m256i a = load8(f + j), b = load8(f + j + len);
                    inverse(a, b, z, zq);
                    store8(f + j, a);
                    store8(f + j + len, b);
                }
            }
        }
        const __m256i s = _mm256_set1_epi32(tables.inverse_scale), sq = _mm256_set1_epi32(tables.inverse_scale_qinv);
        for (size_t j = 0; j < N; j += 8) {
            store8(f + j, montgomery8(load8(f + j), s, sq));
        }
    }
#endif
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // IWYU pragma: keep (needed by x86-64); SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/paths.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

// The ring of ML-DSA (FIPS 204 §2.3, §7.5): polynomials of 256
// coefficients in Z_q, q = 8380417 = 2^23 − 2^13 + 1, modulo X^256 + 1, and
// their number-theoretic transform (Algorithms 41 and 42). A coefficient is
// an int32_t; the transform's products go through Montgomery's reduction
// with R = 2^32, so the constants ζ^BitRev8(k) are kept times R, and a
// pointwise product of two transformed polynomials is a·b·R^-1, which the
// inverse transform's last multiplication puts right (by R/256 instead of
// 1/256). Secrets (s1, s2, t0, y, c·s1, c·s2) go through all of it: no
// branch, no index and no division depends on a value here; a reduction is
// a multiplication and a shift, a conditional addition a mask. The
// constants are computed from ζ = 1753, not typed in.
namespace sgcl::inline v1::crypto::detail::mldsa {
    inline constexpr int32_t Q = 8380417;
    inline constexpr size_t N = 256;
    inline constexpr unsigned D = 13;              // the bits dropped from t (Power2Round)
    inline constexpr uint32_t QInv = 58728449;     // q^-1 mod 2^32

    using Poly = std::array<int32_t, N>;

    // A word the optimizer may not reason about, as the EC and 25519 code
    // has it (ec_field.h's ct_barrier): every mask made of a sign or a
    // comparison of a secret coefficient goes through it, so that the
    // compiler cannot turn the mask back into a branch. Not at compile
    // time: the tables are made there
    SGCL_INLINE_HOT constexpr int32_t barrier(int32_t v) noexcept {
#if defined(__GNUC__) || defined(__clang__)
        if (!std::is_constant_evaluated()) {
            __asm__("" : "+r"(v));
        }
#endif
        return v;
    }

    // a·2^-32 mod q in (−q, q), for |a| < 2^31·q
    SGCL_INLINE_HOT constexpr int32_t montgomery(int64_t a) noexcept {
        const int32_t t = int32_t(uint32_t(uint64_t(a)) * QInv);
        return int32_t((a - int64_t(t) * Q) >> 32);
    }

    // a + q for a negative a (a in (−q, q) to [0, q))
    SGCL_INLINE_HOT constexpr int32_t add_q(int32_t a) noexcept {
        return a + (barrier(a >> 31) & Q);
    }

    // a mod q in [0, q) for any int32_t a: a − round(a / 2^23)·q leaves
    // (−q, q) (2^23 is within 2^13 of q), then add_q
    SGCL_INLINE_HOT constexpr int32_t freeze(int32_t a) noexcept {
        const int32_t t = int32_t((int64_t(a) + (1 << 22)) >> 23);
        return add_q(int32_t(int64_t(a) - int64_t(t) * Q));
    }

    // |a| of the representative of a in (−(q−1)/2, (q−1)/2], for a in [0, q)
    SGCL_INLINE_HOT constexpr uint32_t centered_abs(int32_t a) noexcept {
        const int32_t c = a - (barrier(((Q - 1) / 2 - a) >> 31) & Q);     // a > (q−1)/2: a − q
        const int32_t s = barrier(c >> 31);
        return uint32_t((c ^ s) - s);
    }

    constexpr int64_t power_mod(int64_t b, uint64_t e) noexcept {
        int64_t r = 1;
        b %= Q;
        while (e) {
            if (e & 1) {
                r = r * b % Q;
            }
            b = b * b % Q;
            e >>= 1;
        }
        return r;
    }

    constexpr unsigned bitrev8(unsigned i) noexcept {
        unsigned r = 0;
        for (unsigned k = 0; k < 8; ++k) {
            r |= ((i >> k) & 1) << (7 - k);
        }
        return r;
    }

    // ζ^BitRev8(k)·2^32 mod q, centered in (−q/2, q/2), for k < 256 (k = 0
    // is never read: Algorithm 41 starts at m = 1); and R²/256 mod q, the
    // last factor of the inverse transform
    // (and each times q^-1 mod 2^32, for NEON's Montgomery product)
    struct Tables {
        int32_t zetas[N] = {};
        int32_t zetas_qinv[N] = {};
        int32_t inverse_scale = 0;
        int32_t inverse_scale_qinv = 0;

        constexpr Tables() noexcept {
            constexpr int64_t R = (int64_t(1) << 32) % Q;
            for (unsigned k = 0; k < N; ++k) {
                int64_t z = power_mod(1753, bitrev8(k)) * R % Q;
                zetas[k] = int32_t(z > Q / 2 ? z - Q : z);
                zetas_qinv[k] = int32_t(uint32_t(zetas[k]) * QInv);
            }
            inverse_scale = int32_t(R * R % Q * power_mod(256, Q - 2) % Q);
            inverse_scale_qinv = int32_t(uint32_t(inverse_scale) * QInv);
        }
    };

    inline constexpr Tables tables;

    // Algorithm 41's levels of len from `from` down to `to`, from the m-th
    // constant on
    SGCL_INLINE_HOT void ntt_levels(Poly& w, unsigned from, unsigned to, unsigned& m) noexcept {
        for (unsigned len = from; len >= to; len >>= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                const int64_t z = tables.zetas[++m];
                for (unsigned j = start; j < start + len; ++j) {
                    const int32_t t = montgomery(z * w[j + len]);
                    w[j + len] = w[j] - t;
                    w[j] = w[j] + t;
                }
            }
        }
    }

    // Algorithm 42's levels of len from `from` up to `to`, from the m-th
    // constant down
    SGCL_INLINE_HOT void inverse_levels(Poly& w, unsigned from, unsigned to, unsigned& m) noexcept {
        for (unsigned len = from; len <= to; len <<= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                const int64_t z = -int64_t(tables.zetas[--m]);
                for (unsigned j = start; j < start + len; ++j) {
                    const int32_t t = w[j];
                    w[j] = t + w[j + len];                 // below 256q < 2^31 after the eight levels
                    w[j + len] = montgomery(z * (t - w[j + len]));
                }
            }
        }
    }

    // Algorithm 41, in place: coefficients of |a| < q in, below 9q out
    SGCL_INLINE_HOT void ntt_portable(Poly& w) noexcept {
        unsigned m = 0;
        ntt_levels(w, 128, 1, m);
    }

    // Algorithm 42, in place, times R: coefficients of |a| < q in (a
    // pointwise product's), (−q, q) out, the product's R^-1 undone
    SGCL_INLINE_HOT void inverse_ntt_portable(Poly& w) noexcept {
        unsigned m = N;
        inverse_levels(w, 1, 128, m);
        const int64_t f = tables.inverse_scale;
        for (auto& c : w) {
            c = montgomery(f * c);
        }
    }

#if defined(SGCL_CRYPTO_NEON)
    // Montgomery's product of four lanes by z (zq = z·q^-1 mod 2^32): the
    // high halves of a·z and of t·q, t = a·zq mod 2^32, doubled by vqdmulh
    // and their difference halved; equal low halves make it exact, the
    // scalar montgomery()'s value lane for lane
    SGCL_INLINE_HOT int32x4_t montgomery4(int32x4_t a, int32x4_t z, int32x4_t zq) noexcept {
        const int32x4_t hi = vqdmulhq_s32(a, z);
        const int32x4_t t = vmulq_s32(a, zq);
        return vhsubq_s32(hi, vqdmulhq_s32(t, vdupq_n_s32(Q)));
    }

    // The constants of two groups, each over two lanes
    SGCL_INLINE_HOT int32x4_t pair_of(int32_t a, int32_t b) noexcept {
        return vcombine_s32(vdup_n_s32(a), vdup_n_s32(b));
    }

    // Four constants in reverse lane order
    SGCL_INLINE_HOT int32x4_t reversed(int32x4_t v) noexcept {
        const int32x4_t r = vrev64q_s32(v);
        return vextq_s32(r, r, 2);
    }

    // The transform on NEON, four butterflies an instruction: the six
    // levels of len 128 to 4 on whole vectors, the last two on eight
    // coefficients regrouped (len 2: lanes 0-1 and 4-5 against 2-3 and 6-7;
    // len 1: the even lanes against the odd ones) and put back
    SGCL_INLINE_HOT void ntt(Poly& w) noexcept {
        unsigned m = 0;
        for (unsigned len = 128; len >= 4; len >>= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                ++m;
                const int32x4_t z = vdupq_n_s32(tables.zetas[m]), zq = vdupq_n_s32(tables.zetas_qinv[m]);
                for (unsigned j = start; j < start + len; j += 4) {
                    const int32x4_t a = vld1q_s32(&w[j]);
                    const int32x4_t t = montgomery4(vld1q_s32(&w[j + len]), z, zq);
                    vst1q_s32(&w[j + len], vsubq_s32(a, t));
                    vst1q_s32(&w[j], vaddq_s32(a, t));
                }
            }
        }
        for (unsigned b = 0; b < N / 8; ++b) {
            int32_t* p = &w[8 * b];
            const int32x4_t v0 = vld1q_s32(p), v1 = vld1q_s32(p + 4);
            // len 2: groups 2b and 2b + 1, constants 64 + 2b and 65 + 2b
            int32x4_t a = vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(v0), vreinterpretq_s64_s32(v1)));
            int32x4_t c = vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(v0), vreinterpretq_s64_s32(v1)));
            int32x4_t t = montgomery4(c, pair_of(tables.zetas[64 + 2 * b], tables.zetas[65 + 2 * b]),
                                      pair_of(tables.zetas_qinv[64 + 2 * b], tables.zetas_qinv[65 + 2 * b]));
            const int32x4_t a2 = vaddq_s32(a, t), c2 = vsubq_s32(a, t);
            const int32x4_t u0 = vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(a2), vreinterpretq_s64_s32(c2)));
            const int32x4_t u1 = vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(a2), vreinterpretq_s64_s32(c2)));
            // len 1: groups 4b to 4b + 3, constants 128 + 4b on, in order
            a = vuzp1q_s32(u0, u1);
            c = vuzp2q_s32(u0, u1);
            t = montgomery4(c, vld1q_s32(&tables.zetas[128 + 4 * b]), vld1q_s32(&tables.zetas_qinv[128 + 4 * b]));
            const int32x4_t a1 = vaddq_s32(a, t), c1 = vsubq_s32(a, t);
            vst1q_s32(p, vzip1q_s32(a1, c1));
            vst1q_s32(p + 4, vzip2q_s32(a1, c1));
        }
    }

    SGCL_INLINE_HOT void inverse_ntt(Poly& w) noexcept {
        const int32x4_t zero = vdupq_n_s32(0);
        for (unsigned b = 0; b < N / 8; ++b) {
            int32_t* p = &w[8 * b];
            const int32x4_t v0 = vld1q_s32(p), v1 = vld1q_s32(p + 4);
            // len 1: groups 4b to 4b + 3 take −ζ[255 − 4b − k]
            int32x4_t a = vuzp1q_s32(v0, v1), c = vuzp2q_s32(v0, v1);
            int32x4_t z = vsubq_s32(zero, reversed(vld1q_s32(&tables.zetas[252 - 4 * b])));
            int32x4_t zq = vsubq_s32(zero, reversed(vld1q_s32(&tables.zetas_qinv[252 - 4 * b])));
            int32x4_t a1 = vaddq_s32(a, c), c1 = montgomery4(vsubq_s32(a, c), z, zq);
            const int32x4_t u0 = vzip1q_s32(a1, c1), u1 = vzip2q_s32(a1, c1);
            // len 2: groups 2b and 2b + 1 take −ζ[127 − 2b] and −ζ[126 − 2b]
            a = vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(u0), vreinterpretq_s64_s32(u1)));
            c = vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(u0), vreinterpretq_s64_s32(u1)));
            z = vsubq_s32(zero, pair_of(tables.zetas[127 - 2 * b], tables.zetas[126 - 2 * b]));
            zq = vsubq_s32(zero, pair_of(tables.zetas_qinv[127 - 2 * b], tables.zetas_qinv[126 - 2 * b]));
            a1 = vaddq_s32(a, c);
            c1 = montgomery4(vsubq_s32(a, c), z, zq);
            vst1q_s32(p, vreinterpretq_s32_s64(vzip1q_s64(vreinterpretq_s64_s32(a1), vreinterpretq_s64_s32(c1))));
            vst1q_s32(p + 4, vreinterpretq_s32_s64(vzip2q_s64(vreinterpretq_s64_s32(a1), vreinterpretq_s64_s32(c1))));
        }
        unsigned m = N / 4;                 // the levels of 1 and 2 took 192 constants
        for (unsigned len = 4; len < N; len <<= 1) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                --m;
                const int32x4_t z = vdupq_n_s32(-tables.zetas[m]);
                const int32x4_t zq = vdupq_n_s32(int32_t(0u - uint32_t(tables.zetas_qinv[m])));
                for (unsigned j = start; j < start + len; j += 4) {
                    const int32x4_t t = vld1q_s32(&w[j]);
                    const int32x4_t b = vld1q_s32(&w[j + len]);
                    vst1q_s32(&w[j], vaddq_s32(t, b));
                    vst1q_s32(&w[j + len], montgomery4(vsubq_s32(t, b), z, zq));
                }
            }
        }
        const int32x4_t f = vdupq_n_s32(tables.inverse_scale), fq = vdupq_n_s32(tables.inverse_scale_qinv);
        for (size_t j = 0; j < N; j += 4) {
            vst1q_s32(&w[j], montgomery4(vld1q_s32(&w[j]), f, fq));
        }
    }
#elif defined(SGCL_CRYPTO_X86)
    // The transform and its inverse eight coefficients a vector (AVX2,
    // behind cpu::wide(); src/crypto/detail/mldsa_core.cpp), the portable
    // code's values exactly
    SGCL_API void ntt_avx2(Poly& w) noexcept;
    SGCL_API void inverse_ntt_avx2(Poly& w) noexcept;

    SGCL_INLINE_HOT void ntt(Poly& w) noexcept {
        if (sgcl::detail::cpu::wide()) {
            ntt_avx2(w);
        } else {
            ntt_portable(w);
        }
    }

    SGCL_INLINE_HOT void inverse_ntt(Poly& w) noexcept {
        if (sgcl::detail::cpu::wide()) {
            inverse_ntt_avx2(w);
        } else {
            inverse_ntt_portable(w);
        }
    }
#else
    SGCL_INLINE_HOT void ntt(Poly& w) noexcept {
        ntt_portable(w);
    }

    SGCL_INLINE_HOT void inverse_ntt(Poly& w) noexcept {
        inverse_ntt_portable(w);
    }
#endif

    // The pointwise product of transformed polynomials, R^-1 times
    SGCL_INLINE_HOT void pointwise_portable(Poly& out, const Poly& a, const Poly& b) noexcept {
        for (size_t i = 0; i < N; ++i) {
            out[i] = montgomery(int64_t(a[i]) * b[i]);
        }
    }

    // Σ a[i] ∘ b[i] over the l polynomials, R^-1 times: the products summed
    // in 64 bits and reduced once (a's coefficients below q, b's below 9q:
    // at most 7·9·q² < 2^31·q)
    template<size_t L>
    SGCL_INLINE_HOT void dot_portable(Poly& out, const Poly* a, const std::array<Poly, L>& b) noexcept {
        for (size_t j = 0; j < N; ++j) {
            int64_t acc = 0;
            for (size_t i = 0; i < L; ++i) {
                acc += int64_t(a[i][j]) * b[i][j];
            }
            out[j] = montgomery(acc);
        }
    }

#if defined(SGCL_CRYPTO_NEON)
    // montgomery() of two 64-bit lanes, the scalar's value: t = the low
    // half times q^-1 mod 2^32, (x − t·q) / 2^32
    SGCL_INLINE_HOT int32x2_t montgomery2(int64x2_t x) noexcept {
        const int32x2_t t = vmul_s32(vmovn_s64(x), vdup_n_s32(int32_t(QInv)));
        return vshrn_n_s64(vmlsl_s32(x, t, vdup_n_s32(Q)), 32);
    }

    // The same products and sums as the plain loops, exact in 64-bit
    // lanes, four coefficients a turn
    SGCL_INLINE_HOT void pointwise(Poly& out, const Poly& a, const Poly& b) noexcept {
        for (size_t j = 0; j < N; j += 4) {
            const int32x4_t x = vld1q_s32(&a[j]), y = vld1q_s32(&b[j]);
            const int64x2_t lo = vmull_s32(vget_low_s32(x), vget_low_s32(y));
            const int64x2_t hi = vmull_high_s32(x, y);
            vst1q_s32(&out[j], vcombine_s32(montgomery2(lo), montgomery2(hi)));
        }
    }

    template<size_t L>
    SGCL_INLINE_HOT void dot(Poly& out, const Poly* a, const std::array<Poly, L>& b) noexcept {
        for (size_t j = 0; j < N; j += 4) {
            int64x2_t lo = vdupq_n_s64(0), hi = vdupq_n_s64(0);
            for (size_t i = 0; i < L; ++i) {
                const int32x4_t x = vld1q_s32(&a[i][j]), y = vld1q_s32(&b[i][j]);
                lo = vmlal_s32(lo, vget_low_s32(x), vget_low_s32(y));
                hi = vmlal_high_s32(hi, x, y);
            }
            vst1q_s32(&out[j], vcombine_s32(montgomery2(lo), montgomery2(hi)));
        }
    }
#else
    SGCL_INLINE_HOT void pointwise(Poly& out, const Poly& a, const Poly& b) noexcept {
        pointwise_portable(out, a, b);
    }

    template<size_t L>
    SGCL_INLINE_HOT void dot(Poly& out, const Poly* a, const std::array<Poly, L>& b) noexcept {
        dot_portable<L>(out, a, b);
    }
#endif
}

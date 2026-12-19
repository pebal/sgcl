//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/mlkem_poly.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/mlkem_poly.h>
#include <sgcl/crypto/detail/paths.h>

#include <cstddef>
#include <cstdint>

#if defined(SGCL_CRYPTO_X86)
#include <emmintrin.h>
#endif

namespace sgcl::inline v1::crypto::detail::mlkem {
    void ntt_portable(Poly& f) noexcept {
        unsigned i = 1;
        for (unsigned len = 128; len >= 2; len /= 2) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                uint16_t zeta = tables.zetas[i++];
                for (unsigned j = start; j < start + len; ++j) {
                    uint16_t t = mul(zeta, f[j + len]);
                    f[j + len] = sub(f[j], t);
                    f[j] = add(f[j], t);
                }
            }
        }
    }

    void ntt_inverse_portable(Poly& f) noexcept {
        unsigned i = 127;
        for (unsigned len = 2; len <= 128; len *= 2) {
            for (unsigned start = 0; start < N; start += 2 * len) {
                uint16_t zeta = tables.zetas[i--];
                for (unsigned j = start; j < start + len; ++j) {
                    uint16_t t = f[j];
                    f[j] = add(t, f[j + len]);
                    f[j + len] = mul(zeta, sub(f[j + len], t));
                }
            }
        }
        for (auto& c : f) {
            c = mul(c, InverseOf128);
        }
    }

    void multiply_ntts_portable(Poly& h, const Poly& f, const Poly& g) noexcept {
        for (unsigned i = 0; i < 128; ++i) {
            uint16_t a0 = f[2 * i], a1 = f[2 * i + 1];
            uint16_t b0 = g[2 * i], b1 = g[2 * i + 1];
            uint16_t gamma = tables.gammas[i];
            h[2 * i] = add(mul(a0, b0), mul(mul(a1, b1), gamma));
            h[2 * i + 1] = add(mul(a0, b1), mul(a1, b0));
        }
    }

    void multiply_ntts_add_portable(Poly& h, const Poly& f, const Poly& g) noexcept {
        for (unsigned i = 0; i < 128; ++i) {
            uint16_t a0 = f[2 * i], a1 = f[2 * i + 1];
            uint16_t b0 = g[2 * i], b1 = g[2 * i + 1];
            uint16_t gamma = tables.gammas[i];
            h[2 * i] = add(h[2 * i], add(mul(a0, b0), mul(mul(a1, b1), gamma)));
            h[2 * i + 1] = add(h[2 * i + 1], add(mul(a0, b1), mul(a1, b0)));
        }
    }

#if defined(SGCL_CRYPTO_NEON) || defined(SGCL_CRYPTO_X86)
    // The transform, its inverse and the products eight coefficients a
    // vector (NEON, SSE2: both in their family's minimum), every result
    // the same reduced value as the portable code's. A product by a
    // constant ζ is Shoup's: with ζ' = ⌊ζ·2^w / q⌋ precomputed, t = ⌊x·ζ' /
    // 2^w⌋ is the quotient of x·ζ by q or one less (x < 2^w), so x·ζ − t·q,
    // taken modulo 2^16, is in [0, 2q); one masked subtraction ends it. A
    // product of two variables goes through 32 bits (NEON: Barrett's high
    // product; SSE2: the quotient in single precision, exact below 2^24,
    // off by at most one either way). No branch and no table index
    // depends on a coefficient.
    namespace {
#if defined(SGCL_CRYPTO_NEON)
        constexpr unsigned ShoupBits = 15;   // vqdmulh: ⌊2·x·ζ' / 2^16⌋
#else
        constexpr unsigned ShoupBits = 16;   // pmulhuw: ⌊x·ζ' / 2^16⌋
#endif

        constexpr uint16_t shoup(uint16_t z) noexcept {
            return uint16_t((uint32_t(z) << ShoupBits) / Q);
        }

        // The constants in the order the vector code reads them: per layer
        // of 8 and more one ζ a group; the layers of 4 and 2 a vector each
        // for 16 coefficients (ζ for each lane); the inverse the same
        // groups backwards; the γ of the products in pair order
        struct VectorTables {
            uint16_t z4[16][8], z4p[16][8];          // layer 4, 16 blocks of 16 coefficients
            uint16_t z2[16][8], z2p[16][8];          // layer 2
            uint16_t zp[128];                        // ζ' of tables.zetas
            uint16_t gp[128];                        // ζ' of tables.gammas

            constexpr VectorTables() noexcept
            : z4{}, z4p{}, z2{}, z2p{}, zp{}, gp{} {
                for (unsigned b = 0; b < 16; ++b) {
                    for (unsigned l = 0; l < 8; ++l) {
                        // layer 4: lanes 0-3 the block's first group, 4-7 its second
                        const uint16_t z = tables.zetas[32 + 2 * b + l / 4];
                        z4[b][l] = z;
                        z4p[b][l] = shoup(z);
                        // layer 2: lane pairs the block's four groups in order
                        const uint16_t y = tables.zetas[64 + 4 * b + l / 2];
                        z2[b][l] = y;
                        z2p[b][l] = shoup(y);
                    }
                }
                for (unsigned i = 0; i < 128; ++i) {
                    zp[i] = shoup(tables.zetas[i]);
                    gp[i] = shoup(tables.gammas[i]);
                }
            }
        };

        constexpr VectorTables vt;

#if defined(SGCL_CRYPTO_NEON)
        using V = uint16x8_t;

        SGCL_INLINE_HOT V load(const uint16_t* p) noexcept { return vld1q_u16(p); }
        SGCL_INLINE_HOT void store(uint16_t* p, V v) noexcept { vst1q_u16(p, v); }
        SGCL_INLINE_HOT V dup(uint16_t x) noexcept { return vdupq_n_u16(x); }

        // r in [0, 2q) to [0, q): r − q wraps above r when r < q
        SGCL_INLINE_HOT V fold(V r) noexcept { return vminq_u16(r, vsubq_u16(r, vdupq_n_u16(Q))); }
        SGCL_INLINE_HOT V add(V a, V b) noexcept { return fold(vaddq_u16(a, b)); }
        SGCL_INLINE_HOT V sub(V a, V b) noexcept { return fold(vsubq_u16(vaddq_u16(a, vdupq_n_u16(Q)), b)); }

        // x·z mod q, zp = shoup(z)
        SGCL_INLINE_HOT V mulc(V x, V z, V zp) noexcept {
            const V t = vreinterpretq_u16_s16(vqdmulhq_s16(vreinterpretq_s16_u16(x), vreinterpretq_s16_u16(zp)));
            return fold(vmlsq_u16(vmulq_u16(x, z), t, vdupq_n_u16(Q)));
        }

        // a·b mod q of variables: p < q² < 2^24, t = ⌊p·m / 2^31⌋ with m =
        // ⌊2^31 / q⌋ is the quotient or one less, p − t·q in [0, 2q)
        SGCL_INLINE_HOT uint16x4_t reduce4(uint32x4_t p) noexcept {
            constexpr int32_t M = int32_t((uint64_t(1) << 31) / Q);
            const uint32x4_t t = vreinterpretq_u32_s32(vqdmulhq_s32(vreinterpretq_s32_u32(p), vdupq_n_s32(M)));
            return vmovn_u32(vmlsq_u32(p, t, vdupq_n_u32(Q)));
        }

        SGCL_INLINE_HOT V mulv(V a, V b) noexcept {
            const uint16x4_t lo = reduce4(vmull_u16(vget_low_u16(a), vget_low_u16(b)));
            const uint16x4_t hi = reduce4(vmull_high_u16(a, b));
            return fold(vcombine_u16(lo, hi));
        }

        // 16 coefficients as the halves of the layer of 4 (lanes 0-3 and 8-11
        // against 4-7 and 12-15) and back
        SGCL_INLINE_HOT void split4(V v0, V v1, V& a, V& b) noexcept {
            a = vreinterpretq_u16_u64(vzip1q_u64(vreinterpretq_u64_u16(v0), vreinterpretq_u64_u16(v1)));
            b = vreinterpretq_u16_u64(vzip2q_u64(vreinterpretq_u64_u16(v0), vreinterpretq_u64_u16(v1)));
        }

        SGCL_INLINE_HOT void join4(V a, V b, V& v0, V& v1) noexcept { split4(a, b, v0, v1); }

        // ... of the layer of 2: the first pair of each 4 against the second
        SGCL_INLINE_HOT void split2(V v0, V v1, V& a, V& b) noexcept {
            a = vreinterpretq_u16_u32(vuzp1q_u32(vreinterpretq_u32_u16(v0), vreinterpretq_u32_u16(v1)));
            b = vreinterpretq_u16_u32(vuzp2q_u32(vreinterpretq_u32_u16(v0), vreinterpretq_u32_u16(v1)));
        }

        SGCL_INLINE_HOT void join2(V a, V b, V& v0, V& v1) noexcept {
            v0 = vreinterpretq_u16_u32(vzip1q_u32(vreinterpretq_u32_u16(a), vreinterpretq_u32_u16(b)));
            v1 = vreinterpretq_u16_u32(vzip2q_u32(vreinterpretq_u32_u16(a), vreinterpretq_u32_u16(b)));
        }

        // 16 coefficients as their even and odd ones, and back
        SGCL_INLINE_HOT void load_pairs(const uint16_t* p, V& even, V& odd) noexcept {
            const uint16x8x2_t v = vld2q_u16(p);
            even = v.val[0];
            odd = v.val[1];
        }

        SGCL_INLINE_HOT void store_pairs(uint16_t* p, V even, V odd) noexcept {
            const uint16x8x2_t v = {{even, odd}};
            vst2q_u16(p, v);
        }
#else
        using V = __m128i;

        SGCL_INLINE_HOT V load(const uint16_t* p) noexcept { return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p)); }
        SGCL_INLINE_HOT void store(uint16_t* p, V v) noexcept { _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v); }
        SGCL_INLINE_HOT V dup(uint16_t x) noexcept { return _mm_set1_epi16(int16_t(x)); }

        // r in (−q, q) as signed lanes to [0, q)
        SGCL_INLINE_HOT V lift(V r) noexcept { return _mm_add_epi16(r, _mm_and_si128(_mm_srai_epi16(r, 15), dup(Q))); }
        // r in [0, 2q) to [0, q)
        SGCL_INLINE_HOT V fold(V r) noexcept { return lift(_mm_sub_epi16(r, dup(Q))); }
        SGCL_INLINE_HOT V add(V a, V b) noexcept { return fold(_mm_add_epi16(a, b)); }
        SGCL_INLINE_HOT V sub(V a, V b) noexcept { return lift(_mm_sub_epi16(a, b)); }

        SGCL_INLINE_HOT V mulc(V x, V z, V zp) noexcept {
            const V t = _mm_mulhi_epu16(x, zp);
            return fold(_mm_sub_epi16(_mm_mullo_epi16(x, z), _mm_mullo_epi16(t, dup(Q))));
        }

        // a·b mod q of variables: the quotient of the exact product (below
        // 2^24) in single precision, off by at most one; the remainder
        // modulo 2^16 is then in [−q, 2q)
        SGCL_INLINE_HOT V mulv(V a, V b) noexcept {
            const __m128i zero = _mm_setzero_si128();
            const __m128 inv = _mm_set1_ps(1.0f / float(Q));
            const __m128 pl = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpacklo_epi16(a, zero)), _mm_cvtepi32_ps(_mm_unpacklo_epi16(b, zero)));
            const __m128 ph = _mm_mul_ps(_mm_cvtepi32_ps(_mm_unpackhi_epi16(a, zero)), _mm_cvtepi32_ps(_mm_unpackhi_epi16(b, zero)));
            const V t = _mm_packs_epi32(_mm_cvttps_epi32(_mm_mul_ps(pl, inv)), _mm_cvttps_epi32(_mm_mul_ps(ph, inv)));
            const V r = _mm_sub_epi16(_mm_mullo_epi16(a, b), _mm_mullo_epi16(t, dup(Q)));
            return fold(lift(r));
        }

        SGCL_INLINE_HOT void split4(V v0, V v1, V& a, V& b) noexcept {
            a = _mm_unpacklo_epi64(v0, v1);
            b = _mm_unpackhi_epi64(v0, v1);
        }

        SGCL_INLINE_HOT void join4(V a, V b, V& v0, V& v1) noexcept { split4(a, b, v0, v1); }

        SGCL_INLINE_HOT void split2(V v0, V v1, V& a, V& b) noexcept {
            a = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(v0), _mm_castsi128_ps(v1), _MM_SHUFFLE(2, 0, 2, 0)));
            b = _mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(v0), _mm_castsi128_ps(v1), _MM_SHUFFLE(3, 1, 3, 1)));
        }

        SGCL_INLINE_HOT void join2(V a, V b, V& v0, V& v1) noexcept {
            v0 = _mm_unpacklo_epi32(a, b);
            v1 = _mm_unpackhi_epi32(a, b);
        }

        // (coefficients below 2^15: the signed packing keeps them)
        SGCL_INLINE_HOT void load_pairs(const uint16_t* p, V& even, V& odd) noexcept {
            const V v0 = load(p), v1 = load(p + 8);
            const V low = _mm_set1_epi32(0xFFFF);
            even = _mm_packs_epi32(_mm_and_si128(v0, low), _mm_and_si128(v1, low));
            odd = _mm_packs_epi32(_mm_srli_epi32(v0, 16), _mm_srli_epi32(v1, 16));
        }

        SGCL_INLINE_HOT void store_pairs(uint16_t* p, V even, V odd) noexcept {
            store(p, _mm_unpacklo_epi16(even, odd));
            store(p + 8, _mm_unpackhi_epi16(even, odd));
        }
#endif

        // a's first and second halves of a layer of `len` >= 8, ζ of index i
        SGCL_INLINE_HOT void forward_layer(uint16_t* f, unsigned len, unsigned& i) noexcept {
            for (unsigned start = 0; start < N; start += 2 * len) {
                const V z = dup(tables.zetas[i]), zp = dup(vt.zp[i]);
                ++i;
                for (unsigned j = start; j < start + len; j += 8) {
                    const V a = load(f + j), t = mulc(load(f + j + len), z, zp);
                    store(f + j + len, sub(a, t));
                    store(f + j, add(a, t));
                }
            }
        }

        SGCL_INLINE_HOT void inverse_layer(uint16_t* f, unsigned len, unsigned& i) noexcept {
            for (unsigned start = 0; start < N; start += 2 * len) {
                const V z = dup(tables.zetas[i]), zp = dup(vt.zp[i]);
                --i;
                for (unsigned j = start; j < start + len; j += 8) {
                    const V a = load(f + j), b = load(f + j + len);
                    store(f + j, add(a, b));
                    store(f + j + len, mulc(sub(b, a), z, zp));
                }
            }
        }
    }

    void ntt(Poly& p) noexcept {
        uint16_t* f = p.data();
        unsigned i = 1;
        for (unsigned len = 128; len >= 8; len /= 2) {
            forward_layer(f, len, i);
        }
        for (unsigned b = 0; b < 16; ++b) {
            V v0 = load(f + 16 * b), v1 = load(f + 16 * b + 8), a, c;
            split4(v0, v1, a, c);
            const V t4 = mulc(c, load(vt.z4[b]), load(vt.z4p[b]));
            join4(add(a, t4), sub(a, t4), v0, v1);
            split2(v0, v1, a, c);
            const V t2 = mulc(c, load(vt.z2[b]), load(vt.z2p[b]));
            join2(add(a, t2), sub(a, t2), v0, v1);
            store(f + 16 * b, v0);
            store(f + 16 * b + 8, v1);
        }
    }

    void ntt_inverse(Poly& p) noexcept {
        uint16_t* f = p.data();
        for (unsigned b = 0; b < 16; ++b) {
            // the groups of layer 2 take ζ from 127 down, those of layer 4
            // from 63 down: the same constants as the forward layers,
            // read in the other direction (block b's groups are the
            // forward blocks' 15 − b, lanes reversed within)
            V v0 = load(f + 16 * b), v1 = load(f + 16 * b + 8), a, c;
            split2(v0, v1, a, c);
            const V b2 = load(vt.z2[15 - b]), b2p = load(vt.z2p[15 - b]);
#if defined(SGCL_CRYPTO_NEON)
            // lane pairs in reverse order: groups 4b..4b+3 take ζ[127 − 4b − k]
            const V z2 = vreinterpretq_u16_u32(vrev64q_u32(vreinterpretq_u32_u16(vextq_u16(b2, b2, 4))));
            const V z2p = vreinterpretq_u16_u32(vrev64q_u32(vreinterpretq_u32_u16(vextq_u16(b2p, b2p, 4))));
            const V z4 = vextq_u16(load(vt.z4[15 - b]), load(vt.z4[15 - b]), 4);
            const V z4p = vextq_u16(load(vt.z4p[15 - b]), load(vt.z4p[15 - b]), 4);
#else
            const V z2 = _mm_shuffle_epi32(b2, _MM_SHUFFLE(0, 1, 2, 3));
            const V z2p = _mm_shuffle_epi32(b2p, _MM_SHUFFLE(0, 1, 2, 3));
            const V z4 = _mm_shuffle_epi32(load(vt.z4[15 - b]), _MM_SHUFFLE(1, 0, 3, 2));
            const V z4p = _mm_shuffle_epi32(load(vt.z4p[15 - b]), _MM_SHUFFLE(1, 0, 3, 2));
#endif
            join2(add(a, c), mulc(sub(c, a), z2, z2p), v0, v1);
            split4(v0, v1, a, c);
            join4(add(a, c), mulc(sub(c, a), z4, z4p), v0, v1);
            store(f + 16 * b, v0);
            store(f + 16 * b + 8, v1);
        }
        unsigned i = 31;
        for (unsigned len = 8; len <= 128; len *= 2) {
            inverse_layer(f, len, i);
        }
        const V s = dup(InverseOf128), sp = dup(shoup(InverseOf128));
        for (unsigned j = 0; j < N; j += 8) {
            store(f + j, mulc(load(f + j), s, sp));
        }
    }

    void multiply_ntts(Poly& h, const Poly& f, const Poly& g) noexcept {
        for (unsigned i = 0; i < 128; i += 8) {
            V a0, a1, b0, b1;
            load_pairs(f.data() + 2 * i, a0, a1);
            load_pairs(g.data() + 2 * i, b0, b1);
            const V c0 = add(mulv(a0, b0), mulc(mulv(a1, b1), load(tables.gammas + i), load(vt.gp + i)));
            const V c1 = add(mulv(a0, b1), mulv(a1, b0));
            store_pairs(h.data() + 2 * i, c0, c1);
        }
    }

    void multiply_ntts_add(Poly& h, const Poly& f, const Poly& g) noexcept {
        for (unsigned i = 0; i < 128; i += 8) {
            V a0, a1, b0, b1, h0, h1;
            load_pairs(f.data() + 2 * i, a0, a1);
            load_pairs(g.data() + 2 * i, b0, b1);
            load_pairs(h.data() + 2 * i, h0, h1);
            const V c0 = add(mulv(a0, b0), mulc(mulv(a1, b1), load(tables.gammas + i), load(vt.gp + i)));
            const V c1 = add(mulv(a0, b1), mulv(a1, b0));
            store_pairs(h.data() + 2 * i, add(h0, c0), add(h1, c1));
        }
    }
#else
    void ntt(Poly& f) noexcept {
        ntt_portable(f);
    }

    void ntt_inverse(Poly& f) noexcept {
        ntt_inverse_portable(f);
    }

    void multiply_ntts(Poly& h, const Poly& f, const Poly& g) noexcept {
        multiply_ntts_portable(h, f, g);
    }

    void multiply_ntts_add(Poly& h, const Poly& f, const Poly& g) noexcept {
        multiply_ntts_add_portable(h, f, g);
    }
#endif

    void byte_encode(uint8_t* out, const Poly& f, unsigned d) noexcept {
        uint64_t acc = 0;
        unsigned bits = 0;
        size_t o = 0;
        for (size_t i = 0; i < N; ++i) {
            acc |= uint64_t(f[i]) << bits;
            bits += d;
            while (bits >= 8) {
                out[o++] = uint8_t(acc);
                acc >>= 8;
                bits -= 8;
            }
        }
    }

    void byte_decode(Poly& f, const uint8_t* in, unsigned d) noexcept {
        uint64_t acc = 0;
        unsigned bits = 0;
        size_t o = 0;
        const uint32_t mask = (uint32_t(1) << d) - 1;
        for (size_t i = 0; i < N; ++i) {
            while (bits < d) {
                acc |= uint64_t(in[o++]) << bits;
                bits += 8;
            }
            uint32_t v = uint32_t(acc) & mask;
            acc >>= d;
            bits -= d;
            f[i] = d == 12 ? reduce(v) : uint16_t(v);
        }
    }
}

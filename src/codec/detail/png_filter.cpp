//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/png_filter.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/png_filter.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace sgcl::inline v1::codec::detail {
    uint8_t paeth(int a, int b, int c) noexcept {
        const int p = a + b - c;
        const int pa = std::abs(p - a);
        const int pb = std::abs(p - b);
        const int pc = std::abs(p - c);
        if (pa <= pb && pa <= pc) {
            return static_cast<uint8_t>(a);
        }
        return static_cast<uint8_t>(pb <= pc ? b : c);
    }

    void unfilter_plain(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        const size_t lead = bpp < n ? bpp : n;
        switch (type) {
            case FilterNone:
                sgcl::detail::copy_bytes(out, raw, n);
                break;
            case FilterSub:
                sgcl::detail::copy_bytes(out, raw, lead);
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + out[i - bpp]);
                }
                break;
            case FilterUp:
                for (size_t i = 0; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + prior[i]);
                }
                break;
            case FilterAverage:
                for (size_t i = 0; i < lead; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + (prior[i] >> 1));
                }
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + ((unsigned(out[i - bpp]) + prior[i]) >> 1));
                }
                break;
            case FilterPaeth:
                // a and c are 0 before the row: the prediction is b
                for (size_t i = 0; i < lead; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + prior[i]);
                }
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(raw[i] + paeth(out[i - bpp], prior[i], prior[i - bpp]));
                }
                break;
        }
    }

    namespace unfilter_vector {
#if ((defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2))) && ((defined(SGCL_CODEC_NEON)))
        Vector paeth(Vector a8, Vector b8, Vector c8) noexcept {
            const int16x8_t a = vreinterpretq_s16_u16(vmovl_u8(a8)), b = vreinterpretq_s16_u16(vmovl_u8(b8)), c = vreinterpretq_s16_u16(vmovl_u8(c8));
            const int16x8_t pa = vabdq_s16(b, c);
            const int16x8_t pb = vabdq_s16(a, c);
            const int16x8_t pc = vabsq_s16(vsubq_s16(vaddq_s16(a, b), vaddq_s16(c, c)));
            const uint16x8_t take_a = vandq_u16(vcleq_s16(pa, pb), vcleq_s16(pa, pc));
            const uint16x8_t take_b = vcleq_s16(pb, pc);
            const int16x8_t bc = vbslq_s16(take_b, b, c);
            return vmovn_u16(vreinterpretq_u16_s16(vbslq_s16(take_a, a, bc)));
        }
#endif

#if ((defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2))) && (!(defined(SGCL_CODEC_NEON)))
        Vector paeth(Vector a8, Vector b8, Vector c8) noexcept {
            const __m128i zero = _mm_setzero_si128();
            const __m128i a = _mm_unpacklo_epi8(a8, zero), b = _mm_unpacklo_epi8(b8, zero), c = _mm_unpacklo_epi8(c8, zero);
            const __m128i pa = abs16(_mm_sub_epi16(b, c));
            const __m128i pb = abs16(_mm_sub_epi16(a, c));
            const __m128i pc = abs16(_mm_sub_epi16(_mm_add_epi16(a, b), _mm_add_epi16(c, c)));
            // x <= y as not (x > y)
            const __m128i not_a = _mm_or_si128(_mm_cmpgt_epi16(pa, pb), _mm_cmpgt_epi16(pa, pc));
            const __m128i not_b = _mm_cmpgt_epi16(pb, pc);
            const __m128i bc = _mm_or_si128(_mm_andnot_si128(not_b, b), _mm_and_si128(not_b, c));
            const __m128i r = _mm_or_si128(_mm_andnot_si128(not_a, a), _mm_and_si128(not_a, bc));
            return _mm_packus_epi16(r, zero);
        }
#endif
    }

    void unfilter(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        if ((type == FilterSub || type == FilterAverage || type == FilterPaeth) && (bpp == 3 || bpp == 4 || bpp == 6 || bpp == 8) && n > bpp) {
            // the first pixel as the plain road makes it (a and c are 0)
            unfilter_plain(type, raw, prior, out, bpp, bpp);
            const size_t done = unfilter_row_vector(type, raw, prior, out, n, bpp);
            for (size_t i = done; i < n; ++i) {
                const uint8_t a = out[i - bpp];
                switch (type) {
                    case FilterSub: out[i] = uint8_t(raw[i] + a); break;
                    case FilterAverage: out[i] = uint8_t(raw[i] + ((unsigned(a) + prior[i]) >> 1)); break;
                    default: out[i] = uint8_t(raw[i] + paeth(a, prior[i], prior[i - bpp])); break;
                }
            }
            return;
        }
#endif
        unfilter_plain(type, raw, prior, out, n, bpp);
    }

    void filter(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        const size_t lead = bpp < n ? bpp : n;
        switch (type) {
            case FilterNone:
                sgcl::detail::copy_bytes(out, x, n);
                break;
            case FilterSub:
                sgcl::detail::copy_bytes(out, x, lead);
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - x[i - bpp]);
                }
                break;
            case FilterUp:
                for (size_t i = 0; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - prior[i]);
                }
                break;
            case FilterAverage:
                for (size_t i = 0; i < lead; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - (prior[i] >> 1));
                }
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - ((unsigned(x[i - bpp]) + prior[i]) >> 1));
                }
                break;
            case FilterPaeth:
                for (size_t i = 0; i < lead; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - prior[i]);
                }
                for (size_t i = bpp; i < n; ++i) {
                    out[i] = static_cast<uint8_t>(x[i] - paeth(x[i - bpp], prior[i], prior[i - bpp]));
                }
                break;
        }
    }

#if defined(SGCL_CODEC_NEON)
    namespace {
        struct FilterNeon {
            using V = uint8x16_t;

            static V load(const uint8_t* p) noexcept {
                return vld1q_u8(p);
            }

            static void store(uint8_t* p, V v) noexcept {
                vst1q_u8(p, v);
            }

            static V sub(V x, V y) noexcept {
                return vsubq_u8(x, y);
            }

            static V average(V a, V b) noexcept {
                return vhaddq_u8(a, b);
            }

            static V paeth(V a, V b, V c) noexcept {
                const V pa = vabdq_u8(b, c), pb = vabdq_u8(a, c);
                const int16x8_t lo = vaddq_s16(vreinterpretq_s16_u16(vsubl_u8(vget_low_u8(a), vget_low_u8(c))),
                                               vreinterpretq_s16_u16(vsubl_u8(vget_low_u8(b), vget_low_u8(c))));
                const int16x8_t hi = vaddq_s16(vreinterpretq_s16_u16(vsubl_high_u8(a, c)), vreinterpretq_s16_u16(vsubl_high_u8(b, c)));
                const V pc = vcombine_u8(vqmovn_u16(vreinterpretq_u16_s16(vabsq_s16(lo))), vqmovn_u16(vreinterpretq_u16_s16(vabsq_s16(hi))));
                const V take_a = vandq_u8(vcleq_u8(pa, pb), vcleq_u8(pa, pc));
                return vbslq_u8(take_a, a, vbslq_u8(vcleq_u8(pb, pc), b, c));
            }

            // the magnitudes of 16 signed bytes, summed into four lanes
            struct Sum {
                uint32x4_t acc = vdupq_n_u32(0);

                void add(V r) noexcept {
                    acc = vpadalq_u16(acc, vpaddlq_u8(vreinterpretq_u8_s8(vabsq_s8(vreinterpretq_s8_u8(r)))));
                }

                uint64_t total() const noexcept {
                    return vaddlvq_u32(acc);
                }
            };
        };
    }
    using FilterVector = FilterNeon;
#elif defined(SGCL_CODEC_SSE2)
    namespace {
        struct FilterSse2 {
            using V = __m128i;

            static V load(const uint8_t* p) noexcept {
                return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            }

            static void store(uint8_t* p, V v) noexcept {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v);
            }

            static V sub(V x, V y) noexcept {
                return _mm_sub_epi8(x, y);
            }

            // floor((a + b) / 2): PAVGB rounds up, the odd sums' bit taken back
            static V average(V a, V b) noexcept {
                return _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi8(1)));
            }

            // x <= y, unsigned bytes
            static V le(V x, V y) noexcept {
                return _mm_cmpeq_epi8(_mm_min_epu8(x, y), x);
            }

            static V absdiff(V x, V y) noexcept {
                return _mm_or_si128(_mm_subs_epu8(x, y), _mm_subs_epu8(y, x));
            }

            static V paeth(V a, V b, V c) noexcept {
                const V zero = _mm_setzero_si128();
                const V pa = absdiff(b, c), pb = absdiff(a, c);
                auto pc16 = [&](V a16, V b16, V c16) {
                    const V d = _mm_sub_epi16(_mm_add_epi16(a16, b16), _mm_add_epi16(c16, c16));
                    return _mm_max_epi16(d, _mm_sub_epi16(zero, d));
                };
                const V pc = _mm_packus_epi16(pc16(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero), _mm_unpacklo_epi8(c, zero)),
                                              pc16(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero), _mm_unpackhi_epi8(c, zero)));
                const V take_a = _mm_and_si128(le(pa, pb), le(pa, pc)), take_b = le(pb, pc);
                const V bc = _mm_or_si128(_mm_and_si128(take_b, b), _mm_andnot_si128(take_b, c));
                return _mm_or_si128(_mm_and_si128(take_a, a), _mm_andnot_si128(take_a, bc));
            }

            // |v| of a signed byte is min(v, -v) of the unsigned ones; PSADBW sums
            struct Sum {
                __m128i acc = _mm_setzero_si128();

                void add(V r) noexcept {
                    const V m = _mm_min_epu8(r, _mm_sub_epi8(_mm_setzero_si128(), r));
                    acc = _mm_add_epi64(acc, _mm_sad_epu8(m, _mm_setzero_si128()));
                }

                uint64_t total() const noexcept {
                    return uint64_t(_mm_cvtsi128_si64(acc)) + uint64_t(_mm_cvtsi128_si64(_mm_unpackhi_epi64(acc, acc)));
                }
            };
        };
    }
    using FilterVector = FilterSse2;
#endif

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    uint64_t score(const uint8_t* p, size_t n) noexcept {
        using F = FilterVector;
        typename F::Sum sum;
        size_t i = 0;
        for (; i + 16 <= n; i += 16) {
            sum.add(F::load(p + i));
        }
        return sum.total() + score_plain(p + i, n - i);
    }

    uint64_t filter_scored(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        using F = FilterVector;
        if (type == FilterNone || type > FilterPaeth || n < bpp + 16) {
            return filter_scored_plain(type, x, prior, out, n, bpp);
        }
        // the first pixel (a and c 0 before the row) as the plain road makes it
        filter(type, x, prior, out, bpp, bpp);
        typename F::Sum sum;
        size_t i = bpp;
        switch (type) {
            case FilterSub:
                for (; i + 16 <= n; i += 16) {
                    const typename F::V r = F::sub(F::load(x + i), F::load(x + i - bpp));
                    F::store(out + i, r);
                    sum.add(r);
                }
                for (size_t k = i; k < n; ++k) {
                    out[k] = uint8_t(x[k] - x[k - bpp]);
                }
                break;
            case FilterUp:
                for (; i + 16 <= n; i += 16) {
                    const typename F::V r = F::sub(F::load(x + i), F::load(prior + i));
                    F::store(out + i, r);
                    sum.add(r);
                }
                for (size_t k = i; k < n; ++k) {
                    out[k] = uint8_t(x[k] - prior[k]);
                }
                break;
            case FilterAverage:
                for (; i + 16 <= n; i += 16) {
                    const typename F::V r = F::sub(F::load(x + i), F::average(F::load(x + i - bpp), F::load(prior + i)));
                    F::store(out + i, r);
                    sum.add(r);
                }
                for (size_t k = i; k < n; ++k) {
                    out[k] = uint8_t(x[k] - ((unsigned(x[k - bpp]) + prior[k]) >> 1));
                }
                break;
            default:
                for (; i + 16 <= n; i += 16) {
                    const typename F::V r = F::sub(F::load(x + i), F::paeth(F::load(x + i - bpp), F::load(prior + i), F::load(prior + i - bpp)));
                    F::store(out + i, r);
                    sum.add(r);
                }
                for (size_t k = i; k < n; ++k) {
                    out[k] = uint8_t(x[k] - paeth(x[k - bpp], prior[k], prior[k - bpp]));
                }
                break;
        }
        return score_plain(out, bpp) + sum.total() + score_plain(out + i, n - i);
    }
#else
    uint64_t score(const uint8_t* p, size_t n) noexcept {
        return score_plain(p, n);
    }

    uint64_t filter_scored(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        return filter_scored_plain(type, x, prior, out, n, bpp);
    }
#endif
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/vp8l_simd.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <src/codec/detail/vp8l_simd.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec::detail::vp8l {
    void argb_to_rgba(const uint32_t* src, uint8_t* dst, size_t n) noexcept {
        size_t i = 0;
#if defined(SGCL_CODEC_NEON)
        for (; i + 16 <= n; i += 16) {
            uint8x16x4_t v = vld4q_u8(reinterpret_cast<const uint8_t*>(src + i));   // b g r a planes
            uint8x16x4_t o = {{v.val[2], v.val[1], v.val[0], v.val[3]}};
            vst4q_u8(dst + i * 4, o);
        }
#elif defined(SGCL_CODEC_SSE2)
        const __m128i ag = _mm_set1_epi32(int(0xff00ff00u));
        const __m128i low = _mm_set1_epi32(0xff);
        for (; i + 4 <= n; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + i));
            const __m128i r = _mm_and_si128(_mm_srli_epi32(v, 16), low);
            const __m128i b = _mm_slli_epi32(_mm_and_si128(v, low), 16);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i * 4), _mm_or_si128(_mm_and_si128(v, ag), _mm_or_si128(r, b)));
        }
#endif
        for (; i < n; ++i) {
            const uint32_t v = src[i];
            dst[i * 4] = uint8_t(v >> 16);
            dst[i * 4 + 1] = uint8_t(v >> 8);
            dst[i * 4 + 2] = uint8_t(v);
            dst[i * 4 + 3] = uint8_t(v >> 24);
        }
    }

    void argb_to_rgb(const uint32_t* src, uint8_t* dst, size_t n) noexcept {
        size_t i = 0;
#if defined(SGCL_CODEC_NEON)
        for (; i + 16 <= n; i += 16) {
            uint8x16x4_t v = vld4q_u8(reinterpret_cast<const uint8_t*>(src + i));
            uint8x16x3_t o = {{v.val[2], v.val[1], v.val[0]}};
            vst3q_u8(dst + i * 3, o);
        }
#elif defined(SGCL_CODEC_SSE2)
        // each word r g b 0 (R and B swapped, A dropped), then the four
        // pixels of a vector packed to its low 12 bytes: three bytes of each
        // 64-bit half moved down to the first's, the second half's six to
        // byte 6; four vectors of 12 make three stores of 16
        const __m128i g = _mm_set1_epi32(0xff00), low = _mm_set1_epi32(0xff);
        const __m128i first = _mm_set_epi32(0, 0xffffff, 0, 0xffffff), second = _mm_set_epi32(0xffff, int(0xff000000u), 0xffff, int(0xff000000u));
        const __m128i half0 = _mm_set_epi32(0, 0, 0xffff, -1), half1 = _mm_set_epi32(0, -1, int(0xffff0000u), 0);
        auto twelve = [&](const uint32_t* p) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            const __m128i rgb = _mm_or_si128(_mm_and_si128(v, g), _mm_or_si128(_mm_and_si128(_mm_srli_epi32(v, 16), low), _mm_slli_epi32(_mm_and_si128(v, low), 16)));
            // 64-bit halves: bytes 0-2 stay, 4-6 to 3-5
            const __m128i six = _mm_or_si128(_mm_and_si128(rgb, first), _mm_and_si128(_mm_srli_epi64(rgb, 8), second));
            return _mm_or_si128(_mm_and_si128(six, half0), _mm_and_si128(_mm_srli_si128(six, 2), half1));
        };
        for (; i + 16 <= n; i += 16) {
            const __m128i a = twelve(src + i), b = twelve(src + i + 4), c = twelve(src + i + 8), d = twelve(src + i + 12);
            uint8_t* o = dst + i * 3;
            _mm_storeu_si128(reinterpret_cast<__m128i*>(o), _mm_or_si128(a, _mm_slli_si128(b, 12)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 16), _mm_or_si128(_mm_srli_si128(b, 4), _mm_slli_si128(c, 8)));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(o + 32), _mm_or_si128(_mm_srli_si128(c, 8), _mm_slli_si128(d, 4)));
        }
#endif
        for (; i < n; ++i) {
            const uint32_t v = src[i];
            dst[i * 3] = uint8_t(v >> 16);
            dst[i * 3 + 1] = uint8_t(v >> 8);
            dst[i * 3 + 2] = uint8_t(v);
        }
    }

    void add_green(uint32_t* p, size_t n) noexcept {
        size_t i = 0;
#if defined(SGCL_CODEC_NEON)
        const uint32x4_t low = vdupq_n_u32(0xff);
        for (; i + 4 <= n; i += 4) {
            const uint32x4_t v = vld1q_u32(p + i);
            const uint32x4_t g = vandq_u32(vshrq_n_u32(v, 8), low);
            const uint32x4_t add = vorrq_u32(g, vshlq_n_u32(g, 16));
            vst1q_u32(p + i, vreinterpretq_u32_u8(vaddq_u8(vreinterpretq_u8_u32(v), vreinterpretq_u8_u32(add))));
        }
#elif defined(SGCL_CODEC_SSE2)
        const __m128i low = _mm_set1_epi32(0xff);
        for (; i + 4 <= n; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
            const __m128i g = _mm_and_si128(_mm_srli_epi32(v, 8), low);
            const __m128i add = _mm_or_si128(g, _mm_slli_epi32(g, 16));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p + i), _mm_add_epi8(v, add));
        }
#endif
        for (; i < n; ++i) {
            const uint32_t v = p[i];
            const uint32_t g = (v >> 8) & 0xff;
            p[i] = add_pixels(v, g | g << 16);
        }
    }

    void color_transform(uint32_t* p, size_t n, uint32_t element) noexcept {
        const int8_t g2r = int8_t(element & 0xff);
        const int8_t g2b = int8_t((element >> 8) & 0xff);
        const int8_t r2b = int8_t((element >> 16) & 0xff);
        size_t i = 0;
#if defined(SGCL_CODEC_NEON)
        const int8x8_t tg2r = vdup_n_s8(g2r), tg2b = vdup_n_s8(g2b), tr2b = vdup_n_s8(r2b);
        for (; i + 16 <= n; i += 16) {
            uint8x16x4_t v = vld4q_u8(reinterpret_cast<const uint8_t*>(p + i));   // b g r a
            const int8x16_t g = vreinterpretq_s8_u8(v.val[1]);
            auto delta = [](int8x16_t c, int8x8_t t) {
                const int16x8_t lo = vshrq_n_s16(vmull_s8(vget_low_s8(c), t), 5);
                const int16x8_t hi = vshrq_n_s16(vmull_s8(vget_high_s8(c), t), 5);
                return vcombine_u8(vmovn_u16(vreinterpretq_u16_s16(lo)), vmovn_u16(vreinterpretq_u16_s16(hi)));
            };
            const uint8x16_t red = vaddq_u8(v.val[2], delta(g, tg2r));
            uint8x16_t blue = vaddq_u8(v.val[0], delta(g, tg2b));
            blue = vaddq_u8(blue, delta(vreinterpretq_s8_u8(red), tr2b));
            v.val[2] = red;
            v.val[0] = blue;
            vst4q_u8(reinterpret_cast<uint8_t*>(p + i), v);
        }
#elif defined(SGCL_CODEC_SSE2)
        const __m128i low = _mm_set1_epi32(0xff);
        const __m128i ag = _mm_set1_epi32(int(0xff00ff00u));
        const __m128i tg2r = _mm_set1_epi32(g2r), tg2b = _mm_set1_epi32(g2b), tr2b = _mm_set1_epi32(r2b);
        // a signed byte of each lane's word at bit `shift`, sign-extended
        auto signed_byte = [](__m128i v, int shift) {
            return _mm_srai_epi32(_mm_sll_epi32(v, _mm_cvtsi32_si128(24 - shift)), 24);
        };
        // (t * c) >> 5 in the low 16 bits of each lane (the products fit)
        auto delta = [&](__m128i c, __m128i t) {
            return _mm_and_si128(_mm_srai_epi16(_mm_mullo_epi16(c, t), 5), low);
        };
        for (; i + 4 <= n; i += 4) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + i));
            const __m128i g = signed_byte(v, 8);
            const __m128i red = _mm_and_si128(_mm_add_epi32(_mm_and_si128(_mm_srli_epi32(v, 16), low), delta(g, tg2r)), low);
            __m128i blue = _mm_add_epi32(_mm_and_si128(v, low), delta(g, tg2b));
            blue = _mm_and_si128(_mm_add_epi32(blue, delta(signed_byte(red, 0), tr2b)), low);
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p + i), _mm_or_si128(_mm_and_si128(v, ag), _mm_or_si128(_mm_slli_epi32(red, 16), blue)));
        }
#endif
        for (; i < n; ++i) {
            const uint32_t v = p[i];
            const int8_t green = int8_t((v >> 8) & 0xff);
            const uint32_t red = ((v >> 16) + uint32_t(color_delta(g2r, green))) & 0xff;
            uint32_t blue = (v + uint32_t(color_delta(g2b, green))) & 0xff;
            blue = (blue + uint32_t(color_delta(r2b, int8_t(red)))) & 0xff;
            p[i] = (v & 0xff00ff00u) | red << 16 | blue;
        }
    }

    void predict_top(unsigned mode, uint32_t* cur, const uint32_t* top, size_t n) noexcept {
        size_t i = 0;
#if defined(SGCL_CODEC_NEON)
        for (; i + 4 <= n; i += 4) {
            const uint8x16_t t = vreinterpretq_u8_u32(vld1q_u32(top + i));
            uint8x16_t pred;
            switch (mode) {
                case 2: pred = t; break;
                case 3: pred = vreinterpretq_u8_u32(vld1q_u32(top + i + 1)); break;
                case 4: pred = vreinterpretq_u8_u32(vld1q_u32(top + i - 1)); break;
                case 8: pred = vhaddq_u8(vreinterpretq_u8_u32(vld1q_u32(top + i - 1)), t); break;
                case 9: pred = vhaddq_u8(t, vreinterpretq_u8_u32(vld1q_u32(top + i + 1))); break;
                default: pred = vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u)); break;
            }
            vst1q_u32(cur + i, vreinterpretq_u32_u8(vaddq_u8(vreinterpretq_u8_u32(vld1q_u32(cur + i)), pred)));
        }
#elif defined(SGCL_CODEC_SSE2)
        const __m128i half = _mm_set1_epi8(0x7f);
        auto avg = [&](__m128i a, __m128i b) {
            return _mm_add_epi8(_mm_and_si128(a, b), _mm_and_si128(_mm_srli_epi16(_mm_xor_si128(a, b), 1), half));
        };
        auto load = [](const uint32_t* q) {
            return _mm_loadu_si128(reinterpret_cast<const __m128i*>(q));
        };
        for (; i + 4 <= n; i += 4) {
            const __m128i t = load(top + i);
            __m128i pred;
            switch (mode) {
                case 2: pred = t; break;
                case 3: pred = load(top + i + 1); break;
                case 4: pred = load(top + i - 1); break;
                case 8: pred = avg(load(top + i - 1), t); break;
                case 9: pred = avg(t, load(top + i + 1)); break;
                default: pred = _mm_set1_epi32(int(0xff000000u)); break;
            }
            _mm_storeu_si128(reinterpret_cast<__m128i*>(cur + i), _mm_add_epi8(load(cur + i), pred));
        }
#endif
        for (; i < n; ++i) {
            uint32_t pred;
            switch (mode) {
                case 2: pred = top[i]; break;
                case 3: pred = top[i + 1]; break;
                case 4: pred = top[ptrdiff_t(i) - 1]; break;
                case 8: pred = average2(top[ptrdiff_t(i) - 1], top[i]); break;
                case 9: pred = average2(top[i], top[i + 1]); break;
                default: pred = 0xff000000u; break;
            }
            cur[i] = add_pixels(cur[i], pred);
        }
    }

    uint32_t predict_left_plain(unsigned mode, uint32_t L, uint32_t T, uint32_t TL, uint32_t TR) noexcept {
        switch (mode) {
            case 1: return L;
            case 5: return average2(average2(L, TR), T);
            case 6: return average2(L, TL);
            case 7: return average2(L, T);
            case 10: return average2(average2(L, TL), average2(T, TR));
            case 11: return select_plain(L, T, TL);
            case 12: return clamp_full_plain(L, T, TL);
            default: return clamp_half_plain(average2(L, T), TL);
        }
    }

    namespace predict_run {
#if (defined(SGCL_CODEC_NEON))
        void left(uint32_t* cur, size_t n) noexcept {
            size_t i = 0;
            uint8x16_t carry = vreinterpretq_u8_u32(vdupq_n_u32(cur[-1]));
            const uint8x16_t zero = vdupq_n_u8(0);
            for (; i + 4 <= n; i += 4) {
                uint8x16_t v = vreinterpretq_u8_u32(vld1q_u32(cur + i));
                v = vaddq_u8(v, vextq_u8(zero, v, 12));
                v = vaddq_u8(v, vextq_u8(zero, v, 8));
                v = vaddq_u8(v, carry);
                vst1q_u32(cur + i, vreinterpretq_u32_u8(v));
                carry = vreinterpretq_u8_u32(vdupq_laneq_u32(vreinterpretq_u32_u8(v), 3));
            }
            for (; i < n; ++i) {
                cur[i] = add_pixels(cur[i], cur[ptrdiff_t(i) - 1]);
            }
        }
#endif

#if !(defined(SGCL_CODEC_NEON)) && (defined(SGCL_CODEC_SSE2))
        void left(uint32_t* cur, size_t n) noexcept {
            size_t i = 0;
            __m128i carry = _mm_set1_epi32(int(cur[-1]));
            for (; i + 4 <= n; i += 4) {
                __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(cur + i));
                v = _mm_add_epi8(v, _mm_slli_si128(v, 4));
                v = _mm_add_epi8(v, _mm_slli_si128(v, 8));
                v = _mm_add_epi8(v, carry);
                _mm_storeu_si128(reinterpret_cast<__m128i*>(cur + i), v);
                carry = _mm_shuffle_epi32(v, _MM_SHUFFLE(3, 3, 3, 3));
            }
            for (; i < n; ++i) {
                cur[i] = add_pixels(cur[i], cur[ptrdiff_t(i) - 1]);
            }
        }
#endif
    }

    void predict_left_run(unsigned mode, uint32_t* cur, const uint32_t* top, size_t n) noexcept {
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
        using namespace predict_run;
        switch (mode) {
            case 1: left(cur, n); return;
            case 12: vector<12>(cur, top, n); return;
            case 13: vector<13>(cur, top, n); return;
            default: break;
        }
#endif
        predict_left_run_plain(mode, cur, top, n);
    }

#if defined(SGCL_CODEC_NEON)
    namespace {
        struct ResidualNeon {
            using V = uint8x16_t;

            static V load(const uint32_t* p) noexcept {
                return vreinterpretq_u8_u32(vld1q_u32(p));
            }

            static void store(uint32_t* p, V v) noexcept {
                vst1q_u32(p, vreinterpretq_u32_u8(v));
            }

            static V black() noexcept {
                return vreinterpretq_u8_u32(vdupq_n_u32(0xff000000u));
            }

            static V avg(V a, V b) noexcept {
                return vhaddq_u8(a, b);
            }

            static V sub(V a, V b) noexcept {
                return vsubq_u8(a, b);
            }

            // L when Σ|T − TL| < Σ|L − TL| over a pixel's channels, else T
            static V select(V L, V T, V TL) noexcept {
                const uint32x4_t pl = vpaddlq_u16(vpaddlq_u8(vabdq_u8(T, TL)));
                const uint32x4_t pt = vpaddlq_u16(vpaddlq_u8(vabdq_u8(L, TL)));
                return vbslq_u8(vreinterpretq_u8_u32(vcltq_u32(pl, pt)), L, T);
            }

            static V clamp_full(V a, V b, V c) noexcept {
                const int16x8_t lo = vaddq_s16(vreinterpretq_s16_u16(vsubl_u8(vget_low_u8(b), vget_low_u8(c))), vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(a))));
                const int16x8_t hi = vaddq_s16(vreinterpretq_s16_u16(vsubl_high_u8(b, c)), vreinterpretq_s16_u16(vmovl_high_u8(a)));
                return vcombine_u8(vqmovun_s16(lo), vqmovun_s16(hi));
            }

            // clamp(a + (a − b) / 2), the division toward zero
            static V clamp_half(V a, V b) noexcept {
                auto eight = [](int16x8_t x, int16x8_t y) {
                    const int16x8_t d = vsubq_s16(x, y);
                    return vqmovun_s16(vaddq_s16(x, vshrq_n_s16(vsubq_s16(d, vshrq_n_s16(d, 15)), 1)));
                };
                return vcombine_u8(eight(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(a))), vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(b)))),
                                   eight(vreinterpretq_s16_u16(vmovl_high_u8(a)), vreinterpretq_s16_u16(vmovl_high_u8(b))));
            }
        };
    }
    using ResidualVector = ResidualNeon;
#elif defined(SGCL_CODEC_SSE2)
    namespace {
        struct ResidualSse2 {
            using V = __m128i;

            static V load(const uint32_t* p) noexcept {
                return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
            }

            static void store(uint32_t* p, V v) noexcept {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v);
            }

            static V black() noexcept {
                return _mm_set1_epi32(int(0xff000000u));
            }

            // rounded down: PAVGB rounds up, the odd sums' bit taken back
            static V avg(V a, V b) noexcept {
                return _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi8(1)));
            }

            static V sub(V a, V b) noexcept {
                return _mm_sub_epi8(a, b);
            }

            // a pixel's four absolute differences summed into its 32-bit lane
            static V sums(V a, V b) noexcept {
                const V d = _mm_or_si128(_mm_subs_epu8(a, b), _mm_subs_epu8(b, a));
                const V pairs = _mm_add_epi16(_mm_and_si128(d, _mm_set1_epi16(0xff)), _mm_srli_epi16(d, 8));
                return _mm_add_epi32(_mm_and_si128(pairs, _mm_set1_epi32(0xffff)), _mm_srli_epi32(pairs, 16));
            }

            static V select(V L, V T, V TL) noexcept {
                const V take_l = _mm_cmplt_epi32(sums(T, TL), sums(L, TL));   // the sums are at most 1020: signed compare
                return _mm_or_si128(_mm_and_si128(take_l, L), _mm_andnot_si128(take_l, T));
            }

            static V clamp_full(V a, V b, V c) noexcept {
                const V zero = _mm_setzero_si128();
                auto eight = [&](V x, V y, V z) { return _mm_sub_epi16(_mm_add_epi16(x, y), z); };
                return _mm_packus_epi16(eight(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero), _mm_unpacklo_epi8(c, zero)),
                                        eight(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero), _mm_unpackhi_epi8(c, zero)));
            }

            static V clamp_half(V a, V b) noexcept {
                const V zero = _mm_setzero_si128();
                auto eight = [](V x, V y) {
                    const V d = _mm_sub_epi16(x, y);
                    return _mm_add_epi16(x, _mm_srai_epi16(_mm_sub_epi16(d, _mm_srai_epi16(d, 15)), 1));
                };
                return _mm_packus_epi16(eight(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero)), eight(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero)));
            }
        };
    }
    using ResidualVector = ResidualSse2;
#endif

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    namespace {
        template<unsigned Mode>
        size_t residuals_of(const uint32_t* cur, const uint32_t* top, uint32_t* out, size_t n) noexcept {
            using F = ResidualVector;
            size_t i = 0;
            for (; i + 4 <= n; i += 4) {
                const typename F::V L = F::load(cur + i - 1), T = F::load(top + i), TL = F::load(top + i - 1), TR = F::load(top + i + 1);
                typename F::V pred;
                if constexpr (Mode == 0) {
                    pred = F::black();
                } else if constexpr (Mode == 1) {
                    pred = L;
                } else if constexpr (Mode == 2) {
                    pred = T;
                } else if constexpr (Mode == 3) {
                    pred = TR;
                } else if constexpr (Mode == 4) {
                    pred = TL;
                } else if constexpr (Mode == 5) {
                    pred = F::avg(F::avg(L, TR), T);
                } else if constexpr (Mode == 6) {
                    pred = F::avg(L, TL);
                } else if constexpr (Mode == 7) {
                    pred = F::avg(L, T);
                } else if constexpr (Mode == 8) {
                    pred = F::avg(TL, T);
                } else if constexpr (Mode == 9) {
                    pred = F::avg(T, TR);
                } else if constexpr (Mode == 10) {
                    pred = F::avg(F::avg(L, TL), F::avg(T, TR));
                } else if constexpr (Mode == 11) {
                    pred = F::select(L, T, TL);
                } else if constexpr (Mode == 12) {
                    pred = F::clamp_full(L, T, TL);
                } else {
                    pred = F::clamp_half(F::avg(L, T), TL);
                }
                F::store(out + i, F::sub(F::load(cur + i), pred));
            }
            return i;
        }
    }

    void residuals(unsigned mode, const uint32_t* cur, const uint32_t* top, uint32_t* out, size_t n) noexcept {
        size_t i;
        switch (mode) {
            case 0: i = residuals_of<0>(cur, top, out, n); break;
            case 1: i = residuals_of<1>(cur, top, out, n); break;
            case 2: i = residuals_of<2>(cur, top, out, n); break;
            case 3: i = residuals_of<3>(cur, top, out, n); break;
            case 4: i = residuals_of<4>(cur, top, out, n); break;
            case 5: i = residuals_of<5>(cur, top, out, n); break;
            case 6: i = residuals_of<6>(cur, top, out, n); break;
            case 7: i = residuals_of<7>(cur, top, out, n); break;
            case 8: i = residuals_of<8>(cur, top, out, n); break;
            case 9: i = residuals_of<9>(cur, top, out, n); break;
            case 10: i = residuals_of<10>(cur, top, out, n); break;
            case 11: i = residuals_of<11>(cur, top, out, n); break;
            case 12: i = residuals_of<12>(cur, top, out, n); break;
            default: i = residuals_of<13>(cur, top, out, n); break;
        }
        residuals_plain(mode, cur + i, top + i, out + i, n - i);
    }
#else
    void residuals(unsigned mode, const uint32_t* cur, const uint32_t* top, uint32_t* out, size_t n) noexcept {
        residuals_plain(mode, cur, top, out, n);
    }
#endif
}

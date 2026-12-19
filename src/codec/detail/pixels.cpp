//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tables of sgcl/codec/detail/pixels.h (DESIGN 570: constant data no program needs at compile time)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/cpu.h>

#if defined(SGCL_CODEC_SSE2) && defined(SGCL_CPU_X86)
#include <immintrin.h>
#endif

namespace sgcl::inline v1::codec::detail {
    // The hot pairs of integer formats on the vector road (NEON; SSE2 the
    // ones it does without a byte shuffle), the same bytes as
    // convert_pixels: gray spread to RGB(A), RGB(A) to gray by luma (the
    // sums in 32-bit lanes, the high half of sum + 2^15), and 16-bit
    // channels to 8-bit ones (narrow: the high half of v · 255 + 32895).
    // The pixels after the last whole vector go through convert_pixels.
    // Kept where they measured faster (rgb8 to gray8 did not: clang
    // vectorises the template, 0.150 vs 0.155 ns a pixel on arm64)
    namespace {
        using Pf = pixel_format;

        template<Pf S, Pf D>
        void rest(const std::byte* src, std::byte* dst, size_t i, size_t count) noexcept {
            convert_pixels<S, D, false>(src + i * bytes_per_pixel(S), dst + i * bytes_per_pixel(D), count - i);
        }

        constexpr unsigned at(Pf s, Pf d) noexcept {
            return static_cast<unsigned>(s) * PixelFormatCount + static_cast<unsigned>(d);
        }

#if defined(SGCL_CODEC_NEON)
        const uint8_t* u8(const std::byte* p) noexcept {
            return reinterpret_cast<const uint8_t*>(p);
        }

        uint8_t* u8(std::byte* p) noexcept {
            return reinterpret_cast<uint8_t*>(p);
        }

        void gray8_to_rgba8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            size_t i = 0;
            const uint8x16_t full = vdupq_n_u8(255);
            for (; i + 16 <= count; i += 16) {
                const uint8x16_t g = vld1q_u8(u8(src) + i);
                vst4q_u8(u8(dst) + 4 * i, (uint8x16x4_t{{g, g, g, full}}));
            }
            rest<Pf::gray8, Pf::rgba8>(src, dst, i, count);
        }

        void gray8_to_rgb8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            size_t i = 0;
            for (; i + 16 <= count; i += 16) {
                const uint8x16_t g = vld1q_u8(u8(src) + i);
                vst3q_u8(u8(dst) + 3 * i, (uint8x16x3_t{{g, g, g}}));
            }
            rest<Pf::gray8, Pf::rgb8>(src, dst, i, count);
        }

        // luma (pixels.h) of 16 pixels
        uint8x16_t luma16(uint8x16_t r, uint8x16_t g, uint8x16_t b) noexcept {
            const uint32x4_t half = vdupq_n_u32(32768);
            auto four = [&](uint16x4_t r4, uint16x4_t g4, uint16x4_t b4) {
                const uint32x4_t s = vmlal_n_u16(vmlal_n_u16(vmull_n_u16(r4, 19595), g4, 38470), b4, 7471);
                return vaddhn_u32(s, half);
            };
            const uint16x8_t rl = vmovl_u8(vget_low_u8(r)), gl = vmovl_u8(vget_low_u8(g)), bl = vmovl_u8(vget_low_u8(b));
            const uint16x8_t rh = vmovl_high_u8(r), gh = vmovl_high_u8(g), bh = vmovl_high_u8(b);
            const uint16x8_t lo = vcombine_u16(four(vget_low_u16(rl), vget_low_u16(gl), vget_low_u16(bl)), four(vget_high_u16(rl), vget_high_u16(gl), vget_high_u16(bl)));
            const uint16x8_t hi = vcombine_u16(four(vget_low_u16(rh), vget_low_u16(gh), vget_low_u16(bh)), four(vget_high_u16(rh), vget_high_u16(gh), vget_high_u16(bh)));
            return vcombine_u8(vmovn_u16(lo), vmovn_u16(hi));
        }

        void rgba8_to_gray8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            size_t i = 0;
            for (; i + 16 <= count; i += 16) {
                const uint8x16x4_t v = vld4q_u8(u8(src) + 4 * i);
                vst1q_u8(u8(dst) + i, luma16(v.val[0], v.val[1], v.val[2]));
            }
            rest<Pf::rgba8, Pf::gray8>(src, dst, i, count);
        }

        void rgba8_to_gray_alpha8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            size_t i = 0;
            for (; i + 16 <= count; i += 16) {
                const uint8x16x4_t v = vld4q_u8(u8(src) + 4 * i);
                vst2q_u8(u8(dst) + 2 * i, (uint8x16x2_t{{luma16(v.val[0], v.val[1], v.val[2]), v.val[3]}}));
            }
            rest<Pf::rgba8, Pf::gray_alpha8>(src, dst, i, count);
        }

        // 16-bit channels to 8-bit ones, the layout kept: k channels a pixel
        template<Pf S, Pf D, unsigned K>
        void narrow16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;   // channels
            const uint32x4_t round = vdupq_n_u32(32895);
            size_t c = 0;
            for (; c + 16 <= n; c += 16) {
                uint16x8_t v[2];
                std::memcpy(v, src + 2 * c, sizeof v);   // the machine's words (little-endian)
                auto half = [&](uint16x8_t x) {
                    return vcombine_u16(vaddhn_u32(vmull_n_u16(vget_low_u16(x), 255), round), vaddhn_u32(vmull_high_n_u16(x, 255), round));
                };
                vst1q_u8(u8(dst) + c, vcombine_u8(vmovn_u16(half(v[0])), vmovn_u16(half(v[1]))));
            }
            rest<S, D>(src, dst, c / K, count);
        }

        // Half floats to floats and back, channel by channel (the layouts
        // of a pair the same): FCVTL/FCVTN, the instructions the scalar
        // _Float16 conversions are (the same bits, NaNs included)
        template<Pf S, Pf D, unsigned K>
        void half_to_float16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;
            size_t c = 0;
            // byte loads and stores: a row need not sit at the address of its words
            for (; c + 16 <= n; c += 16) {
                const uint8x16x2_t b = vld1q_u8_x2(u8(src) + 2 * c);
                const uint16x8_t h0 = vreinterpretq_u16_u8(b.val[0]), h1 = vreinterpretq_u16_u8(b.val[1]);
                vst1q_u8_x4(u8(dst) + 4 * c, (uint8x16x4_t{{vreinterpretq_u8_f32(vcvt_f32_f16(vreinterpret_f16_u16(vget_low_u16(h0)))),
                                                           vreinterpretq_u8_f32(vcvt_high_f32_f16(vreinterpretq_f16_u16(h0))),
                                                           vreinterpretq_u8_f32(vcvt_f32_f16(vreinterpret_f16_u16(vget_low_u16(h1)))),
                                                           vreinterpretq_u8_f32(vcvt_high_f32_f16(vreinterpretq_f16_u16(h1)))}}));
            }
            rest<S, D>(src, dst, c / K, count);
        }

        template<Pf S, Pf D, unsigned K>
        void float_to_half16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;
            size_t c = 0;
            for (; c + 16 <= n; c += 16) {
                const uint8x16x4_t b = vld1q_u8_x4(u8(src) + 4 * c);
                auto f = [&](int k) { return vreinterpretq_f32_u8(b.val[k]); };
                vst1q_u8_x2(u8(dst) + 2 * c, (uint8x16x2_t{{vreinterpretq_u8_f16(vcvt_high_f16_f32(vcvt_f16_f32(f(0)), f(1))),
                                                           vreinterpretq_u8_f16(vcvt_high_f16_f32(vcvt_f16_f32(f(2)), f(3)))}}));
            }
            rest<S, D>(src, dst, c / K, count);
        }
#elif defined(SGCL_CODEC_SSE2)
        __m128i load(const std::byte* p) noexcept {
            return _mm_loadu_si128(reinterpret_cast<const __m128i*>(p));
        }

        void store(std::byte* p, __m128i v) noexcept {
            _mm_storeu_si128(reinterpret_cast<__m128i*>(p), v);
        }

        void gray8_to_rgba8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            size_t i = 0;
            const __m128i full = _mm_set1_epi8(-1);
            for (; i + 16 <= count; i += 16) {
                const __m128i g = load(src + i);
                const __m128i gg[2] = {_mm_unpacklo_epi8(g, g), _mm_unpackhi_epi8(g, g)};
                const __m128i ga[2] = {_mm_unpacklo_epi8(g, full), _mm_unpackhi_epi8(g, full)};
                for (int h = 0; h < 2; ++h) {
                    store(dst + 4 * i + 32 * size_t(h), _mm_unpacklo_epi16(gg[h], ga[h]));
                    store(dst + 4 * i + 32 * size_t(h) + 16, _mm_unpackhi_epi16(gg[h], ga[h]));
                }
            }
            rest<Pf::gray8, Pf::rgba8>(src, dst, i, count);
        }

        void rgb8_to_rgba8(const std::byte* src, std::byte* dst, size_t count) noexcept {
            // 12 bytes (4 pixels) into the halves: pixels 0, 1 low, 2, 3 high;
            // in each half the second pixel's bytes one place up, alpha set
            size_t i = 0;
            const __m128i first = _mm_set_epi32(0, 0xffffff, 0, 0xffffff), second = _mm_set_epi32(0xffffff, 0, 0xffffff, 0);
            const __m128i alpha = _mm_set1_epi32(int(0xff000000u));
            for (; i + 6 <= count; i += 4) {   // a load of 16 bytes: 5⅓ pixels
                const __m128i x = load(src + 3 * i);
                const __m128i y = _mm_unpacklo_epi64(x, _mm_srli_si128(x, 6));
                store(dst + 4 * i, _mm_or_si128(_mm_or_si128(_mm_and_si128(y, first), _mm_and_si128(_mm_slli_epi64(y, 8), second)), alpha));
            }
            rest<Pf::rgb8, Pf::rgba8>(src, dst, i, count);
        }

        template<Pf S, Pf D, unsigned K>
        void narrow16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;
            const __m128i k255 = _mm_set1_epi16(255), round = _mm_set1_epi16(int16_t(32895)), top = _mm_set1_epi16(int16_t(0x8000));
            // the high half of v · 255 + 32895: PMULHUW's high half plus the carry of the low halves' sum
            auto eight = [&](__m128i v) {
                const __m128i lo = _mm_mullo_epi16(v, k255), sum = _mm_add_epi16(lo, round);
                const __m128i carry = _mm_cmpgt_epi16(_mm_xor_si128(lo, top), _mm_xor_si128(sum, top));   // sum < lo, unsigned: -1
                return _mm_sub_epi16(_mm_mulhi_epu16(v, k255), carry);
            };
            size_t c = 0;
            for (; c + 16 <= n; c += 16) {
                store(dst + c, _mm_packus_epi16(eight(load(src + 2 * c)), eight(load(src + 2 * c + 16))));
            }
            rest<S, D>(src, dst, c / K, count);
        }

#if defined(SGCL_CPU_X86)
        // Half floats to floats and back by F16C behind the wide gate:
        // VCVTPH2PS and VCVTPS2PH (rounding to nearest even), eight lanes a
        // vector, sixteen a turn; the bits of float_pixels.h's portable
        // forms, NaNs included (quieted, the payload's top kept; a float's
        // subnormal, whatever MXCSR.DAZ says, is a signed zero in a half).
        // The elements done returned, a multiple of 8
        SGCL_TARGET_X86_WIDE size_t half_to_float_f16c(const std::byte* src, std::byte* dst, size_t n) noexcept {
            size_t c = 0;
            for (; c + 16 <= n; c += 16) {
                const __m256i h = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(src + 2 * c));
                _mm256_storeu_ps(reinterpret_cast<float*>(dst + 4 * c), _mm256_cvtph_ps(_mm256_castsi256_si128(h)));
                _mm256_storeu_ps(reinterpret_cast<float*>(dst + 4 * c + 32), _mm256_cvtph_ps(_mm256_extracti128_si256(h, 1)));
            }
            if (c + 8 <= n) {
                _mm256_storeu_ps(reinterpret_cast<float*>(dst + 4 * c), _mm256_cvtph_ps(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 2 * c))));
                c += 8;
            }
            return c;
        }

        SGCL_TARGET_X86_WIDE size_t float_to_half_f16c(const std::byte* src, std::byte* dst, size_t n) noexcept {
            size_t c = 0;
            for (; c + 16 <= n; c += 16) {
                const __m128i a = _mm256_cvtps_ph(_mm256_loadu_ps(reinterpret_cast<const float*>(src + 4 * c)), _MM_FROUND_TO_NEAREST_INT);
                const __m128i b = _mm256_cvtps_ph(_mm256_loadu_ps(reinterpret_cast<const float*>(src + 4 * c + 32)), _MM_FROUND_TO_NEAREST_INT);
                _mm256_storeu_si256(reinterpret_cast<__m256i*>(dst + 2 * c), _mm256_set_m128i(b, a));
            }
            if (c + 8 <= n) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + 2 * c), _mm256_cvtps_ph(_mm256_loadu_ps(reinterpret_cast<const float*>(src + 4 * c)), _MM_FROUND_TO_NEAREST_INT));
                c += 8;
            }
            return c;
        }
#endif

        // Half floats to floats and back on SSE2 where the wide gate is
        // shut: float_pixels.h's portable bit forms, four lanes at once,
        // every case as a mask and the cases blended
        template<Pf S, Pf D, unsigned K>
        void half_to_float16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;
#if defined(SGCL_CPU_X86)
            if (n >= 16 && sgcl::detail::cpu::wide()) {
                rest<S, D>(src, dst, half_to_float_f16c(src, dst, n) / K, count);
                return;
            }
#endif
            const __m128i zero = _mm_setzero_si128(), low15 = _mm_set1_epi32(0x7fff), exp = _mm_set1_epi32(0x7c00), man = _mm_set1_epi32(0x3ff);
            const __m128i inf = _mm_set1_epi32(0x7f800000), quiet = _mm_set1_epi32(0x400000);
            const __m128 scale = _mm_set1_ps(0x1p112f);
            auto four = [&](__m128i h) {
                const __m128i magnitude = _mm_slli_epi32(_mm_and_si128(h, low15), 13);
                const __m128i scaled = _mm_castps_si128(_mm_mul_ps(_mm_castsi128_ps(magnitude), scale));
                const __m128i special = _mm_cmpeq_epi32(_mm_and_si128(h, exp), exp);
                const __m128i nan = _mm_andnot_si128(_mm_cmpeq_epi32(_mm_and_si128(h, man), zero), special);
                const __m128i odd = _mm_or_si128(_mm_or_si128(inf, magnitude), _mm_and_si128(nan, quiet));
                const __m128i bits = _mm_or_si128(_mm_and_si128(special, odd), _mm_andnot_si128(special, scaled));
                return _mm_or_si128(bits, _mm_slli_epi32(_mm_srli_epi32(_mm_slli_epi32(h, 16), 31), 31));
            };
            size_t c = 0;
            for (; c + 8 <= n; c += 8) {
                const __m128i h = load(src + 2 * c);
                store(dst + 4 * c, four(_mm_unpacklo_epi16(h, zero)));
                store(dst + 4 * c + 16, four(_mm_unpackhi_epi16(h, zero)));
            }
            rest<S, D>(src, dst, c / K, count);
        }

        template<Pf S, Pf D, unsigned K>
        void float_to_half16(const std::byte* src, std::byte* dst, size_t count) noexcept {
            const size_t n = count * K;
#if defined(SGCL_CPU_X86)
            if (n >= 16 && sgcl::detail::cpu::wide()) {
                rest<S, D>(src, dst, float_to_half_f16c(src, dst, n) / K, count);
                return;
            }
#endif
            const __m128i abs = _mm_set1_epi32(0x7fffffff), inf = _mm_set1_epi32(0x7f800000), big = _mm_set1_epi32(0x477ff000 - 1);
            const __m128i small = _mm_set1_epi32(0x38800000), one = _mm_set1_epi32(1), man = _mm_set1_epi32(0x3ff);
            const __m128i h_inf = _mm_set1_epi32(0x7c00), h_nan = _mm_set1_epi32(0x7e00), rebias = _mm_set1_epi32(int((uint32_t(15 - 127) << 23) + 0xfff));
            const __m128i half_bits = _mm_set1_epi32(0x3f000000);
            auto four = [&](__m128i f) {
                const __m128i sign = _mm_and_si128(_mm_srli_epi32(f, 16), _mm_set1_epi32(0x8000));
                const __m128i x = _mm_and_si128(f, abs);
                // the cases, as float_to_half_portable takes them
                const __m128i nan_or_inf = _mm_cmpgt_epi32(x, _mm_sub_epi32(inf, one));   // x >= 0x7f800000
                const __m128i is_nan = _mm_cmpgt_epi32(x, inf);
                const __m128i too_big = _mm_cmpgt_epi32(x, big);                           // x >= 0x477ff000
                const __m128i tiny = _mm_cmpgt_epi32(small, x);                            // x < 0x38800000
                const __m128i a = _mm_or_si128(_mm_and_si128(is_nan, _mm_or_si128(h_nan, _mm_and_si128(_mm_srli_epi32(x, 13), man))), _mm_andnot_si128(is_nan, h_inf));
                const __m128i c = _mm_sub_epi32(_mm_castps_si128(_mm_add_ps(_mm_castsi128_ps(x), _mm_castsi128_ps(half_bits))), half_bits);
                const __m128i d = _mm_srli_epi32(_mm_add_epi32(_mm_add_epi32(x, rebias), _mm_and_si128(_mm_srli_epi32(x, 13), one)), 13);
                __m128i out = _mm_or_si128(_mm_and_si128(tiny, c), _mm_andnot_si128(tiny, d));
                out = _mm_or_si128(_mm_and_si128(too_big, h_inf), _mm_andnot_si128(too_big, out));
                out = _mm_or_si128(_mm_and_si128(nan_or_inf, a), _mm_andnot_si128(nan_or_inf, out));
                out = _mm_or_si128(out, sign);
                return _mm_srai_epi32(_mm_slli_epi32(out, 16), 16);   // sign-extended: the pack below keeps the 16 bits
            };
            size_t c = 0;
            for (; c + 8 <= n; c += 8) {
                store(dst + 2 * c, _mm_packs_epi32(four(load(src + 4 * c)), four(load(src + 4 * c + 16))));
            }
            rest<S, D>(src, dst, c / K, count);
        }
#endif

        template<bool Srgb>
        constexpr ConvertRows table() noexcept {
            ConvertRows t = make_convert_table<Srgb>(std::make_index_sequence<PixelFormatCount * PixelFormatCount>());
#if defined(SGCL_CODEC_NEON)
            t.f[at(Pf::gray8, Pf::rgba8)] = gray8_to_rgba8;
            t.f[at(Pf::gray8, Pf::rgb8)] = gray8_to_rgb8;
            t.f[at(Pf::rgba8, Pf::gray8)] = rgba8_to_gray8;
            t.f[at(Pf::rgba8, Pf::gray_alpha8)] = rgba8_to_gray_alpha8;
#elif defined(SGCL_CODEC_SSE2)
            t.f[at(Pf::gray8, Pf::rgba8)] = gray8_to_rgba8;
            t.f[at(Pf::rgb8, Pf::rgba8)] = rgb8_to_rgba8;
#endif
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
            t.f[at(Pf::rgba16, Pf::rgba8)] = narrow16<Pf::rgba16, Pf::rgba8, 4>;
            t.f[at(Pf::rgb16, Pf::rgb8)] = narrow16<Pf::rgb16, Pf::rgb8, 3>;
            t.f[at(Pf::gray_alpha16, Pf::gray_alpha8)] = narrow16<Pf::gray_alpha16, Pf::gray_alpha8, 2>;
            t.f[at(Pf::gray16, Pf::gray8)] = narrow16<Pf::gray16, Pf::gray8, 1>;
            t.f[at(Pf::rgba_f16, Pf::rgba_f32)] = half_to_float16<Pf::rgba_f16, Pf::rgba_f32, 4>;
            t.f[at(Pf::rgb_f16, Pf::rgb_f32)] = half_to_float16<Pf::rgb_f16, Pf::rgb_f32, 3>;
            t.f[at(Pf::rgba_f32, Pf::rgba_f16)] = float_to_half16<Pf::rgba_f32, Pf::rgba_f16, 4>;
            t.f[at(Pf::rgb_f32, Pf::rgb_f16)] = float_to_half16<Pf::rgb_f32, Pf::rgb_f16, 3>;
#endif
            return t;
        }
    }

    constinit const ConvertRows ConvertTable = table<true>();

    constinit const ConvertRows ConvertTableLinear = table<false>();
}

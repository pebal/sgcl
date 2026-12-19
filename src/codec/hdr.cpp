//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/hdr.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/error.h>
#include <sgcl/codec/hdr.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/hdr_codec.h>
#include <sgcl/codec/detail/simd.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        // the plain roads of the runs, a pixel at a time, from `from` on
        namespace {
            void rgbe_to_float_plain(const uint8_t* p, float* out, size_t from, size_t n) noexcept {
                for (size_t j = from; j < n; ++j) {
                    rgbe_to_float(p + 4 * j, out + 3 * j);
                }
            }

            void float_to_rgbe_plain(const float* f, size_t from, size_t to, size_t n, uint8_t* planes, bool planar) noexcept {
                for (size_t x = from; x < to; ++x) {
                    if (planar) {
                        uint8_t q[4];
                        float_to_rgbe(f[3 * x], f[3 * x + 1], f[3 * x + 2], q);
                        for (size_t c = 0; c < 4; ++c) {
                            planes[c * n + x] = q[c];
                        }
                    } else {
                        float_to_rgbe(f[3 * x], f[3 * x + 1], f[3 * x + 2], planes + 4 * x);
                    }
                }
            }
        }

#if defined(SGCL_CODEC_NEON)
        void rgbe_to_float_run(const uint8_t* p, float* out, size_t n) noexcept {
            size_t j = 0;
            const uint32x4_t nine = vdupq_n_u32(9);
            for (; j + 16 <= n; j += 16) {
                const uint8x16x4_t v = vld4q_u8(p + 4 * j);   // the planes R, G, B, E
                if (vminvq_u8(v.val[3]) < 10) {
                    // an exponent of a subnormal scale (or 0) among them: pixel by pixel
                    rgbe_to_float_plain(p, out, j, j + 16);
                    continue;
                }
                const uint16x8_t r16[2] = {vmovl_u8(vget_low_u8(v.val[0])), vmovl_high_u8(v.val[0])};
                const uint16x8_t g16[2] = {vmovl_u8(vget_low_u8(v.val[1])), vmovl_high_u8(v.val[1])};
                const uint16x8_t b16[2] = {vmovl_u8(vget_low_u8(v.val[2])), vmovl_high_u8(v.val[2])};
                const uint16x8_t e16[2] = {vmovl_u8(vget_low_u8(v.val[3])), vmovl_high_u8(v.val[3])};
                for (int q = 0; q < 4; ++q) {
                    auto lane = [&](const uint16x8_t* x) { return q & 1 ? vmovl_high_u16(x[q / 2]) : vmovl_u16(vget_low_u16(x[q / 2])); };
                    // 2^(e - 136): the exponent field e - 9
                    const float32x4_t scale = vreinterpretq_f32_u32(vshlq_n_u32(vsubq_u32(lane(e16), nine), 23));
                    float32x4x3_t o;
                    o.val[0] = vmulq_f32(vcvtq_f32_u32(lane(r16)), scale);
                    o.val[1] = vmulq_f32(vcvtq_f32_u32(lane(g16)), scale);
                    o.val[2] = vmulq_f32(vcvtq_f32_u32(lane(b16)), scale);
                    vst3q_f32(out + 3 * (j + 4 * size_t(q)), o);
                }
            }
            rgbe_to_float_plain(p, out, j, n);
        }

        void float_to_rgbe_run(const float* f, size_t n, uint8_t* planes, bool planar) noexcept {
            constexpr float Most = 255.0f * 0x1p119f;
            const float32x4_t most = vdupq_n_f32(Most), zero = vdupq_n_f32(0.0f), half = vdupq_n_f32(0.5f), top = vdupq_n_f32(256.0f);
            const float32x4_t least = vdupq_n_f32(0x1p-100f);
            size_t x = 0;
            for (; x + 16 <= n; x += 16) {
                uint32x4_t ch[4][4];   // [channel][group of 4]
                bool slow = false;
                for (int q = 0; q < 4 && !slow; ++q) {
                    const float32x4x3_t v = vld3q_f32(f + 3 * (x + 4 * size_t(q)));
                    // negative and NaN 0 (the max that drops a NaN), past the largest the largest
                    const float32x4_t r = vminq_f32(vmaxnmq_f32(v.val[0], zero), most);
                    const float32x4_t g = vminq_f32(vmaxnmq_f32(v.val[1], zero), most);
                    const float32x4_t b = vminq_f32(vmaxnmq_f32(v.val[2], zero), most);
                    const float32x4_t m = vmaxq_f32(r, vmaxq_f32(g, b));
                    if (vminvq_u32(vcgeq_f32(m, least)) == 0) {
                        slow = true;
                        break;
                    }
                    // the exponent from the bits: m = μ · 2^e, μ in [0.5, 1); the scale 2^(8 - e)
                    const int32x4_t e0 = vsubq_s32(vreinterpretq_s32_u32(vandq_u32(vshrq_n_u32(vreinterpretq_u32_f32(m), 23), vdupq_n_u32(0xff))), vdupq_n_s32(126));
                    float32x4_t scale = vreinterpretq_f32_s32(vshlq_n_s32(vsubq_s32(vdupq_n_s32(135), e0), 23));
                    const uint32x4_t up = vcgeq_f32(vaddq_f32(vmulq_f32(m, scale), half), top);
                    const int32x4_t e = vsubq_s32(e0, vreinterpretq_s32_u32(up));   // the mask is -1
                    scale = vbslq_f32(up, vmulq_f32(scale, half), scale);
                    ch[0][q] = vcvtq_u32_f32(vaddq_f32(vmulq_f32(r, scale), half));
                    ch[1][q] = vcvtq_u32_f32(vaddq_f32(vmulq_f32(g, scale), half));
                    ch[2][q] = vcvtq_u32_f32(vaddq_f32(vmulq_f32(b, scale), half));
                    ch[3][q] = vreinterpretq_u32_s32(vaddq_s32(e, vdupq_n_s32(128)));
                }
                if (slow) {
                    float_to_rgbe_plain(f, x, x + 16, n, planes, planar);
                    continue;
                }
                uint8x16_t c8[4];
                for (int c = 0; c < 4; ++c) {
                    const uint16x8_t lo = vcombine_u16(vmovn_u32(ch[c][0]), vmovn_u32(ch[c][1]));
                    const uint16x8_t hi = vcombine_u16(vmovn_u32(ch[c][2]), vmovn_u32(ch[c][3]));
                    c8[c] = vcombine_u8(vmovn_u16(lo), vmovn_u16(hi));
                }
                if (planar) {
                    for (size_t c = 0; c < 4; ++c) {
                        vst1q_u8(planes + c * n + x, c8[c]);
                    }
                } else {
                    vst4q_u8(planes + 4 * x, (uint8x16x4_t{{c8[0], c8[1], c8[2], c8[3]}}));
                }
            }
            float_to_rgbe_plain(f, x, n, n, planes, planar);
        }
#elif defined(SGCL_CODEC_SSE2)
        void rgbe_to_float_run(const uint8_t* p, float* out, size_t n) noexcept {
            size_t j = 0;
            const __m128i zero = _mm_setzero_si128(), nine = _mm_set1_epi32(9);
            // four pixels a vector, each stored as four floats (the fourth
            // overwritten by the next pixel): the last pixel of the run plain
            for (; j + 5 <= n; j += 4) {
                const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 4 * j));
                const __m128i e = _mm_srli_epi32(v, 24);
                if (_mm_movemask_epi8(_mm_cmpgt_epi32(_mm_set1_epi32(10), e)) != 0) {
                    rgbe_to_float_plain(p, out, j, j + 4);
                    continue;
                }
                const __m128 scale = _mm_castsi128_ps(_mm_slli_epi32(_mm_sub_epi32(e, nine), 23));
                const __m128i lo = _mm_unpacklo_epi8(v, zero), hi = _mm_unpackhi_epi8(v, zero);
                const __m128 px[4] = {_mm_cvtepi32_ps(_mm_unpacklo_epi16(lo, zero)), _mm_cvtepi32_ps(_mm_unpackhi_epi16(lo, zero)),
                                      _mm_cvtepi32_ps(_mm_unpacklo_epi16(hi, zero)), _mm_cvtepi32_ps(_mm_unpackhi_epi16(hi, zero))};
                _mm_storeu_ps(out + 3 * j, _mm_mul_ps(px[0], _mm_shuffle_ps(scale, scale, 0x00)));
                _mm_storeu_ps(out + 3 * j + 3, _mm_mul_ps(px[1], _mm_shuffle_ps(scale, scale, 0x55)));
                _mm_storeu_ps(out + 3 * j + 6, _mm_mul_ps(px[2], _mm_shuffle_ps(scale, scale, 0xAA)));
                _mm_storeu_ps(out + 3 * j + 9, _mm_mul_ps(px[3], _mm_shuffle_ps(scale, scale, 0xFF)));
            }
            rgbe_to_float_plain(p, out, j, n);
        }

        void float_to_rgbe_run(const float* f, size_t n, uint8_t* planes, bool planar) noexcept {
            float_to_rgbe_plain(f, 0, n, n, planes, planar);
        }
#else
        void rgbe_to_float_run(const uint8_t* p, float* out, size_t n) noexcept {
            rgbe_to_float_plain(p, out, 0, n);
        }

        void float_to_rgbe_run(const float* f, size_t n, uint8_t* planes, bool planar) noexcept {
            float_to_rgbe_plain(f, 0, n, n, planes, planar);
        }
#endif

        uint8_t* hdr_channel(const uint8_t* v, size_t n, uint8_t* out) noexcept {
            size_t x = 0;
            while (x < n) {
                // the next run of 4 or more from x, or the end
                size_t run_at = x, run = 0;
                while (run_at < n) {
                    run = 1;
                    while (run_at + run < n && run < 127 && v[run_at + run] == v[run_at]) {
                        ++run;
                    }
                    if (run >= 4) {
                        break;
                    }
                    run_at += run;
                    run = 0;
                }
                while (x < run_at) {
                    const size_t k = std::min<size_t>(128, run_at - x);
                    *out++ = uint8_t(k);
                    sgcl::detail::copy_bytes(out, v + x, k);
                    out += k;
                    x += k;
                }
                if (run >= 4) {
                    *out++ = uint8_t(128 + run);
                    *out++ = v[run_at];
                    x = run_at + run;
                }
            }
            return out;
        }
    }

    auto hdr::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        detail::MemoryInput in(data);
        return detail::HdrDecoder<detail::MemoryInput>(in, o).run();
    }

    auto hdr::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::HdrDecoder<detail::ReaderInput>(source, o).run();
    }

    auto hdr::encode(const image& im) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        detail::hdr_encode(im, sink);
        return out;
    }

    auto hdr::encode(const image& im, const io::writer& out) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::hdr_encode(im, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}

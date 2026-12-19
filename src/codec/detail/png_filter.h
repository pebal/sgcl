//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace sgcl::inline v1::codec::detail {
    // The five filters of PNG (PNG 3rd ed., 7.3 and 9), undone: each byte
    // x of a row is stored as x minus a prediction from a, the byte one
    // pixel to the left (bpp bytes back, 0 before the row), b, the byte
    // above (0 in the first row of a pass), and c, the byte above a:
    //   0 None   no prediction
    //   1 Sub    a
    //   2 Up     b
    //   3 Average  floor((a + b) / 2)
    //   4 Paeth  the one of a, b, c nearest to a + b - c (ties to a, then b)
    // bpp: the bytes of a pixel, 1 for pixels smaller than a byte.
    enum : uint8_t {
        FilterNone = 0,
        FilterSub = 1,
        FilterUp = 2,
        FilterAverage = 3,
        FilterPaeth = 4
    };

    SGCL_API uint8_t paeth(int a, int b, int c) noexcept;

    // raw (the filtered bytes of the row, the filter byte not among them)
    // into out, `prior` the row above as it was reconstructed (zeros for
    // the first row of a pass); out never overlaps raw or prior. The plain
    // road, a byte at a time
    SGCL_API void unfilter_plain(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept;

#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    // The vector road of Sub, Average and Paeth for pixels of 3, 4, 6 and 8
    // bytes (RGB, RGBA, 16-bit gray with alpha, RGB and RGBA): each byte of
    // a row hangs on the byte a pixel before it, so the row goes a pixel at
    // a time, the pixel's bytes in the lanes of one vector. Paeth from its
    // definition (PNG 3rd ed., 9.4): p = a + b - c, and of pa = |p - a| =
    // |b - c|, pb = |p - b| = |a - c|, pc = |p - c| = |a + b - 2c| the least
    // chooses, a before b before c on a tie: 16-bit lanes, the choice as
    // masks, no branch. Row bytes after the last whole pixel go the plain way.
    namespace unfilter_vector {
        // A pixel's bytes in the low bytes of a word (the vector roads are
        // little-endian ones), by loads and stores of fixed widths: 3 as
        // 2 + 1, 6 as 4 + 2, nothing read or written past the pixel
        template<unsigned Bpp>
        inline uint64_t load(const uint8_t* p) noexcept {
            static_assert(Bpp == 3 || Bpp == 4 || Bpp == 6 || Bpp == 8);
            if constexpr (Bpp == 8) {
                uint64_t v;
                std::memcpy(&v, p, 8);
                return v;
            } else if constexpr (Bpp == 4) {
                uint32_t v;
                std::memcpy(&v, p, 4);
                return v;
            } else if constexpr (Bpp == 3) {
                uint16_t v;
                std::memcpy(&v, p, 2);
                return v | uint64_t(p[2]) << 16;
            } else {
                uint32_t v;
                uint16_t w;
                std::memcpy(&v, p, 4);
                std::memcpy(&w, p + 4, 2);
                return v | uint64_t(w) << 32;
            }
        }

        template<unsigned Bpp>
        inline void store(uint8_t* p, uint64_t v) noexcept {
            if constexpr (Bpp == 8) {
                std::memcpy(p, &v, 8);
            } else if constexpr (Bpp == 4) {
                const uint32_t x = uint32_t(v);
                std::memcpy(p, &x, 4);
            } else if constexpr (Bpp == 3) {
                const uint16_t x = uint16_t(v);
                std::memcpy(p, &x, 2);
                p[2] = uint8_t(v >> 16);
            } else {
                const uint32_t x = uint32_t(v);
                const uint16_t y = uint16_t(v >> 32);
                std::memcpy(p, &x, 4);
                std::memcpy(p + 4, &y, 2);
            }
        }
    }

#if defined(SGCL_CODEC_NEON)
    namespace unfilter_vector {
        using Vector = uint8x8_t;

        SGCL_INLINE_HOT Vector v8(uint64_t x) noexcept {
            return vcreate_u8(x);
        }

        SGCL_INLINE_HOT uint64_t bits(Vector v) noexcept {
            return vget_lane_u64(vreinterpret_u64_u8(v), 0);
        }

        SGCL_INLINE_HOT Vector add(Vector x, Vector y) noexcept {
            return vadd_u8(x, y);
        }

        // floor((a + b) / 2), which VHADD is
        SGCL_INLINE_HOT Vector average(Vector a, Vector b) noexcept {
            return vhadd_u8(a, b);
        }

        // Paeth's predictor of each lane
        SGCL_API Vector paeth(Vector a8, Vector b8, Vector c8) noexcept;
    }
#else
    namespace unfilter_vector {
        using Vector = __m128i;

        SGCL_INLINE_HOT Vector v8(uint64_t x) noexcept {
            return _mm_cvtsi64_si128(int64_t(x));
        }

        SGCL_INLINE_HOT uint64_t bits(Vector v) noexcept {
            return uint64_t(_mm_cvtsi128_si64(v));
        }

        SGCL_INLINE_HOT Vector add(Vector x, Vector y) noexcept {
            return _mm_add_epi8(x, y);
        }

        // floor((a + b) / 2): PAVGB rounds up, the odd sums' bit taken back
        SGCL_INLINE_HOT Vector average(Vector a, Vector b) noexcept {
            return _mm_sub_epi8(_mm_avg_epu8(a, b), _mm_and_si128(_mm_xor_si128(a, b), _mm_set1_epi8(1)));
        }

        SGCL_INLINE_HOT __m128i abs16(__m128i x) noexcept {
            return _mm_max_epi16(x, _mm_sub_epi16(_mm_setzero_si128(), x));
        }

        SGCL_API Vector paeth(Vector a8, Vector b8, Vector c8) noexcept;
    }
#endif

    namespace unfilter_vector {
        template<unsigned Bpp>
        inline size_t row(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n) noexcept {
            size_t i = Bpp;
            Vector a = v8(load<Bpp>(out));
            switch (type) {
                case 1:   // Sub
                    for (; i + Bpp <= n; i += Bpp) {
                        a = add(v8(load<Bpp>(raw + i)), a);
                        store<Bpp>(out + i, bits(a));
                    }
                    break;
                case 3:   // Average
                    for (; i + Bpp <= n; i += Bpp) {
                        a = add(v8(load<Bpp>(raw + i)), average(a, v8(load<Bpp>(prior + i))));
                        store<Bpp>(out + i, bits(a));
                    }
                    break;
                default: {   // Paeth
                    Vector c = v8(load<Bpp>(prior));
                    for (; i + Bpp <= n; i += Bpp) {
                        const Vector b = v8(load<Bpp>(prior + i));
                        a = add(v8(load<Bpp>(raw + i)), paeth(a, b, c));
                        store<Bpp>(out + i, bits(a));
                        c = b;
                    }
                    break;
                }
            }
            return i;
        }
    }

    // The row after its first pixel, a whole pixel a step; returns where
    // it stopped. bpp: 3, 4, 6 or 8
    SGCL_INLINE_HOT size_t unfilter_row_vector(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        switch (bpp) {
            case 3: return unfilter_vector::row<3>(type, raw, prior, out, n);
            case 4: return unfilter_vector::row<4>(type, raw, prior, out, n);
            case 6: return unfilter_vector::row<6>(type, raw, prior, out, n);
            default: return unfilter_vector::row<8>(type, raw, prior, out, n);
        }
    }
#endif

    SGCL_API void unfilter(uint8_t type, const uint8_t* raw, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept;

    // The other way: the row x filtered by `type` into out, `prior` the
    // row above (zeros for the first row); out never overlaps x or prior
    SGCL_API void filter(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept;

    // The sum the encoder's choice of a filter minimizes (PNG 3rd ed.,
    // 12.8): each byte of a filtered row as a signed value, its magnitude
    inline uint64_t score_plain(const uint8_t* p, size_t n) noexcept {
        uint64_t sum = 0;
        for (size_t i = 0; i < n; ++i) {
            const unsigned v = p[i];
            sum += v < 128 ? v : 256 - v;
        }
        return sum;
    }

    // filter() and the score of what it wrote, the plain road
    inline uint64_t filter_scored_plain(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept {
        filter(type, x, prior, out, n, bpp);
        return score_plain(out, n);
    }

    // The same in one pass on the vector road (NEON, SSE2; else the plain
    // one): the encoder has the whole row, so every byte's a, b and c are
    // known and 16 bytes go at once whatever bpp is; Paeth as unfilter's
    // (the choice as masks; pc saturated to 8 bits, which keeps each
    // comparison, as pa and pb are at most 255), the score summed beside
    SGCL_API uint64_t score(const uint8_t* p, size_t n) noexcept;

    SGCL_API uint64_t filter_scored(uint8_t type, const uint8_t* x, const uint8_t* prior, uint8_t* out, size_t n, unsigned bpp) noexcept;
}

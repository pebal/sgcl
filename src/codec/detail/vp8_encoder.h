//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/detail/simd.h>
#include <sgcl/core/detail/os.h>
#include <src/codec/detail/vp8_decoder.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// The VP8 encoder of lossy WebP (RFC 6386), key frames: the picture to
// planes of Y, U and V (4:2:0, BT.601's limited range), each macroblock
// predicted from what the decoder will have reconstructed (16x16 or 4x4
// luma modes and the chroma modes, each chosen by its distortion and an
// estimate of its bits), its residue through the forward DCT (and the WHT
// of the luma DCs) and quantized, the tokens written with probabilities
// updated for the frame where that saves bits, through the boolean entropy
// encoder of RFC 6386 §7; the normal loop filter at a level from the
// quantizer.
namespace sgcl::inline v1::codec::detail::vp8 {
    // The boolean entropy encoder (RFC 6386 §7.3): a range and the low end
    // of the interval, the bytes that a carry may still change held back
    class BoolEncoder {
    public:
        std::vector<uint8_t> out;

        SGCL_INLINE_HOT void put(bool bit, unsigned prob) noexcept {
            const uint32_t split = 1 + (((_range - 1) * prob) >> 8);
            if (bit) {
                _bottom += split;
                _range -= split;
            } else {
                _range = split;
            }
            // the range back to 128..255: a bit of the low end shifted out
            // a doubling, a byte out every 8; a bit 31 set before a shift is
            // a carry into the bytes out already
            while (_range < 128) {
                _range <<= 1;
                if (_bottom & 0x80000000u) {
                    _carry();
                }
                _bottom <<= 1;
                if (--_bits == 0) {
                    out.push_back(uint8_t(_bottom >> 24));
                    _bottom &= 0xFFFFFFu;
                    _bits = 8;
                }
            }
        }

        // n bits of v, the most significant first, at even odds
        void literal(uint32_t v, unsigned n) noexcept {
            while (n-- > 0) {
                put((v >> n) & 1, 128);
            }
        }

        // A leaf of a tree (§8.1): the branches on the way to the leaf
        // -value, each at the probability of its node
        SGCL_API void tree(const int8_t* t, const uint8_t* probs, int value) noexcept;

        // The last bits out: 32 zeros at even odds push every pending bit
        // into the bytes (the decoder reads past the end as zeros anyway)
        void finish() noexcept {
            for (int i = 0; i < 32; ++i) {
                put(false, 128);
            }
        }

    private:
        // A carry into the bytes out: 0xFF bytes become 0, the one before
        // them one more
        void _carry() noexcept {
            for (size_t i = out.size(); i-- > 0;) {
                if (++out[i] != 0) {
                    break;
                }
            }
        }

        uint32_t _range = 255;
        uint32_t _bottom = 0;
        int _bits = 24;
    };

    // The bits of a branch taken with probability p of 0, in 1/256 of a bit
    struct BitCosts {
        uint16_t zero[256];
        uint16_t one[256];
        SGCL_API BitCosts() noexcept;
    };

    inline const BitCosts& bit_costs() noexcept {
        static const BitCosts t;
        return t;
    }

    SGCL_INLINE_HOT uint32_t cost(bool bit, unsigned prob) noexcept {
        const BitCosts& t = bit_costs();
        return bit ? t.one[prob] : t.zero[prob];
    }

    // The forward transforms: 4x4 DCT and WHT, the inverses of the
    // decoder's (inverse_dct_add, inverse_wht): its basis is (1, 1, 1, 1),
    // (c, s, −s, −c), (1, −1, −1, 1), (s, −c, c, −s) with c = √2·cos(π/8),
    // s = √2·sin(π/8), each row of norm 2, and the inverse takes 1/8 of
    // Bᵀ·X·B, so the forward is ½·B·r·Bᵀ; c and s in 12-bit fixed point
    inline void forward_dct(const int* r, int16_t* out) noexcept {
        int t[16];
        for (int i = 0; i < 4; ++i) {
            const int* p = r + 4 * i;
            const int a = p[0] + p[3], b = p[1] + p[2], cc = p[1] - p[2], d = p[0] - p[3];
            t[4 * i] = (a + b) * 8;
            t[4 * i + 2] = (a - b) * 8;
            t[4 * i + 1] = (d * 5352 + cc * 2217 + 256) >> 9;
            t[4 * i + 3] = (d * 2217 - cc * 5352 + 256) >> 9;
        }
        for (int i = 0; i < 4; ++i) {
            const int a = t[i] + t[12 + i], b = t[4 + i] + t[8 + i], cc = t[4 + i] - t[8 + i], d = t[i] - t[12 + i];
            out[i] = int16_t((a + b + 8) >> 4);
            out[8 + i] = int16_t((a - b + 8) >> 4);
            out[4 + i] = int16_t((d * 5352 + cc * 2217 + 32768) >> 16);
            out[12 + i] = int16_t((d * 2217 - cc * 5352 + 32768) >> 16);
        }
    }

    // The WHT of the 16 DCs (in raster order of the blocks): ½·H·D·H, H
    // the symmetric Walsh–Hadamard matrix of the decoder's inverse
    SGCL_API void forward_wht(const int* dc, int16_t* out) noexcept;

    // The residue of a 4x4 block (source minus prediction) through the
    // forward DCT: the plain road, and the vector road, the same integers
    inline void residue_dct_plain(const uint8_t* src, size_t ss, const uint8_t* pred, size_t ps, int16_t* out) noexcept {
        int r[16];
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                r[4 * y + x] = int(src[y * ss + x]) - int(pred[y * ps + x]);
            }
        }
        forward_dct(r, out);
    }

    // A block of 16 coefficients (raster order) quantized: the levels in
    // zigzag order, the levels times their quantizers back in raster order
    // (what the decoder multiplies), the places before `first` zero; the
    // zigzag index of the last level not zero, -1 for none. (a + bias) / q
    // by a reciprocal of 17 bits, no division: one more where the
    // quotient's fraction is within a quarter of the next step at the
    // largest magnitudes (the decoder multiplies back whatever level is
    // written). The DC rounds to the nearest, the AC with a dead zone (0.42
    // of a step rounds up)
    struct Quantizer4 {
        int16_t q[2];
        uint32_t r[2];
        int bias[2];

        SGCL_INLINE_HOT Quantizer4(int16_t q_dc, int16_t q_ac) noexcept {
            q[0] = q_dc;
            q[1] = q_ac;
            r[0] = (1u << 17) / uint32_t(q_dc) + 1;
            r[1] = (1u << 17) / uint32_t(q_ac) + 1;
            bias[0] = q_dc / 2;
            bias[1] = (q_ac * 107) >> 8;
        }
    };

    inline int quantize_plain(const int16_t* in, int first, const Quantizer4& k, int16_t* levels, int16_t* deq) noexcept {
        int last = -1;
        for (int i = 0; i < 16; ++i) {
            const int z = Zigzag[i];
            const int t = z != 0;
            const int c = in[z];
            const int a = c < 0 ? -c : c;
            int l = int((uint32_t(a + k.bias[t]) * k.r[t]) >> 17);
            l = std::min(l, 2048);
            if (i < first) {
                l = 0;
            }
            levels[i] = int16_t(c < 0 ? -l : l);
            deq[z] = int16_t(levels[i] * k.q[t]);
            last = l ? i : last;
        }
        return last;
    }

    // The squared error of a w × h block (w 4, 8 or 16)
    inline uint32_t sse_plain(const uint8_t* a, size_t as, const uint8_t* b, size_t bs, int w, int h) noexcept {
        uint32_t s = 0;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const int d = int(a[y * as + x]) - int(b[y * bs + x]);
                s += uint32_t(d * d);
            }
        }
        return s;
    }

#if defined(SGCL_CODEC_NEON)
    namespace fdct4 {
        SGCL_INLINE_HOT void transpose(int32x4_t& a, int32x4_t& b, int32x4_t& c, int32x4_t& d) noexcept {
            const int32x4x2_t ab = vtrnq_s32(a, b), cd = vtrnq_s32(c, d);
            a = vcombine_s32(vget_low_s32(ab.val[0]), vget_low_s32(cd.val[0]));
            b = vcombine_s32(vget_low_s32(ab.val[1]), vget_low_s32(cd.val[1]));
            c = vcombine_s32(vget_high_s32(ab.val[0]), vget_high_s32(cd.val[0]));
            d = vcombine_s32(vget_high_s32(ab.val[1]), vget_high_s32(cd.val[1]));
        }

        SGCL_INLINE_HOT int32x4_t row(const uint8_t* s, const uint8_t* p) noexcept {
            uint32_t a, b;
            std::memcpy(&a, s, 4);
            std::memcpy(&b, p, 4);
            const int16x8_t d = vreinterpretq_s16_u16(vsubl_u8(vcreate_u8(a), vcreate_u8(b)));
            return vmovl_s16(vget_low_s16(d));
        }
    }
#endif

    // The vector roads, the same integers as the plain ones. The residue's
    // DCT on NEON only: SSE2's (madd for the products) measured no faster
    // than the plain road, which clang vectorises (under Rosetta 2: 6.7 vs
    // 6.3 ns a block; no native x86 measurement yet)
#if defined(SGCL_CODEC_NEON)
    SGCL_API void residue_dct(const uint8_t* src, size_t ss, const uint8_t* pred, size_t ps, int16_t* out) noexcept;
#else
    SGCL_INLINE_HOT void residue_dct(const uint8_t* src, size_t ss, const uint8_t* pred, size_t ps, int16_t* out) noexcept {
        residue_dct_plain(src, ss, pred, ps, out);
    }
#endif

    // The quantizer and the squared error on NEON and SSE2 (mul_epu32 for
    // the 32-bit products, word shuffles for the zigzag; madd)
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
    SGCL_API int quantize(const int16_t* in, int first, const Quantizer4& k, int16_t* levels, int16_t* deq) noexcept;

    SGCL_API uint32_t sse(const uint8_t* a, size_t as, const uint8_t* b, size_t bs, int w, int h) noexcept;
#else
    SGCL_INLINE_HOT int quantize(const int16_t* in, int first, const Quantizer4& k, int16_t* levels, int16_t* deq) noexcept {
        return quantize_plain(in, first, k, levels, deq);
    }

    SGCL_INLINE_HOT uint32_t sse(const uint8_t* a, size_t as, const uint8_t* b, size_t bs, int w, int h) noexcept {
        return sse_plain(a, as, b, bs, w, h);
    }
#endif

    // The settings of a frame from the quality: the quantizer index, the
    // filter level and the weights of the decisions
    struct Vp8Settings {
        int q = 0;            // the base quantizer index, 0..127
        int filter = 0;       // the loop filter level, 0..63
        int lambda16 = 0;     // the weight of a bit against squared error, ×256: 16x16 and chroma
        int lambda4 = 0;      // the same for 4x4 decisions
        int16_t y1[2], y2[2], uv[2];   // DC and AC quantizers
        bool i4 = true;       // 4x4 modes tried
    };

    // The quantizer index of a quality (0..100): calibrated so that the
    // pictures come out near the PSNR of cwebp at the same -q on photos
    SGCL_API int quality_to_q(int quality) noexcept;

    SGCL_API Vp8Settings settings_of(int quality) noexcept;

    // The rows of a picture as the encoder takes them: row(context, y,
    // out) writes the w ARGB words of row y (0 <= y < h), asked for in order
    struct Rows {
        void (*row)(const void* context, uint32_t y, uint32_t* out) noexcept = nullptr;
        const void* context = nullptr;
    };

    // The encoder of a frame
    class Encoder {
    public:
        // The VP8 bitstream of w × h ARGB pixels (w, h up to 16383) at the
        // quality (0..100), appended to out
        SGCL_API void encode(const uint32_t* argb, uint32_t w, uint32_t h, int quality, std::vector<uint8_t>& out);

        // The same from rows made as the planes take them (two at a time):
        // no ARGB words of the whole picture beside it (memory survey E12)
        SGCL_API void encode(const Rows& rows, uint32_t w, uint32_t h, int quality, std::vector<uint8_t>& out);

    private:
        struct Mb {
            uint8_t y_mode = DC_PRED;
            uint8_t uv_mode = DC_PRED;
            bool skip = false;
            uint8_t sub[16] = {};
            int16_t levels[25][16] = {};   // in zigzag order: 16 Y, 4 U, 4 V, Y2
        };

        // The picture as planes of whole macroblocks (the edges repeated):
        // the source; the reconstruction made as the decoder makes it
        SGCL_API void _planes(const Rows& rows);

        // The cost of a block's tokens (§13) in 1/256 bits under the
        // probabilities of the analysis: levels in zigzag order from first;
        // each coefficient's token from the tables (_level_cost), the
        // branch of the end of block where it is coded
        SGCL_API uint32_t _block_cost(int plane, int ctx, int first, const int16_t* levels) const noexcept;

        static constexpr int LevelTable = 68;   // the levels whose cost is tabled: 0..66, and 67 for CAT6's path

        // The cost of a CAT6 level's extra bits past those of 67
        SGCL_API static uint32_t _cat6_extra(int v) noexcept;

        // The cost of a magnitude v >= 1 after the "not zero" branch
        SGCL_API static uint32_t _value_cost(int v, const uint8_t* p) noexcept;

        // The tables of the costs under _probs: a level at each place and
        // context (its token, its extra bits and its sign), the end of
        // block or not; the modes
        SGCL_API void _cost_tables() noexcept;

        // A block of 16 coefficients quantized into levels (zigzag order),
        // dequantized back into deq (raster); the index of the last level
        // not zero, -1 for none. dc_bias and ac_bias in 1/256 of the
        // quantizer: how far below a half the rounding goes
        // The edges of a macroblock's prediction as the decoder has them:
        // above (P, 16, 4 above-right) and left of the luma, A and L of each
        // chroma plane
        struct Edges {
            uint8_t above[21];
            uint8_t left[16];
            uint8_t ca[2][9];
            uint8_t cl[2][8];
        };

        SGCL_API void _edges(uint32_t mx, uint32_t my, Edges& e) const noexcept;

        // The dequantized block added to the prediction: what the decoder
        // will have
        SGCL_API static void _add(const int16_t* deq, int last, uint8_t* dst, size_t stride) noexcept;

        // The 16x16 luma of mode `mode`: levels of the 16 Y blocks (from 1)
        // and of Y2 into m, the reconstruction into rec (stride 16), the
        // score (distortion ×256 plus λ times bits)
        SGCL_API uint64_t _try16(uint8_t mode, const Edges& e, bool top, bool leftmost, const uint8_t* src, uint8_t* rec, Mb& m, const uint8_t* anz,
                        const uint8_t* lnz) const noexcept;

        // The cost of a leaf of a tree under probs
        SGCL_API static uint32_t _tree_cost(const int8_t* t, const uint8_t* probs, int value) noexcept;

        // The 4x4 luma: each subblock's mode chosen in turn, its
        // reconstruction kept for the next
        SGCL_API uint64_t _try4(const uint8_t* above_modes, const uint8_t* left_modes, const Edges& e, const uint8_t* src, uint8_t* rec, Mb& m,
                       const uint8_t* anz, const uint8_t* lnz) const noexcept;

        // The chroma: the mode of least score for U and V together
        SGCL_API uint64_t _try_uv(uint8_t mode, const Edges& e, bool top, bool leftmost, const uint8_t* su, const uint8_t* sv, uint8_t* ru, uint8_t* rv, Mb& m,
                         const uint8_t* anz, const uint8_t* lnz) const noexcept;

        // Every macroblock's modes and levels decided, the reconstruction
        // made
        SGCL_API void _analyse();

        // After a macroblock: the non-zero contexts and the subblock modes
        // as the decoder carries them; the skip flag
        SGCL_API void _contexts(Mb& m, uint8_t* anz, uint8_t* lnz, uint8_t* am, uint8_t* lm) noexcept;

        // The tokens of a block (§13), the mirror of the decoder's _block;
        // stats counts the branches taken instead of writing them
        template<class Put>
        static void _tokens(int plane, int ctx, int first, const int16_t* levels, const uint8_t (*probs)[8][3][11], Put&& put) noexcept {
            int last = 15;
            while (last >= first && levels[last] == 0) {
                --last;
            }
            bool prev_zero = false;
            for (int i = first; i <= last; ++i) {
                const int band = Bands[i];
                const uint8_t* p = probs[plane][band][ctx];
                if (!prev_zero) {
                    put(plane, band, ctx, 0, true, p[0]);
                }
                const int v = levels[i] < 0 ? -levels[i] : levels[i];
                if (v == 0) {
                    put(plane, band, ctx, 1, false, p[1]);
                    ctx = 0;
                    prev_zero = true;
                    continue;
                }
                put(plane, band, ctx, 1, true, p[1]);
                if (v == 1) {
                    put(plane, band, ctx, 2, false, p[2]);
                } else {
                    put(plane, band, ctx, 2, true, p[2]);
                    if (v <= 4) {
                        put(plane, band, ctx, 3, false, p[3]);
                        if (v == 2) {
                            put(plane, band, ctx, 4, false, p[4]);
                        } else {
                            put(plane, band, ctx, 4, true, p[4]);
                            put(plane, band, ctx, 5, v == 4, p[5]);
                        }
                    } else {
                        put(plane, band, ctx, 3, true, p[3]);
                        int cat;
                        if (v <= 10) {
                            put(plane, band, ctx, 6, false, p[6]);
                            cat = v <= 6 ? 0 : 1;
                            put(plane, band, ctx, 7, cat == 1, p[7]);
                        } else {
                            put(plane, band, ctx, 6, true, p[6]);
                            if (v <= 34) {
                                put(plane, band, ctx, 8, false, p[8]);
                                cat = v <= 18 ? 2 : 3;
                                put(plane, band, ctx, 9, cat == 3, p[9]);
                            } else {
                                put(plane, band, ctx, 8, true, p[8]);
                                cat = v <= 66 ? 4 : 5;
                                put(plane, band, ctx, 10, cat == 5, p[10]);
                            }
                        }
                        const uint8_t* pc = Pcats[cat];
                        int n = 0;
                        while (pc[n]) {
                            ++n;
                        }
                        const int extra = v - CatBase[cat];
                        for (int k = 0; k < n; ++k) {
                            put(-1, 0, 0, 0, (extra >> (n - 1 - k)) & 1, pc[k]);
                        }
                    }
                }
                put(-1, 0, 0, 0, levels[i] < 0, 128);
                ctx = v > 1 ? 2 : 1;
                prev_zero = false;
            }
            if (last < 15) {
                const int band = Bands[last + 1];
                if (!prev_zero) {
                    put(plane, band, ctx, 0, false, probs[plane][band][ctx][0]);
                }
            }
        }

        // Every macroblock's tokens in order, through put
        template<class Put>
        void _all_tokens(Put&& put) const noexcept {
            std::vector<uint8_t> above_nz(size_t(_mbw) * 9, 0);
            for (uint32_t my = 0; my < _mbh; ++my) {
                uint8_t lnz[9] = {};
                for (uint32_t mx = 0; mx < _mbw; ++mx) {
                    const Mb& m = _mbs[size_t(my) * _mbw + mx];
                    uint8_t* anz = above_nz.data() + size_t(mx) * 9;
                    const bool i16 = m.y_mode != B_PRED;
                    if (m.skip) {
                        std::memset(anz, 0, 8);
                        std::memset(lnz, 0, 8);
                        if (i16) {
                            anz[8] = lnz[8] = 0;
                        }
                        continue;
                    }
                    auto block = [&](int plane, int ctx, int first, const int16_t* levels) {
                        _tokens(plane, ctx, first, levels, _probs, put);
                        for (int i = first; i < 16; ++i) {
                            if (levels[i]) {
                                return uint8_t(1);
                            }
                        }
                        return uint8_t(0);
                    };
                    int first = 0, plane = 3;
                    if (i16) {
                        anz[8] = lnz[8] = block(1, anz[8] + lnz[8], 0, m.levels[24]);
                        first = 1;
                        plane = 0;
                    }
                    for (int y = 0; y < 4; ++y) {
                        for (int x = 0; x < 4; ++x) {
                            anz[x] = lnz[y] = block(plane, anz[x] + lnz[y], first, m.levels[y * 4 + x]);
                        }
                    }
                    for (int c = 0; c < 2; ++c) {
                        for (int y = 0; y < 2; ++y) {
                            for (int x = 0; x < 2; ++x) {
                                const int k = 4 + c * 2;
                                anz[k + x] = lnz[k + y] = block(2, anz[k + x] + lnz[k + y], 0, m.levels[16 + c * 4 + y * 2 + x]);
                            }
                        }
                    }
                }
            }
        }

        // The probabilities of the frame: each branch's from what it took,
        // where writing it costs less than it saves
        SGCL_API void _update_probs(bool (&updated)[4][8][3][11]) noexcept;

        SGCL_API void _write(std::vector<uint8_t>& out);

        uint32_t _w = 0, _h = 0, _mbw = 0, _mbh = 0;
        size_t _ys = 0, _cs = 0;
        Vp8Settings _s;
        Quantizer4 _q_y1{4, 4}, _q_y2{8, 8}, _q_uv{4, 4};
        std::vector<uint8_t> _sy, _su, _sv, _ry, _ru, _rv;
        std::vector<Mb> _mbs;
        uint8_t _probs[4][8][3][11];
        uint16_t _level_cost[4][8][3][LevelTable];
        uint16_t _eob_cost[4][8][3][2];
        uint16_t _bmode_cost[10][10][10];
        uint16_t _ymode_cost[5];
        uint16_t _uvmode_cost[4];
    };
}

namespace sgcl::inline v1::codec::detail {
    using Vp8Encoder = vp8::Encoder;
    using Vp8Rows = vp8::Rows;
}

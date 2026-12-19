//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/vp8_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <sgcl/codec/error.h>
#include <sgcl/core/aliases.h>
#include <src/codec/detail/vp8_decoder.h>
#include <src/codec/detail/input.h>   // note_output
#include <src/codec/detail/vp8_tables.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::codec::detail::vp8 {
    void BoolDecoder::init(const uint8_t* p, size_t n) noexcept {
        _p = p;
        _end = p + n;
        _value = 0;
        _bits = -8;
        _range = 255;
        _eof = false;
        _bad_start = n != 0 && p[0] == 0xFF;
        _fill();
    }

    int BoolDecoder::tree(const int8_t* t, const uint8_t* probs, int start) noexcept {
        int i = start;
        while ((i = t[i + int(bit(probs[i >> 1]))]) > 0) {
        }
        return -i;
    }

    void inverse_wht(const int16_t* in, int16_t* out) noexcept {
        int t[16];
        for (int i = 0; i < 4; ++i) {
            const int a1 = in[i] + in[12 + i];
            const int b1 = in[4 + i] + in[8 + i];
            const int c1 = in[4 + i] - in[8 + i];
            const int d1 = in[i] - in[12 + i];
            t[i] = a1 + b1;
            t[4 + i] = c1 + d1;
            t[8 + i] = a1 - b1;
            t[12 + i] = d1 - c1;
        }
        for (int i = 0; i < 4; ++i) {
            const int a1 = t[4 * i] + t[4 * i + 3];
            const int b1 = t[4 * i + 1] + t[4 * i + 2];
            const int c1 = t[4 * i + 1] - t[4 * i + 2];
            const int d1 = t[4 * i] - t[4 * i + 3];
            out[4 * i] = int16_t((a1 + b1 + 3) >> 3);
            out[4 * i + 1] = int16_t((c1 + d1 + 3) >> 3);
            out[4 * i + 2] = int16_t((a1 - b1 + 3) >> 3);
            out[4 * i + 3] = int16_t((d1 - c1 + 3) >> 3);
        }
    }

    namespace filter {
        int common_adjust(bool outer, uint8_t* q, ptrdiff_t step) noexcept {
            const int p1 = u2s(q[-2 * step]), p0 = u2s(q[-step]), q0 = u2s(q[0]), q1 = u2s(q[step]);
            int a = c8((outer ? c8(p1 - q1) : 0) + 3 * (q0 - p0));
            const int b = c8(a + 3) >> 3;
            a = c8(a + 4) >> 3;
            q[0] = s2u(q0 - a);
            q[-step] = s2u(p0 + b);
            return a;
        }

        void simple_edge(uint8_t* q, ptrdiff_t step, ptrdiff_t along, int n, int edge) noexcept {
            for (int i = 0; i < n; ++i, q += along) {
                if (simple_yes(q, step, edge)) {
                    common_adjust(true, q, step);
                }
            }
        }

        void subblock_edge(uint8_t* q, ptrdiff_t step, ptrdiff_t along, int n, int edge, int interior, int hev_threshold) noexcept {
            for (int i = 0; i < n; ++i, q += along) {
                if (!normal_yes(q, step, interior, edge)) {
                    continue;
                }
                const bool hv = hev(q, step, hev_threshold);
                const int p1 = u2s(q[-2 * step]), q1 = u2s(q[step]);
                const int a = (common_adjust(hv, q, step) + 1) >> 1;
                if (!hv) {
                    q[step] = s2u(q1 - a);
                    q[-2 * step] = s2u(p1 + a);
                }
            }
        }

        void macroblock_edge(uint8_t* q, ptrdiff_t step, ptrdiff_t along, int n, int edge, int interior, int hev_threshold) noexcept {
            for (int i = 0; i < n; ++i, q += along) {
                if (!normal_yes(q, step, interior, edge)) {
                    continue;
                }
                if (hev(q, step, hev_threshold)) {
                    common_adjust(true, q, step);
                    continue;
                }
                const int p2 = u2s(q[-3 * step]), p1 = u2s(q[-2 * step]), p0 = u2s(q[-step]);
                const int q0 = u2s(q[0]), q1 = u2s(q[step]), q2 = u2s(q[2 * step]);
                const int w = c8(c8(p1 - q1) + 3 * (q0 - p0));
                int a = c8((27 * w + 63) >> 7);
                q[0] = s2u(q0 - a);
                q[-step] = s2u(p0 + a);
                a = c8((18 * w + 63) >> 7);
                q[step] = s2u(q1 - a);
                q[-2 * step] = s2u(p1 + a);
                a = c8((9 * w + 63) >> 7);
                q[2 * step] = s2u(q2 - a);
                q[-3 * step] = s2u(p2 + a);
            }
        }
    }

    void Decoder::release() noexcept {
        std::vector<uint8_t>().swap(_y);
        std::vector<uint8_t>().swap(_u);
        std::vector<uint8_t>().swap(_v);
        std::vector<FilterInfo>().swap(_filters);
    }

    bool Decoder::size_of(const uint8_t* data, size_t size, uint32_t& width, uint32_t& height) noexcept {
        if (size < 10) {
            return false;
        }
        const uint32_t tag = uint32_t(data[0]) | uint32_t(data[1]) << 8 | uint32_t(data[2]) << 16;
        const bool key = !(tag & 1);
        const unsigned version = (tag >> 1) & 7;
        const bool show = (tag >> 4) & 1;
        const uint32_t first = tag >> 5;
        if (!key || version > 3 || !show || data[3] != 0x9d || data[4] != 0x01 || data[5] != 0x2a || first >= size) {
            return false;
        }
        width = (uint32_t(data[6]) | uint32_t(data[7]) << 8) & 0x3fff;
        height = (uint32_t(data[8]) | uint32_t(data[9]) << 8) & 0x3fff;
        return width && height;
    }

    bool Decoder::_header(const uint8_t* data, size_t size, optional<error>& err) noexcept {
        if (size < 10) {
            return _fail(err, errc::unexpected_end, "webp: a VP8 chunk shorter than its header");
        }
        if (!size_of(data, size, _width, _height)) {
            return _fail(err, errc::corrupt, "webp: not a VP8 key frame header (frame tag, start code, size)");
        }
        const uint32_t tag = uint32_t(data[0]) | uint32_t(data[1]) << 8 | uint32_t(data[2]) << 16;
        const uint32_t first = tag >> 5;
        if (first > size - 10) {
            return _fail(err, errc::corrupt, "webp: a VP8 first partition past the chunk");
        }
        _mbw = (_width + 15) / 16;
        _mbh = (_height + 15) / 16;
        // The first partition holds each macroblock's modes, a key
        // frame's at the fixed probabilities of RFC 6386 §11.2: the y
        // mode 0.82 bits at the least (B_PRED, the first branch at 145
        // of 256), the uv mode 0.85 (DC_PRED at 142), so more than a
        // bit a macroblock; a partition of fewer bits than macroblocks
        // ends before the last one's modes, and is refused before the
        // planes are made (DESIGN 560's rule a, 561 (3): 32 bytes
        // claiming 16383 × 6103 made 150 MB of planes)
        if (uint64_t(first) * 8 < uint64_t(_mbw) * _mbh) {
            return _fail(err, errc::unexpected_end, "webp: a VP8 first partition too short for its macroblocks' modes", Damage::overrun);
        }
        _part0.init(data + 10, first);
        if (_part0.bad_start()) {
            return _fail(err, errc::corrupt, "webp: a VP8 partition no encoder writes (its value past its range)", Damage::bad_start);
        }
        BoolDecoder& b = _part0;
        (void)b.literal(1);   // color space: 0 (the only one there is)
        (void)b.literal(1);   // clamping type: pixels are clamped in any case
        _segmentation = b.literal(1);
        _update_map = false;
        std::memset(_seg_quant, 0, sizeof _seg_quant);
        std::memset(_seg_filter, 0, sizeof _seg_filter);
        std::memset(_seg_probs, 255, sizeof _seg_probs);
        // segmentation on with no segment data (no encoder writes it):
        // the segments' values are absolute zeros, as libwebp and Go
        // take them; RFC 6386's reference decoder clears the mode on a
        // key frame to deltas, which leaves the frame's values (the
        // module's planes are libwebp's and Go's, webp.md)
        _seg_absolute = true;
        if (_segmentation) {
            _update_map = b.literal(1);
            const bool update_data = b.literal(1);
            if (update_data) {
                _seg_absolute = b.literal(1);   // 1: absolute values (Annex A), 0: deltas
                for (auto& q : _seg_quant) {
                    q = b.literal(1) ? int8_t(b.signed_literal(7)) : 0;
                }
                for (auto& f : _seg_filter) {
                    f = b.literal(1) ? int8_t(b.signed_literal(6)) : 0;
                }
            }
            if (_update_map) {
                for (auto& p : _seg_probs) {
                    p = b.literal(1) ? uint8_t(b.literal(8)) : 255;
                }
            }
        }
        _simple = b.literal(1);
        _level = int(b.literal(6));
        _sharpness = int(b.literal(3));
        _lf_delta = b.literal(1);
        std::memset(_ref_delta, 0, sizeof _ref_delta);
        std::memset(_mode_delta, 0, sizeof _mode_delta);
        if (_lf_delta && b.literal(1)) {
            for (auto& d : _ref_delta) {
                d = b.literal(1) ? b.signed_literal(6) : 0;
            }
            for (auto& d : _mode_delta) {
                d = b.literal(1) ? b.signed_literal(6) : 0;
            }
        }
        // the token partitions: their sizes after the first partition
        const unsigned parts = 1u << b.literal(2);
        const uint8_t* sizes = data + 10 + first;
        const uint8_t* end = data + size;
        if (size_t(end - sizes) < 3 * (parts - 1)) {
            return _fail(err, errc::unexpected_end, "webp: the VP8 data ends in its partition sizes");
        }
        // each partition as long as it says (cut at the data's end), the
        // last one the rest, which has to begin before the end
        const uint8_t* part = sizes + 3 * (parts - 1);
        _parts = parts;
        for (unsigned p = 0; p + 1 < parts; ++p) {
            const size_t declared = size_t(sizes[3 * p]) | size_t(sizes[3 * p + 1]) << 8 | size_t(sizes[3 * p + 2]) << 16;
            const size_t n = std::min(declared, size_t(end - part));
            _tokens[p].init(part, n);
            part += n;
        }
        if (part >= end) {
            return _fail(err, errc::unexpected_end, "webp: the VP8 data ends before its last partition");
        }
        _tokens[parts - 1].init(part, size_t(end - part));
        // the quantizer indices
        const int base = int(b.literal(7));
        const int ydc = b.literal(1) ? b.signed_literal(4) : 0;
        const int y2dc = b.literal(1) ? b.signed_literal(4) : 0;
        const int y2ac = b.literal(1) ? b.signed_literal(4) : 0;
        const int uvdc = b.literal(1) ? b.signed_literal(4) : 0;
        const int uvac = b.literal(1) ? b.signed_literal(4) : 0;
        auto dc_q = [](int i) { return DcQuant[i < 0 ? 0 : i > 127 ? 127 : i]; };
        auto ac_q = [](int i) { return AcQuant[i < 0 ? 0 : i > 127 ? 127 : i]; };
        for (int s = 0; s < 4; ++s) {
            int q = base;
            if (_segmentation) {
                q = _seg_absolute ? _seg_quant[s] : base + _seg_quant[s];
            }
            Segment& g = _segments[s];
            g.y1[0] = dc_q(q + ydc);
            g.y1[1] = ac_q(q);
            g.uv[0] = dc_q(q + uvdc);
            g.uv[1] = ac_q(q + uvac);
            g.y2[0] = int16_t(dc_q(q + y2dc) * 2);
            g.y2[1] = int16_t(ac_q(q + y2ac) * 155 / 100);
            if (g.y2[1] < 8) {
                g.y2[1] = 8;
            }
            if (g.uv[0] > 132) {
                g.uv[0] = 132;
            }
        }
        (void)b.literal(1);   // refresh_entropy_probs: one frame, no matter
        std::memcpy(_probs, DefaultCoeffProbs, sizeof _probs);
        for (int i = 0; i < 4; ++i) {
            for (int j = 0; j < 8; ++j) {
                for (int k = 0; k < 3; ++k) {
                    for (int l = 0; l < 11; ++l) {
                        if (b.bit(CoeffUpdateProbs[i][j][k][l])) {
                            _probs[i][j][k][l] = uint8_t(b.literal(8));
                        }
                    }
                }
            }
        }
        _skip_prob_used = b.literal(1);
        _skip_prob = _skip_prob_used ? uint8_t(b.literal(8)) : 0;
        if (b.eof()) {
            return _fail(err, errc::unexpected_end, "webp: the VP8 data ends in its frame header", Damage::overrun);
        }
        return true;
    }

    void Decoder::_modes(MbInfo& m, uint8_t* above, uint8_t* left) noexcept {
        BoolDecoder& b = _part0;
        m.segment = _update_map ? uint8_t(b.tree(SegmentTree, _seg_probs)) : 0;
        m.skip = _skip_prob_used ? b.bit(_skip_prob) : false;
        m.y_mode = uint8_t(b.tree(KfYmodeTree, KfYmodeProbs));
        if (m.y_mode == B_PRED) {
            for (int i = 0; i < 16; ++i) {
                const uint8_t a = above[i & 3], l = left[i >> 2];
                const uint8_t mode = uint8_t(b.tree(BmodeTree, KfBmodeProbs[a][l]));
                m.sub[i] = mode;
                above[i & 3] = mode;
                left[i >> 2] = mode;
            }
        } else {
            // the subblock mode a 16x16 mode stands for, for the contexts (§11.3)
            const uint8_t b_mode = m.y_mode == DC_PRED ? B_DC_PRED : m.y_mode == V_PRED ? B_VE_PRED : m.y_mode == H_PRED ? B_HE_PRED : B_TM_PRED;
            std::memset(above, b_mode, 4);
            std::memset(left, b_mode, 4);
        }
        m.uv_mode = uint8_t(b.tree(UvModeTree, KfUvModeProbs));
    }

    int Decoder::_block(BoolDecoder& b, int plane, int ctx, int first, const int16_t* dq, int16_t* out) noexcept {
        const uint8_t(*probs)[3][11] = _probs[plane];
        bool prev_zero = false;
        int i = first;
        for (; i < 16; ++i) {
            const uint8_t* p = probs[Bands[i]][ctx];
            if (!prev_zero && !b.bit(p[0])) {
                break;   // DCT_EOB
            }
            if (!b.bit(p[1])) {   // DCT_0
                ctx = 0;
                prev_zero = true;
                continue;
            }
            int v;
            if (!b.bit(p[2])) {
                v = 1;
            } else if (!b.bit(p[3])) {
                v = !b.bit(p[4]) ? 2 : 3 + int(b.bit(p[5]));
            } else {
                int token;
                if (!b.bit(p[6])) {
                    token = !b.bit(p[7]) ? CAT1 : CAT2;
                } else if (!b.bit(p[8])) {
                    token = !b.bit(p[9]) ? CAT3 : CAT4;
                } else {
                    token = !b.bit(p[10]) ? CAT5 : CAT6;
                }
                const uint8_t* cat = Pcats[token - CAT1];
                int extra = 0;
                while (*cat) {
                    extra = extra * 2 + int(b.bit(*cat++));
                }
                v = CatBase[token - CAT1] + extra;
            }
            ctx = v > 1 ? 2 : 1;
            prev_zero = false;
            if (b.bit(128)) {
                v = -v;
            }
            const int16_t c = int16_t(v * dq[i > 0]);
            if (plane != 1 && (c > MadeLimit || c < -MadeLimit)) {
                _beyond_encoders = true;
            }
            out[Zigzag[i]] = c;
        }
        return i;
    }

    bool Decoder::_residue(BoolDecoder& b, const MbInfo& m, uint8_t* above, uint8_t* left, int16_t (*coeffs)[16], uint8_t* kinds) noexcept {
        const Segment& q = _segments[m.segment];
        int first = 0;
        int plane = 3;
        bool any = false;
        if (m.y_mode != B_PRED) {
            const int ctx = above[8] + left[8];
            const bool nz = _block(b, 1, ctx, 0, q.y2, coeffs[24]) > 0;
            above[8] = left[8] = nz;
            int16_t dc[16];
            inverse_wht(coeffs[24], dc);
            std::memset(coeffs[24], 0, sizeof coeffs[24]);
            for (int i = 0; i < 16; ++i) {
                coeffs[i][0] = dc[i];
                if (dc[i] > MadeLimit || dc[i] < -MadeLimit) {
                    _beyond_encoders = true;
                }
            }
            first = 1;
            plane = 0;
        }
        for (int y = 0; y < 4; ++y) {
            for (int x = 0; x < 4; ++x) {
                const int ctx = above[x] + left[y];
                const int end = _block(b, plane, ctx, first, q.y1, coeffs[y * 4 + x]);
                above[x] = left[y] = end > first;
                any |= end > 1 || coeffs[y * 4 + x][0] != 0;
                kinds[y * 4 + x] = end > 1 ? BlockFull : coeffs[y * 4 + x][0] ? BlockDcOnly : BlockZero;
            }
        }
        for (int c = 0; c < 2; ++c) {
            for (int y = 0; y < 2; ++y) {
                for (int x = 0; x < 2; ++x) {
                    const int ctx = above[4 + c * 2 + x] + left[4 + c * 2 + y];
                    const int k = 16 + c * 4 + y * 2 + x;
                    const int end = _block(b, 2, ctx, 0, q.uv, coeffs[k]);
                    above[4 + c * 2 + x] = left[4 + c * 2 + y] = end > 0;
                    any |= end > 1 || coeffs[k][0] != 0;
                    kinds[k] = end > 1 ? BlockFull : coeffs[k][0] ? BlockDcOnly : BlockZero;
                }
            }
        }
        return any;
    }

    void Decoder::_predict_sub(uint8_t mode, uint8_t* B, ptrdiff_t stride, const uint8_t* A, const uint8_t* L) noexcept {
        auto avg3 = [](int x, int y, int z) { return uint8_t((x + y + y + z + 2) >> 2); };
        auto avg2 = [](int x, int y) { return uint8_t((x + y + 1) >> 1); };
        // E: L[3], L[2], L[1], L[0], P, A[0..3]
        const uint8_t E[9] = {L[3], L[2], L[1], L[0], A[-1], A[0], A[1], A[2], A[3]};
        auto at = [&](int r, int c) -> uint8_t& { return B[r * stride + c]; };
        switch (mode) {
            case B_DC_PRED: {
                int v = 4;
                for (int i = 0; i < 4; ++i) {
                    v += A[i] + L[i];
                }
                v >>= 3;
                for (int r = 0; r < 4; ++r) {
                    std::memset(B + r * stride, v, 4);
                }
                break;
            }
            case B_TM_PRED:
                for (int r = 0; r < 4; ++r) {
                    for (int c = 0; c < 4; ++c) {
                        at(r, c) = clamp255(L[r] + A[c] - A[-1]);
                    }
                }
                break;
            case B_VE_PRED:
                for (int c = 0; c < 4; ++c) {
                    const uint8_t v = avg3(A[c - 1], A[c], A[c + 1]);
                    at(0, c) = at(1, c) = at(2, c) = at(3, c) = v;
                }
                break;
            case B_HE_PRED: {
                const uint8_t rows[4] = {avg3(A[-1], L[0], L[1]), avg3(L[0], L[1], L[2]), avg3(L[1], L[2], L[3]), avg3(L[2], L[3], L[3])};
                for (int r = 0; r < 4; ++r) {
                    std::memset(B + r * stride, rows[r], 4);
                }
                break;
            }
            case B_LD_PRED:
                at(0, 0) = avg3(A[0], A[1], A[2]);
                at(0, 1) = at(1, 0) = avg3(A[1], A[2], A[3]);
                at(0, 2) = at(1, 1) = at(2, 0) = avg3(A[2], A[3], A[4]);
                at(0, 3) = at(1, 2) = at(2, 1) = at(3, 0) = avg3(A[3], A[4], A[5]);
                at(1, 3) = at(2, 2) = at(3, 1) = avg3(A[4], A[5], A[6]);
                at(2, 3) = at(3, 2) = avg3(A[5], A[6], A[7]);
                at(3, 3) = avg3(A[6], A[7], A[7]);
                break;
            case B_RD_PRED:
                at(3, 0) = avg3(E[0], E[1], E[2]);
                at(3, 1) = at(2, 0) = avg3(E[1], E[2], E[3]);
                at(3, 2) = at(2, 1) = at(1, 0) = avg3(E[2], E[3], E[4]);
                at(3, 3) = at(2, 2) = at(1, 1) = at(0, 0) = avg3(E[3], E[4], E[5]);
                at(2, 3) = at(1, 2) = at(0, 1) = avg3(E[4], E[5], E[6]);
                at(1, 3) = at(0, 2) = avg3(E[5], E[6], E[7]);
                at(0, 3) = avg3(E[6], E[7], E[8]);
                break;
            case B_VR_PRED:
                at(3, 0) = avg3(E[1], E[2], E[3]);
                at(2, 0) = avg3(E[2], E[3], E[4]);
                at(3, 1) = at(1, 0) = avg3(E[3], E[4], E[5]);
                at(2, 1) = at(0, 0) = avg2(E[4], E[5]);
                at(3, 2) = at(1, 1) = avg3(E[4], E[5], E[6]);
                at(2, 2) = at(0, 1) = avg2(E[5], E[6]);
                at(3, 3) = at(1, 2) = avg3(E[5], E[6], E[7]);
                at(2, 3) = at(0, 2) = avg2(E[6], E[7]);
                at(1, 3) = avg3(E[6], E[7], E[8]);
                at(0, 3) = avg2(E[7], E[8]);
                break;
            case B_VL_PRED:
                at(0, 0) = avg2(A[0], A[1]);
                at(1, 0) = avg3(A[0], A[1], A[2]);
                at(2, 0) = at(0, 1) = avg2(A[1], A[2]);
                at(1, 1) = at(3, 0) = avg3(A[1], A[2], A[3]);
                at(2, 1) = at(0, 2) = avg2(A[2], A[3]);
                at(3, 1) = at(1, 2) = avg3(A[2], A[3], A[4]);
                at(2, 2) = at(0, 3) = avg2(A[3], A[4]);
                at(3, 2) = at(1, 3) = avg3(A[3], A[4], A[5]);
                at(2, 3) = avg3(A[4], A[5], A[6]);
                at(3, 3) = avg3(A[5], A[6], A[7]);
                break;
            case B_HD_PRED:
                at(3, 0) = avg2(E[0], E[1]);
                at(3, 1) = avg3(E[0], E[1], E[2]);
                at(2, 0) = at(3, 2) = avg2(E[1], E[2]);
                at(2, 1) = at(3, 3) = avg3(E[1], E[2], E[3]);
                at(2, 2) = at(1, 0) = avg2(E[2], E[3]);
                at(2, 3) = at(1, 1) = avg3(E[2], E[3], E[4]);
                at(1, 2) = at(0, 0) = avg2(E[3], E[4]);
                at(1, 3) = at(0, 1) = avg3(E[3], E[4], E[5]);
                at(0, 2) = avg3(E[4], E[5], E[6]);
                at(0, 3) = avg3(E[5], E[6], E[7]);
                break;
            default:   // B_HU_PRED
                at(0, 0) = avg2(L[0], L[1]);
                at(0, 1) = avg3(L[0], L[1], L[2]);
                at(0, 2) = at(1, 0) = avg2(L[1], L[2]);
                at(0, 3) = at(1, 1) = avg3(L[1], L[2], L[3]);
                at(1, 2) = at(2, 0) = avg2(L[2], L[3]);
                at(1, 3) = at(2, 1) = avg3(L[2], L[3], L[3]);
                at(2, 2) = at(2, 3) = at(3, 0) = at(3, 1) = at(3, 2) = at(3, 3) = L[3];
                break;
        }
    }

    void Decoder::_reconstruct(int mx, int my, const MbInfo& m, int16_t (*coeffs)[16], const uint8_t* kinds) noexcept {
        const bool top = my == 0, leftmost = mx == 0;
        // luma: the row above (P, 16, and 4 above-right) and the column to the left
        const size_t ys = y_stride();
        uint8_t* Y = _y.data() + size_t(my) * 16 * ys + size_t(mx) * 16;
        uint8_t above[21];
        uint8_t left[16];
        if (top) {
            std::memset(above, 127, sizeof above);
        } else {
            std::memcpy(above + 1, Y - ys, 16);
            above[0] = leftmost ? 129 : Y[-ptrdiff_t(ys) - 1];
            if (mx + 1 < int(_mbw)) {
                std::memcpy(above + 17, Y - ys + 16, 4);
            } else {
                std::memset(above + 17, above[16], 4);
            }
        }
        for (int r = 0; r < 16; ++r) {
            left[r] = leftmost ? 129 : Y[ptrdiff_t(r * ys) - 1];
        }
        if (m.y_mode == B_PRED) {
            for (int i = 0; i < 16; ++i) {
                const int r = i >> 2, c = i & 3;
                uint8_t* B = Y + r * 4 * ys + c * 4;
                uint8_t A[9];   // P, A[0..7]
                uint8_t L[4];
                if (r == 0) {
                    std::memcpy(A, above + c * 4, 9);
                } else {
                    A[0] = c == 0 ? left[r * 4 - 1] : B[-ptrdiff_t(ys) - 1];
                    std::memcpy(A + 1, B - ys, 4);
                    if (c < 3) {
                        std::memcpy(A + 5, B - ys + 4, 4);
                    } else {
                        std::memcpy(A + 5, above + 17, 4);   // subblocks 7, 11, 15: those of 3
                    }
                }
                for (int k = 0; k < 4; ++k) {
                    L[k] = c == 0 ? left[r * 4 + k] : B[ptrdiff_t(k * ys) - 1];
                }
                _predict_sub(m.sub[i], B, ptrdiff_t(ys), A + 1, L);
                _add_residue(coeffs[i], kinds[i], B, ptrdiff_t(ys));
            }
        } else {
            _predict_block<16>(m.y_mode, Y, ptrdiff_t(ys), above + 1, left, top, leftmost);
            for (int i = 0; i < 16; ++i) {
                _add_residue(coeffs[i], kinds[i], Y + (i >> 2) * 4 * ys + (i & 3) * 4, ptrdiff_t(ys));
            }
        }
        // chroma
        const size_t cs = uv_stride();
        for (int c = 0; c < 2; ++c) {
            uint8_t* C = (c == 0 ? _u.data() : _v.data()) + size_t(my) * 8 * cs + size_t(mx) * 8;
            uint8_t A[9];
            uint8_t L[8];
            if (top) {
                std::memset(A, 127, sizeof A);
            } else {
                std::memcpy(A + 1, C - cs, 8);
                A[0] = leftmost ? 129 : C[-ptrdiff_t(cs) - 1];
            }
            for (int r = 0; r < 8; ++r) {
                L[r] = leftmost ? 129 : C[ptrdiff_t(r * cs) - 1];
            }
            _predict_block<8>(m.uv_mode, C, ptrdiff_t(cs), A + 1, L, top, leftmost);
            for (int i = 0; i < 4; ++i) {
                _add_residue(coeffs[16 + c * 4 + i], kinds[16 + c * 4 + i], C + (i >> 1) * 4 * cs + (i & 1) * 4, ptrdiff_t(cs));
            }
        }
    }

#if (defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2))
    void Decoder::_filter_vector(uint8_t* Y, uint8_t* U, uint8_t* V, ptrdiff_t yss, ptrdiff_t css, bool left, bool top, bool inner, int mb_edge,
                        int sub_edge, int interior, int hev_threshold) const noexcept {
        using namespace filter_vector;
        const int i = interior, h = hev_threshold;
        if (_simple) {
            if (left) {
                vertical_edge<Simple>(Y, nullptr, yss, mb_edge, i, h);
            }
            if (inner) {
                for (int x = 4; x < 16; x += 4) {
                    vertical_edge<Simple>(Y + x, nullptr, yss, sub_edge, i, h);
                }
            }
            if (top) {
                horizontal_edge<Simple>(Y, nullptr, yss, mb_edge, i, h);
            }
            if (inner) {
                for (int y = 4; y < 16; y += 4) {
                    horizontal_edge<Simple>(Y + y * yss, nullptr, yss, sub_edge, i, h);
                }
            }
            return;
        }
        if (left) {
            vertical_edge<Macroblock>(Y, nullptr, yss, mb_edge, i, h);
            vertical_edge<Macroblock>(U, V, css, mb_edge, i, h);
        }
        if (inner) {
            for (int x = 4; x < 16; x += 4) {
                vertical_edge<Subblock>(Y + x, nullptr, yss, sub_edge, i, h);
            }
            vertical_edge<Subblock>(U + 4, V + 4, css, sub_edge, i, h);
        }
        if (top) {
            horizontal_edge<Macroblock>(Y, nullptr, yss, mb_edge, i, h);
            horizontal_edge<Macroblock>(U, V, css, mb_edge, i, h);
        }
        if (inner) {
            for (int y = 4; y < 16; y += 4) {
                horizontal_edge<Subblock>(Y + y * yss, nullptr, yss, sub_edge, i, h);
            }
            horizontal_edge<Subblock>(U + 4 * css, V + 4 * css, css, sub_edge, i, h);
        }
    }
#endif

    void Decoder::_loop_filter() noexcept {
        if (_level == 0) {
            return;
        }
        const size_t ys = y_stride(), cs = uv_stride();
        for (uint32_t my = 0; my < _mbh; ++my) {
            for (uint32_t mx = 0; mx < _mbw; ++mx) {
                const FilterInfo& f = _filters[size_t(my) * _mbw + mx];
                const int level = f.level;
                if (level == 0) {
                    continue;
                }
                int interior = level;
                if (_sharpness) {
                    interior >>= _sharpness > 4 ? 2 : 1;
                    if (interior > 9 - _sharpness) {
                        interior = 9 - _sharpness;
                    }
                }
                if (!interior) {
                    interior = 1;
                }
                const int hev_threshold = level >= 40 ? 2 : level >= 15 ? 1 : 0;
                const int mb_edge = (level + 2) * 2 + interior;
                const int sub_edge = level * 2 + interior;
                uint8_t* Y = _y.data() + size_t(my) * 16 * ys + size_t(mx) * 16;
                uint8_t* U = _u.data() + size_t(my) * 8 * cs + size_t(mx) * 8;
                uint8_t* V = _v.data() + size_t(my) * 8 * cs + size_t(mx) * 8;
                const ptrdiff_t yss = ptrdiff_t(ys), css = ptrdiff_t(cs);
#if defined(SGCL_CODEC_NEON) || defined(SGCL_CODEC_SSE2)
                _filter_vector(Y, U, V, yss, css, mx > 0, my > 0, f.inner, mb_edge, sub_edge, interior, hev_threshold);
                continue;
#endif
                if (_simple) {
                    if (mx > 0) {
                        filter::simple_edge(Y, 1, yss, 16, mb_edge);
                    }
                    if (f.inner) {
                        for (int x = 4; x < 16; x += 4) {
                            filter::simple_edge(Y + x, 1, yss, 16, sub_edge);
                        }
                    }
                    if (my > 0) {
                        filter::simple_edge(Y, yss, 1, 16, mb_edge);
                    }
                    if (f.inner) {
                        for (int y = 4; y < 16; y += 4) {
                            filter::simple_edge(Y + y * yss, yss, 1, 16, sub_edge);
                        }
                    }
                    continue;
                }
                if (mx > 0) {
                    filter::macroblock_edge(Y, 1, yss, 16, mb_edge, interior, hev_threshold);
                    filter::macroblock_edge(U, 1, css, 8, mb_edge, interior, hev_threshold);
                    filter::macroblock_edge(V, 1, css, 8, mb_edge, interior, hev_threshold);
                }
                if (f.inner) {
                    for (int x = 4; x < 16; x += 4) {
                        filter::subblock_edge(Y + x, 1, yss, 16, sub_edge, interior, hev_threshold);
                    }
                    filter::subblock_edge(U + 4, 1, css, 8, sub_edge, interior, hev_threshold);
                    filter::subblock_edge(V + 4, 1, css, 8, sub_edge, interior, hev_threshold);
                }
                if (my > 0) {
                    filter::macroblock_edge(Y, yss, 1, 16, mb_edge, interior, hev_threshold);
                    filter::macroblock_edge(U, css, 1, 8, mb_edge, interior, hev_threshold);
                    filter::macroblock_edge(V, css, 1, 8, mb_edge, interior, hev_threshold);
                }
                if (f.inner) {
                    for (int y = 4; y < 16; y += 4) {
                        filter::subblock_edge(Y + y * yss, yss, 1, 16, sub_edge, interior, hev_threshold);
                    }
                    filter::subblock_edge(U + 4 * css, css, 1, 8, sub_edge, interior, hev_threshold);
                    filter::subblock_edge(V + 4 * css, css, 1, 8, sub_edge, interior, hev_threshold);
                }
            }
        }
    }

    bool Decoder::_frame(optional<error>& err) noexcept {

        const size_t ys = y_stride(), cs = uv_stride();
        // the planes grow with the rows of macroblocks decoded (doubling),
        // not made whole from the header: a frame whose data stops early
        // holds what it decoded (DESIGN 561 (3), quality-1 Q11: 118 bytes
        // made 5.3 MB of planes); counted for the fuzzing's memory mode
        _y.clear();
        _u.clear();
        _v.clear();
        // Past the first 16th of the rows (at least one), decoded from
        // the data, the whole planes are set aside at once: the doubling's
        // last copy held the old planes and the new together (129 rows
        // resident for 85)
        const uint32_t proven = std::max<uint32_t>(1, _mbh >> 4);
        auto rows_of = [&](uint32_t mbs) noexcept {
            const size_t had = _y.capacity() + _u.capacity() + _v.capacity();
            if (mbs > proven && _y.capacity() < ys * size_t(_mbh) * 16) {
                _y.reserve(ys * size_t(_mbh) * 16);
                _u.reserve(cs * size_t(_mbh) * 8);
                _v.reserve(cs * size_t(_mbh) * 8);
            }
            _y.resize(ys * mbs * 16, 0);
            _u.resize(cs * mbs * 8, 0);
            _v.resize(cs * mbs * 8, 0);
            const size_t now = _y.capacity() + _u.capacity() + _v.capacity();
            if (now > had) {
                note_output(now - had);
            }
        };
        _filters.assign(size_t(_mbw) * _mbh, FilterInfo{});
        // the contexts: subblock modes (4 a macroblock) and non-zero
        // blocks (4 Y, 2 U, 2 V, 1 Y2 a macroblock) above, and to the left
        std::vector<uint8_t> above_modes(size_t(_mbw) * 4, B_DC_PRED);
        std::vector<uint8_t> above_nz(size_t(_mbw) * 9, 0);
        // all zero between macroblocks (_residue and _reconstruct keep it so)
        int16_t coeffs[25][16] = {};
        uint8_t kinds[24];
        for (uint32_t my = 0; my < _mbh; ++my) {
            rows_of(my + 1);
            uint8_t left_modes[4] = {B_DC_PRED, B_DC_PRED, B_DC_PRED, B_DC_PRED};
            uint8_t left_nz[9] = {};
            BoolDecoder& tokens = _tokens[my & (_parts - 1)];
            if (tokens.bad_start()) {
                return _fail(err, errc::corrupt, "webp: a VP8 partition no encoder writes (its value past its range)", Damage::bad_start);
            }
            for (uint32_t mx = 0; mx < _mbw; ++mx) {
                MbInfo m;
                _modes(m, above_modes.data() + size_t(mx) * 4, left_modes);
                uint8_t* anz = above_nz.data() + size_t(mx) * 9;
                bool any = false;
                if (!m.skip) {
                    any = _residue(tokens, m, anz, left_nz, coeffs, kinds);
                } else {
                    std::memset(kinds, BlockZero, sizeof kinds);
                    // the Y2 context left as it is for B_PRED, which has none (§13.3)
                    std::memset(anz, 0, 8);
                    std::memset(left_nz, 0, 8);
                    if (m.y_mode != B_PRED) {
                        anz[8] = left_nz[8] = 0;
                    }
                }
                _reconstruct(int(mx), int(my), m, coeffs, kinds);
                FilterInfo& f = _filters[size_t(my) * _mbw + mx];
                f.level = uint8_t(_filter_level(m));
                f.inner = m.y_mode == B_PRED || any;
                if (tokens.eof()) {
                    return _fail(err, errc::unexpected_end, "webp: the VP8 data ends before the last macroblock", Damage::overrun);
                }
            }
            if (_part0.eof()) {
                return _fail(err, errc::unexpected_end, "webp: the VP8 data ends in the macroblocks' modes", Damage::overrun);
            }
        }
        _loop_filter();
        return true;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/vp8l_decoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/vp8l_decoder.h>
#include <src/codec/detail/vp8l_simd.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    namespace vp8l {
        bool build(const uint8_t* lengths, unsigned n, std::vector<uint32_t>& table, uint32_t& offset, uint32_t& mask, uint32_t* single) noexcept {
            unsigned count[MaxLength + 1] = {};
            unsigned symbols = 0;
            unsigned last = 0;
            for (unsigned s = 0; s < n; ++s) {
                if (lengths[s]) {
                    ++count[lengths[s]];
                    ++symbols;
                    last = s;
                }
            }
            if (symbols == 0) {
                return false;
            }
            if (symbols == 1 && single && single[last] != UINT32_MAX) {
                offset = single[last];   // the table of that symbol made already
                mask = 0;
                return true;
            }
            offset = uint32_t(table.size());
            if (symbols == 1) {
                // one entry, read at index 0 whatever the bits (mask 0)
                table.resize(table.size() + 1, entry(last, 0));
                mask = 0;
                if (single) {
                    single[last] = offset;
                }
                return true;
            }
            uint32_t kraft = 0;
            for (unsigned l = 1; l <= MaxLength; ++l) {
                kraft += count[l] << (MaxLength - l);
            }
            if (kraft != uint32_t(1) << MaxLength) {
                return false;
            }
            uint32_t next[MaxLength + 2];
            uint32_t code = 0;
            count[0] = 0;
            for (unsigned l = 1; l <= MaxLength; ++l) {
                code = (code + count[l - 1]) << 1;
                next[l] = code;
            }
            auto reverse = [](uint32_t c, unsigned len) {
                uint32_t r = 0;
                for (unsigned i = 0; i < len; ++i) {
                    r = r << 1 | (c & 1);
                    c >>= 1;
                }
                return r;
            };
            // the longest code under each first-8-bit prefix, for the size
            // of its second table
            uint8_t longest[256] = {};
            uint32_t codes[2328];
            for (unsigned s = 0; s < n; ++s) {
                const unsigned len = lengths[s];
                if (len) {
                    codes[s] = reverse(next[len]++, len);
                    if (len > 8) {
                        uint8_t& m = longest[codes[s] & 0xff];
                        m = std::max<uint8_t>(m, uint8_t(len));
                    }
                }
            }
            // the first level as wide as the longest code, 8 bits at most
            // (a code of two symbols: 2 entries, not 256; the bits taken
            // by `mask`): a table a code costs what its lengths say
            unsigned longest_code = 0;
            for (unsigned l = 1; l <= MaxLength; ++l) {
                if (count[l]) {
                    longest_code = l;
                }
            }
            const unsigned root_bits = std::min(longest_code, 8u);
            const uint32_t root_size = uint32_t(1) << root_bits;
            mask = root_size - 1;
            const size_t root = table.size();
            table.resize(root + root_size, 0);
            uint32_t sub[256];
            for (unsigned i = 0; i < 256; ++i) {
                if (longest[i]) {
                    const unsigned width = longest[i] - 8u;
                    sub[i] = uint32_t(table.size() - root);
                    table[root + i] = Pointer | entry(sub[i], width);
                    table.resize(table.size() + (size_t(1) << width), 0);
                }
            }
            for (unsigned s = 0; s < n; ++s) {
                const unsigned len = lengths[s];
                if (!len) {
                    continue;
                }
                const uint32_t c = codes[s];
                if (len <= 8) {
                    for (uint32_t i = c; i < root_size; i += uint32_t(1) << len) {
                        table[root + i] = entry(s, len);
                    }
                } else {
                    const unsigned width = longest[c & 0xff] - 8u;
                    const size_t base = root + sub[c & 0xff];
                    for (uint32_t i = c >> 8; i < (uint32_t(1) << width); i += uint32_t(1) << (len - 8)) {
                        table[base + i] = entry(s, len - 8);
                    }
                }
            }
            return true;
        }
    }

    bool Vp8lHeader::parse(const uint8_t* p) noexcept {
        if (p[0] != 0x2F) {
            return false;
        }
        const uint32_t v = uint32_t(p[1]) | uint32_t(p[2]) << 8 | uint32_t(p[3]) << 16 | uint32_t(p[4]) << 24;
        width = (v & 0x3FFF) + 1;
        height = ((v >> 14) & 0x3FFF) + 1;
        alpha = (v >> 28) & 1;
        return (v >> 29) == 0;
    }

    void Vp8lDecoder::release() noexcept {
        for (Transform& t : _transforms) {
            std::vector<uint32_t>().swap(t.data);
        }
        std::vector<uint32_t>().swap(_pixels);
        std::vector<uint32_t>().swap(_stage);
        _out = nullptr;
        std::vector<uint32_t>().swap(_entropy);
        std::vector<uint8_t>().swap(_used);
        std::vector<uint32_t>().swap(_tables);
        std::vector<Group>().swap(_groups);
        std::vector<uint32_t>().swap(_cache);
        std::vector<uint32_t>().swap(_single);
    }

    void Vp8lDecoder::_inverse(const Transform& t) noexcept {
        uint32_t* p = _out;
        const uint32_t w = t.xsize;
        switch (t.type) {
            case 0:
                _predict(t, p, w);
                break;
            case 1: {
                const uint32_t tw = vp8l::div_round_up(w, t.bits);
                const uint32_t block = uint32_t(1) << t.bits;
                for (uint32_t y = 0; y < _height; ++y) {
                    const uint32_t* row = t.data.data() + size_t(y >> t.bits) * tw;
                    uint32_t* line = p + size_t(y) * w;
                    for (uint32_t x = 0, k = 0; x < w; x += block, ++k) {
                        vp8l::color_transform(line + x, std::min(block, w - x), row[k]);
                    }
                }
                break;
            }
            case 2:
                vp8l::add_green(p, size_t(w) * _height);
                break;
            default:
                _unpack(t, p);
                break;
        }
    }

    void Vp8lDecoder::_predict(const Transform& t, uint32_t* p, uint32_t w) noexcept {
        const uint32_t tw = vp8l::div_round_up(w, t.bits);
        const uint32_t block = uint32_t(1) << t.bits;
        p[0] = vp8l::add_pixels(p[0], 0xff000000u);
        for (uint32_t x = 1; x < w; ++x) {
            p[x] = vp8l::add_pixels(p[x], p[x - 1]);
        }
        for (uint32_t y = 1; y < _height; ++y) {
            uint32_t* cur = p + size_t(y) * w;
            const uint32_t* top = cur - w;
            const uint32_t* modes = t.data.data() + size_t(y >> t.bits) * tw;
            cur[0] = vp8l::add_pixels(cur[0], top[0]);
            for (uint32_t x0 = 0, k = 0; x0 < w; x0 += block, ++k) {
                const uint32_t from = std::max<uint32_t>(x0, 1);
                const uint32_t to = std::min(x0 + block, w);
                if (from >= to) {
                    continue;
                }
                unsigned mode = (modes[k] >> 8) & 0xf;
                if (mode >= 14) {
                    mode = 0;
                }
                // TR of the last pixel is the row's first pixel: the
                // vector loop stops before it
                const uint32_t vend = to == w ? to - 1 : to;
                if (mode == 0 || mode == 2 || mode == 3 || mode == 4 || mode == 8 || mode == 9) {
                    if (vend > from) {
                        vp8l::predict_top(mode, cur + from, top + from, vend - from);
                    }
                    if (vend < to) {
                        _predict_one(mode, cur, top, vend, w);
                    }
                } else {
                    // the modes that read L: a run by the mode (vp8l_simd.h)
                    if (vend > from) {
                        vp8l::predict_left_run(mode, cur + from, top + from, vend - from);
                    }
                    if (vend < to) {
                        _predict_one(mode, cur, top, vend, w);
                    }
                }
            }
        }
    }

    void Vp8lDecoder::_predict_one(unsigned mode, uint32_t* cur, const uint32_t* top, uint32_t x, uint32_t w) noexcept {
        const uint32_t L = cur[x - 1];
        const uint32_t T = top[x];
        const uint32_t TL = top[x - 1];
        const uint32_t TR = x + 1 < w ? top[x + 1] : cur[0];
        uint32_t pred;
        switch (mode) {
            case 1: pred = L; break;
            case 2: pred = T; break;
            case 3: pred = TR; break;
            case 4: pred = TL; break;
            case 5: pred = vp8l::average2(vp8l::average2(L, TR), T); break;
            case 6: pred = vp8l::average2(L, TL); break;
            case 7: pred = vp8l::average2(L, T); break;
            case 8: pred = vp8l::average2(TL, T); break;
            case 9: pred = vp8l::average2(T, TR); break;
            case 10: pred = vp8l::average2(vp8l::average2(L, TL), vp8l::average2(T, TR)); break;
            case 11: pred = vp8l::select_plain(L, T, TL); break;
            case 12: pred = vp8l::clamp_full_plain(L, T, TL); break;
            case 13: pred = vp8l::clamp_half_plain(vp8l::average2(L, T), TL); break;
            default: pred = 0xff000000u; break;
        }
        cur[x] = vp8l::add_pixels(cur[x], pred);
    }

    void Vp8lDecoder::_unpack_alpha(const Transform& t, uint8_t* a) noexcept {
        const uint32_t* table = t.data.data();
        uint8_t green[256];
        for (unsigned i = 0; i < 256; ++i) {
            green[i] = uint8_t(table[i] >> 8);
        }
        if (t.bits == 0) {
            const size_t n = size_t(_width) * _height;
            for (size_t i = 0; i < n; ++i) {
                a[i] = green[a[i]];
            }
            return;
        }
        const uint32_t packed = vp8l::div_round_up(_width, t.bits);
        const unsigned per = 1u << t.bits;
        const unsigned width = 8 >> t.bits;
        const uint32_t m = (1u << width) - 1;
        for (uint32_t y = _height; y-- > 0;) {
            const uint8_t* src = a + size_t(y) * packed;
            uint8_t* dst = a + size_t(y) * _width;
            for (uint32_t x = _width; x-- > 0;) {
                const uint32_t g = src[x >> t.bits];
                dst[x] = green[(g >> ((x & (per - 1)) * width)) & m];
            }
        }
    }

    void Vp8lDecoder::_unpack(const Transform& t, uint32_t* p) noexcept {

        const uint32_t* table = t.data.data();
        const uint32_t packed = vp8l::div_round_up(_width, t.bits);
        if (t.bits == 0) {
            const size_t n = size_t(_width) * _height;
            for (size_t i = 0; i < n; ++i) {
                p[i] = table[(p[i] >> 8) & 0xff];
            }
            return;
        }
        const unsigned per = 1u << t.bits;
        const unsigned width = 8 >> t.bits;
        const uint32_t m = (1u << width) - 1;
        for (uint32_t y = _height; y-- > 0;) {
            const uint32_t* src = p + size_t(y) * packed;
            uint32_t* dst = p + size_t(y) * _width;
            for (uint32_t x = _width; x-- > 0;) {
                const uint32_t g = (src[x >> t.bits] >> 8) & 0xff;
                dst[x] = table[(g >> ((x & (per - 1)) * width)) & m];
            }
        }
    }
}

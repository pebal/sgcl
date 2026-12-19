//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_encoder.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/jpeg_encoder.h>

#include <algorithm>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    void scaled_quant(const uint8_t* base, int quality, uint16_t* out) noexcept {
        const int scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
        for (int i = 0; i < 64; ++i) {
            long v = (long(base[i]) * scale + 50) / 100;
            out[i] = uint16_t(std::clamp(v, 1L, 255L));
        }
    }

    void HuffmanCodes::build(const uint8_t* counts, const uint8_t* values) noexcept {
        unsigned k = 0, c = 0;
        for (int l = 1; l <= 16; ++l) {
            for (unsigned i = 0; i < counts[l - 1]; ++i, ++k, ++c) {
                code[values[k]] = uint16_t(c);
                size[values[k]] = uint8_t(l);
            }
            c <<= 1;
        }
    }

    void OptimalTable::build(const uint32_t* frequencies) noexcept {
        int64_t freq[257];
        int codesize[257] = {};
        int others[257];
        for (int i = 0; i < 256; ++i) {
            freq[i] = frequencies[i];
        }
        freq[256] = 1;
        for (int i = 0; i < 257; ++i) {
            others[i] = -1;
        }
        for (;;) {
            int v1 = -1, v2 = -1;
            int64_t least = INT64_MAX;
            for (int i = 0; i <= 256; ++i) {
                if (freq[i] && freq[i] <= least) {
                    least = freq[i];
                    v1 = i;
                }
            }
            least = INT64_MAX;
            for (int i = 0; i <= 256; ++i) {
                if (freq[i] && freq[i] <= least && i != v1) {
                    least = freq[i];
                    v2 = i;
                }
            }
            if (v2 < 0) {
                break;
            }
            freq[v1] += freq[v2];
            freq[v2] = 0;
            ++codesize[v1];
            while (others[v1] >= 0) {
                v1 = others[v1];
                ++codesize[v1];
            }
            others[v1] = v2;
            ++codesize[v2];
            while (others[v2] >= 0) {
                v2 = others[v2];
                ++codesize[v2];
            }
        }
        int bits[33] = {};
        for (int i = 0; i <= 256; ++i) {
            if (codesize[i]) {
                ++bits[std::min(codesize[i], 32)];
            }
        }
        for (int i = 32; i > 16; --i) {
            while (bits[i] > 0) {
                int j = i - 2;
                while (bits[j] == 0) {
                    --j;
                }
                bits[i] -= 2;
                bits[i - 1] += 1;
                bits[j + 1] += 2;
                bits[j] -= 1;
            }
        }
        int i = 16;
        while (bits[i] == 0) {
            --i;
        }
        --bits[i];   // the reserved code point
        for (int l = 1; l <= 16; ++l) {
            counts[l - 1] = uint8_t(bits[l]);
        }
        int k = 0;
        for (int l = 1; l <= 32; ++l) {
            for (int s = 0; s <= 255; ++s) {
                if (codesize[s] == l) {
                    values[k++] = uint8_t(s);
                }
            }
        }
    }

    unsigned OptimalTable::total() const noexcept {
        unsigned n = 0;
        for (int l = 0; l < 16; ++l) {
            n += counts[l];
        }
        return n;
    }
}

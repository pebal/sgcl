//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_huffman.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/jpeg_huffman.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::codec::detail {
    bool HuffmanTable::build(const uint8_t* counts, const uint8_t* values, bool dc) noexcept {
        unsigned total = 0;
        for (int l = 0; l < 16; ++l) {
            total += counts[l];
        }
        if (total > 256) {
            return false;
        }
        sgcl::detail::copy_bytes(symbols, values, total);
        if (dc) {
            for (unsigned i = 0; i < total; ++i) {
                if (symbols[i] > 15) {
                    return false;
                }
            }
        }
        std::memset(fast, 0, sizeof(fast));
        int32_t code = 0;
        unsigned k = 0;
        for (int l = 1; l <= 16; ++l) {
            const unsigned n = counts[l - 1];
            offset[l] = int32_t(k) - code;
            for (unsigned i = 0; i < n; ++i, ++k, ++code) {
                // each code in its l bits, and never all ones (C.2)
                if (code + 1 >= (int32_t(1) << l)) {
                    return false;
                }
                if (unsigned(l) <= FastBits) {
                    const unsigned shift = FastBits - l;
                    const unsigned first = unsigned(code) << shift;
                    for (unsigned j = 0; j < (1u << shift); ++j) {
                        fast[first + j] = uint16_t(l << 8 | symbols[k]);
                    }
                }
            }
            maxcode[l] = n ? code - 1 : -1;
            code <<= 1;
        }
        maxcode[17] = 0x7FFFFFFF;
        for (unsigned look = 0; look < (1u << FastBits); ++look) {
            ac_fast[look] = AcFast{0, 0, 0};
            const unsigned e = fast[look];
            const unsigned l = e >> 8, s = e & 15, r = (e >> 4) & 15;
            if (dc || !e || s == 0 || l + s > FastBits) {
                continue;
            }
            const int v = int(look >> (FastBits - l - s)) & ((1 << s) - 1);
            ac_fast[look] = AcFast{int16_t(v < (1 << (s - 1)) ? v - (1 << s) + 1 : v), uint8_t(r), uint8_t(l + s)};
        }
        defined = true;
        return true;
    }
}

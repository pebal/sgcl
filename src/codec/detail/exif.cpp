//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/detail/exif.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/exif.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    size_t exif_orientation_at(const uint8_t* p, size_t n, bool& little) noexcept {
        if (n < 8) {
            return n;
        }
        if (p[0] == 'I' && p[1] == 'I') {
            little = true;
        } else if (p[0] == 'M' && p[1] == 'M') {
            little = false;
        } else {
            return n;
        }
        auto u16 = [&](size_t at) -> uint32_t {
            return little ? p[at] | p[at + 1] << 8 : p[at] << 8 | p[at + 1];
        };
        auto u32 = [&](size_t at) -> uint32_t {
            return little ? u16(at) | u16(at + 2) << 16 : u16(at) << 16 | u16(at + 2);
        };
        if (u16(2) != 42) {
            return n;
        }
        const size_t ifd = u32(4);
        if (ifd > n - 2) {
            return n;
        }
        const size_t count = u16(ifd);
        for (size_t i = 0; i < count; ++i) {
            const size_t e = ifd + 2 + 12 * i;
            // the entry whole inside the block: n - e, not e > n - 12,
            // which wraps for a block of 8 to 11 bytes and let a read past it
            if (e > n || n - e < 12) {
                return n;
            }
            if (u16(e) == 0x0112) {
                return u16(e + 2) == 3 && u32(e + 4) >= 1 ? e + 8 : n;
            }
        }
        return n;
    }

    bool set_exif_orientation(uint8_t* p, size_t n, unsigned v) noexcept {
        bool little = false;
        const size_t at = exif_orientation_at(p, n, little);
        if (at == n) {
            return false;
        }
        p[at + (little ? 0 : 1)] = uint8_t(v);
        p[at + (little ? 1 : 0)] = uint8_t(v >> 8);
        return true;
    }
}

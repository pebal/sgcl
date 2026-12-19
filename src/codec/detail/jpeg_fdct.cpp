//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_fdct.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/jpeg_fdct.h>

#include <bit>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::codec::detail {
    QuantSteps::QuantSteps(const uint16_t* table) noexcept {
        std::memcpy(q, table, sizeof q);
        for (int i = 0; i < 64; ++i) {
            const uint32_t qi = table[i];
            if (qi < 1 || qi > 255) {
                return;
            }
            const uint32_t step = 8 * qi;
            uint32_t s = uint32_t(std::bit_width(step)) - 1;
            uint32_t mi;
            if ((step & (step - 1)) == 0) {
                mi = 1u << 15;
                s -= 1;
            } else {
                mi = uint32_t(((uint64_t(1) << (16 + s)) + step - 1) / step);
            }
            half[i] = uint16_t(4 * qi);
            m[i] = uint16_t(mi);
            scale[i] = uint16_t(1u << (16 - s));
        }
        reciprocal = true;
    }
}

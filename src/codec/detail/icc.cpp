//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/icc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/icc.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    bool icc_fits(const void* p, size_t n, IccModel m) noexcept {
        if (n < 20) {
            return true;
        }
        const auto* b = static_cast<const uint8_t*>(p) + 16;
        const uint32_t space = uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3];
        auto sig = [](const char (&s)[5]) {
            return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]);
        };
        const uint32_t want = m == IccModel::gray ? sig("GRAY") : m == IccModel::rgb ? sig("RGB ") : sig("CMYK");
        if (space == want) {
            return true;
        }
        // the data color spaces of ICC.1 (Table 19): another of them is
        // another model
        static constexpr char Known[][5] = {"XYZ ", "Lab ", "Luv ", "YCbr", "Yxy ", "RGB ", "GRAY", "HSV ", "HLS ",
                                            "CMYK", "CMY ", "2CLR", "3CLR", "4CLR", "5CLR", "6CLR", "7CLR", "8CLR",
                                            "9CLR", "ACLR", "BCLR", "CCLR", "DCLR", "ECLR", "FCLR"};
        for (const auto& k : Known) {
            if (space == sig(k)) {
                return false;
            }
        }
        return true;
    }
}

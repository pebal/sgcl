//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/orient.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/simd.h>
#include <src/codec/detail/orient.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec::detail::orient {
#if (defined(SGCL_CODEC_NEON))
    void transpose8x8(uint8x8_t* r) noexcept {
        const uint8x8x2_t a0 = vtrn_u8(r[0], r[1]), a1 = vtrn_u8(r[2], r[3]), a2 = vtrn_u8(r[4], r[5]), a3 = vtrn_u8(r[6], r[7]);
        const uint16x4x2_t b0 = vtrn_u16(vreinterpret_u16_u8(a0.val[0]), vreinterpret_u16_u8(a1.val[0]));
        const uint16x4x2_t b1 = vtrn_u16(vreinterpret_u16_u8(a0.val[1]), vreinterpret_u16_u8(a1.val[1]));
        const uint16x4x2_t b2 = vtrn_u16(vreinterpret_u16_u8(a2.val[0]), vreinterpret_u16_u8(a3.val[0]));
        const uint16x4x2_t b3 = vtrn_u16(vreinterpret_u16_u8(a2.val[1]), vreinterpret_u16_u8(a3.val[1]));
        const uint32x2x2_t c0 = vtrn_u32(vreinterpret_u32_u16(b0.val[0]), vreinterpret_u32_u16(b2.val[0]));
        const uint32x2x2_t c1 = vtrn_u32(vreinterpret_u32_u16(b1.val[0]), vreinterpret_u32_u16(b3.val[0]));
        const uint32x2x2_t c2 = vtrn_u32(vreinterpret_u32_u16(b0.val[1]), vreinterpret_u32_u16(b2.val[1]));
        const uint32x2x2_t c3 = vtrn_u32(vreinterpret_u32_u16(b1.val[1]), vreinterpret_u32_u16(b3.val[1]));
        r[0] = vreinterpret_u8_u32(c0.val[0]);
        r[1] = vreinterpret_u8_u32(c1.val[0]);
        r[2] = vreinterpret_u8_u32(c2.val[0]);
        r[3] = vreinterpret_u8_u32(c3.val[0]);
        r[4] = vreinterpret_u8_u32(c0.val[1]);
        r[5] = vreinterpret_u8_u32(c1.val[1]);
        r[6] = vreinterpret_u8_u32(c2.val[1]);
        r[7] = vreinterpret_u8_u32(c3.val[1]);
    }
#endif

    void apply(const uint8_t* src, size_t w, size_t h, unsigned bytes, unsigned o, uint8_t* dst) noexcept {
        switch (bytes) {
            case 1: run<1>(src, w, h, o, dst); break;
            case 2: run<2>(src, w, h, o, dst); break;
            case 3: run<3>(src, w, h, o, dst); break;
            case 4: run<4>(src, w, h, o, dst); break;
            case 6: run<6>(src, w, h, o, dst); break;
            case 8: run<8>(src, w, h, o, dst); break;
            case 12: run<12>(src, w, h, o, dst); break;
            default: run<16>(src, w, h, o, dst); break;
        }
    }

    void apply_plain(const uint8_t* src, size_t w, size_t h, unsigned bytes, unsigned o, uint8_t* dst) noexcept {
        switch (bytes) {
            case 1: plain<1>(src, w, h, o, dst); break;
            case 2: plain<2>(src, w, h, o, dst); break;
            case 3: plain<3>(src, w, h, o, dst); break;
            case 4: plain<4>(src, w, h, o, dst); break;
            case 6: plain<6>(src, w, h, o, dst); break;
            case 8: plain<8>(src, w, h, o, dst); break;
            case 12: plain<12>(src, w, h, o, dst); break;
            default: plain<16>(src, w, h, o, dst); break;
        }
    }
}

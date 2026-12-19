//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jxl_apple.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <src/codec/detail/imageio_decode.h>
#include <src/codec/detail/jxl_apple.h>

#include <cstdint>

namespace sgcl::inline v1::codec::detail {
#if (defined(__APPLE__))
    bool jxl_gray_alpha_broken() noexcept {
        static const bool broken = [] {
            static constexpr uint8_t probe[] = {0xff, 0x0a, 0x00, 0x70, 0xb0, 0x28, 0x6e, 0x04, 0x08, 0x00, 0x10, 0x00, 0x30,
                                                0x00, 0x4b, 0x18, 0x8b, 0x15, 0xc2, 0x49, 0x55, 0x0e, 0x0a, 0x1e, 0xf2, 0x0a};
            static constexpr ImageioKind plain{"jxl", jxl_type, nullptr, "not a JPEG XL file to ImageIO"};
            auto im = imageio_decode_memory(probe, sizeof(probe), decode_options(), plain);
            if (!im || im->format() != pixel_format::gray_alpha8) {
                return true;
            }
            const auto row = im->row(0);
            return !(uint8_t(row[0]) == 10 && uint8_t(row[1]) == 200 && uint8_t(row[2]) == 250 && uint8_t(row[3]) == 50);
        }();
        return broken;
    }
#endif
}

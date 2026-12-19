//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The two enums of the pixels, which image.h and options.h both name: a
// public header of their own, since neither of the two includes the other
// (DESIGN 1036)
#pragma once

#include <cstdint>

namespace sgcl::inline v1::codec {
    // How the pixels of an image lie in its rows: the channels in the
    // order of the name, each a byte (…8), a 16-bit value in the byte
    // order of the machine (…16), an IEEE 754 binary16 (…_f16, its bits as
    // a uint16_t in the machine's order) or a float (…_f32), with no
    // padding between the pixels or at the end of a row. Alpha is straight
    // (not premultiplied), as PNG, GIF and WebP store it. cmyk8 is what an
    // Adobe CMYK or YCCK JPEG holds: the ink of each channel, 0 for none
    // and 255 for full. The integer formats hold sRGB-encoded values, the
    // float formats linear light, 1.0 the white of the integer ones and
    // more for what is brighter (transfer says how they meet).
    enum class pixel_format : uint8_t {
        gray8,
        gray_alpha8,
        rgb8,
        rgba8,
        gray16,
        gray_alpha16,
        rgb16,
        rgba16,
        cmyk8,
        rgb_f16,
        rgba_f16,
        rgb_f32,
        rgba_f32
    };

    // How the values of the integer formats relate to the light of the
    // float formats in a conversion between the two (image::convert)
    enum class transfer : uint8_t {
        srgb,     // integer channels sRGB-encoded (IEC 61966-2-1), float channels linear light: the curve between them
        linear    // integer channels linear as well: a plain scaling, v / 255 or v / 65535 and back
    };
}

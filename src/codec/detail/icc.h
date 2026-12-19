//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>

// Whether an image's ICC profile goes into a file with its pixels. A
// profile describes pixels of one color model, the data color space its
// header names (ICC.1, 7.2.6: bytes 16 to 19, 'RGB ', 'GRAY', 'CMYK', …);
// PNG allows only an RGB profile with color pixels and a gray one with
// gray pixels (PNG 3rd ed., 11.3.2.3), and a JPEG of YCbCr or a WebP with a
// CMYK profile is read through the wrong model. So an encoder writes the
// profile unless its header names a known color space other than the
// model of the pixels written (a CMYK image written as RGB, a gray one as
// a palette of RGB). The encoders never checked a profile: one too short
// to have a header, or whose bytes there name no color space the ICC
// lists, is written as it is, as before.
namespace sgcl::inline v1::codec::detail {
    // The model of the pixels a file holds
    enum class IccModel : uint8_t {
        gray,
        rgb,
        cmyk
    };

    // Whether a profile of n bytes at p goes with pixels of model m
    SGCL_API bool icc_fits(const void* p, size_t n, IccModel m) noexcept;
}

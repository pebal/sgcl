//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <src/codec/detail/png_encoder.h>
#include <sgcl/codec/image.h>

#include <cstddef>
#include <cstring>

namespace sgcl::inline v1::codec::detail {
    // The palette of an image for PNG's color type 3, of at most `colors`
    // entries (2..256): the image's own colors with their alpha, every one
    // kept, when it has no more of them (an icon, a chart, a screenshot:
    // lossless); otherwise the module's quantizer (GIF's: median cut and,
    // unless dither is false, Floyd–Steinberg), whose alpha has one bit, a
    // pixel of alpha below 128 transparent. 16-bit and float images are
    // taken through rgba8 first (image::convert's rules). The entries with
    // alpha below 255 come first, so that tRNS holds only them.
    SGCL_API PngPalette png_palette(const image& im, unsigned colors, bool dither);
}

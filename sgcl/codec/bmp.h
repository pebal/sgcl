//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/family.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>

namespace sgcl::inline v1::codec {
    // BMP, Windows' bitmap: every header from BITMAPCOREHEADER to V5, 1 to
    // 32 bits, RLE4 and RLE8, bit fields (detail::BmpDecoder says which
    // alpha is read). encode writes gray8 through a palette of grays, an
    // image with alpha as 32 bits with a V4 header, any other as 24 bits.
    class bmp {
    public:
        using families = sgcl::families<family::image_format>;

        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes: errc::invalid_argument for an image past BMP's
        // 32-bit sizes (a side past 2^31 − 1, a file past 4 GB)
        SGCL_API static expected<vector<byte>, error> encode(const image& im) noexcept;

        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out);
    };
}

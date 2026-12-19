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
    // Radiance RGBE (.hdr, .pic): high dynamic range as a shared exponent
    // per pixel, 8 bits of mantissa a channel, the light of the scene.
    // decode gives rgb_f32 (linear light; decode_options.want another,
    // through image::convert's rules), every orientation of the resolution
    // line and both forms of scanline, XYZE converted to RGB; encode writes
    // RGBE in the run-length form from any image (an integer one taken to
    // light through the sRGB curve, alpha left out).
    class hdr {
    public:
        using families = sgcl::families<family::image_format>;

        // The file in memory, read in place
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The file from a stream, read as it comes
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes: every image encodes
        SGCL_API static expected<vector<byte>, error> encode(const image& im) noexcept;

        // The file into a stream: errc::io when the stream fails, at the
        // offset of the bytes written before
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out);
    };
}

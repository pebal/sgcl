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
    // HEIF: HEIC photos (HEVC) and, where the system reads them, AVIF
    // (AV1, the same container), through the system's codec: ImageIO on
    // macOS. The module has no HEVC or AV1 decoder of its own; elsewhere
    // every call is errc::unsupported. The first image of the file.
    //
    // Decoding: gray or RGB as the file has it (another color model comes
    // in sRGB), alpha straight, 16 bits a channel when the file has more
    // than 8 (10-bit HDR among them, its profile in icc(), no tone
    // mapping). A file whose alpha ImageIO gives premultiplied is
    // unpremultiplied, which loses what premultiplying lost. orientation()
    // is ImageIO's reading of the file's rotation and mirror; exif() is
    // empty (ImageIO gives the tags, not the block). A stream is read to
    // its end before ImageIO sees it. A file with an HEVC slice whose entry
    // points lie past its data, on which VideoToolbox waits for ever, is
    // errc::corrupt before ImageIO sees it.
    //
    // Encoding: HEIC at a quality of 1 to 100 (85 by default), the image's
    // ICC profile and orientation with it; 16-bit images as the system's
    // encoder writes them (10 bits); CMYK through RGB, 16-bit gray with
    // alpha through RGBA (the system writes neither). errc::unsupported
    // when the system has no HEVC encoder (some virtual machines).
    class heif {
    public:
        using families = sgcl::families<family::image_format>;

        // What an encoding takes: the quality, 1 to 100; one outside is
        // errc::invalid_argument at encode
        struct options {
            int quality = 85;
        };

        // The image, the file in memory read in place; o's limits checked
        // against the size the file gives before anything is decoded, its
        // pixel format, metadata and max_size (the thumbnail the file holds)
        // as for every format
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The image from a stream, read to its end first (at most 8 bytes a
        // pixel of o.limits.max_pixels and 64 MB, errc::too_large past it)
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes. (The overloads without options stand for a
        // default argument, which a nested struct with member initializers
        // cannot be inside its class.)
        SGCL_API static expected<vector<byte>, error> encode(const image& im) noexcept;

        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o) noexcept;

        // The file into a stream: errc::io when the stream fails, at the
        // offset of the bytes written before
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out);

        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o);
    };
}

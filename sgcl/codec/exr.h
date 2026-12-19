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
#include <sgcl/compress/level.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        // exr::compression and exr::options, outside the class (a nested
        // struct with member initializers cannot be a default argument
        // inside its class). The values are the file's own numbers.
        enum class ExrCompression : uint8_t {
            none,    // the samples as they are
            rle,     // runs of bytes, after the predictor
            zips,    // zlib, a line at a time
            zip,     // zlib, 16 lines at a time: OpenEXR's default
            piz,     // a wavelet and a Huffman code, 32 lines: the best of the lossless for grainy pictures
            pxr24,   // lossy for FLOAT (24 bits kept), lossless for HALF and UINT; zlib, 16 lines
            b44,     // lossy for HALF: a 4 × 4 block in 14 bytes; 32 lines
            b44a,    // B44 with a flat block in 3 bytes
            dwaa,    // lossy: a DCT of the color, 32 lines; alpha lossless
            dwab     // the same, 256 lines
        };

        inline constexpr compress::level ExrZipLevel{4};

        struct ExrOptions {
            ExrCompression compression = ExrCompression::zip;
            bool tiled = false;          // tiles of tile_size × tile_size, one level, rather than scanlines
            uint32_t tile_size = 64;
            float dwa_level = 45.0f;     // DWAA and DWAB's loss: OpenEXR's dwaCompressionLevel, 0 or more
        };
    }

    // OpenEXR, the format of ILM's renderers and of VFX: high dynamic range
    // in half floats or floats, linear light, scanlines or tiles in blocks
    // each compressed on its own. decode reads the first image part of a
    // file, its data window (the display window not applied), level 0 of a
    // mipmapped or ripmapped one, the channels R, G, B and A (or a layer's,
    // or Y as gray) as rgb_f16/rgba_f16 when all are HALF and as
    // rgb_f32/rgba_f32 otherwise (decode_options.want another, through
    // image::convert's rules); the compressions NONE, RLE, ZIPS, ZIP, PIZ,
    // PXR24, B44, B44A, DWAA and DWAB (version 2, OpenEXR 2.2 on). encode
    // writes one part, ZIP unless told, HALF for a half or an integer image
    // (its light by the sRGB curve) and FLOAT for a float one.
    class exr {
    public:
        using families = sgcl::families<family::image_format>;

        using compression = detail::ExrCompression;
        using options = detail::ExrOptions;

        // The file in memory, read in place
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The file from a stream, read to its end first (the offset table
        // points anywhere in it)
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes: errc::invalid_argument for options outside
        // their ranges or a side past 2^31 - 1
        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept;

        // The file into a stream, in one write: errc::io when it fails
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {});
    };
}

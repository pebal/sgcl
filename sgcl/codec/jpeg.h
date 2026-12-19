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

#include <cstdint>

namespace sgcl::inline v1::codec {
    namespace detail {
        struct JpegEncodeSettings;   // src/codec/detail/jpeg_encoder.h (the library's)
    }

    // JPEG: the DCT modes with Huffman coding of 8-bit samples (baseline,
    // extended and progressive, successive approximation included), every
    // sampling factor, restart intervals, gray, YCbCr, RGB, CMYK and YCCK;
    // the pixels those of libjpeg-turbo's `djpeg -dct int` bit for bit (its
    // integer IDCT, its "fancy" upsampling, its YCbCr conversion). EXIF
    // (orientation() from it; the image is not turned) and the ICC profile
    // kept as bytes. The image comes gray8, rgb8 or cmyk8 unless
    // decode_options.want asks for another. Arithmetic coding, 12-bit
    // samples, lossless and hierarchical files: unsupported.
    //
    // Encoding: baseline JPEG, byte for byte what libjpeg-turbo's cjpeg
    // writes with `-dct int -baseline` and the same quality, sampling and
    // -optimize, or progressive (options.progressive, cjpeg's -progressive): the tables of Annex K scaled by the IJG's quality, its
    // integer FDCT, JFIF; the image's EXIF and ICC profile as APP1 and
    // APP2. A gray image (gray8, gray16, gray with alpha) becomes a gray
    // JPEG, any other YCbCr (alpha dropped, 16 bits to 8, CMYK through
    // RGB).
    class jpeg {
    public:
        using families = sgcl::families<family::image_format>;

        // The resolution of the chrominance: whole (4:4:4), half across
        // (4:2:2), half both ways (4:2:0)
        enum class subsampling : uint8_t {
            s444,
            s422,
            s420
        };

        struct options {
            int quality = 85;                                            // 1..100, the IJG's scale
            jpeg::subsampling subsampling = jpeg::subsampling::s420;
            bool optimize = false;                                       // Huffman tables made for the image: smaller, two passes
            bool progressive = false;                                    // SOF2, libjpeg's scans, tables made for each scan (optimize implied)
        };

        // The file in memory, read in place. With decode_options.max_size,
        // the thumbnail of its EXIF when that is no smaller and of the
        // image's shape (the image's metadata with it), else the image
        // scaled by 1/2, 1/4 or 1/8 in its IDCT
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The file from a stream, read as it comes: memory is the image and
        // three rows of MCUs (a file of one scan per component: the
        // components whole), not the file
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // The file as bytes: errc::invalid_argument for a side past 65 535
        // pixels, which SOF cannot hold (any other image encodes); a
        // quality outside 1..100 or a subsampling outside the list is a
        // thrown invalid_argument (a contract).
        // (The overloads without options stand for a default argument,
        // which a nested struct with member initializers cannot be inside
        // its class.)
        SGCL_API static expected<vector<byte>, error> encode(const image& im) noexcept;

        SGCL_API static expected<vector<byte>, error> encode(const image& im, const options& o);

        // The file into a stream: errc::invalid_argument for a side past
        // 65 535 pixels, nothing written; errc::io when the stream fails, at
        // the offset of the bytes written before
        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out);

        SGCL_API static expected<void, error> encode(const image& im, const io::writer& out, const options& o);

    private:
        SGCL_API static optional<image> _thumbnail(span<const byte> data, const decode_options& o) noexcept;

        SGCL_API static expected<vector<byte>, error> _encode(const image& im, const detail::JpegEncodeSettings& s) noexcept;

        SGCL_API static detail::JpegEncodeSettings _settings(const options& o);
    };
}

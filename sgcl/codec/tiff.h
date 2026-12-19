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
        // tiff::compression and tiff::options, outside the class (a nested
        // struct with member initializers cannot be a default argument
        // inside its class)
        enum class TiffCompression : uint8_t {
            none,
            lzw,       // with the horizontal predictor
            deflate    // zlib's, with the horizontal predictor
        };

        struct TiffOptions {
            TiffCompression compression = TiffCompression::lzw;
        };
    }

    // TIFF: baseline and the common extensions read (detail::TiffReader
    // says which), every page through decode_all; written uncompressed,
    // with LZW (the default) or Deflate, one page or several. A stream is
    // read to its end first (TIFF's directories point anywhere in the
    // file); a file is made in memory and written at once.
    class tiff {
    public:
        using families = sgcl::families<family::image_format>;

        using compression = detail::TiffCompression;
        using options = detail::TiffOptions;

        // The first page
        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // Every page, in the file's order
        SGCL_API static expected<vector<image>, error> decode_all(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<vector<image>, error> decode_all(const io::reader& in, const decode_options& o = {});

        // One page, or several, as bytes: errc::invalid_argument for no
        // page, a compression outside the list or a file past 4 GB
        static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept {
            return encode(span<const image>(&im, 1), o);
        }

        SGCL_API static expected<vector<byte>, error> encode(span<const image> pages, const options& o = {}) noexcept;

        static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {}) {
            return encode(span<const image>(&im, 1), out, o);
        }

        SGCL_API static expected<void, error> encode(span<const image> pages, const io::writer& out, const options& o = {});

    private:
        // A stream to its end: at most 8 bytes a pixel of limits.max_pixels
        // and 64 MB more, errc::too_large past it
        SGCL_API static expected<void, error> _read_all(const io::reader& in, const decode_options& o, vector<byte>& all);
    };
}

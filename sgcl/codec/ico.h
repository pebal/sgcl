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
        // ico::options, outside the class (a nested struct with member
        // initializers cannot be a default argument inside its class)
        struct IcoOptions {
            bool cursor = false;       // CUR rather than ICO: each entry with the hotspot below
            uint16_t hotspot_x = 0;    // the cursor's hot pixel, from the left
            uint16_t hotspot_y = 0;    // and from the top
        };
    }

    // ICO and CUR, Windows' icons and cursors: a directory of entries, each
    // a PNG or a BMP with an AND mask. decode gives the largest entry (the
    // most pixels, then the most bits), decode_all every entry in the
    // directory's order; a stream is read to its end first (the entries lie
    // where the directory says). encode writes one image or several, PNG
    // inside for a side of 256, a 32-bit BMP and its mask below.
    class ico {
    public:
        using families = sgcl::families<family::image_format>;

        using options = detail::IcoOptions;

        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});

        // Every entry, in the directory's order
        SGCL_API static expected<vector<image>, error> decode_all(span<const byte> data, const decode_options& o = {}) noexcept;

        SGCL_API static expected<vector<image>, error> decode_all(const io::reader& in, const decode_options& o = {});

        // The file of one image, or of several (one entry each), as bytes:
        // errc::invalid_argument for a side past 256 or no image
        static expected<vector<byte>, error> encode(const image& im, const options& o = {}) noexcept {
            return encode(span<const image>(&im, 1), o);
        }

        SGCL_API static expected<vector<byte>, error> encode(span<const image> images, const options& o = {}) noexcept;

        static expected<void, error> encode(const image& im, const io::writer& out, const options& o = {}) {
            return encode(span<const image>(&im, 1), out, o);
        }

        SGCL_API static expected<void, error> encode(span<const image> images, const io::writer& out, const options& o = {});

    private:
        // A stream to its end: at most 4 bytes a pixel of limits.max_pixels
        // (and 64 KB), errc::too_large past it
        SGCL_API static expected<void, error> _read_all(const io::reader& in, const decode_options& o, vector<byte>& all);
    };
}

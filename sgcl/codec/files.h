//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/level.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

// Images on files (DESIGN 325): codec::load reads a file of any of the
// module's formats, told by its signature; image::save and codec::save
// write one in the format its path's extension names
namespace sgcl::inline v1::codec {
    // What save writes: each field is for the formats it names, the others
    // leave it alone. img.save("photo.jpg", {.quality = 90})
    struct save_options {
        compress::level level = detail::PngLevel;                    // PNG: 0 stores, 1 fastest, 9 smallest; 7 the default
        int quality = 85;                                            // JPEG, HEIC and WebP: 1..100 (WebP's lossless effort too)
        jpeg::subsampling subsampling = jpeg::subsampling::s420;     // JPEG
        bool lossless = false;                                       // WebP: VP8L, every pixel as it is
    };

    // The image of the file at path, in any of the module's formats, told
    // by its first bytes as decode tells them: errc::io with io's error
    // inside when the file does not read, the decoder's error else
    SGCL_API expected<image, error> load(string_view path, const decode_options& o = {});

    // The same, run on the blocking pool for a task
    SGCL_API async::task<expected<image, error>> async_load(const string& path, const decode_options& o = {}) noexcept;

    // The image into the file at path, in the format its extension names
    // (.png, .jpg or .jpeg, .gif, .webp, .bmp, .tif or .tiff, .ico, .cur,
    // .qoi, .pbm, .pgm, .ppm, .pam, .pnm, .pfm, .hdr or .pic, .exr, and .heic or .heif where the
    // system writes HEIC): errc::unsupported for .avif (read, not written)
    // and any other extension. Written as a temporary file beside path,
    // made new under a name of its own (never a file or a link there
    // already), and renamed over path when whole: a failure leaves no
    // temporary and path as it was, and a symbolic link at path is replaced,
    // not written through
    SGCL_API expected<void, error> save(const image& im, string_view path, const save_options& o = {});

    SGCL_API async::task<expected<void, error>> async_save(const image& im, const string& path, const save_options& o = {}) noexcept;

    // image's own (declared in image.h)
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::save_options) == 12);
    static_assert(alignof(sgcl::codec::save_options) == 4);
}
#endif
// ABI layout end

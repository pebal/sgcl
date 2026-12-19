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

namespace sgcl::inline v1::codec {
    // JPEG XL (ISO/IEC 18181), decoded through the system's codec as HEIF
    // is: ImageIO on macOS (14 and later), errc::unsupported elsewhere. The
    // module has no decoder of its own and writes none. The first frame of
    // the file, in its native format (gray or RGB, alpha when it has any,
    // 16 bits when its samples have more than 8);
    // the orientation of its header and its color profile come with it.
    // decode takes decode_options as every format does: its limits checked
    // against the size the file gives before anything is decoded.
    class jxl {
    public:
        using families = sgcl::families<family::image_format>;

        SGCL_API static expected<image, error> decode(span<const byte> data, const decode_options& o = {}) noexcept;

        // The stream read to its end (at most 8 bytes a pixel of
        // o.limits.max_pixels and 64 MB, errc::too_large past it), then
        // decoded as bytes are
        SGCL_API static expected<image, error> decode(const io::reader& in, const decode_options& o = {});
    };
}

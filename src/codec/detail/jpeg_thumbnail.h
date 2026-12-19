//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

// A JPEG's head as far as its first scan, without decoding: the frame's
// sides, the EXIF block (APP1) and the ICC profile (APP2's chunks, whole
// only when every one came), and the thumbnail of EXIF's IFD1 (CIPA DC-008:
// JPEGInterchangeFormat and its length, a JPEG of its own inside the block).
namespace sgcl::inline v1::codec::detail {
    struct JpegHead {
        uint32_t width = 0, height = 0;
        const uint8_t* exif = nullptr;   // the TIFF structure, from its byte-order mark
        size_t exif_size = 0;
        std::vector<uint8_t> icc;
        const uint8_t* thumbnail = nullptr;
        size_t thumbnail_size = 0;
    };

    // The thumbnail of an EXIF block: IFD1's offset and length, within the block
    SGCL_API bool exif_thumbnail(const uint8_t* t, size_t n, size_t& at, size_t& len) noexcept;

    SGCL_API bool jpeg_head(const uint8_t* p, size_t n, JpegHead& h);
}

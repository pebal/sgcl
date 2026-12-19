//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>

#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::codec {
    // The file formats the module reads
    enum class format : uint8_t {
        png,
        jpeg,
        gif,
        webp,
        heif,   // HEIC and HEIF: read and written through the system's codec (heif.h)
        avif,   // AVIF: read through the system's codec, as HEIF (heif.h)
        bmp,
        tiff,
        ico,    // ICO and CUR
        qoi,
        pnm,    // PBM, PGM, PPM, PAM and PFM
        jxl,    // JPEG XL: read through the system's codec, as HEIF (jxl.h)
        hdr,    // Radiance RGBE
        exr     // OpenEXR
    };

    namespace detail {
        // The bytes sniff may need: 12 for most formats, the ftyp box of
        // HEIF and AVIF when their brand is among the compatible ones
        inline constexpr size_t SniffBytes = 64;

        // 1 for a brand of HEIF with HEVC, 2 for one of AVIF, 0 otherwise
        SGCL_API int isobmff_brand(const unsigned char* b) noexcept;
    }

    // The format of a file by its signature, from its first bytes (12 are
    // enough for each but a HEIF or AVIF file whose major brand is a
    // general one: its ftyp box, up to 64); nullopt for anything else, or
    // for too few bytes to tell. Says what the file claims to be: a file
    // with a PNG signature and a broken body is png here, and an error of
    // decode.
    //   PNG   89 50 4E 47 0D 0A 1A 0A
    //   JPEG  FF D8 FF (SOI and the first byte of the next marker)
    //   GIF   "GIF87a" or "GIF89a"
    //   WebP  "RIFF", 4 bytes of size, "WEBP"
    //   HEIF  an ftyp box first whose major brand is heic, heix, hevc, hevx,
    //         heim, heis, hevm or hevs, or, under any other major brand
    //         (mif1, msf1, miaf, isom...), whose first compatible brand of
    //         HEIF or AVIF is one
    //   AVIF  the same with the brand avif or avis
    //   BMP   "BM", then at byte 14 a DIB header's size (12, 40, 52, 56,
    //         64, 108 or 124): 18 bytes
    //   TIFF  "II" 42 0 or "MM" 0 42
    //   ICO   0 0 1 0 (CUR: 0 0 2 0), a count not zero, the first entry's
    //         reserved byte 0: 10 bytes
    //   QOI   "qoif"
    //   PNM   'P', a digit 1 to 7 or 'F' or 'f' (PFM), whitespace
    //   HDR   "#?RADIANCE" or "#?RGBE" (Radiance), a line feed
    //   EXR   76 2F 31 01
    //   JXL   FF 0A (a bare codestream), or the container's signature box
    //         00 00 00 0C 'JXL ' 0D 0A 87 0A
    SGCL_API optional<format> sniff(span<const byte> head) noexcept;
}

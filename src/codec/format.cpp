//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/format.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/format.h>
#include <sgcl/core/aliases.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::codec {
    namespace detail {
        int isobmff_brand(const unsigned char* b) noexcept {
            for (const char* heif : {"heic", "heix", "hevc", "hevx", "heim", "heis", "hevm", "hevs"}) {
                if (std::memcmp(b, heif, 4) == 0) {
                    return 1;
                }
            }
            if (std::memcmp(b, "avif", 4) == 0 || std::memcmp(b, "avis", 4) == 0) {
                return 2;
            }
            return 0;
        }
    }

    optional<format> sniff(span<const byte> head) noexcept {
        const auto* p = reinterpret_cast<const unsigned char*>(head.data());
        const size_t n = head.size();
        if (n >= 8 && std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) == 0) {
            return format::png;
        }
        if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8 && p[2] == 0xFF) {
            return format::jpeg;
        }
        if (n >= 6 && (std::memcmp(p, "GIF87a", 6) == 0 || std::memcmp(p, "GIF89a", 6) == 0)) {
            return format::gif;
        }
        if (n >= 12 && std::memcmp(p, "RIFF", 4) == 0 && std::memcmp(p + 8, "WEBP", 4) == 0) {
            return format::webp;
        }
        if (n >= 18 && p[0] == 'B' && p[1] == 'M') {
            const uint32_t dib = uint32_t(p[14]) | uint32_t(p[15]) << 8 | uint32_t(p[16]) << 16 | uint32_t(p[17]) << 24;
            if (dib == 12 || dib == 40 || dib == 52 || dib == 56 || dib == 64 || dib == 108 || dib == 124) {
                return format::bmp;
            }
        }
        if (n >= 4 && (std::memcmp(p, "II\x2a\0", 4) == 0 || std::memcmp(p, "MM\0\x2a", 4) == 0)) {
            return format::tiff;
        }
        if (n >= 10 && p[0] == 0 && p[1] == 0 && (p[2] == 1 || p[2] == 2) && p[3] == 0 && (p[4] | p[5]) != 0 && p[9] == 0) {
            return format::ico;
        }
        if (n >= 4 && std::memcmp(p, "qoif", 4) == 0) {
            return format::qoi;
        }
        if (n >= 4 && std::memcmp(p, "\x76\x2f\x31\x01", 4) == 0) {
            return format::exr;
        }
        if ((n >= 11 && std::memcmp(p, "#?RADIANCE\n", 11) == 0) || (n >= 7 && std::memcmp(p, "#?RGBE\n", 7) == 0)) {
            return format::hdr;
        }
        if (n >= 2 && p[0] == 0xFF && p[1] == 0x0A) {
            return format::jxl;
        }
        if (n >= 12 && std::memcmp(p, "\0\0\0\x0cJXL \r\n\x87\n", 12) == 0) {
            return format::jxl;
        }
        if (n >= 3 && p[0] == 'P' && ((p[1] >= '1' && p[1] <= '7') || p[1] == 'F' || p[1] == 'f') &&
            (p[2] == ' ' || p[2] == '\t' || p[2] == '\n' || p[2] == '\r' || p[2] == '\v' || p[2] == '\f')) {
            return format::pnm;
        }
        if (n >= 12 && std::memcmp(p + 4, "ftyp", 4) == 0) {
            if (int k = detail::isobmff_brand(p + 8)) {
                return k == 1 ? format::heif : format::avif;
            }
            // the compatible brands, after the minor version, within the
            // box and the bytes given
            // (within the first SniffBytes, as a stream's head holds them: a
            // file sniffs the same from memory and from a stream)
            const size_t box = size_t(p[0]) << 24 | size_t(p[1]) << 16 | size_t(p[2]) << 8 | size_t(p[3]);
            const size_t end = std::min({box, n, detail::SniffBytes});
            for (size_t at = 16; at + 4 <= end; at += 4) {
                if (int k = detail::isobmff_brand(p + at)) {
                    return k == 1 ? format::heif : format::avif;
                }
            }
        }
        return nullopt;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/jpeg_thumbnail.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/codec/detail/jpeg_thumbnail.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    bool exif_thumbnail(const uint8_t* t, size_t n, size_t& at, size_t& len) noexcept {
        if (n < 8) {
            return false;
        }
        const bool little = t[0] == 'I' && t[1] == 'I';
        if (!little && !(t[0] == 'M' && t[1] == 'M')) {
            return false;
        }
        auto u16 = [&](size_t o) { return little ? uint32_t(t[o] | t[o + 1] << 8) : uint32_t(t[o] << 8 | t[o + 1]); };
        auto u32 = [&](size_t o) {
            return little ? uint32_t(t[o]) | uint32_t(t[o + 1]) << 8 | uint32_t(t[o + 2]) << 16 | uint32_t(t[o + 3]) << 24
                          : uint32_t(t[o]) << 24 | uint32_t(t[o + 1]) << 16 | uint32_t(t[o + 2]) << 8 | t[o + 3];
        };
        if (u16(2) != 42) {
            return false;
        }
        size_t ifd0 = u32(4);
        if (ifd0 + 2 > n) {
            return false;
        }
        const size_t count0 = u16(ifd0);
        const size_t next_at = ifd0 + 2 + 12 * count0;
        if (next_at + 4 > n) {
            return false;
        }
        const size_t ifd1 = u32(next_at);
        if (ifd1 == 0 || ifd1 + 2 > n) {
            return false;
        }
        const size_t count1 = u16(ifd1);
        if (ifd1 + 2 + 12 * count1 > n) {
            return false;
        }
        size_t offset = 0, length = 0;
        for (size_t i = 0; i < count1; ++i) {
            const size_t e = ifd1 + 2 + 12 * i;
            const uint32_t tag = u16(e), type = u16(e + 2);
            const uint32_t v = type == 3 ? u16(e + 8) : u32(e + 8);
            if (tag == 0x0201) {
                offset = v;
            } else if (tag == 0x0202) {
                length = v;
            }
        }
        if (offset == 0 || length < 4 || offset > n || length > n - offset) {
            return false;
        }
        at = offset;
        len = length;
        return true;
    }

    bool jpeg_head(const uint8_t* p, size_t n, JpegHead& h) {
        if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) {
            return false;
        }
        size_t at = 2;
        std::vector<std::vector<uint8_t>> chunks;
        unsigned icc_count = 0;
        bool icc_broken = false;
        while (at + 4 <= n) {
            if (p[at] != 0xFF) {
                return false;
            }
            const uint8_t code = p[at + 1];
            if (code == 0xFF) {
                ++at;   // a fill byte
                continue;
            }
            if (code == 0xD8 || code == 0xD9 || code == 0xDA || code == 0x01 || (code >= 0xD0 && code <= 0xD7)) {
                break;
            }
            const size_t len = size_t(p[at + 2]) << 8 | p[at + 3];
            if (len < 2 || at + 2 + len > n) {
                return false;
            }
            const uint8_t* body = p + at + 4;
            const size_t blen = len - 2;
            if (code == 0xE1 && blen >= 6 && std::memcmp(body, "Exif\0\0", 6) == 0 && !h.exif) {
                h.exif = body + 6;
                h.exif_size = blen - 6;
            } else if (code == 0xE2 && blen >= 14 && std::memcmp(body, "ICC_PROFILE\0", 12) == 0) {
                const unsigned seq = body[12], total = body[13];
                if (seq == 0 || total == 0 || seq > total || (icc_count && total != icc_count)) {
                    icc_broken = true;
                } else {
                    icc_count = total;
                    chunks.resize(total);
                    chunks[seq - 1].assign(body + 14, body + blen);
                }
            } else if ((code >= 0xC0 && code <= 0xCF) && code != 0xC4 && code != 0xC8 && code != 0xCC && blen >= 6) {
                h.height = uint32_t(body[1]) << 8 | body[2];
                h.width = uint32_t(body[3]) << 8 | body[4];
            }
            at += 2 + len;
        }
        if (icc_count && !icc_broken) {
            bool whole = true;
            for (const auto& c : chunks) {
                whole = whole && !c.empty();
            }
            if (whole) {
                for (const auto& c : chunks) {
                    h.icc.insert(h.icc.end(), c.begin(), c.end());
                }
            }
        }
        size_t t_at, t_len;
        if (h.exif && exif_thumbnail(h.exif, h.exif_size, t_at, t_len)) {
            h.thumbnail = h.exif + t_at;
            h.thumbnail_size = t_len;
        }
        return h.width && h.height;
    }
}

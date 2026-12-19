//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/png_palette.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/png_encoder.h>
#include <src/codec/detail/png_palette.h>
#include <src/codec/detail/quantize.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    PngPalette png_palette(const image& im, unsigned colors, bool dither) {
        const auto& s = ImageAccess::state(im);
        const uint32_t w = s.width, h = s.height;
        const size_t n = size_t(w) * h;
        PngPalette out;
        out.index.resize(n);
        // the pixels as words r | g << 8 | b << 16 | a << 24
        std::vector<uint32_t> px(n);
        {
            const ConvertRow to_rgba = s.format == pixel_format::rgba8 ? nullptr : converter(s.format, pixel_format::rgba8);
            std::unique_ptr<uint8_t[]> row(new uint8_t[size_t(w) * 4]);
            const uint8_t* pixels = reinterpret_cast<const uint8_t*>(s.pixels.data());
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* src = pixels + size_t(y) * s.stride;
                if (to_rgba) {
                    to_rgba(reinterpret_cast<const std::byte*>(src), reinterpret_cast<std::byte*>(row.get()), w);
                    src = row.get();
                }
                uint32_t* d = px.data() + size_t(y) * w;
                for (uint32_t x = 0; x < w; ++x) {
                    d[x] = uint32_t(src[4 * x]) | uint32_t(src[4 * x + 1]) << 8 | uint32_t(src[4 * x + 2]) << 16 | uint32_t(src[4 * x + 3]) << 24;
                }
            }
        }
        // the exact colors: an open-addressed table of 1024, a quarter full at most
        std::vector<uint32_t> found;
        {
            constexpr uint32_t Slots = 1024;
            uint32_t key[Slots];
            int16_t slot_index[Slots];
            std::fill(slot_index, slot_index + Slots, int16_t(-1));
            bool fits = true;
            for (size_t i = 0; i < n && fits; ++i) {
                const uint32_t v = px[i];
                uint32_t hsh = (v * 0x9E3779B1u) >> 22;
                for (;;) {
                    if (slot_index[hsh] < 0) {
                        if (found.size() == colors) {
                            fits = false;
                            break;
                        }
                        slot_index[hsh] = int16_t(found.size());
                        key[hsh] = v;
                        found.push_back(v);
                        out.index[i] = uint8_t(found.size() - 1);
                        break;
                    }
                    if (key[hsh] == v) {
                        out.index[i] = uint8_t(slot_index[hsh]);
                        break;
                    }
                    hsh = (hsh + 1) & (Slots - 1);
                }
            }
            if (!fits) {
                found.clear();
            }
        }
        std::vector<uint32_t> entries;
        if (!found.empty()) {
            entries = found;
        } else {
            std::vector<uint32_t> shown_px(n);
            for (size_t i = 0; i < n; ++i) {
                const uint32_t v = px[i];
                shown_px[i] = shown(uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24));
            }
            Quantizer q(colors, dither);
            auto rows = [&](uint32_t y) { return shown_px.data() + size_t(y) * w; };
            q.build(rows, w, h);
            for (uint32_t y = 0; y < h; ++y) {
                uint8_t* d = out.index.data() + size_t(y) * w;
                if (q.exact()) {
                    sgcl::detail::copy_bytes(d, q.stored(y), w);
                } else {
                    q.map_row(rows(y), d);
                }
            }
            const Palette& p = q.palette();
            for (unsigned k = 0; k < p.size; ++k) {
                entries.push_back(uint32_t(p.rgb[k][0]) | uint32_t(p.rgb[k][1]) << 8 | uint32_t(p.rgb[k][2]) << 16 | 0xFF000000u);
            }
            if (p.transparent) {
                entries.push_back(0);   // the transparent entry, index p.size
            }
        }
        // the translucent entries first, each keeping its order among its kind
        std::vector<uint8_t> order(entries.size()), place(entries.size());
        size_t k = 0;
        for (size_t i = 0; i < entries.size(); ++i) {
            if ((entries[i] >> 24) != 255) {
                order[k++] = uint8_t(i);
            }
        }
        out.translucent = unsigned(k);
        for (size_t i = 0; i < entries.size(); ++i) {
            if ((entries[i] >> 24) == 255) {
                order[k++] = uint8_t(i);
            }
        }
        out.rgba.resize(entries.size() * 4);
        for (size_t j = 0; j < entries.size(); ++j) {
            place[order[j]] = uint8_t(j);
            const uint32_t v = entries[order[j]];
            out.rgba[4 * j] = uint8_t(v);
            out.rgba[4 * j + 1] = uint8_t(v >> 8);
            out.rgba[4 * j + 2] = uint8_t(v >> 16);
            out.rgba[4 * j + 3] = uint8_t(v >> 24);
        }
        for (uint8_t& i : out.index) {
            i = place[i];
        }
        if (out.rgba.empty()) {
            out.rgba = {0, 0, 0, 255};   // no pixel can leave it so, but PLTE needs an entry
        }
        return out;
    }
}

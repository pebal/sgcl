//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/webp_container.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/input.h>
#include <src/codec/detail/vp8l_simd.h>
#include <src/codec/detail/webp_container.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    void WebpCanvas::draw(const WebpFrame& f, const uint32_t* src) noexcept {
        if (_pixels.empty()) {
            _pixels.assign(size_t(_width) * _height, 0);
            note_output(_pixels.size() * 4);   // the canvas, for the fuzzing's memory mode (input.h)
        }
        if (_has_prev && _prev.dispose) {
            for (uint32_t y = 0; y < _prev.height; ++y) {
                std::fill_n(_pixels.data() + size_t(_prev.y + y) * _width + _prev.x, _prev.width, 0u);
            }
        }
        for (uint32_t y = 0; y < f.height; ++y) {
            uint32_t* dst = _pixels.data() + size_t(f.y + y) * _width + f.x;
            const uint32_t* row = src + size_t(y) * f.width;
            if (!f.blend) {
                sgcl::detail::copy_bytes(dst, row, size_t(f.width) * 4);
            } else {
                for (uint32_t x = 0; x < f.width; ++x) {
                    dst[x] = blend(row[x], dst[x]);
                }
            }
        }
        _prev = f;
        _has_prev = true;
    }

    uint32_t WebpCanvas::blend(uint32_t src, uint32_t dst) noexcept {
        const uint32_t sa = src >> 24;
        if (sa == 255) {
            return src;
        }
        const uint32_t da = dst >> 24;
        if (sa == 0) {
            return da ? dst : 0;
        }
        const uint32_t weight = da * (255 - sa);       // dA(255 − sA): dst's share, × 255
        const uint32_t total = sa * 255 + weight;      // A × 255
        if (total == 0) {
            return 0;
        }
        const uint32_t a = (total + 127) / 255;
        uint32_t out = a << 24;
        for (unsigned s = 0; s < 24; s += 8) {
            const uint32_t sc = (src >> s) & 0xff, dc = (dst >> s) & 0xff;
            const uint32_t num = sc * sa * 255 + dc * weight;
            out |= ((num + total / 2) / total) << s;
        }
        return out;
    }

    image webp_image(const uint32_t* argb, uint32_t width, uint32_t height, pixel_format out) noexcept {
        image im(width, height, out);
        auto& s = ImageAccess::state(im);
        auto* dst = reinterpret_cast<uint8_t*>(s.pixels.data());
        if (out == pixel_format::rgba8) {
            vp8l::argb_to_rgba(argb, dst, size_t(width) * height);
        } else if (out == pixel_format::rgb8) {
            vp8l::argb_to_rgb(argb, dst, size_t(width) * height);
        } else {
            std::vector<uint8_t> row(size_t(width) * 4);
            const auto run = converter(pixel_format::rgba8, out);
            for (uint32_t y = 0; y < height; ++y) {
                vp8l::argb_to_rgba(argb + size_t(y) * width, row.data(), width);
                run(reinterpret_cast<const std::byte*>(row.data()), reinterpret_cast<std::byte*>(dst + y * s.stride), width);
            }
        }
        return im;
    }
}

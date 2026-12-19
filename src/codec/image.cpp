//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/image.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <src/codec/detail/orient.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::codec {
    image image::convert(pixel_format f, transfer t) const {
        if (!detail::valid(f)) {
            throw invalid_argument("sgcl::codec::image::convert: pixel format outside the list");
        }
        if (t != transfer::srgb && t != transfer::linear) {
            throw invalid_argument("sgcl::codec::image::convert: transfer outside the list");
        }
        image out(_s->width, _s->height, f);
        const auto run = detail::converter(_s->format, f, t);
        const std::byte* src = _s->pixels.data();
        std::byte* dst = out._s->pixels.data();
        for (uint32_t y = 0; y < _s->height; ++y) {
            run(src + size_t(y) * _s->stride, dst + size_t(y) * out._s->stride, _s->width);
        }
        out._copy_metadata(*this);
        return out;
    }

    image image::cropped(uint32_t x, uint32_t y, uint32_t width, uint32_t height) const {
        if (width == 0 || height == 0 || x >= _s->width || y >= _s->height || width > _s->width - x || height > _s->height - y) {
            throw out_of_range("sgcl::codec::image::cropped: a rectangle outside the image");
        }
        image out(width, height, _s->format);
        const size_t b = detail::bytes_per_pixel(_s->format);
        const std::byte* src = _s->pixels.data() + size_t(y) * _s->stride + size_t(x) * b;
        std::byte* dst = out._s->pixels.data();
        for (uint32_t r = 0; r < height; ++r) {
            sgcl::detail::copy_bytes(dst + size_t(r) * out._s->stride, src + size_t(r) * _s->stride, out._s->stride);
        }
        out._copy_metadata(*this);
        return out;
    }

    image image::rotated(int degrees) const {
        if (degrees % 90 != 0) {
            throw invalid_argument("sgcl::codec::image::rotated: an angle that is not a multiple of 90 degrees");
        }
        const int quarter = ((degrees / 90) % 4 + 4) % 4;
        static constexpr unsigned transform[4] = {1, 6, 3, 8};   // EXIF's: none, clockwise, 180, counterclockwise
        return _transformed(transform[quarter]);
    }

    image image::_transformed(unsigned o) const noexcept {
        const bool swap = o >= 5 && o <= 8;
        image out(swap ? _s->height : _s->width, swap ? _s->width : _s->height, _s->format);
        detail::orient::apply(reinterpret_cast<const uint8_t*>(_s->pixels.data()), _s->width, _s->height,
                                 detail::bytes_per_pixel(_s->format), o, reinterpret_cast<uint8_t*>(out._s->pixels.data()));
        out._copy_metadata(*this);
        return out;
    }
}

namespace sgcl::inline v1::codec {
    image image::oriented() const noexcept {
        image out = _transformed(_s->orientation);
        out._set_orientation(1);
        return out;
    }
}

namespace sgcl::inline v1::codec {
    image image::flipped(flip direction) const noexcept {
        image out = _transformed(direction == flip::vertical ? 4u : 2u);
        return out;
    }
}

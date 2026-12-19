//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/codec/error.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace sgcl::inline v1::codec {
    // What a decoder accepts before it allocates: the pixels a file may
    // claim (a small file can claim a huge image, a pixel bomb), the
    // pixels the images of one call hold together and the bytes of
    // metadata a file may carry. Past any of them, errc::too_large, with
    // nothing allocated for the image. Pillow warns from about 89 million
    // pixels and refuses from about 179 million; Go has no limit.
    struct limits {
        uint64_t max_pixels = 100'000'000;
        size_t max_metadata = 64u << 20;
        // The pixels of all the images one call returns at once, together
        // (decode_all of TIFF's pages and ICO's entries); about 4 GB at
        // rgba8, ten times the default max_pixels. Never less than
        // max_pixels: the bound is the larger of the two, so one image
        // max_pixels allows is never refused by the sum alone. Past it,
        // errc::too_large at the page or entry that would pass it, with
        // nothing allocated for that image; UINT64_MAX is no limit. Frames
        // handed out one at a time (codec::frames) are not counted:
        // nothing accumulates there. A tiled TIFF page counts the pixels
        // its tiles cover. The field added last, after max_metadata: a
        // limits{a, b} written before it still sets max_metadata (DESIGN
        // 535).
        uint64_t max_total_pixels = 1'000'000'000;
    };

    struct decode_options {
        // The pixel format of the result: when not given, the file's own
        // (a gray PNG stays gray8 or gray16, a CMYK JPEG cmyk8); when
        // given, each row is converted as it is decoded, with no second
        // pass over the image (image::convert says how)
        optional<pixel_format> want;
        codec::limits limits;
        // EXIF and the ICC profile; false leaves both empty (orientation
        // 1)
        bool metadata = true;
        // 0: the image whole. Else the longer side the program needs: a
        // decoder that can make a smaller image cheaply gives the smallest of
        // them whose longer side is still max_size or more (or the whole
        // image, when it is smaller): JPEG by 1/2, 1/4 or 1/8 in its IDCT, or
        // the thumbnail of its EXIF; HEIF the thumbnail it holds. The others
        // give the image whole. The size is exact only to that step: a
        // program scales the rest.
        uint32_t max_size = 0;
    };

    namespace detail {
        // The size a file claims, against the limits: corrupt for a side
        // of zero, too_large past max_pixels, and past what the image's
        // buffer can be at 16 bytes a pixel (rgba_f32) whatever max_pixels
        // says (the image's constructor would throw length_error there; PNG
        // and HEIF sides reach it), at the offset of the header that
        // claimed it
        SGCL_INLINE_HOT optional<error> check_size(uint32_t width, uint32_t height, const codec::limits& l, uint64_t offset) noexcept {
            if (width == 0 || height == 0) {
                return error(errc::corrupt, offset, "image of zero pixels");
            }
            const uint64_t pixels = uint64_t(width) * height;
            if (pixels > l.max_pixels || pixels > uint64_t(std::numeric_limits<ptrdiff_t>::max()) / 16) {
                return error(errc::too_large, offset);
            }
            return nullopt;
        }

        // One more image of those a call returns together (decode_all),
        // `pixels` of them, against l.max_total_pixels or l.max_pixels,
        // whichever is more: too_large at `offset` (the page's or the
        // entry's) with `what` past it, with nothing added to `total`. The
        // sum saturates at UINT64_MAX, so that a limit of UINT64_MAX is no
        // limit
        SGCL_INLINE_HOT optional<error> check_total(uint64_t& total, uint64_t pixels, const codec::limits& l, uint64_t offset,
                                                    const char* what) noexcept {
            uint64_t sum;
            if (!sgcl::detail::checked_add(total, pixels, sum)) {
                sum = UINT64_MAX;
            }
            if (sum > std::max(l.max_total_pixels, l.max_pixels)) {
                return error(errc::too_large, offset, string(what));
            }
            total = sum;
            return nullopt;
        }

        // The most bytes a decoder holds of a stream it reads whole before
        // decoding (TIFF, ICO, EXR, APNG, HEIF, JPEG XL, metadata::read):
        // bytes_per_pixel bytes a pixel of l.max_pixels and `slack` more,
        // saturated at UINT64_MAX, so that a max_pixels of UINT64_MAX ("no
        // limit") is no limit rather than a product that wrapped to a few
        // megabytes
        SGCL_INLINE_HOT constexpr uint64_t stream_limit(const codec::limits& l, uint64_t bytes_per_pixel,
                                                        uint64_t slack = uint64_t(64) << 20) noexcept {
            uint64_t product, sum;
            if (!sgcl::detail::checked_mul(l.max_pixels, bytes_per_pixel, product) || !sgcl::detail::checked_add(product, slack, sum)) {
                return UINT64_MAX;
            }
            return sum;
        }

        // Whether a thumbnail of tw × th stands for an image of w × h asked
        // for at max_size: its longer side max_size or more, and its shape
        // the image's (the sides in proportion within two pixels of the
        // thumbnail, as a codec rounds them to even: a letterboxed EXIF
        // thumbnail is not one)
        SGCL_INLINE_HOT bool thumbnail_fits(uint64_t tw, uint64_t th, uint64_t w, uint64_t h, uint32_t max_size) noexcept {
            if (tw == 0 || th == 0 || w == 0 || h == 0 || std::max(tw, th) < max_size || tw > w || th > h) {
                return false;
            }
            const uint64_t a = tw * h, b = th * w;
            return (a > b ? a - b : b - a) <= 2 * std::max(w, h);
        }
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::codec::limits) == 24);
    static_assert(alignof(sgcl::codec::limits) == 8);
    static_assert(sizeof(sgcl::codec::decode_options) == 40);
    static_assert(alignof(sgcl::codec::decode_options) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/imageio_decode.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/apple_imageio.h>
#include <src/codec/detail/imageio_decode.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>
#include <vector>

namespace sgcl::inline v1::codec::detail {
#if (defined(__APPLE__))
    bool imageio_type_in(apple::Ref type, std::initializer_list<const char*> names) noexcept {
        if (!type) {
            return false;
        }
        for (const char* name : names) {
            apple::Owned s(apple::string_create(nullptr, name, apple::Utf8));
            if (s && apple::equal(type, s.get())) {
                return true;
            }
        }
        return false;
    }

    error imageio_status_error(apple::Status st, const ImageioKind& k) noexcept {
        switch (st) {
            case apple::StatusUnexpectedEof:
            case apple::StatusIncomplete:
            case apple::StatusReadingHeader:
                return imageio_error(errc::unexpected_end, k, "the file ends before its image");
            case apple::StatusUnknownType:
                return imageio_error(errc::unsupported, k, "a kind of file this system's ImageIO does not read");
            default:
                return imageio_error(errc::corrupt, k, "ImageIO refuses the file");
        }
    }

    bool imageio_vimage(apple::Ref cg, apple::Ref space, pixel_format f, std::byte* dst, size_t stride, size_t w, size_t h) noexcept {
        using namespace apple;
        const bool deep = f == pixel_format::gray16 || f == pixel_format::gray_alpha16 || f == pixel_format::rgb16 || f == pixel_format::rgba16;
        const bool alpha = f == pixel_format::gray_alpha8 || f == pixel_format::gray_alpha16 || f == pixel_format::rgba8 || f == pixel_format::rgba16;
        VImageFormat format{};
        format.bits_per_component = deep ? 16 : 8;
        format.bits_per_pixel = uint32_t(bytes_per_pixel(f)) * 8;
        format.color_space = space;
        format.bitmap_info = (alpha ? AlphaLast : AlphaNone) | (deep ? ByteOrder16Little : 0);
        VImageBuffer buffer{dst, h, w, stride};
        return vimage_init_with_image(&buffer, &format, nullptr, cg, VImageNoAllocate) == VImageNoError;
    }

    bool imageio_draw(apple::Ref cg, apple::Ref space, bool deep, bool alpha, std::byte* dst, size_t stride, size_t w, size_t h) noexcept {
        using namespace apple;
        Owned context(bitmap_context_create(dst, w, h, deep ? 16 : 8, stride, space,
                                            (alpha ? AlphaPremultipliedLast : AlphaNoneSkipLast) | (deep ? ByteOrder16Little : 0)));
        if (!context) {
            return false;
        }
        context_draw_image(context.get(), Rect{0, 0, double(w), double(h)}, cg);
        for (size_t y = 0; y < h; ++y) {
            std::byte* row = dst + y * stride;
            for (size_t x = 0; x < w; ++x) {
                if (deep) {
                    uint16_t px[4];
                    std::memcpy(px, row + x * 8, 8);
                    if (!alpha) {
                        px[3] = 0xFFFF;
                    } else if (px[3] != 0xFFFF) {
                        for (int c = 0; c < 3; ++c) {
                            px[c] = px[3] ? uint16_t(std::min<uint32_t>(0xFFFF, (uint32_t(px[c]) * 0xFFFF + px[3] / 2) / px[3])) : 0;
                        }
                    }
                    std::memcpy(row + x * 8, px, 8);
                } else {
                    auto* px = reinterpret_cast<uint8_t*>(row + x * 4);
                    if (!alpha) {
                        px[3] = 0xFF;
                    } else if (px[3] != 0xFF) {
                        for (int c = 0; c < 3; ++c) {
                            px[c] = px[3] ? uint8_t(std::min<uint32_t>(0xFF, (uint32_t(px[c]) * 0xFF + px[3] / 2) / px[3])) : 0;
                        }
                    }
                }
            }
        }
        return true;
    }

    void imageio_rows(const std::byte* rows, size_t stride, pixel_format f, image& im, size_t w, size_t h) noexcept {
        auto& s = ImageAccess::state(im);
        const auto run = converter(f, s.format);
        for (size_t y = 0; y < h; ++y) {
            run(rows + y * stride, s.pixels.data() + y * s.stride, w);
        }
    }

    expected<image, error> imageio_decode_memory(const uint8_t* data, size_t size, const decode_options& o, const ImageioKind& k) noexcept {
        using namespace apple;
        if (o.want && !valid(*o.want)) {
            return unexpected(imageio_error(errc::invalid_argument, k, "the pixel format outside the list"));
        }
        // what the system's decoder does not survive, refused before it
        // sees the file (heif_guard.h)
        if (k.guard) {
            if (auto e = k.guard(data, size)) {
                return unexpected(*e);
            }
        }
        Owned bytes(data_create_no_copy(nullptr, data, Index(size), allocator_null));
        if (!bytes) [[unlikely]] {
            sgcl::detail::os::memory_refused("a CFData over the file to decode");
        }
        const Ref keys[] = {source_should_cache};
        const Ref values[] = {boolean_false};
        Owned no_cache(dictionary(keys, values, 1));
        Owned source(source_create_with_data(bytes.get(), no_cache.get()));
        if (!source) {
            return unexpected(imageio_error(errc::corrupt, k, "ImageIO refuses the file"));
        }
        if (Status st = source_status(source.get()); st != StatusComplete) {
            return unexpected(imageio_status_error(st, k));
        }
        if (!k.type_ok(source_type(source.get()))) {
            return unexpected(imageio_error(errc::corrupt, k, k.not_type));
        }
        if (source_count(source.get()) == 0) {
            return unexpected(imageio_error(errc::corrupt, k, "no image in the file"));
        }
        if (Status st = source_status_at(source.get(), 0); st != StatusComplete) {
            return unexpected(imageio_status_error(st, k));
        }
        // the size from the properties, checked before anything is decoded
        Owned props(source_copy_properties_at(source.get(), 0, nullptr));
        const long long pw = number_of(props.get(), property_pixel_width, 0), ph = number_of(props.get(), property_pixel_height, 0);
        if (pw < 0 || ph < 0 || pw > 0xFFFFFFFFll || ph > 0xFFFFFFFFll) {
            return unexpected(imageio_error(errc::corrupt, k, "a size ImageIO gives out of range"));
        }
        if (pw && ph) {
            if (auto e = check_size(uint32_t(pw), uint32_t(ph), o.limits, 0)) {
                return unexpected(*e);
            }
        }
        // a thumbnail the file holds (HEIF's thumbnail item), when one is asked
        // for and it is no smaller than max_size and of the image's shape
        Owned cg;
        if (o.max_size && pw && ph) {
            const Ref tkeys[] = {thumbnail_if_absent, thumbnail_always, source_should_cache};
            const Ref tvalues[] = {boolean_false, boolean_false, boolean_false};
            Owned topts(dictionary(tkeys, tvalues, 3));
            Owned thumb(source_create_thumbnail_at(source.get(), 0, topts.get()));
            if (thumb && thumbnail_fits(uint64_t(image_width(thumb.get())), uint64_t(image_height(thumb.get())), uint64_t(pw), uint64_t(ph), o.max_size)) {
                cg = std::move(thumb);
            }
        }
        if (!cg) {
            cg = Owned(source_create_image_at(source.get(), 0, no_cache.get()));
        }
        if (!cg) {
            return unexpected(imageio_status_error(source_status_at(source.get(), 0), k));
        }
        const size_t w = image_width(cg.get()), h = image_height(cg.get());
        if (w > 0xFFFFFFFFu || h > 0xFFFFFFFFu) {
            return unexpected(error(errc::too_large, 0));
        }
        if (auto e = check_size(uint32_t(w), uint32_t(h), o.limits, 0)) {
            return unexpected(*e);
        }
        // the layout: the image's color model and alpha, its depth
        Ref space = image_color_space(cg.get());
        const ColorSpaceModel model = space ? color_space_model(space) : ModelRgb;
        const AlphaInfo alpha_info = image_alpha_info(cg.get()) & AlphaInfoMask;
        const bool alpha = alpha_info != AlphaNone && alpha_info != AlphaNoneSkipFirst && alpha_info != AlphaNoneSkipLast;
        const bool deep = image_bits_per_component(cg.get()) > 8;
        const bool gray = model == ModelMonochrome && alpha_info != AlphaOnly;
        Owned srgb;
        if (!space || (model != ModelMonochrome && model != ModelRgb) || alpha_info == AlphaOnly) {
            srgb = Owned(color_space_create_with_name(color_space_srgb));
            space = srgb.get();
        }
        const pixel_format native = gray ? (alpha ? (deep ? pixel_format::gray_alpha16 : pixel_format::gray_alpha8) : (deep ? pixel_format::gray16 : pixel_format::gray8))
                                         : (alpha ? (deep ? pixel_format::rgba16 : pixel_format::rgba8) : (deep ? pixel_format::rgb16 : pixel_format::rgb8));
        const pixel_format out = o.want.value_or(native);
        image result(uint32_t(w), uint32_t(h), out);
        auto& s = ImageAccess::state(result);
        // the pixels by vImage: straight into the image, or into rows of
        // the native format when another is asked for (converter, row by row)
        std::vector<std::byte> rows;
        bool done;
        if ((native == pixel_format::gray_alpha8 || native == pixel_format::gray_alpha16) && k.gray_alpha_broken && k.gray_alpha_broken()) {
            return unexpected(imageio_error(errc::unsupported, k, "gray with alpha, which this system's ImageIO decodes wrong"));
        }
        if (out == native) {
            done = imageio_vimage(cg.get(), space, native, s.pixels.data(), s.stride, w, h);
        } else if (bytes_per_pixel(out) >= bytes_per_pixel(native)) {
            // the native rows at the end of the image's own buffer, then
            // converted from the top a strip of 64 rows at a time (copied
            // out first): a converted strip ends before the native rows of
            // the next one begin, so no second image beside the result
            // (memory survey E15: the native image whole, 4.2 MB for 1024 x
            // 1024 asked as rgba16)
            const size_t stride = row_bytes(uint32_t(w), native);
            std::byte* tail = s.pixels.data() + (s.stride - stride) * h;
            done = imageio_vimage(cg.get(), space, native, tail, stride, w, h);
            if (done) {
                constexpr size_t Strip = 64;
                rows.resize(stride * std::min(h, Strip));
                const auto run = converter(native, out);
                for (size_t y0 = 0; y0 < h; y0 += Strip) {
                    const size_t n = std::min(Strip, h - y0);
                    sgcl::detail::copy_bytes(rows.data(), tail + y0 * stride, n * stride);
                    for (size_t y = 0; y < n; ++y) {
                        run(rows.data() + y * stride, s.pixels.data() + (y0 + y) * s.stride, w);
                    }
                }
            }
        } else {
            // a format of fewer bytes a pixel than the native one: the native
            // rows in a buffer of their own, converted into the image
            const size_t stride = row_bytes(uint32_t(w), native);
            rows.resize(stride * h);
            done = imageio_vimage(cg.get(), space, native, rows.data(), stride, w, h);
            if (done) {
                imageio_rows(rows.data(), stride, native, result, w, h);
            }
        }
        if (!done) {
            // a layout vImage does not read (the packed 10 bits of an HDR
            // HEIC): drawn by CoreGraphics into RGBA in an RGB space, then
            // straightened and converted as the rows above
            Owned rgb;
            if (gray) {
                rgb = Owned(color_space_create_with_name(color_space_srgb));
            }
            const pixel_format drawn = deep ? pixel_format::rgba16 : pixel_format::rgba8;
            const size_t stride = row_bytes(uint32_t(w), drawn);
            rows.assign(stride * h, std::byte{0});
            if (!imageio_draw(cg.get(), gray ? rgb.get() : space, deep, alpha, rows.data(), stride, w, h)) {
                return unexpected(imageio_error(errc::corrupt, k, "ImageIO's pixels could not be converted"));
            }
            imageio_rows(rows.data(), stride, drawn, result, w, h);
        }
        if (o.metadata) {
            // the orientation (ImageIO's reading of irot and imir) and the
            // profile of the pixels' color space; EXIF's own bytes are not
            // given by ImageIO
            ImageAccess::set_orientation(result, number_of(props.get(), property_orientation, 1));
            Owned icc(color_space_copy_icc(space));
            if (icc) {
                const size_t n = size_t(data_length(icc.get()));
                if (n > o.limits.max_metadata) {
                    return unexpected(imageio_error(errc::too_large, k, "the ICC profile past limits.max_metadata"));
                }
                const auto* p = reinterpret_cast<const byte*>(data_bytes(icc.get()));
                s.icc.insert(s.icc.end(), p, p + n);
            }
        }
        return result;
    }
#endif
}

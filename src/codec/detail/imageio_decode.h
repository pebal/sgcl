//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/pixels.h>
#include <src/codec/detail/apple_imageio.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

// Decoding through the system's codec, ImageIO on Apple's systems: the
// first image of a file the system reads and the module does not (HEIF and
// AVIF, heif_apple.h; JPEG XL, jxl_apple.h), its pixels straight (not
// premultiplied), 16 bits a channel when the file has more than 8. Each
// format names itself by an ImageioKind: the prefix of its messages, the
// types ImageIO knows it by, and a guard against files the system's
// decoder does not survive.
namespace sgcl::inline v1::codec::detail {
#if defined(__APPLE__)
    struct ImageioKind {
        const char* name;                                     // "heif", "jxl"
        bool (*type_ok)(apple::Ref type) noexcept;            // the UTIs of the format
        optional<error> (*guard)(const uint8_t*, size_t) noexcept;   // null for none
        const char* not_type;                                 // a file ImageIO takes for another format
        bool (*gray_alpha_broken)() noexcept = nullptr;       // whether the system decodes gray with alpha wrong
    };

    inline error imageio_error(errc code, const ImageioKind& k, const char* what) noexcept {
        return error(code, 0, string::concat(k.name, ": ", what));
    }

    // Whether ImageIO names a type by one of the UTIs
    SGCL_API bool imageio_type_in(apple::Ref type, std::initializer_list<const char*> names) noexcept;

    SGCL_API error imageio_status_error(apple::Status st, const ImageioKind& k) noexcept;

    // The pixels of a CGImage in format f (gray or RGB, alpha straight, 16
    // bits in the machine's order) into dst by vImage, in the image's own
    // color space (no color conversion); false for a layout it does not read
    SGCL_API bool imageio_vimage(apple::Ref cg, apple::Ref space, pixel_format f, std::byte* dst, size_t stride, size_t w, size_t h) noexcept;

    // The pixels of a CGImage drawn by CoreGraphics into RGBA of 8 or 16
    // bits in an RGB space: premultiplied as a bitmap context holds them,
    // straightened here (what premultiplying lost stays lost); opaque when
    // the image has no alpha
    SGCL_API bool imageio_draw(apple::Ref cg, apple::Ref space, bool deep, bool alpha, std::byte* dst, size_t stride, size_t w, size_t h) noexcept;

    // Rows of format f into the image, converted to its format
    SGCL_API void imageio_rows(const std::byte* rows, size_t stride, pixel_format f, image& im, size_t w, size_t h) noexcept;

    // The first image of a file in memory, of the kind k. Its native pixel format: gray
    // or RGB (any other color model converted to sRGB), alpha when it has
    // any, 16 bits when its components have more than 8. Cannot throw: a
    // CFData the system does not make (it has no other reason to refuse
    // one) ends the program (os::memory_refused)
    SGCL_API expected<image, error> imageio_decode_memory(const uint8_t* data, size_t size, const decode_options& o, const ImageioKind& k) noexcept;

    // A stream read to its end first: ImageIO reads a file whole (the items
    // of a HEIF file lie where its iloc box says, anywhere in it); at most
    // 8 bytes a pixel of limits.max_pixels and 64 MB more, errc::too_large
    // past it (as TIFF, EXR and APNG bound theirs)
    template<class Input>
    expected<image, error> imageio_decode_input(Input& in, const decode_options& o, const ImageioKind& k) {
        std::vector<uint8_t> file;
        const uint64_t most = stream_limit(o.limits, 8);
        for (;;) {
            const uint8_t* p;
            size_t got;
            if (!in.peek(size_t(1) << 20, p, got)) {
                return unexpected(*in.failure);
            }
            if (got == 0) {
                break;
            }
            if (file.size() + got > most) {
                return unexpected(error(errc::too_large, file.size()));
            }
            file.insert(file.end(), p, p + got);
            in.consume(got);
        }
        return imageio_decode_memory(file.data(), file.size(), o, k);
    }
#endif
}

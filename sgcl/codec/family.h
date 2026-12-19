//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of codec (DESIGN 734, 786, 790, MIXINS.md §2–§3): a class is
// a member by one line in its body, `using families =
// sgcl::families<codec::family::image_format>;`, and its contract met,
// checked where it is passed (req::declares<T, codec::family::x>).
// Membership is nominal: a type with the methods and no line is refused.
// Both families are static — an image format and a symbol are called per
// image and are the library's; an image format is a type of static
// functions (an empty aggregate), so a function over any of them takes it
// as a template parameter. Neither has a provider (no shared code), and
// neither implies another family.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <concepts>

namespace sgcl::inline v1::io {
    class reader;   // io/reader.h
}

namespace sgcl::inline v1::codec {
    class image;            // image.h
    class error;            // error.h
    struct decode_options;  // options.h
}

namespace sgcl::inline v1::codec::detail {
    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1). encode, where the format is written (all but jxl), is the
    // class's own, asked at the call that needs it
    template<class T>
    concept ImageFormatContract = requires(span<const byte> b, const io::reader& r, const decode_options& o) {
        { T::decode(b) } -> std::same_as<expected<image, error>>;
        { T::decode(r) } -> std::same_as<expected<image, error>>;
        { T::decode(b, o) } -> std::same_as<expected<image, error>>;
        { T::decode(r, o) } -> std::same_as<expected<image, error>>;
    };

    template<class T>
    concept SymbolContract = requires(const T& s, const image& im) {
        { T::read(im) } -> std::same_as<expected<T, error>>;
        { T::read_all(im) } -> std::same_as<vector<T>>;
        { s.text() } -> std::same_as<string>;
        { s.data() } -> std::same_as<vector<byte>>;
        { s.corners() };
        { s.to_svg() } -> std::same_as<string>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `req::declares<codec::family::x> auto&` (or a template parameter
// constrained so) may call by name
namespace sgcl::inline v1::codec::family {
    // A file format of images: decode(bytes) and decode(io::reader), each
    // also with a decode_options -> expected<image, error>, static functions
    // of the class (png, jpeg, gif, webp, heif, tiff, bmp, ico, qoi, pnm,
    // hdr, exr, jxl). A family of types: its members are empty aggregates
    struct image_format {
        template<class T>
        static constexpr bool contract = detail::ImageFormatContract<T>;
    };

    // A symbol of a symbology found in an image and drawn: read(image) ->
    // expected<T, error>, read_all(image) -> vector<T>, text(), data(),
    // corners(), to_svg() (qr, barcode)
    struct symbol {
        template<class T>
        static constexpr bool contract = detail::SymbolContract<T>;
    };
}

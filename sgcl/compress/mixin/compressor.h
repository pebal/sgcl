//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/text_bytes.h>

#include <concepts>
#include <utility>

namespace sgcl::inline v1::compress::mixin {
    // compressor<D>: the provider of the compressors (compress::family::
    // compressor: flate, zlib, gzip, bzip2, lzma, xz, lz4, snappy, zstd,
    // brotli, and a program's class), a format of one stream with the whole
    // of the data in memory either way, over what the class D gives itself:
    // compress(span<const byte>), and with D::options the same with
    // the options; decompress(data) and the rest of each format's forms.
    //
    // What it gives is the form of compress for text, the same for every
    // format: compress(string_view) (RULES 4 "Text in": the text is only
    // read), the text's bytes where they lie, compressed as D's compress of
    // bytes compresses them, no string made and no owner copied (DESIGN
    // 967). A string, a text slice, a std::string, a std::string_view, a
    // literal, an array of char or a pointer to a C string each convert to
    // the view; none of them converts to a span of bytes, nor does a span or
    // a vector of bytes to a view, so the text and the bytes forms never tie.
    // A literal, an array or a pointer is read as a std::string_view made
    // from it reads it, to its first NUL (DESIGN 980): an array must hold
    // one, and a literal with a NUL inside is cut there. A text built per
    // call (a document node, a class with as_string() alone) has no view:
    // it is compressed through its as_string(), spelled at the call (DESIGN
    // 962). The form with the options is there for a class that has
    // options (snappy has none), and is noexcept as far as that class's
    // compress of bytes with the options is (an option the format cannot
    // hold is std::invalid_argument). A class that declares its own
    // compress hides these, so it names them with
    // `using compressor::compress;`.
    //
    // The provider in the form of MIXINS.md §6: D is the final class; a
    // public default constructor, a protected copy, so that no provider is
    // copied from outside while a member stays an empty aggregate (`zlib{}`,
    // its copy and assignment, trivially); every form is a static function,
    // so the class is reached by its name, D::compress, and no self() is
    // needed. The provider declares nothing: the class's families line does.
    template<class D>
    class compressor {
    public:
        compressor() noexcept = default;

        SGCL_INLINE_HOT static vector<byte> compress(string_view text) noexcept {
            return D::compress(encoding::detail::text_bytes(text));
        }

        // O, the class itself, defers the name D::options to the call (D is
        // incomplete in its own base list)
        template<class O = D>
        requires std::same_as<O, D> && requires { typename O::options; }
        SGCL_INLINE_HOT static vector<byte> compress(string_view text, const typename O::options& o) noexcept(noexcept(O::compress(std::declval<span<const byte>>(), o))) {
            return O::compress(encoding::detail::text_bytes(text), o);
        }

    protected:
        compressor(const compressor&) noexcept = default;
        compressor& operator=(const compressor&) noexcept = default;
    };
}

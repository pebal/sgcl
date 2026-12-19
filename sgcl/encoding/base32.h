//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/detail/radix.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/binary_text.h>
#include <sgcl/core/aliases.h>
#include <sgcl/io/detail/bind.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail { using namespace sgcl::detail; }
    // Base32 (RFC 4648 sections 6 and 7): five bytes as eight characters
    // of an alphabet of 32 — letters of one case and digits, so a text a
    // person reads aloud or types, a name that must not care about case
    // on a file system, the secret of a one-time password. The same shape as
    // base64: a codec is a value, the two alphabets of the RFC are
    // constants, the decoding is strict by default and lenient() on
    // request, and without_padding() leaves the '=' out:
    //
    //     base32::standard.encode("foobar")         // "MZXW6YTBOI======"
    //     base32::hex.without_padding().decode(t)   // the extended hex alphabet
    //
    // The letters are upper case, as the RFC writes them; a lower case
    // letter is outside the alphabet. The forms are mixin::binary_text's,
    // as base64's.
    class base32
    : public mixin::binary_text<base32> {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
        using error = encoding::error;

        class encoder;
        class decoder;

        // RFC 4648 section 6, A-Z and 2-7; section 7, "base32hex", 0-9 and
        // A-V, which keeps the order of the bytes in the order of the text
        static const base32 standard;
        static const base32 hex;

        // An alphabet of 32 characters, all different, no '\r' or '\n' and
        // not the padding; the padding, or nullopt for none
        SGCL_INLINE_HOT constexpr base32(const char (&alphabet)[33], optional<char> padding = '=')
        : _r("base32", alphabet, padding ? int(uint8_t(*padding)) : -1) {
        }

    private:
        // The radix the forms of mixin::binary_text read, and a codec made of one
        friend class mixin::binary_text<base32>;

        SGCL_INLINE_HOT constexpr explicit base32(const detail::Radix<5>& r) noexcept
        : _r(r) {
        }

        SGCL_INLINE_HOT constexpr const detail::Radix<5>& _radix() const noexcept {
            return _r;
        }

        detail::Radix<5> _r;
    };

    inline constexpr base32 base32::standard {"ABCDEFGHIJKLMNOPQRSTUVWXYZ234567"};
    inline constexpr base32 base32::hex {"0123456789ABCDEFGHIJKLMNOPQRSTUV"};

    // The streams: handles of one word, the state made by encoder_to and
    // decoder_from (detail/codec.h: WriterHandle, ReaderHandle)
    class base32::encoder final
    : public detail::WriterHandle<base32::encoder, detail::CodecWriter<detail::Radix<5>>> {
    public:
        using WriterHandle::WriterHandle;
    };

    class base32::decoder final
    : public detail::ReaderHandle<base32::decoder, detail::CodecReader<detail::Radix<5>>> {
    public:
        using ReaderHandle::ReaderHandle;
    };
}

// The streams of the codec are handles: a stream made of one binds its state
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<encoding::base32::encoder> = true;

    template<>
    struct EmptyHandle<encoding::base32::encoder> {
        static constexpr const char* name = "encoding::base32::encoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::base32::decoder> = true;

    template<>
    struct EmptyHandle<encoding::base32::decoder> {
        static constexpr const char* name = "encoding::base32::decoder";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::base32) == 304);
    static_assert(alignof(sgcl::encoding::base32) == 8);
    static_assert(sizeof(sgcl::encoding::base32::decoder) == 8);
    static_assert(alignof(sgcl::encoding::base32::decoder) == 8);
    static_assert(sizeof(sgcl::encoding::base32::encoder) == 8);
    static_assert(alignof(sgcl::encoding::base32::encoder) == 8);
}
#endif
// ABI layout end

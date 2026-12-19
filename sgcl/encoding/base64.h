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
    // Base64 (RFC 4648 sections 4 and 5): three bytes as four characters of
    // an alphabet of 64. A codec is a value — the alphabet, the padding or
    // none, strict or lenient — with encode and decode as its methods; the
    // four alphabets Go names are constants, and a program with an
    // alphabet of its own makes one:
    //
    //     base64::standard.encode("ala:sekret")        // "YWxhOnNla3JldA=="
    //     base64::raw_url.decode(part)                 // a JWT's segment
    //     base64 mine("...64 characters...", nullopt); // no padding
    //
    // The decoding is strict by default: a character outside the alphabet
    // is an error (section 3.3), a line ending included, and so are bits
    // past the data in the last character, which would let two texts
    // decode to the same bytes (section 3.5) — what a signature or a key
    // cannot have. lenient() lets both through, for MIME and the older
    // encoders that wrap lines. A padded codec wants its padding; a codec
    // without_padding() refuses it. The forms (encode, decode, encode_to,
    // decode_to, the sizes, the streams, without_padding, lenient) are
    // mixin::binary_text's, over the radix the codec holds; a member of
    // encoding::family::binary_text.
    class base64
    : public mixin::binary_text<base64> {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
        using error = encoding::error;

        class encoder;
        class decoder;

        // RFC 4648 section 4 with '=', section 5 (- and _ for + and /) with
        // '=', and both without padding (a JWT's is raw_url)
        static const base64 standard;
        static const base64 url;
        static const base64 raw_standard;
        static const base64 raw_url;

        // An alphabet of 64 characters, all different, no '\r' or '\n' and
        // not the padding; the padding, or nullopt for none. An alphabet
        // that breaks this is invalid_argument (in a constant, an
        // error at compile time).
        SGCL_INLINE_HOT constexpr base64(const char (&alphabet)[65], optional<char> padding = '=')
        : _r("base64", alphabet, padding ? int(uint8_t(*padding)) : -1) {
        }

    private:
        // The radix the forms of mixin::binary_text read, and a codec made of one
        friend class mixin::binary_text<base64>;

        SGCL_INLINE_HOT constexpr explicit base64(const detail::Radix<6>& r) noexcept
        : _r(r) {
        }

        SGCL_INLINE_HOT constexpr const detail::Radix<6>& _radix() const noexcept {
            return _r;
        }

        detail::Radix<6> _r;
    };

    inline constexpr base64 base64::standard {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"};
    inline constexpr base64 base64::url {"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"};
    inline constexpr base64 base64::raw_standard = base64::standard.without_padding();
    inline constexpr base64 base64::raw_url = base64::url.without_padding();

    // The streams: handles of one word, the state made by encoder_to and
    // decoder_from (detail/codec.h: WriterHandle, ReaderHandle)
    class base64::encoder final
    : public detail::WriterHandle<base64::encoder, detail::CodecWriter<detail::Radix<6>>> {
    public:
        using WriterHandle::WriterHandle;
    };

    class base64::decoder final
    : public detail::ReaderHandle<base64::decoder, detail::CodecReader<detail::Radix<6>>> {
    public:
        using ReaderHandle::ReaderHandle;
    };
}

// The streams of the codec are handles: a stream made of one binds its state
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<encoding::base64::encoder> = true;

    template<>
    struct EmptyHandle<encoding::base64::encoder> {
        static constexpr const char* name = "encoding::base64::encoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::base64::decoder> = true;

    template<>
    struct EmptyHandle<encoding::base64::decoder> {
        static constexpr const char* name = "encoding::base64::decoder";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::base64) == 336);
    static_assert(alignof(sgcl::encoding::base64) == 8);
    static_assert(sizeof(sgcl::encoding::base64::decoder) == 8);
    static_assert(alignof(sgcl::encoding::base64::decoder) == 8);
    static_assert(sizeof(sgcl::encoding::base64::encoder) == 8);
    static_assert(alignof(sgcl::encoding::base64::encoder) == 8);
}
#endif
// ABI layout end

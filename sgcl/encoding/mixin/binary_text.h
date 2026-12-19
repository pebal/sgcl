//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace sgcl::inline v1::encoding::mixin {
    // binary_text<D>: the provider of the radix codecs of the family
    // encoding::family::binary_text (MIXINS.md §6), a value of an alphabet,
    // a padding and strict or lenient decoding (base64, base32): the whole of
    // the codec, one body for both, over the radix D holds. D gives a private
    // `const detail::Radix<Bits>& _radix() const` and a private constructor
    // from a radix, and names the provider a friend; the provider's default
    // constructor checks it, where D is complete.
    //
    // What it carries: encode(data) of bytes, and encode(text) of a text's
    // bytes read where they lie (a string_view: a string, a text slice, a
    // literal, a std::string, a std::string_view); decode(text), the bytes or the place of
    // the first character that is not of the text; encode_to and decode_to,
    // into a buffer of the caller's, with encoded_size(n) and
    // max_decoded_size(n), the sizes that buffer needs; encoder_to(writer)
    // and decoder_from(reader), the same as streams (D's encoder and
    // decoder); without_padding(), lenient(), padded(), is_lenient(). Every
    // form is a static call: it costs what the body costs.
    //
    // The other members of the family (hex, ascii85, quoted_printable) have
    // forms of their own and do not derive it.
    template<class D>
    class binary_text {
    public:
        constexpr binary_text() noexcept {
            static_assert(requires(const D& d) { d._radix(); },
                          "encoding::mixin::binary_text: the class holds a radix (its private _radix(), the provider a friend)");
        }

        SGCL_INLINE_HOT constexpr D without_padding() const noexcept {
            return D(self()._radix().without_padding());
        }

        // A decoding that skips '\r' and '\n' anywhere and takes any bits
        // past the data in the last character
        SGCL_INLINE_HOT constexpr D lenient() const noexcept {
            return D(self()._radix().lenient());
        }

        SGCL_INLINE_HOT constexpr bool padded() const noexcept {
            return self()._radix().padded();
        }

        SGCL_INLINE_HOT constexpr bool is_lenient() const noexcept {
            return self()._radix().is_lenient();
        }

        SGCL_INLINE_HOT string encode(span<const byte> data) const {
            return detail::encode_text(self()._radix(), reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // The bytes of a text: "user:password" for Basic authentication.
        // Read where they lie: a string, a text slice, a std::string, a
        // literal, a std::string_view (RULES 4 "Text in"); no text converts
        // to a span of bytes, nor bytes to a view, so the two forms never tie
        SGCL_INLINE_HOT string encode(string_view text) const {
            return detail::encode_text(self()._radix(), reinterpret_cast<const uint8_t*>(text.data()), text.size());
        }

        SGCL_INLINE_HOT expected<vector<byte>, error> decode(string_view text) const noexcept {
            return detail::decode_text(self()._radix(), text);
        }

        // The characters n bytes take (SIZE_MAX when no size_t holds them),
        // and the most bytes n characters decode to
        SGCL_INLINE_HOT constexpr size_t encoded_size(size_t n) const noexcept {
            return self()._radix().encoded_size(n);
        }

        SGCL_INLINE_HOT constexpr size_t max_decoded_size(size_t n) const noexcept {
            return self()._radix().max_decoded_size(n);
        }

        // Into the caller's buffer, nothing allocated: out holds at least
        // encoded_size(data.size()) characters, or max_decoded_size of the
        // text's size bytes — a smaller one is length_error. The
        // characters or the bytes written.
        SGCL_INLINE_HOT size_t encode_to(span<char> out, span<const byte> data) const {
            return detail::encode_into(self()._radix(), out, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // From characters read where they lie, no string made (a string, a
        // text slice, a literal, a std::string, a pointer: one overload,
        // DESIGN 642): a file's bytes, a secret's (a private key's PEM, whose
        // DER must not pass through managed memory: crypto's from_pem)
        SGCL_INLINE_HOT expected<size_t, error> decode_to(span<byte> out, string_view text) const {
            return detail::decode_to(self()._radix(), out, text.data(), text.size());
        }

        // A writer that encodes what is written to it into out (close()
        // writes the last group and leaves out open), and a reader of the
        // bytes the text of in decodes to. Templates over E = D: the stream
        // types are the class's own, named once the class is complete
        template<class E = D>
        requires std::same_as<E, D>
        SGCL_INLINE_HOT typename E::encoder encoder_to(const io::writer& out) const {
            using Radix = std::remove_cvref_t<decltype(self()._radix())>;
            const io::writer& kept = io::detail::kept(out, io::detail::EmptyHandle<typename E::encoder>::name, "writer");   // an empty one refused at the call (DESIGN 782)
            return detail::CodecAccess::make<typename E::encoder>(make_tracked<detail::CodecWriter<Radix>>(self()._radix(), kept));
        }

        template<class E = D>
        requires std::same_as<E, D>
        SGCL_INLINE_HOT typename E::decoder decoder_from(const io::reader& in) const {
            using Radix = std::remove_cvref_t<decltype(self()._radix())>;
            const io::reader& kept = io::detail::kept(in, io::detail::EmptyHandle<typename E::decoder>::name, "reader");
            return detail::CodecAccess::make<typename E::decoder>(make_tracked<detail::CodecReader<Radix>>(self()._radix(), kept));
        }

    protected:
        constexpr binary_text(const binary_text&) = default;
        constexpr binary_text& operator=(const binary_text&) = default;

    private:
        SGCL_INLINE_HOT constexpr const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // Ascii85 as the btoa tool writes it and Go's encoding/ascii85
        // reads it: four bytes as a number of 32 bits written in five
        // digits of base 85, the digits the characters '!' (0) to 'u' (84);
        // a group of four zero bytes is the one character 'z'; the last
        // group of n bytes (1 to 3) is padded with zeros, encoded, and cut
        // to its first n + 1 characters, which the decoder pads back with
        // 'u'. No "<~" and "~>" around it (that is Adobe's variant, a
        // matter of the file that carries it). The codec interface of
        // codec.h: the same text and stream helpers as base64.
        struct Ascii85 {
            static constexpr size_t GroupBytes = 4;
            static constexpr size_t MaxGroupChars = 5;
            static constexpr size_t MaxGroupBytes = 4;

            SGCL_INLINE_HOT const char* name() const noexcept {
                return "ascii85";
            }

            // Every group five characters, the last n + 1: the bound, which
            // a 'z' only makes smaller. SIZE_MAX when no size_t holds it.
            SGCL_INLINE_HOT constexpr size_t encode_bound(size_t n) const noexcept {
                size_t groups = n / 4;
                size_t tail = n % 4 ? n % 4 + 1 : 0;
                if (groups > (SIZE_MAX - tail) / 5) {
                    return SIZE_MAX;
                }
                return groups * 5 + tail;
            }

            // A 'z' is four bytes from one character, every other
            // character at most four fifths of a byte, a short group
            // included (k characters: k - 1 bytes)
            SGCL_INLINE_HOT size_t decode_bound(const char* p, size_t n) const noexcept {
                size_t z = size_t(std::count(p, p + n, 'z'));
                return (n - z) / 5 * 4 + (n - z) % 5 + z * 4;
            }

            SGCL_API void encode_groups(const uint8_t*& in, const uint8_t* in_end, char*& out, char* out_end) const noexcept;

            SGCL_API void encode_final(const uint8_t* in, size_t n, char*& out) const noexcept;

            struct decoding {
                uint64_t acc = 0;
                uint64_t offset = 0;
                uint8_t count = 0;
            };

            // Any byte up to the space is skipped (the format wraps lines
            // and Go reads it so); 'z' stands only between groups; a group
            // worth more than 32 bits is out_of_range at its fifth
            // character — no encoder writes one, and Go, which takes it
            // modulo 2^32, reads it as some other bytes.
            SGCL_API FeedStatus feed(decoding& d, const char*& in, const char* in_end, uint8_t*& out, uint8_t* out_end, optional<error>& e) const noexcept;

            SGCL_API FeedStatus finish(decoding& d, uint8_t*& out, uint8_t* out_end, optional<error>& e) const noexcept;

        private:
            SGCL_API static void _emit(uint64_t v, size_t n, uint8_t*& o) noexcept;
        };
    }

    // Ascii85, the btoa variant Go reads and writes: four bytes as five
    // characters from '!' to 'u', four zero bytes as 'z', a quarter more
    // text for the bytes where base64 takes a third. Nothing to choose, so
    // everything is static:
    //
    //     ascii85::encode("Hello")      // "87cURDZ"
    //     ascii85::decode("87cURD]i")   // "Hello " as bytes
    //
    // The decoding skips white space and every control character, as Go's
    // does, and refuses a group that is worth more than 32 bits, which Go
    // takes modulo 2^32. A member of encoding::family::binary_text with static forms of
    // its own, as hex.
    class ascii85 {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
        using error = encoding::error;

        class encoder;
        class decoder;

        SGCL_INLINE_HOT static string encode(span<const byte> data) {
            return detail::encode_text(detail::Ascii85{}, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // The bytes of a text, read where they lie (a string, a text slice,
        // a std::string, a literal, a std::string_view: RULES 4 "Text in");
        // the text and the bytes forms never tie
        SGCL_INLINE_HOT static string encode(string_view text) {
            return detail::encode_text(detail::Ascii85{}, reinterpret_cast<const uint8_t*>(text.data()), text.size());
        }

        SGCL_INLINE_HOT static expected<vector<byte>, error> decode(string_view text) noexcept {
            return detail::decode_text(detail::Ascii85{}, text);
        }

        // The most characters n bytes take (a 'z' makes it fewer) and the
        // most bytes n characters decode to (every one a 'z'): bounds, as
        // base64's sizes are for its padding-free forms
        SGCL_INLINE_HOT static constexpr size_t max_encoded_size(size_t n) noexcept {
            return detail::Ascii85{}.encode_bound(n);
        }

        SGCL_INLINE_HOT static constexpr size_t max_decoded_size(size_t n) noexcept {
            return n > SIZE_MAX / 4 ? SIZE_MAX : n * 4;
        }

        // Into the caller's buffer, nothing allocated: out holds at least
        // max_encoded_size(data.size()) characters, or max_decoded_size of
        // the text's size bytes (the bound of the text itself suffices) —
        // a smaller one is length_error. The characters or the bytes
        // written.
        SGCL_INLINE_HOT static size_t encode_to(span<char> out, span<const byte> data) {
            return detail::encode_into(detail::Ascii85{}, out, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // From characters read where they lie, no string made (a string, a
        // text slice, a literal, a std::string, a pointer: one overload,
        // DESIGN 642), as base64's
        SGCL_INLINE_HOT static expected<size_t, error> decode_to(span<byte> out, string_view text) {
            return detail::decode_to(detail::Ascii85{}, out, text.data(), text.size());
        }

        // A writer that encodes what is written to it into out (close()
        // writes the last group and leaves out open), and a reader of the
        // bytes the text of in decodes to
        static encoder encoder_to(const io::writer& out);
        static decoder decoder_from(const io::reader& in);
    };

    // The streams: handles of one word, the state made by encoder_to and
    // decoder_from (detail/codec.h: WriterHandle, ReaderHandle)
    class ascii85::encoder final
    : public detail::WriterHandle<ascii85::encoder, detail::CodecWriter<detail::Ascii85>> {
    public:
        using WriterHandle::WriterHandle;
    };

    class ascii85::decoder final
    : public detail::ReaderHandle<ascii85::decoder, detail::CodecReader<detail::Ascii85>> {
    public:
        using ReaderHandle::ReaderHandle;
    };

    SGCL_INLINE_HOT ascii85::encoder ascii85::encoder_to(const io::writer& out) {
        return detail::CodecAccess::make<encoder>(make_tracked<detail::CodecWriter<detail::Ascii85>>(detail::Ascii85{}, io::detail::kept(out, "encoding::ascii85::encoder", "writer")));
    }

    SGCL_INLINE_HOT ascii85::decoder ascii85::decoder_from(const io::reader& in) {
        return detail::CodecAccess::make<decoder>(make_tracked<detail::CodecReader<detail::Ascii85>>(detail::Ascii85{}, io::detail::kept(in, "encoding::ascii85::decoder", "reader")));
    }
}

// The streams of the codec are handles: a stream made of one binds its state
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<encoding::ascii85::encoder> = true;

    template<>
    struct EmptyHandle<encoding::ascii85::encoder> {
        static constexpr const char* name = "encoding::ascii85::encoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::ascii85::decoder> = true;

    template<>
    struct EmptyHandle<encoding::ascii85::decoder> {
        static constexpr const char* name = "encoding::ascii85::decoder";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::ascii85::decoder) == 8);
    static_assert(alignof(sgcl::encoding::ascii85::decoder) == 8);
    static_assert(sizeof(sgcl::encoding::ascii85::encoder) == 8);
    static_assert(alignof(sgcl::encoding::ascii85::encoder) == 8);
}
#endif
// ABI layout end

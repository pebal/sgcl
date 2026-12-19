//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/detail/radix.h>
#include <sgcl/encoding/detail/text_bytes.h>
#include <sgcl/encoding/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/writer.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::encoding {
    namespace detail { using namespace sgcl::detail; }
    namespace detail {
        // Base16 (RFC 4648 section 8) is the radix codec of four bits, two
        // characters a byte and nothing to pad; the decoding takes either
        // case, as the section says a decoder may
        inline constexpr Radix<4> HexLower {"hex", "0123456789abcdef", -1, true};
        inline constexpr Radix<4> HexUpper {"hex", "0123456789ABCDEF", -1, true};

        // One line of a dump: the offset in eight hexadecimal digits (more
        // past 4 GB), the sixteen bytes in two columns of eight, and the
        // bytes again as characters, a dot for what is not printable ASCII.
        // The line of fewer bytes at the end keeps the columns where they
        // are. At most 79 characters; the end of what was written.
        SGCL_API char* dump_line(char* o, uint64_t offset, const uint8_t* p, size_t n) noexcept;

        inline constexpr size_t DumpLineChars = 16 + 2 + 16 * 3 + 1 + 1 + 1 + 16 + 2;
    }

    // Hexadecimal: a byte as two digits. The digits of encode are lower
    // case (encode_upper for the other), and decode takes either case and
    // fails on an odd length or anything that is not a digit. dump is the
    // view hexdump -C gives, a line of sixteen bytes and their characters,
    // for a log or a test that shows what came over a wire. A member of
    // encoding::family::binary_text with forms of its own, static: there is nothing to
    // choose, so there is no codec to hold.
    class hex {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
        using error = encoding::error;

        class encoder;
        class decoder;
        class dumper;

        SGCL_INLINE_HOT static string encode(span<const byte> data) {
            return detail::encode_text(detail::HexLower, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // The bytes of a text, read where they lie (a string, a text slice,
        // a std::string, a literal, a std::string_view: RULES 4 "Text in").
        // No text converts to a span of bytes, nor bytes to a view, so the
        // two forms never tie
        SGCL_INLINE_HOT static string encode(string_view text) {
            return detail::encode_text(detail::HexLower, reinterpret_cast<const uint8_t*>(text.data()), text.size());
        }

        SGCL_INLINE_HOT static string encode_upper(span<const byte> data) {
            return detail::encode_text(detail::HexUpper, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        SGCL_INLINE_HOT static string encode_upper(string_view text) {
            return detail::encode_text(detail::HexUpper, reinterpret_cast<const uint8_t*>(text.data()), text.size());
        }

        // The first character that is not a digit is invalid_character at
        // its offset; an odd length is unexpected_end at the end
        SGCL_INLINE_HOT static expected<vector<byte>, error> decode(string_view text) noexcept {
            return detail::decode_text(detail::HexLower, text);
        }

        // The characters n bytes take, and the most bytes n characters
        // decode to, as base64's
        SGCL_INLINE_HOT static constexpr size_t encoded_size(size_t n) noexcept {
            return detail::HexLower.encoded_size(n);
        }

        SGCL_INLINE_HOT static constexpr size_t max_decoded_size(size_t n) noexcept {
            return detail::HexLower.max_decoded_size(n);
        }

        // Into the caller's buffer, nothing allocated: out holds at least
        // encoded_size(data.size()) characters, or max_decoded_size of the
        // text's size bytes — a smaller one is length_error. The
        // characters or the bytes written.
        SGCL_INLINE_HOT static size_t encode_to(span<char> out, span<const byte> data) {
            return detail::encode_into(detail::HexLower, out, reinterpret_cast<const uint8_t*>(data.data()), data.size());
        }

        // From characters read where they lie, no string made (a string, a
        // text slice, a literal, a std::string, a pointer: one overload,
        // DESIGN 642), as base64's
        SGCL_INLINE_HOT static expected<size_t, error> decode_to(span<byte> out, string_view text) {
            return detail::decode_to(detail::HexLower, out, text.data(), text.size());
        }

        // A writer that encodes what is written to it into out, in lower
        // case (close() leaves out open), and a reader of the bytes the
        // digits of in decode to, as base64's
        static encoder encoder_to(const io::writer& out);
        static decoder decoder_from(const io::reader& in);

        // Go's hex.Dump and hexdump -C without its closing line:
        //
        //     00000000  48 65 6c 6c 6f 2c 20 57  6f 72 6c 64 21 0a        |Hello, World!.|
        SGCL_API static string dump(span<const byte> data);

        // The bytes of a text, read where they lie
        SGCL_INLINE_HOT static string dump(string_view text) {
            return dump(detail::text_bytes(text));
        }

        // A writer that writes the dump of what is written to it into out,
        // a line as soon as its sixteen bytes are there; close() writes the
        // line that is short and leaves out open. A failure of out is kept
        // for good: every later write and close reports it
        static dumper dumper_to(const io::writer& out);
    };

    // The streams: handles of one word, the state made by encoder_to and
    // decoder_from (detail/codec.h: WriterHandle, ReaderHandle)
    class hex::encoder final
    : public detail::WriterHandle<hex::encoder, detail::CodecWriter<detail::Radix<4>>> {
    public:
        using WriterHandle::WriterHandle;
    };

    class hex::decoder final
    : public detail::ReaderHandle<hex::decoder, detail::CodecReader<detail::Radix<4>>> {
    public:
        using ReaderHandle::ReaderHandle;
    };

    SGCL_INLINE_HOT hex::encoder hex::encoder_to(const io::writer& out) {
        return detail::CodecAccess::make<encoder>(make_tracked<detail::CodecWriter<detail::Radix<4>>>(detail::HexLower, io::detail::kept(out, "encoding::hex::encoder", "writer")));
    }

    SGCL_INLINE_HOT hex::decoder hex::decoder_from(const io::reader& in) {
        return detail::CodecAccess::make<decoder>(make_tracked<detail::CodecReader<detail::Radix<4>>>(detail::HexLower, io::detail::kept(in, "encoding::hex::decoder", "reader")));
    }

    namespace detail {
        // The state of hex::dumper: a line of sixteen bytes, written out as
        // `hexdump -C` does once it is full
        class HexDumperState final
        : public io::mixin::writer<HexDumperState> {
        public:
            using families = sgcl::families<io::family::writer>;

            using io::mixin::writer<HexDumperState>::write;
            using io::mixin::writer<HexDumperState>::async_write;

            SGCL_INLINE_HOT explicit HexDumperState(const io::writer& out) noexcept
            : _out(out), _block(make_tracked<CodecBlock>()) {
            }

            SGCL_API expected<size_t, io::error> write(span<const byte> data);

            SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept;

            SGCL_API expected<void, io::error> close();

            SGCL_API async::task<expected<void, io::error>> async_close() noexcept;

            SGCL_INLINE_HOT bool is_closed() const noexcept {
                return _closed;
            }

        private:
            SGCL_INLINE_HOT char* _chars() const noexcept {
                return reinterpret_cast<char*>(_block->data());
            }

            SGCL_INLINE_HOT slice<const byte> _chunk(size_t n) const noexcept {
                return slice<const byte>(_block, _block->data(), n);
            }

            // The same for a synchronous write, which keeps nothing of it
            SGCL_INLINE_HOT span<const byte> _span(size_t n) const noexcept {
                return span<const byte>(_block->data(), n);
            }

            // The whole lines the input from p makes, into the block while it
            // has room for one; bytes short of a line wait for the next write
            SGCL_API size_t _fill(const uint8_t*& p, const uint8_t* end) noexcept;

            SGCL_INLINE_HOT size_t _final() noexcept {
                if (_n == 0) {
                    return 0;
                }
                char* o = detail::dump_line(_chars(), _offset, _line, _n);
                _offset += _n;
                _n = 0;
                return size_t(o - _chars());
            }

            io::writer _out;
            tracked_ptr<CodecBlock> _block;
            uint64_t _offset = 0;
            uint8_t _line[16] {};
            uint8_t _n = 0;
            optional<io::error> _error;   // the first failure of the writer under it, for good
            bool _closed = false;
        };
    }

    // The dumper as a handle of one word, the state made by dumper_to
    class hex::dumper final
    : public detail::WriterHandle<hex::dumper, detail::HexDumperState> {
    public:
        using WriterHandle::WriterHandle;
    };

    SGCL_INLINE_HOT hex::dumper hex::dumper_to(const io::writer& out) {
        return detail::CodecAccess::make<dumper>(make_tracked<detail::HexDumperState>(io::detail::kept(out, "encoding::hex::dumper", "writer")));
    }
}

// The streams of the codec are handles: a stream made of one binds its state
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<encoding::hex::encoder> = true;

    template<>
    struct EmptyHandle<encoding::hex::encoder> {
        static constexpr const char* name = "encoding::hex::encoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::hex::decoder> = true;

    template<>
    struct EmptyHandle<encoding::hex::decoder> {
        static constexpr const char* name = "encoding::hex::decoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::hex::dumper> = true;

    template<>
    struct EmptyHandle<encoding::hex::dumper> {
        static constexpr const char* name = "encoding::hex::dumper";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::hex::decoder) == 8);
    static_assert(alignof(sgcl::encoding::hex::decoder) == 8);
    static_assert(sizeof(sgcl::encoding::hex::dumper) == 8);
    static_assert(alignof(sgcl::encoding::hex::dumper) == 8);
    static_assert(sizeof(sgcl::encoding::hex::encoder) == 8);
    static_assert(alignof(sgcl::encoding::hex::encoder) == 8);
}
#endif
// ABI layout end

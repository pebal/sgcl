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
#include <sgcl/encoding/detail/text_buffer.h>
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
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        inline constexpr char QpHex[] = "0123456789ABCDEF";

        SGCL_INLINE_HOT constexpr int qp_hex_value(uint8_t c) noexcept {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        }

        // The encoding of RFC 2045 §6.7 as a machine fed in pieces: a byte
        // of 33 to 126 but '=' as itself, every other as =XX (capitals), a
        // space or a tab as itself but before a line break or the end
        // (rule 3), lines of at most 76 characters with '=' at the end of
        // a line broken by the encoding (rule 5). Text: a line break of
        // the input (CRLF, or LF alone) is CRLF, a CR alone =0D. Binary:
        // CR and LF are bytes as any other, =0D and =0A.
        struct QpEncoder {
            bool binary = false;
            bool pending_cr = false;
            int pending_ws = -1;    // a space or a tab whose fate the next byte decides
            unsigned column = 0;

            static constexpr unsigned MaxLine = 75;   // and the soft break's '=': 76

            template<class Out>
            SGCL_INLINE_HOT void _room(Out& out, unsigned n) noexcept {
                if (column + n > MaxLine) {
                    out += "=\r\n";
                    column = 0;
                }
                column += n;
            }

            template<class Out>
            SGCL_INLINE_HOT void _literal(Out& out, char c) noexcept {
                _room(out, 1);
                out += c;
            }

            template<class Out>
            SGCL_INLINE_HOT void _escaped(Out& out, uint8_t c) noexcept {
                _room(out, 3);
                char e[3] = {'=', QpHex[c >> 4], QpHex[c & 15]};
                out.append(e, 3);
            }

            template<class Out>
            SGCL_INLINE_HOT void _break(Out& out) noexcept {
                if (pending_ws >= 0) {
                    _escaped(out, uint8_t(pending_ws));
                    pending_ws = -1;
                }
                out += "\r\n";
                column = 0;
            }

            // Into a call's own text (std::string: qp_encode, a mail's
            // part) or a holder's counted buffer (CharBuffer: the encoder's
            // stream, DESIGN 1418)
            SGCL_API void feed(const uint8_t* p, size_t n, std::string& out) noexcept;
            SGCL_API void feed(const uint8_t* p, size_t n, CharBuffer& out) noexcept;

            SGCL_API void finish(std::string& out) noexcept;
            SGCL_API void finish(CharBuffer& out) noexcept;

            // The bodies of both forms (src/encoding/quoted_printable.cpp)
            template<class Out>
            void _feed(const uint8_t* p, size_t n, Out& out) noexcept;
            template<class Out>
            void _finish(Out& out) noexcept;
        };

        // The decoding as a machine fed in pieces: =XX in either case, '='
        // at the end of a line (after the white space a transport may add)
        // joins it to the next, the white space at the end of a line is
        // dropped (§6.7 rule 3: the transport's, not the text's), a line
        // break kept as it came (CRLF or LF). Strict, '=' before anything
        // else is invalid_escape at the '='; lenient, it stands for itself
        // as the RFC's note on robust decoders has it (Python's quopri).
        struct QpDecoder {
            bool lenient = false;
            enum : uint8_t { Plain, Eq, EqHex, EqSpace, EqCr } state = Plain;
            int hi = 0;
            bool pending_cr = false;
            std::string ws;            // the white space that may end the line
            std::string eq_ws;         // the white space after a '='
            uint64_t offset = 0;       // of the byte now fed, for the error
            uint64_t eq_at = 0;
            optional<error> failed;

            static constexpr size_t MaxPendingSpace = 4096;   // longer runs are the text's, written out

            template<class Out>
            SGCL_INLINE_HOT void _flush_ws(Out& out) noexcept {
                if (!ws.empty()) {
                    out += ws;
                    ws.clear();
                }
            }

            template<class Out>
            SGCL_INLINE_HOT void _flush_cr(Out& out) noexcept {
                if (pending_cr) {
                    out += '\r';
                    pending_cr = false;
                }
            }

            // The '=' that started an escape stands for itself (lenient),
            // with what came after it; false: strict, the error set
            template<class Out>
            bool _bad_escape(Out& out) noexcept;

            // false when the input is refused (failed). Into a call's own
            // text (std::string: qp_decode, a mail's part, an IMAP word) or
            // a holder's counted buffer (CharBuffer: the decoder's stream,
            // DESIGN 1418)
            SGCL_API bool feed(const uint8_t* p, size_t n, std::string& out) noexcept;
            SGCL_API bool feed(const uint8_t* p, size_t n, CharBuffer& out) noexcept;

            // The end of the input: the white space at its end dropped, a
            // '=' at the very end a soft break (or with white space after
            // it), an escape cut short unexpected_end (strict) or itself
            SGCL_API bool finish(std::string& out) noexcept;
            SGCL_API bool finish(CharBuffer& out) noexcept;

            // The bodies of both forms (src/encoding/quoted_printable.cpp)
            template<class Out>
            bool _feed(const uint8_t* p, size_t n, Out& out) noexcept;
            template<class Out>
            bool _finish(Out& out) noexcept;
        };

        template<bool Encode>
        class QpWriter
        : public io::mixin::writer<QpWriter<Encode>> {
        public:
            using families = sgcl::families<io::family::writer>;

            using io::mixin::writer<QpWriter<Encode>>::write;
            using io::mixin::writer<QpWriter<Encode>>::async_write;

            QpWriter(bool binary, const io::writer& out) noexcept
            : _out(out) {
                _enc.binary = binary;
            }

            // The write encoded a piece of an io block at a time, each
            // piece's text written out before the next (as CodecWriter):
            // the writer holds one piece's text (about 3 x 8 KiB at most)
            // whatever the size of the write
            expected<size_t, io::error> write(span<const byte> data) {
                if (auto e = _check()) {
                    return io::detail::fail(*e);
                }
                auto p = reinterpret_cast<const uint8_t*>(data.data());
                size_t left = data.size();
                do {
                    const size_t n = std::min(left, Piece);
                    _buf.clear();
                    _enc.feed(p, n, _buf);
                    if (auto w = _put(); !w) {
                        return io::detail::fail(w);
                    }
                    p += n;
                    left -= n;
                } while (left);
                return data.size();
            }

            async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
                if (auto e = _check()) {
                    co_return io::detail::fail(*e);
                }
                auto p = reinterpret_cast<const uint8_t*>(data.data());
                size_t left = data.size();
                do {
                    const size_t n = std::min(left, Piece);
                    _buf.clear();
                    _enc.feed(p, n, _buf);
                    if (!_buf.empty()) {
                        auto w = co_await _out.async_write(string(_buf.view()));
                        if (!w) {
                            _error = w.error();
                            _buf.clear_keeping(0);   // the writer's first error ends its work (RULES 3.6 e)
                            co_return io::detail::fail(w);
                        }
                    }
                    p += n;
                    left -= n;
                } while (left);
                co_return data.size();
            }

            expected<void, io::error> close() {
                if (_closed) {
                    return {};
                }
                if (_error) {
                    return io::detail::fail(*_error);
                }
                _closed = true;
                _buf.clear();
                _enc.finish(_buf);
                auto w = _put();
                _buf.clear_keeping(0);   // the work ended: the piece's block given back (RULES 3.6 e)
                if (!w) {
                    return io::detail::fail(w);
                }
                return {};
            }

            async::task<expected<void, io::error>> async_close() noexcept {
                if (_closed) {
                    co_return expected<void, io::error>();
                }
                if (_error) {
                    co_return io::detail::fail(*_error);
                }
                _closed = true;
                _buf.clear();
                _enc.finish(_buf);
                const string last = _buf.empty() ? string() : string(_buf.view());
                _buf.clear_keeping(0);   // the work ended: the piece's block given back before the write (RULES 3.6 e)
                if (!last.empty()) {
                    auto w = co_await _out.async_write(last);
                    if (!w) {
                        _error = w.error();
                        co_return io::detail::fail(w);
                    }
                }
                co_return expected<void, io::error>();
            }

            SGCL_INLINE_HOT bool is_closed() const noexcept {
                return _closed;
            }

        private:
            optional<io::error> _check() const noexcept {
                if (_error) {
                    return _error;
                }
                if (_closed) {
                    return io::error(io::errc::closed, "write", "quoted-printable");
                }
                return nullopt;
            }

            expected<void, io::error> _put() {
                if (_buf.empty()) {
                    return {};
                }
                auto w = _out.write(span<const byte>(reinterpret_cast<const byte*>(_buf.data()), _buf.size()));
                if (!w) {
                    _error = w.error();
                    _buf.clear_keeping(0);   // the writer's first error ends its work: the block given back (RULES 3.6 e)
                    return io::detail::fail(w);
                }
                return {};
            }

            static constexpr size_t Piece = config::io_buffer_size;

            io::writer _out;
            QpEncoder _enc;
            // one piece's encoding, Piece (8 KB) of input at most, about 3 x
            // 8 KB: counted plain memory (the writer is a state the collector
            // destroys, made by encoder::wrap; RULES 3.6 e, DESIGN 1418),
            // given back at the close and at the first error
            // (EncodingCountedHolders.AQuotedPrintableEncodersBufferIsCounted,
            // AQuotedPrintableEncoderClosedGivesItsBufferBack)
            CharBuffer _buf;
            optional<io::error> _error;
            bool _closed = false;
        };

        class QpReader
        : public io::mixin::reader<QpReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_API QpReader(bool lenient, const io::reader& in) noexcept;

            SGCL_API expected<size_t, io::error> read(span<byte> buffer);

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> buffer) noexcept;

            SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
                return _error;
            }

        private:
            // What there is to give, or nothing: more input wanted
            SGCL_API optional<expected<size_t, io::error>> _give(span<byte> buffer);

            SGCL_API void _received(const expected<size_t, io::error>& r);

            io::reader _in;
            tracked_ptr<CodecBlock> _block;
            QpDecoder _dec;   // plain: the white space pending at a line's end, at most MaxPendingSpace (4 KB) a run (DESIGN 886)
            // one block's decoding, at most a CodecBlock (8 KB): counted plain
            // memory (the reader is a state the collector destroys, made by
            // decoder::wrap; RULES 3.6 e, DESIGN 1418), given back at the end
            // of the input and at an error
            // (EncodingCountedHolders.AQuotedPrintableDecodersBufferIsCounted,
            // AQuotedPrintableDecoderReadToItsEndGivesItsBufferBack)
            CharBuffer _out;
            size_t _at = 0;
            bool _eof = false;
            optional<error> _error;
        };

        // The decoded bytes of a whole text
        SGCL_API expected<vector<byte>, error> qp_decode(const char* p, size_t n, bool lenient) noexcept;

        SGCL_API string qp_encode(const uint8_t* p, size_t n, bool binary);
    }

    // Quoted-printable (RFC 2045 §6.7): text that is mostly ASCII kept
    // readable, the other bytes as =XX, lines of at most 76 characters
    // broken with a '=' at the end; the transfer encoding of a mail's text
    // that is not plain ASCII. A codec is a value, as base64's: the text
    // form (a line break of the input, CRLF or LF, is a line break of the
    // output), binary() (CR and LF are bytes like the others), strict
    // decoding (a '=' before anything but two hexadecimal digits or the
    // end of a line is invalid_escape) or lenient() (it stands for itself,
    // the robust decoder RFC 2045 recommends). The digits are written in
    // capitals and read in either case; the white space at the end of a
    // line is dropped on reading, as the transport may have added it.
    //
    //     quoted_printable::standard.encode("Grüße")   // "Gr=C3=BC=C3=9Fe"
    //
    // A member of encoding::family::binary_text with forms of its own: it encodes
    // lines, not groups of a radix, so it has no encode_to or sizes.
    class quoted_printable {
    public:
        using families = sgcl::families<encoding::family::binary_text>;
        using error = encoding::error;

        class encoder;
        class decoder;

        static const quoted_printable standard;

        SGCL_INLINE_HOT constexpr quoted_printable binary() const noexcept {
            return quoted_printable(true, _lenient);
        }

        SGCL_INLINE_HOT constexpr quoted_printable lenient() const noexcept {
            return quoted_printable(_binary, true);
        }

        SGCL_INLINE_HOT constexpr bool is_binary() const noexcept {
            return _binary;
        }

        SGCL_INLINE_HOT constexpr bool is_lenient() const noexcept {
            return _lenient;
        }

        SGCL_INLINE_HOT string encode(span<const byte> data) const {
            return detail::qp_encode(reinterpret_cast<const uint8_t*>(data.data()), data.size(), _binary);
        }

        // The bytes of a text, read where they lie (a string, a text slice,
        // a std::string, a literal, a std::string_view: RULES 4 "Text in");
        // the text and the bytes forms never tie
        SGCL_INLINE_HOT string encode(string_view text) const {
            return detail::qp_encode(reinterpret_cast<const uint8_t*>(text.data()), text.size(), _binary);
        }

        SGCL_INLINE_HOT expected<vector<byte>, error> decode(string_view text) const noexcept {
            return detail::qp_decode(text.data(), text.size(), _lenient);
        }

        // A writer that encodes what is written to it into out (close()
        // writes the white space held back at the end and leaves out
        // open), and a reader of the bytes the text of in decodes to
        encoder encoder_to(const io::writer& out) const;
        decoder decoder_from(const io::reader& in) const;

    private:
        SGCL_INLINE_HOT constexpr quoted_printable(bool binary, bool lenient) noexcept
        : _binary(binary), _lenient(lenient) {
        }

        bool _binary = false;
        bool _lenient = false;
    };

    inline constexpr quoted_printable quoted_printable::standard {false, false};

    class quoted_printable::encoder final
    : public detail::WriterHandle<quoted_printable::encoder, detail::QpWriter<true>> {
    public:
        using WriterHandle::WriterHandle;
    };

    class quoted_printable::decoder final
    : public detail::ReaderHandle<quoted_printable::decoder, detail::QpReader> {
    public:
        using ReaderHandle::ReaderHandle;
    };

    SGCL_INLINE_HOT quoted_printable::encoder quoted_printable::encoder_to(const io::writer& out) const {
        return detail::CodecAccess::make<encoder>(make_tracked<detail::QpWriter<true>>(_binary, io::detail::kept(out, "encoding::quoted_printable::encoder", "writer")));
    }

    SGCL_INLINE_HOT quoted_printable::decoder quoted_printable::decoder_from(const io::reader& in) const {
        return detail::CodecAccess::make<decoder>(make_tracked<detail::QpReader>(_lenient, io::detail::kept(in, "encoding::quoted_printable::decoder", "reader")));
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<encoding::quoted_printable::encoder> = true;

    template<>
    struct EmptyHandle<encoding::quoted_printable::encoder> {
        static constexpr const char* name = "encoding::quoted_printable::encoder";
    };

    template<>
    inline constexpr bool IsStreamHandle<encoding::quoted_printable::decoder> = true;

    template<>
    struct EmptyHandle<encoding::quoted_printable::decoder> {
        static constexpr const char* name = "encoding::quoted_printable::decoder";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::quoted_printable) == 2);
    static_assert(alignof(sgcl::encoding::quoted_printable) == 1);
    static_assert(sizeof(sgcl::encoding::quoted_printable::decoder) == 8);
    static_assert(alignof(sgcl::encoding::quoted_printable::decoder) == 8);
    static_assert(sizeof(sgcl::encoding::quoted_printable::encoder) == 8);
    static_assert(alignof(sgcl::encoding::quoted_printable::encoder) == 8);
}
#endif
// ABI layout end

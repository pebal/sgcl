//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/brotli_decode.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/brotli_encode.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstdint>
#include <stdexcept>

namespace sgcl::inline v1::compress {
    // Brotli (.br, RFC 7932): LZ77 with prefix codes chosen by context,
    // block types that switch them, and a static dictionary of words with
    // transforms; the format of HTTP's Content-Encoding: br and of WOFF2. The
    // levels are brotli's qualities: 0 to 11 as `brotli -q N` (11, the
    // command's default). A stream is the window's size and meta-blocks to
    // the last; it carries no checksum and no size.
    class brotli
    : public mixin::compressor<brotli> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        // How hard the compressor works, on brotli's scale: an int converts
        // to it, so that options take `{.level = 5}`; a value outside 0..11
        // is invalid_argument (in a constant, an error at compile time)
        class level {
        public:
            static constexpr int fastest = 0;      // brotli -q 0
            static constexpr int standard = 11;    // the brotli command's default
            static constexpr int smallest = 11;    // brotli -q 11

            SGCL_INLINE_HOT constexpr level() noexcept
            : _value(standard) {
            }

            SGCL_INLINE_HOT constexpr level(int n)
            : _value(n) {
                if (n < 0 || n > 11) {
                    throw std::invalid_argument("compress::brotli::level: 0..11");
                }
            }

            SGCL_INLINE_HOT constexpr int value() const noexcept {
                return _value;
            }

            friend constexpr bool operator==(level a, level b) noexcept = default;

        private:
            int _value;
        };

        struct options {
            brotli::level level;
            uint8_t window_log = 22;   // a window of 2^window_log - 16 bytes, 10..24 (brotli's lgwin)
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // One stream. Options out of range are the program's mistake:
        // std::invalid_argument (the writer's first write reports it as
        // errc::invalid_argument)
        SGCL_API static vector<byte> compress(span<const byte> data, const options& o);

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        // The stream to its last meta-block, up to the limit's size; its
        // window held against max_memory; bytes after its end are corrupt
        // data (a stream has no frame for another to follow)
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;

    private:
        SGCL_API static vector<byte> _compress(span<const byte> data, const options& o) noexcept;
    };

    // What is written, compressed into out as one brotli stream, a
    // meta-block at a time; flush() writes the meta-blocks so far and an
    // empty metadata block that ends on a byte, so that a reader can decode
    // everything written. The first failure — of out, or of options out of
    // range — is kept: every write and close after it gives it at once and
    // writes nothing, so a stream may be written freely and checked once, at
    // the close, which writes the last meta-block and leaves out open.
    class brotli::writer final
    : public detail::CodecWriter<brotli::writer, detail::BrotliFrameEncoder, brotli::options> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using CodecWriter::CodecWriter;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : CodecWriter(out, options{}) {
        }

        SGCL_INLINE_HOT writer(const io::writer& out, const options& o)
        : CodecWriter(out, o) {
        }
    };

    // What the data read from in decompresses to. It reads its input up to 32 KB
    // at a time (1 KB first, then 8 KB and 32 KB after reads that fill it),
    // so it may read past the end of the brotli data, and stops
    // at the stream's end. The reader holds the stream's window and 256 KB,
    // grown with the output from 16 KB; a failure is the error of the read
    // that reaches it and of every read after, last_error() the whole of it.
    class brotli::reader final
    : public detail::CodecReader<brotli::reader, detail::BrotliDecoder, detail::NoOptions> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using CodecReader::CodecReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : CodecReader(in, detail::NoOptions {}, limits{}) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, const limits& l)
        : CodecReader(in, detail::NoOptions {}, l) {
        }
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::brotli::writer> = true;

    template<>
    struct EmptyHandle<compress::brotli::writer> {
        static constexpr const char* name = "compress::brotli::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::brotli::reader> = true;

    template<>
    struct EmptyHandle<compress::brotli::reader> {
        static constexpr const char* name = "compress::brotli::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/brotli.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::BrotliFrameEncoder, compress::brotli::options>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::BrotliDecoder, compress::detail::NoOptions>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::brotli::writer) == 8);
    static_assert(alignof(sgcl::compress::brotli::writer) == 8);
    static_assert(sizeof(sgcl::compress::brotli::reader) == 8);
    static_assert(alignof(sgcl::compress::brotli::reader) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/bzip2_encode.h>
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

#include <stdexcept>

namespace sgcl::inline v1::compress::detail {
    // Bzip2Decoder as CodecReader's decoder (src/compress/bzip2.cpp)
    struct Bzip2StreamDecoder;
}

namespace sgcl::inline v1::compress {
    // bzip2 1.0 (.bz2 files, .tar.bz2): the data in blocks of up to 900 KB,
    // each sorted by the Burrows-Wheeler transform and coded with Huffman
    // codes, both ways. Streams one after another (cat a.bz2 b.bz2, and what
    // pbzip2 writes) are read as one; data after the last that is not
    // another stream is an error. Randomised blocks, which bzip2 stopped
    // writing in 0.9.5, are errc::unsupported, as Go refuses them.
    class bzip2
    : public mixin::compressor<bzip2> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        // The block size in 100 KB, as `bzip2 -1` .. `-9`: an int converts
        // to it, so that options take `{.level = 1}`; a value outside 1..9
        // is invalid_argument (in a constant, an error at compile time)
        class level {
        public:
            static constexpr int fastest = 1;     // bzip2 -1: blocks of 100 KB
            static constexpr int standard = 9;    // the bzip2 command's default
            static constexpr int smallest = 9;    // blocks of 900 KB

            SGCL_INLINE_HOT constexpr level() noexcept
            : _value(standard) {
            }

            SGCL_INLINE_HOT constexpr level(int n)
            : _value(n) {
                if (n < 1 || n > 9) {
                    throw std::invalid_argument("compress::bzip2::level: 1..9");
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
            bzip2::level level;
        };

        class writer;
        class reader;

        // One stream of blocks of the level's size
        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        SGCL_API static vector<byte> compress(span<const byte> data, const options& o) noexcept;

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        // Every stream, one after another, up to the limit
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;
    };

    // What the data read from in decompresses to, every stream of it. It
    // reads its input up to 32 KB at a time (1 KB first, then 8 KB and 32 KB
    // after reads that fill it), so it may read past the end of the bzip2 data.
    // A block comes out only when the whole of it has been read (the
    // transform needs all of it): a stream's first bytes wait for up to 900
    // KB of the data. A read decodes into the caller's buffer directly; the
    // task's form does it in portions of 64 KB with a yield between them. A
    // failure is the error of the read that reaches it and of every read
    // after, last_error() the whole of it. A handle of one word (DESIGN
    // 872): a copy is the same reader, a moved-from reader the same reader;
    // a default-constructed one is empty
    class bzip2::reader final
    : public detail::CodecReader<bzip2::reader, detail::Bzip2StreamDecoder, detail::NoOptions> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using CodecReader::CodecReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : CodecReader(in, detail::NoOptions{}, limits{}) {
        }
    };

    // What is written, compressed into out as a bzip2 stream, a block of the
    // level's size at a time; flush() ends the block and the stream (bzip2
    // has no way to end a block on a byte inside one), and the next write
    // begins another stream, which bzip2 -d and the reader read on as one.
    // The first failure of out is kept: every write and close after it gives
    // it at once and writes nothing, so a stream may be written freely and
    // checked once, at the close, which writes the last block and the end of
    // the stream and leaves out open.
    class bzip2::writer final
    : public detail::CodecWriter<bzip2::writer, detail::Bzip2Encoder, bzip2::options> {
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
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::bzip2::reader> = true;

    template<>
    struct EmptyHandle<compress::bzip2::reader> {
        static constexpr const char* name = "compress::bzip2::reader";
    };

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::Bzip2StreamDecoder, compress::detail::NoOptions>>() noexcept;

    template<>
    inline constexpr bool IsStreamHandle<compress::bzip2::writer> = true;

    template<>
    struct EmptyHandle<compress::bzip2::writer> {
        static constexpr const char* name = "compress::bzip2::writer";
    };

    // the states' tables, made by the library where the states are complete (src/compress/bzip2.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::Bzip2Encoder, compress::bzip2::options>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::bzip2::reader) == 8);
    static_assert(alignof(sgcl::compress::bzip2::reader) == 8);
    static_assert(sizeof(sgcl::compress::bzip2::writer) == 8);
    static_assert(alignof(sgcl::compress::bzip2::writer) == 8);
}
#endif
// ABI layout end

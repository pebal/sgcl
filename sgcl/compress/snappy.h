//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/snappy.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/text_bytes.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::compress {
    // Snappy: Google's byte-aligned LZ77 with no entropy coding and no
    // levels, made for speed. Two formats: the framing format (.sz, HTTP's
    // x-snappy-framed), chunks of up to 64 KB each with the masked CRC-32C
    // of its data, which compress, decompress and the streams speak; and the
    // block format alone, a varint of the length and the elements, which
    // LevelDB, Parquet, Cassandra, Prometheus and gRPC carry, as
    // compress_block and decompress_block. A framed stream may hold several
    // streams one after another; they are read as one.
    class snappy
    : public mixin::compressor<snappy> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        // Every chunk, every stream, up to the limit's size; every chunk's
        // checksum checked
        static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept {
            return detail::snappy_decompress_framed(detail::bytes(data), data.size(), l);
        }

        // The block format: what snappy::Compress makes. A block's length
        // is below 2^32 (the format's varint): 2^32 bytes or more is
        // std::invalid_argument
        SGCL_API static vector<byte> compress_block(span<const byte> data);

        // Text: its bytes where they lie (a string, a text slice, a
        // std::string, a literal, a std::string_view; as the provider's
        // compress takes it, DESIGN 967)
        SGCL_INLINE_HOT static vector<byte> compress_block(string_view text) {
            return compress_block(encoding::detail::text_bytes(text));
        }

        SGCL_API static expected<vector<byte>, error> decompress_block(span<const byte> data) noexcept;

        // A block: its length, from its head, checked against the limit
        // before anything is made; then exactly that many bytes
        static expected<vector<byte>, error> decompress_block(span<const byte> data, const limits& l) noexcept {
            return detail::snappy_decompress_block(detail::bytes(data), data.size(), l);
        }

        // The length a block decompresses to, read from its head
        // (snappy::GetUncompressedLength)
        SGCL_API static expected<uint64_t, error> decompressed_size(span<const byte> block) noexcept;
    };

    // What is written, compressed into out in the framing format, a chunk
    // of 64 KB at a time; flush() writes the chunk so far, so that a reader
    // can decode everything written. The first failure of out is kept:
    // every write and close after it gives it at once and writes nothing,
    // so a stream may be written freely and checked once, at the close,
    // which leaves out open.
    class snappy::writer final
    : public detail::CodecWriter<snappy::writer, detail::SnappyFramedEncoder, detail::NoOptions> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using CodecWriter::CodecWriter;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : CodecWriter(out, detail::NoOptions{}) {
        }
    };

    // What the framed data read from in decompresses to. It reads its input
    // up to 32 KB at a time (1 KB first, then 8 KB and 32 KB after reads
    // that fill it), so it may read past the end of the Snappy data. A
    // chunk comes out once the whole of it has been read; a failure is the
    // error of the read that reaches it and of every read after,
    // last_error() the whole of it.
    class snappy::reader final
    : public detail::CodecReader<snappy::reader, detail::SnappyFramedDecoder, detail::NoOptions> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using CodecReader::CodecReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : CodecReader(in, detail::NoOptions{}, limits{}) {
        }
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::snappy::writer> = true;

    template<>
    struct EmptyHandle<compress::snappy::writer> {
        static constexpr const char* name = "compress::snappy::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::snappy::reader> = true;

    template<>
    struct EmptyHandle<compress::snappy::reader> {
        static constexpr const char* name = "compress::snappy::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/snappy.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::SnappyFramedEncoder, compress::detail::NoOptions>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::SnappyFramedDecoder, compress::detail::NoOptions>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::snappy::writer) == 8);
    static_assert(alignof(sgcl::compress::snappy::writer) == 8);
    static_assert(sizeof(sgcl::compress::snappy::reader) == 8);
    static_assert(alignof(sgcl::compress::snappy::reader) == 8);
}
#endif
// ABI layout end

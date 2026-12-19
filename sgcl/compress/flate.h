//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

namespace sgcl::inline v1::compress {
    // DEFLATE (RFC 1951) with nothing around it: the data of zip, PNG and
    // HTTP's "deflate" as browsers read it. The whole of the data in memory
    // either way, or a stream each way: a writer that compresses what is
    // written to it into another writer, a reader of what the data read
    // from another reader decompresses to. A dictionary is data both sides
    // agree on in advance, which the first matches may refer to (Go's
    // NewWriterDict).
    class flate
    : public mixin::compressor<flate> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        struct options {
            compress::level level;
            slice<const byte> dictionary;
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        SGCL_API static vector<byte> compress(span<const byte> data, const options& o) noexcept;

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;

        // With the dictionary it was compressed with
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o, const limits& l) noexcept;
    };

    // What is written, compressed into out; flush() makes all of it
    // decodable at once, close() ends the stream and leaves out open. A
    // handle of one word (DESIGN 872): a copy is the same writer, a
    // moved-from writer the same writer; a default-constructed one is empty
    class flate::writer final
    : public detail::DeflateWriter<flate::writer, detail::FlateFormat> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using DeflateWriter::DeflateWriter;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : writer(out, options{}) {
        }

        SGCL_INLINE_HOT writer(const io::writer& out, const options& o)
        : DeflateWriter(out, o.level.value(), detail::FlateFormat(), o.dictionary) {
        }
    };

    // What the data read from in decompresses to. It may read past the end
    // of the DEFLATE data (it reads its input a block at a time): a format
    // with more after it gives the reader a limit_reader over its part. A
    // handle of one word, as the writer
    class flate::reader final
    : public detail::InflateReader<flate::reader, detail::FlateFormat> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using InflateReader::InflateReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : InflateReader(in, {}) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, const options& o)
        : InflateReader(in, o.dictionary) {
        }
    };
}

namespace sgcl::inline v1::compress::detail {
    // The reader's data read as Deflate64 (zip's method 9, 7z's 040109:
    // a window of 64 KB, longer matches), set before its first read; the
    // zip reader's and the tests' (a non-empty reader)
    SGCL_API void use_deflate64(const flate::reader& r) noexcept;
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::flate::writer> = true;

    template<>
    struct EmptyHandle<compress::flate::writer> {
        static constexpr const char* name = "compress::flate::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::flate::reader> = true;

    template<>
    struct EmptyHandle<compress::flate::reader> {
        static constexpr const char* name = "compress::flate::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/flate.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::FlateFormat>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::FlateFormat>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::flate::writer) == 8);
    static_assert(alignof(sgcl::compress::flate::writer) == 8);
    static_assert(sizeof(sgcl::compress::flate::reader) == 8);
    static_assert(alignof(sgcl::compress::flate::reader) == 8);
}
#endif
// ABI layout end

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
#include <sgcl/hash/adler32.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstdint>

namespace sgcl::inline v1::compress {
    // zlib (RFC 1950): DEFLATE between a two-byte header and the Adler-32
    // of the data; PNG's image data and PDF's streams. A stream made with
    // a preset dictionary names it by its Adler-32 (dictionary_id), and
    // reading it without that dictionary is errc::dictionary_required.
    class zlib
    : public mixin::compressor<zlib> {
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

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o, const limits& l) noexcept;

        // The Adler-32 of the dictionary a stream was made with, from its
        // header; nullopt for a stream made without one (or not zlib)
        SGCL_INLINE_HOT static optional<uint32_t> dictionary_id(span<const byte> data) noexcept {
            detail::ZlibFormat f;
            auto r = f.header(detail::bytes(data), data.size());
            return r.status == detail::Parsed::ok ? f.dictionary_id : nullopt;
        }

    private:
        SGCL_INLINE_HOT static detail::ZlibFormat _format(const options& o) noexcept {
            detail::ZlibFormat f;
            if (!o.dictionary.empty()) {
                hash::adler32 a;
                a.update(o.dictionary);
                f.dictionary_id = a.value();
            }
            return f;
        }

        friend class writer;
    };

    // What is written, compressed into out as a zlib stream. A handle of
    // one word (DESIGN 872): a copy is the same writer, a moved-from writer
    // the same writer; a default-constructed one is empty
    class zlib::writer final
    : public detail::DeflateWriter<zlib::writer, detail::ZlibFormat> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using DeflateWriter::DeflateWriter;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : writer(out, options{}) {
        }

        SGCL_INLINE_HOT writer(const io::writer& out, const options& o)
        : DeflateWriter(out, o.level.value(), zlib::_format(o), o.dictionary) {
        }
    };

    // A handle of one word, as the writer
    class zlib::reader final
    : public detail::InflateReader<zlib::reader, detail::ZlibFormat> {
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

        // The Adler-32 of the dictionary the stream asks for, once its
        // header is read (nullopt before, and for a stream with none)
        SGCL_API optional<uint32_t> dictionary_id() const;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::zlib::writer> = true;

    template<>
    struct EmptyHandle<compress::zlib::writer> {
        static constexpr const char* name = "compress::zlib::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::zlib::reader> = true;

    template<>
    struct EmptyHandle<compress::zlib::reader> {
        static constexpr const char* name = "compress::zlib::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/zlib.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::DeflateWriterState<compress::detail::ZlibFormat>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::InflateReaderState<compress::detail::ZlibFormat>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::zlib::writer) == 8);
    static_assert(alignof(sgcl::compress::zlib::writer) == 8);
    static_assert(sizeof(sgcl::compress::zlib::reader) == 8);
    static_assert(alignof(sgcl::compress::zlib::reader) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/lz4_frame.h>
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

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace sgcl::inline v1::compress {
    // LZ4 (.lz4): the frame format of lz4 1.6 and later, and the block
    // format alone. The fastest of the module's formats both ways, at a
    // lower ratio than DEFLATE: a byte-aligned LZ77 with no entropy coding.
    // The levels are lz4's own: 1 the fast compressor (the default), 2 two
    // tables, 3..9 hash chains (lz4hc), 10..12 an optimal parser, and -N
    // the fast one with acceleration N (lz4 --fast=N). The frame's options default to
    // what the lz4 command writes: blocks of 4 MB, independent, the
    // content's checksum. Frames one after another are read as one, as
    // lz4 -d reads them, skippable frames passed over, and the legacy
    // frames of lz4 -l read.
    class lz4
    : public mixin::compressor<lz4> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        // How hard the compressor works, on lz4's scale (1 fast, 2 two
        // tables, 3..9 chains, 10..12 the optimal parser, -N acceleration
        // N): an int converts to
        // it, so that options take `{.level = 9}`; a value outside
        // -65537..-1 and 1..12 is invalid_argument (in a constant, an error
        // at compile time)
        class level {
        public:
            static constexpr int fastest = -65537;   // the most acceleration (lz4 --fast=65537)
            static constexpr int standard = 1;       // lz4's default: one probe a position
            static constexpr int high = 9;           // lz4 -9, lz4hc's default
            static constexpr int smallest = 12;      // lz4 -12, the optimal parser at its fullest

            SGCL_INLINE_HOT constexpr level() noexcept
            : _value(standard) {
            }

            SGCL_INLINE_HOT constexpr level(int n)
            : _value(n) {
                if (n < -65537 || n > 12 || n == 0) {
                    throw std::invalid_argument("compress::lz4::level: 1..12, or -1..-65537 for acceleration");
                }
            }

            SGCL_INLINE_HOT constexpr int value() const noexcept {
                return _value;
            }

            friend constexpr bool operator==(level a, level b) noexcept = default;

        private:
            int _value;
        };

        // The largest block of a frame (its BD byte): what a reader holds
        // at once, and the unit a writer compresses
        enum class block_size : uint8_t {
            kb64 = 4,
            kb256 = 5,
            mb1 = 6,
            mb4 = 7
        };

        struct options {
            lz4::level level;
            lz4::block_size block_size = lz4::block_size::mb4;
            bool linked_blocks = false;      // a block may refer to the 64 KB before it (lz4 -BD)
            bool block_checksum = false;     // the XXH32 of every block (lz4 -BX)
            bool content_checksum = true;    // the XXH32 of the content, at the end
            slice<const byte> dictionary;    // compressed against its last 64 KB; read with the same bytes
            uint32_t dictionary_id = 0;      // written in the header when not 0; read: checked when both are
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // One frame, the content's size in its header. Options out of range
        // are the program's mistake: std::invalid_argument (the writer's
        // first write reports it as errc::invalid_argument)
        SGCL_API static vector<byte> compress(span<const byte> data, const options& o);

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o) noexcept;

        // Every frame, one after another, up to the limit's size; every
        // checksum the frames carry checked. Of the options only the
        // dictionary and its id are read
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o, const limits& l) noexcept;

        // The block format alone: no header, no checksum, no size, what
        // LZ4_compress_default and LZ4_compress_HC make. Of the options the
        // level and the dictionary are read. More than 0x7E000000 bytes
        // (LZ4_MAX_INPUT_SIZE) is std::invalid_argument, as the reference
        // refuses them: a block's 32-bit positions do not reach past it
        SGCL_API static vector<byte> compress_block(span<const byte> data);

        SGCL_API static vector<byte> compress_block(span<const byte> data, const options& o);

        // A block of the block format, into at most max_size bytes (the
        // size the caller kept beside it, as LZ4_decompress_safe's
        // capacity): more is errc::too_large
        SGCL_API static expected<vector<byte>, error> decompress_block(span<const byte> data, size_t max_size) noexcept;

        SGCL_API static expected<vector<byte>, error> decompress_block(span<const byte> data, size_t max_size, const options& o) noexcept;

    private:
        SGCL_API static vector<byte> _compress(span<const byte> data, const options& o) noexcept;
    };

    // What is written, compressed into out as one LZ4 frame, a block at a
    // time (the options' block size); flush() writes the block so far, so
    // that a reader can decode everything written. The first failure — of
    // out, or of options out of range — is kept: every write and close
    // after it gives it at once and writes nothing, so a stream may be
    // written freely and checked once, at the close, which writes the end
    // mark and the content's checksum and leaves out open.
    class lz4::writer final
    : public detail::CodecWriter<lz4::writer, detail::Lz4FrameEncoder, lz4::options> {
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

    // What the data read from in decompresses to, every frame of it. It
    // reads its input up to 32 KB at a time (1 KB first, then 8 KB and 32 KB
    // after reads that fill it), so it may read past the end of the LZ4
    // data. A block comes out once the whole of it has been read; a
    // failure is the error of the read that reaches it and of every read
    // after, last_error() the whole of it.
    class lz4::reader final
    : public detail::CodecReader<lz4::reader, detail::Lz4FrameDecoder, lz4::options> {
    public:
        using families = sgcl::families<family::stream_reader>;

        using CodecReader::CodecReader;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : CodecReader(in, options{}, limits{}) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, const options& o)
        : CodecReader(in, o, limits{}) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, const limits& l)
        : CodecReader(in, options{}, l) {
        }

        SGCL_INLINE_HOT reader(const io::reader& in, const options& o, const limits& l)
        : CodecReader(in, o, l) {
        }
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::lz4::writer> = true;

    template<>
    struct EmptyHandle<compress::lz4::writer> {
        static constexpr const char* name = "compress::lz4::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::lz4::reader> = true;

    template<>
    struct EmptyHandle<compress::lz4::reader> {
        static constexpr const char* name = "compress::lz4::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/lz4.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::Lz4FrameEncoder, compress::lz4::options>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::Lz4FrameDecoder, compress::lz4::options>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::lz4::writer) == 8);
    static_assert(alignof(sgcl::compress::lz4::writer) == 8);
    static_assert(sizeof(sgcl::compress::lz4::reader) == 8);
    static_assert(alignof(sgcl::compress::lz4::reader) == 8);
}
#endif
// ABI layout end

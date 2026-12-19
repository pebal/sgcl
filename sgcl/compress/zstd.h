//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/zstd_train.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_encode.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace sgcl::inline v1::compress {
    // Zstandard (.zst, RFC 8878): LZ77 with Huffman-coded literals and the
    // sequences coded by Finite State Entropy, the format of zstd and of
    // HTTP's Content-Encoding: zstd. The levels are zstd's own: 1..19 as the
    // command's -1..-19 (3 the default), 20..22 as --ultra, and negative
    // levels as --fast=N. A frame carries the content's size when it is
    // known and the XXH64 of the content; frames one after another are read
    // as one, skippable frames passed over, as zstd -d reads them. A
    // dictionary (zstd's format, from zstd --train, or raw content) is made
    // once and given to any number of calls and streams.
    class zstd
    : public mixin::compressor<zstd> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        // How hard the compressor works, on zstd's scale: an int converts to
        // it, so that options take `{.level = 19}`; a value outside
        // -131072..-1 and 1..22 is invalid_argument (in a constant, an error
        // at compile time)
        class level {
        public:
            static constexpr int fastest = -131072;   // zstd --fast=131072
            static constexpr int standard = 3;        // zstd's default
            static constexpr int smallest = 19;       // the most without --ultra
            static constexpr int ultra = 22;          // zstd --ultra -22

            SGCL_INLINE_HOT constexpr level() noexcept
            : _value(standard) {
            }

            SGCL_INLINE_HOT constexpr level(int n)
            : _value(n) {
                if (n < -131072 || n > 22 || n == 0) {
                    throw std::invalid_argument("compress::zstd::level: 1..22, or -1..-131072 for --fast");
                }
            }

            SGCL_INLINE_HOT constexpr int value() const noexcept {
                return _value;
            }

            friend constexpr bool operator==(level a, level b) noexcept = default;

        private:
            int _value;
        };

        // A dictionary: zstd's format (its id, its entropy tables, three
        // offsets and its content) or raw content (any other bytes, id 0).
        // A handle: a copy shares the dictionary, which is never changed
        class dictionary {
            friend struct detail::ZstdDictionaryAccess;

        public:
            dictionary() noexcept = default;

            // parse(bytes).value(): a damaged dictionary of zstd's format
            // throws bad_expected_access<compress::error>
            explicit dictionary(span<const byte> bytes)
            : dictionary(parse(bytes).value()) {
            }

            SGCL_API static expected<dictionary, error> parse(span<const byte> bytes) noexcept;

            // The id the dictionary names itself by; 0 for raw content or none
            SGCL_INLINE_HOT uint32_t id() const noexcept {
                return _state ? _state->id : 0;
            }

            // The bytes of its content
            SGCL_INLINE_HOT size_t size() const noexcept {
                return _state ? _state->content_size() : 0;
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return !_state;
            }

            // The dictionary's bytes as it was made from them, or as train
            // made them: zstd's format (or raw content), what a file keeps
            // and zstd -D reads
            SGCL_API vector<byte> bytes() const noexcept;

            // What train takes besides the samples and the size
            struct train_options {
                uint32_t id = 0;   // the dictionary's id; 0: a random one in [32768, 2^31), as zstd picks it
                int level = 3;     // the level whose matches the entropy tables are counted from, 1..22
                unsigned k = 0;    // the segment's bytes, 16..2048; 0: searched (50 to 2000 in 5 steps, on a quarter of the samples held out)
                unsigned d = 8;    // the d-mer's bytes, 6 or 8
            };

            // A dictionary of zstd's format of at most `size` bytes (256 at
            // least; 110 KB as zstd --train), trained on the samples: records
            // of the kind it is to compress (JSON documents, rows, messages).
            // Fewer than 5 samples, samples of fewer than 8 bytes together, or
            // a size that leaves no room for the entropy tables (about 150 to
            // 300 bytes, more for samples of every byte value) and 8 bytes of
            // content, are errc::invalid_argument; options out of range and a
            // size under 256 are the program's mistake, std::invalid_argument
            static expected<dictionary, error> train(const vector<slice<const byte>>& samples, size_t size = 112640) {
                return train(samples, size, train_options{});
            }

            SGCL_API static expected<dictionary, error> train(const vector<slice<const byte>>& samples, size_t size, const train_options& o);

        private:
            tracked_ptr<detail::ZstdDictionaryData> _state;
        };

        struct options {
            zstd::level level;
            bool checksum = true;               // the XXH64 of the content, its low 32 bits at the end
            bool content_size = true;           // compress() writes the size (a writer cannot know it)
            uint8_t window_log = 0;             // a window of 2^window_log bytes, 10..31 (10..30 for a writer or with a dictionary); 0: the level's
            zstd::dictionary dictionary;
            bool write_dictionary_id = true;    // the dictionary's id in the frame, when it has one
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // One frame. Options out of range are the program's mistake:
        // std::invalid_argument (the writer's first write reports it as
        // errc::invalid_argument)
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
        // checksum checked; a frame's window held against max_memory. Of the
        // options only the dictionary is read
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const options& o, const limits& l) noexcept;

        // The content size a frame's header gives, if it gives one
        SGCL_API static optional<uint64_t> content_size(span<const byte> data) noexcept;

        // The id of the dictionary a frame's header names; 0 for none
        SGCL_API static uint32_t dictionary_id(span<const byte> data) noexcept;

    private:
        SGCL_API static vector<byte> _compress(span<const byte> data, const options& o) noexcept;
    };

    // What is written, compressed into out as one zstd frame, a block of up
    // to 128 KB at a time; flush() writes the blocks so far, so that a
    // reader can decode everything written. The first failure — of out, or
    // of options out of range — is kept: every write and close after it
    // gives it at once and writes nothing, so a stream may be written freely
    // and checked once, at the close, which writes the last block and the
    // checksum and leaves out open.
    class zstd::writer final
    : public detail::CodecWriter<zstd::writer, detail::ZstdFrameEncoder, zstd::options> {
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
    // after reads that fill it), so it may read past the end of the zstd
    // data. A block comes out once the whole of it has been read; the
    // reader holds twice the frame's window; a failure is the error of the
    // read that reaches it and of every read after, last_error() the whole
    // of it.
    class zstd::reader final
    : public detail::CodecReader<zstd::reader, detail::ZstdFrameDecoder, zstd::options> {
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
    inline constexpr bool IsStreamHandle<compress::zstd::writer> = true;

    template<>
    struct EmptyHandle<compress::zstd::writer> {
        static constexpr const char* name = "compress::zstd::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::zstd::reader> = true;

    template<>
    struct EmptyHandle<compress::zstd::reader> {
        static constexpr const char* name = "compress::zstd::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/zstd.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::ZstdFrameEncoder, compress::zstd::options>>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::ZstdFrameDecoder, compress::zstd::options>>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::zstd::writer) == 8);
    static_assert(alignof(sgcl::compress::zstd::writer) == 8);
    static_assert(sizeof(sgcl::compress::zstd::reader) == 8);
    static_assert(alignof(sgcl::compress::zstd::reader) == 8);
}
#endif
// ABI layout end

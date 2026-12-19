//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/xz_format.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/mixin/compressor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    // The states of xz::writer and xz::reader, the objects their handles
    // share (src/compress/xz_state.h, the library's alone)
    struct XzWriterState;
    struct XzReaderState;
}

namespace sgcl::inline v1::compress {
    // xz (.xz, .txz, .tar.xz): LZMA2 in the container of xz-file-format
    // 1.2 — blocks, an index of their sizes checked at the end, a check of
    // the data (CRC-32, CRC-64, SHA-256 or none), and before LZMA2 up to
    // three filters: a branch converter for machine code (x86, ARM,
    // ARM-Thumb, ARM64, PowerPC, SPARC, IA-64, RISC-V) and Delta. Streams
    // one after another, with zero bytes between them in fours, are read
    // as one, as xz reads them. The levels are xz's -0 to -9 and -e, as in
    // compress::lzma.
    class xz
    : public mixin::compressor<xz> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        enum class check : uint8_t {
            none = 0,
            crc32 = 1,
            crc64 = 4,
            sha256 = 10
        };

        // The branch converters: the processor the data's code is for
        enum class filter : uint8_t {
            x86,
            arm,
            armt,
            arm64,
            powerpc,
            sparc,
            ia64,
            riscv
        };

        struct options {
            compress::level level;
            bool extreme = false;
            xz::check check = xz::check::crc64;   // xz's default
            optional<xz::filter> bcj;             // a branch converter before LZMA2
            uint16_t delta = 0;                   // Delta's distance, 1..256, before LZMA2 (after the converter); 0: none
            uint32_t dictionary = 0;              // bytes, 4 KiB to 1.5 GiB; 0: the level's
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // Options out of range are the program's mistake: std::invalid_argument
        // (the writer's first write reports it as errc::invalid_argument).
        // One block, its sizes in its header.
        SGCL_API static vector<byte> compress(span<const byte> data, const options& o);

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        // Every stream, one after another, up to the limit's size; every
        // block's check, the index and the footers checked
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;

    private:
        friend class writer;
        friend class reader;
        friend struct detail::XzWriterState;
        friend struct detail::XzReaderState;

        static constexpr uint32_t MaxDictionary = uint32_t(3) << 29;

        struct Setup {
            detail::LzmaEncoderSettings lzma;
            detail::xz_format::Filter filters[4];
            size_t count = 0;
            detail::FilterChain chain;   // the encoding stages
            uint8_t check = 4;
        };

        SGCL_API static uint64_t _filter_id(xz::filter k) noexcept;

        SGCL_API static expected<Setup, const char*> _setup(const options& o) noexcept;

        // What a decoder takes because the header asks: the dictionary
        // (as large as the block, when its header gives its size), the
        // probabilities, the filters' buffer
        SGCL_INLINE_HOT static uint64_t _memory(uint32_t dictionary, uint64_t uncompressed) noexcept {
            uint64_t d = std::max(dictionary, detail::lzma_model::DictionaryMin);
            return std::min(d, uncompressed) + (uint64_t(0x300) << 4) * 2 + sizeof(detail::Lzma2Decoder) + detail::FilterChain::Capacity;
        }
    };

    // What is written, compressed into out as one stream of one block
    // (xz's single-threaded form, the sizes not in the block's header).
    // The work waits for a lookahead of about 4 KB beyond each position;
    // xz has no flush: nothing is decodable before close(), which writes
    // the rest, the block's check, the index and the footer, and leaves
    // out open. The first failure — of out, or of options out of range —
    // is kept: every write and close after it gives it at once and writes
    // nothing, so a stream may be written freely and checked once, at the
    // close. The encoder's memory is let go of at the close or the first
    // error. A handle of one word (DESIGN 872): a copy is the same writer,
    // a moved-from writer the same writer; a default-constructed one is
    // empty: every operation but operator bool and == throws
    // std::logic_error at the call, an async form before a task is made
    class xz::writer final
    : public io::mixin::writer<xz::writer> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using io::mixin::writer<xz::writer>::write;
        using io::mixin::writer<xz::writer>::async_write;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : writer(out, options{}) {
        }

        SGCL_API writer(const io::writer& out, const options& o);

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // The rest compressed, the block's check, the index and the
        // footer; out stays open. A second close does nothing.
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API bool is_closed() const;

        // The first failure, kept
        SGCL_API const optional<io::error>& last_error() const;

        // A new stream into out with the same settings: the encoder's
        // memory (the window, the tables) kept, made again after a close
        SGCL_API void reset(const io::writer& out) const;

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::XzWriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::XzWriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XzWriterState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XzWriterState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::XzWriterState> _s;
    };

    // What the data read from in decompresses to, every stream of it. A
    // block's dictionary is a window of its own, as large as the block's
    // header asks (or as the block, when the header gives its size), held
    // against limits.max_memory before it is taken. The block's check is
    // compared at its end, the index at the stream's; a failure is the
    // error of the read that reaches it and of every read after,
    // last_error() the whole of it. The reader reads its input up to 32 KB
    // at a time (1 KB first, then 8 KB and 32 KB after reads that fill
    // it), so it may read past the end of the xz data. The decoder and the
    // buffers are let go of at the end of the data, the first error or the
    // close. A handle of one word, as the writer
    class xz::reader final
    : public io::mixin::reader<xz::reader> {
    public:
        using families = sgcl::families<family::stream_reader>;

        reader() noexcept = default;

        SGCL_INLINE_HOT explicit reader(const io::reader& in)
        : reader(in, limits{}) {
        }

        SGCL_API reader(const io::reader& in, const limits& l);

        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // Closes in, as buffered_reader's close does; the decoder and the
        // buffers let go of, every later read io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API const optional<error>& last_error() const;

        // A new stream from in: the memory kept (made again after the end
        // of the last stream)
        SGCL_API void reset(const io::reader& in) const;

        // Whether this handle holds a reader
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same reader: the same state
        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::XzReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::XzReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XzReaderState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::XzReaderState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::XzReaderState> _s;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::xz::writer> = true;

    template<>
    struct EmptyHandle<compress::xz::writer> {
        static constexpr const char* name = "compress::xz::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::xz::reader> = true;

    template<>
    struct EmptyHandle<compress::xz::reader> {
        static constexpr const char* name = "compress::xz::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/xz.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::XzWriterState>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::XzReaderState>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::xz::writer) == 8);
    static_assert(alignof(sgcl::compress::xz::writer) == 8);
    static_assert(sizeof(sgcl::compress::xz::reader) == 8);
    static_assert(alignof(sgcl::compress::xz::reader) == 8);
}
#endif
// ABI layout end

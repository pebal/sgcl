//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/detail/stream.h>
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
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // The states of lzma::writer and lzma::reader, the objects their
    // handles share (src/compress/lzma_state.h, the library's alone)
    struct LzmaWriterState;
    struct LzmaReaderState;
}

namespace sgcl::inline v1::compress {
    // LZMA in its first file format, "LZMA alone" (.lzma, what `xz
    // --format=lzma` and `lzma` write): a header of 13 bytes — the
    // properties lc, lp and pb in one byte, the dictionary's size, the
    // size decompressed or all ones when it is not known — then the data
    // of the range coder, which ends with a marker when the size is not
    // known. The levels are xz's -0 to -9 (0 the fastest, 6 the default,
    // 9 the smallest) with its dictionaries of 256 KiB to 64 MiB; extreme
    // is its -e. compress() knows the size and writes it with no marker
    // (as the LZMA SDK does); a writer does not, and ends with the marker
    // (as xz does). Both are read by every decoder of the format.
    class lzma
    : public mixin::compressor<lzma> {
    public:
        using families = sgcl::families<family::compressor>;

        using error = compress::error;

        struct options {
            compress::level level;
            bool extreme = false;
            uint32_t dictionary = 0;   // bytes, 4 KiB to 1.5 GiB; 0: the level's
            uint8_t lc = 3;            // literal context bits, 0..8
            uint8_t lp = 0;            // literal position bits, 0..4
            uint8_t pb = 2;            // position bits, 0..4
        };

        class writer;
        class reader;

        static constexpr size_t HeaderSize = 13;

        SGCL_API static vector<byte> compress(span<const byte> data) noexcept;

        // Options out of range are the program's mistake: std::invalid_argument
        // (the writer's first write reports it as errc::invalid_argument)
        SGCL_API static vector<byte> compress(span<const byte> data, const options& o);

        // Text — a string, a text slice, a std::string, a literal, a
        // std::string_view: the provider's compress(string_view) and its
        // form with the options (mixin/compressor.h), the text's bytes
        // where they lie
        using compressor::compress;

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data) noexcept;

        // Up to the limit's size, with no more memory for the dictionary
        // than it allows; nothing after the data is read
        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, const limits& l) noexcept;

    private:
        friend class writer;
        friend class reader;
        friend struct detail::LzmaWriterState;
        friend struct detail::LzmaReaderState;

        // The encoder's settings of the options, or what is wrong with them
        SGCL_API static expected<detail::LzmaEncoderSettings, const char*> _settings(const options& o) noexcept;

        static constexpr uint32_t MaxDictionary = uint32_t(3) << 29;

        SGCL_INLINE_HOT static void _header(std::vector<uint8_t>& out, const detail::LzmaProperties& props, uint32_t dictionary, uint64_t size) noexcept {
            out.push_back(props.to_byte());
            detail::put_le32(out, dictionary);
            detail::put_le32(out, uint32_t(size));
            detail::put_le32(out, uint32_t(size >> 32));
        }

        // What the decoder needs besides its output: the literal
        // probabilities, and the dictionary when it is a window of its own
        SGCL_INLINE_HOT static uint64_t _memory(const detail::LzmaProperties& props, uint64_t size) noexcept {
            uint64_t dictionary = std::max(props.dictionary, detail::lzma_model::DictionaryMin);
            return std::min(dictionary, size) + uint64_t(props.literal_probs()) * 2 + sizeof(detail::LzmaDecoder);
        }

        // The header of the data: its properties and its size (UINT64_MAX:
        // not known); the memory it asks for held against the limit
        SGCL_API static optional<error> _parse_header(const uint8_t* p, size_t n, const limits& l, detail::LzmaProperties& props, uint64_t& size) noexcept;
    };

    // What is written, compressed into out. The stream's size is not
    // known ahead: the header says so, and close() writes the end marker
    // and the coder's last bytes, leaving out open. The work waits for a
    // lookahead of about 4 KB beyond each position (the parser prices the
    // bytes ahead of it), so output comes some way behind the input, and
    // LZMA has no flush: nothing is decodable before close(). The first
    // failure — of out, or of options out of range — is kept: every write
    // and close after it gives it at once and writes nothing, so a stream
    // may be written freely and checked once, at the close. The encoder's
    // memory is let go of at the close or the first error. A handle of one
    // word (DESIGN 872): a copy is the same writer, a moved-from writer the
    // same writer; a default-constructed one is empty: every operation but
    // operator bool and == throws std::logic_error at the call, an async
    // form before a task is made
    class lzma::writer final
    : public io::mixin::writer<lzma::writer> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using io::mixin::writer<lzma::writer>::write;
        using io::mixin::writer<lzma::writer>::async_write;

        writer() noexcept = default;

        SGCL_INLINE_HOT explicit writer(const io::writer& out)
        : writer(out, options{}) {
        }

        SGCL_API writer(const io::writer& out, const options& o);

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // The rest compressed, the end marker, the coder's last bytes; out
        // stays open. A second close does nothing.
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
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::LzmaWriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LzmaWriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzmaWriterState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzmaWriterState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LzmaWriterState> _s;
    };

    // What the data read from in decompresses to. The dictionary is a
    // window of its own, which grows with the data decoded, doubling, up to
    // as large as the header asks (or as the data, when the header gives
    // its size); that size is held against limits.max_memory at the first
    // read: more is errc::too_large. The reader reads its input up to 32
    // KB at a time (1 KB first, then 8 KB and 32 KB after reads that fill
    // it), so it may read past the end of the LZMA data. A failure
    // is the error of the read that reaches it and of every read after,
    // last_error() the whole of it. The decoder and the buffers are let go
    // of at the end of the data, the first error or the close. A handle of
    // one word, as the writer
    class lzma::reader final
    : public io::mixin::reader<lzma::reader> {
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

        // A new stream from in: the dictionary kept when it is large enough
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

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::LzmaReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LzmaReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzmaReaderState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzmaReaderState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LzmaReaderState> _s;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::lzma::writer> = true;

    template<>
    struct EmptyHandle<compress::lzma::writer> {
        static constexpr const char* name = "compress::lzma::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::lzma::reader> = true;

    template<>
    struct EmptyHandle<compress::lzma::reader> {
        static constexpr const char* name = "compress::lzma::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/lzma.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::LzmaWriterState>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::LzmaReaderState>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::lzma::writer) == 8);
    static_assert(alignof(sgcl::compress::lzma::writer) == 8);
    static_assert(sizeof(sgcl::compress::lzma::reader) == 8);
    static_assert(alignof(sgcl::compress::lzma::reader) == 8);
}
#endif
// ABI layout end

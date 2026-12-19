//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/family.h>
#include <sgcl/compress/limits.h>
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

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // LZW as GIF, TIFF and PDF use it, and Go's compress/lzw. The codes
    // below 2^w are the literals of w bits (the literal width, 2..8), 2^w
    // is clear (the table starts over), 2^w + 1 the end of the data, and
    // each code after the first since a clear makes a new one: the string
    // of the code before it and the first byte of its own. A code takes
    // w + 1 bits at the start and one more each time the next new code
    // reaches the next power of two, up to 12 bits (4096 codes). The codes
    // are packed least significant bit first (GIF) or most significant
    // first (TIFF, PDF).
    //
    // The width grows when the code just made is the first that needs the
    // wider width, not one code earlier: TIFF's "early change", which
    // libtiff writes, is not read here (Go does not either), and is left
    // for when a TIFF codec asks for it.
    inline constexpr uint32_t LzwMaxWidth = 12;
    inline constexpr uint32_t LzwCodes = 1u << LzwMaxWidth;

    SGCL_INLINE_HOT void lzw_check_width(int literal_width) {
        if (literal_width < 2 || literal_width > 8) {
            throw std::invalid_argument("compress::lzw: literal width outside 2..8");
        }
    }

    // The bits of the codes, into bytes
    struct LzwBitWriter {
        bool msb = false;
        uint32_t bits = 0;
        uint32_t count = 0;

        SGCL_API void put(uint32_t code, uint32_t width, std::vector<uint8_t>& out) noexcept;

        SGCL_INLINE_HOT void flush(std::vector<uint8_t>& out) noexcept {
            if (count) {
                out.push_back(msb ? uint8_t(bits << (8 - count)) : uint8_t(bits));
            }
            bits = 0;
            count = 0;
        }
    };

    // The compressor: the longest string the table has, its code out, and
    // a new code for that string and the byte after it. It starts with a
    // clear code, as Go's does and GIF readers expect, and when the next
    // new code would be the last one (4095) it sends a clear code in its
    // place and starts over — Go's choice, so that the two make the same
    // bytes. A decoder makes each code one code later than the compressor
    // (it needs the next code to know the byte), so the width the
    // compressor sets after making a code is the one the decoder reads the
    // next code with.
    class LzwEncoder {
    public:
        SGCL_INLINE_HOT LzwEncoder(bool msb, int literal_width) noexcept
        : _clear(1u << literal_width)
        , _literal_width(uint32_t(literal_width))
        , _slots(std::make_unique<uint32_t[]>(Slots)) {
            _out.msb = msb;
            _start_over();
        }

        // The bytes compressed into out; false at a byte the literal width
        // cannot hold (the bytes before it are compressed). In two steps a
        // block of input at a time: the strings looked up and the table
        // grown with no branch on whether a string was found (which data
        // does not let a processor predict), the codes gathered; then the
        // codes written at their widths. The string read so far and the
        // table are held in locals through the loop: a byte written into
        // out may alias any member, which would make every step reload them.
        SGCL_API bool write(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept;

        // A new stream with the same settings: the table cleared, nothing
        // of the old stream's string or bits kept
        SGCL_INLINE_HOT void reset() noexcept {
            _current = None;
            _started = false;
            _out.bits = 0;
            _out.count = 0;
            _start_over();
        }

        // The last string, the end code, and the last bits to a byte
        SGCL_API void finish(std::vector<uint8_t>& out) noexcept;

        // The plain memory the encoder holds besides its object: its table
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return Slots * sizeof(uint32_t);
        }

    private:
        static constexpr uint32_t None = UINT32_MAX;
        static constexpr uint32_t Slots = 16384;   // four times the codes: short probes, 64 KB within the first cache

        static constexpr size_t Block = 8192;         // the input gathered before its codes are written
        static constexpr uint16_t ClearMark = 0xFFFF; // among the gathered codes: a clear code, the table started over
        // The clear marks a block's codes can hold beside its code a byte:
        // a clear comes when the table fills, after at least 4096 - 258 =
        // 3838 new codes (literal width 8, the fewest codes between two
        // clears), so 3 in a block of 8192 bytes every one of which misses
        // the table (a de Bruijn sequence of order 2 over the 256 bytes)
        static constexpr size_t ClearGap = LzwCodes - ((1u << 8) + 2);
        static constexpr size_t BlockClears = (Block + ClearGap - 1) / ClearGap;
        static_assert(BlockClears == 3);

        // The codes gathered, each written at the width before the code it
        // makes (the width grows when the code made is the first that
        // needs the next one), a clear mark as the clear code at the width
        // then, the widths starting over
        SGCL_API void _emit(const uint16_t* codes, size_t n, std::vector<uint8_t>& out) noexcept;

        SGCL_INLINE_HOT void _start_over() noexcept {
            _width = _literal_width + 1;
            _next = _clear + 2;
            std::memset(_slots.get(), 0, Slots * sizeof(uint32_t));
        }

        // The slot a key starts its probe at. A slot holds the key above
        // the code; a code is never 0 there, as the first code made is
        // 2^w + 2.
        SGCL_INLINE_HOT static uint32_t _hash(uint32_t key) noexcept {
            return (key ^ key >> 8) & (Slots - 1);
        }

        uint32_t _clear;
        uint32_t _literal_width;
        uint32_t _width = 0;
        uint32_t _next = 0;
        uint32_t _current = None;   // the code of the string read so far
        bool _started = false;
        LzwBitWriter _out;
        std::unique_ptr<uint32_t[]> _slots;
    };

    enum class LzwStatus : uint8_t {
        need_input,   // every byte given was taken; more is needed
        need_room,    // the next string does not fit the output
        done,         // the end code was read
        failed
    };

    // The decompressor, resumable at any byte of its input and at any
    // string of its output. A string is kept as the code of the string one
    // byte shorter and its last byte, with its length and its first byte,
    // so that it is written from its end, into its place, at once. The
    // table ends at 4096 codes and stays full until a clear comes, adding
    // nothing (the "deferred clear" GIF encoders use; Go reads it the same
    // way).
    class LzwDecoder {
    public:
        errc error = errc::corrupt;
        const char* error_text = nullptr;

        SGCL_INLINE_HOT LzwDecoder(bool msb, int literal_width) noexcept
        : _msb(msb)
        , _clear(1u << literal_width)
        , _literal_width(uint32_t(literal_width)) {
            reset();
        }

        SGCL_API void reset() noexcept;

        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _pulled - _count / 8;
        }

        // The plain memory the decoder holds besides its object: none, its
        // tables lie in the object
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return 0;
        }

        // Decodes from [in, end) into out[pos, cap); final says that no
        // input follows end
        SGCL_API LzwStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;

    private:
        static constexpr uint32_t None = UINT32_MAX;

        SGCL_INLINE_HOT void _take() noexcept {
            _count -= _width;
            if (!_msb) {
                _bits >>= _width;
            }
        }

        SGCL_INLINE_HOT void _start_over() noexcept {
            _width = _literal_width + 1;
            _next = _clear + 2;
            _previous = None;
        }

        SGCL_API LzwStatus _fail(errc code, const char* text) noexcept;

        bool _msb;
        uint32_t _clear;
        uint32_t _literal_width;
        uint32_t _width = 0;
        uint32_t _next = 0;
        uint32_t _previous = None;
        uint64_t _bits = 0;
        uint32_t _count = 0;
        uint64_t _pulled = 0;
        bool _done = false;
        bool _failed = false;
        uint16_t _prefix[LzwCodes];
        uint8_t _suffix[LzwCodes];
        uint8_t _first[LzwCodes];
        uint16_t _length[LzwCodes];
    };
}

namespace sgcl::inline v1::compress::detail {
    // The states of lzw::writer and lzw::reader, the objects their handles
    // share (src/compress/lzw_state.h, the library's alone)
    struct LzwWriterState;
    struct LzwReaderState;
}

namespace sgcl::inline v1::compress {
    // LZW (Go's compress/lzw): GIF's codes least significant bit first,
    // TIFF's and PDF's most significant first, literals of 2 to 8 bits
    // (GIF's image data is 2..8, TIFF's and PDF's 8). A literal width
    // outside 2..8 is a mistake of the program, std::invalid_argument; a
    // byte the width cannot hold (5 with a width of 2) is invalid_argument
    // too, thrown by compress and the error of the writer's write.
    // Decompression stops at the end code; what follows it is not read.
    class lzw {
    public:
        using error = compress::error;

        // The order of the bits in the bytes: a value of the data's format
        enum class order : uint8_t {
            lsb,   // GIF
            msb    // TIFF, PDF
        };

        class writer;
        class reader;

        SGCL_API static vector<byte> compress(span<const byte> data, order o, int literal_width);

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, order o, int literal_width);

        SGCL_API static expected<vector<byte>, error> decompress(span<const byte> data, order o, int literal_width, const limits& l);
    };

    // What is written, compressed into out, 64 KB of input at a time (the
    // task's form yields between them); close() writes the end code and
    // leaves out open, as Go's does. LZW has no point to flush at short of
    // the end. A failure of out, or a byte the literal width cannot hold,
    // is kept for good (last_error()) until a reset. The encoder's memory
    // is let go of at the close or the first error. A handle of one word
    // (DESIGN 872): a copy is the same writer, a moved-from writer the
    // same writer; a default-constructed one is empty: every operation but
    // operator bool and == throws std::logic_error at the call, an async
    // form before a task is made
    class lzw::writer final
    : public io::mixin::writer<lzw::writer> {
    public:
        using families = sgcl::families<family::stream_writer>;

        using io::mixin::writer<lzw::writer>::write;
        using io::mixin::writer<lzw::writer>::async_write;

        writer() noexcept = default;

        // A width outside 2..8 is the program's mistake: std::invalid_argument
        SGCL_API writer(const io::writer& out, order o, int literal_width);

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // The end code; out stays open. A second close does nothing.
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API bool is_closed() const;

        // The first failure (of out, or a byte past the literal width), kept
        SGCL_API const optional<io::error>& last_error() const;

        // A new stream into out with the same order and width: the
        // encoder's memory (the table) kept, made again after a close,
        // nothing of the old stream carried over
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
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::LzwWriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LzwWriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzwWriterState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzwWriterState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LzwWriterState> _s;
    };

    // What the data read from in decompresses to, up to the end code. It
    // reads its input up to 16 KB at a time (1 KB first, then 8 KB and 16 KB
    // after reads that fill it), so it may read past the end code; a read
    // decodes up to 32 KB (the buffer it hands out from: 1 KB first, then
    // 8 KB and 32 KB). A failure
    // is the error of the read that reaches it and of every read after,
    // last_error() the whole of it. The decoder and the buffers are let go
    // of at the end of the data, the first error or the close. A handle of
    // one word, as the writer
    class lzw::reader final
    : public io::mixin::reader<lzw::reader> {
    public:
        using families = sgcl::families<family::stream_reader>;

        reader() noexcept = default;

        // A width outside 2..8 is the program's mistake: std::invalid_argument
        SGCL_API reader(const io::reader& in, order o, int literal_width);

        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // Closes in, as buffered_reader's close does; the decoder and the
        // buffers let go of, every later read io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API const optional<error>& last_error() const;

        // A new stream from in, with the same order and width: the
        // decoder's memory kept (made again after the end of the last stream)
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

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::LzwReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LzwReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzwReaderState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LzwReaderState>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LzwReaderState> _s;
    };
}

// The streams are handles: a stream made of one binds its state (io/detail/bind.h)
namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool IsStreamHandle<compress::lzw::writer> = true;

    template<>
    struct EmptyHandle<compress::lzw::writer> {
        static constexpr const char* name = "compress::lzw::writer";
    };

    template<>
    inline constexpr bool IsStreamHandle<compress::lzw::reader> = true;

    template<>
    struct EmptyHandle<compress::lzw::reader> {
        static constexpr const char* name = "compress::lzw::reader";
    };

    // the states' tables, made by the library where the states are complete (src/compress/lzw.cpp)
    template<>
    SGCL_API const WriterTable& writer_table<compress::detail::LzwWriterState>() noexcept;

    template<>
    SGCL_API const ReaderTable& reader_table<compress::detail::LzwReaderState>() noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::lzw::writer) == 8);
    static_assert(alignof(sgcl::compress::lzw::writer) == 8);
    static_assert(sizeof(sgcl::compress::lzw::reader) == 8);
    static_assert(alignof(sgcl::compress::lzw::reader) == 8);
}
#endif
// ABI layout end

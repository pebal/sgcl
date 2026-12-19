//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

// The streams of the formats written since the DEFLATE family — LZ4,
// Snappy, zstd, brotli, and bzip2's writer: one writer and one reader each,
// over an encoder and a decoder of the format, as xz's and bzip2's are.
//
// The encoder takes what is written and puts what it makes into the
// writer's managed output (block.h), which goes to the stream after every
// piece of 64 KB; it is made from the format's options, which it copies
// (a dictionary into plain memory: the encoder lives outside the managed
// heap), and says what is wrong with them, if anything, at the first
// write. Its interface:
//
//   static constexpr const char* name;              // "lz4": the stream's errors
//   explicit Encoder(const Options&) noexcept;
//   const char* setup_error() const noexcept;       // an option out of range, or nullptr
//   void start(ManagedOutput&) noexcept;            // the header
//   void write(const uint8_t*, size_t, ManagedOutput&) noexcept;
//   void flush(ManagedOutput&) noexcept;            // everything so far decodable
//   void finish(ManagedOutput&) noexcept;           // the end of the stream
//   void reset() noexcept;                          // a new stream, the same options
//
// The decoder is pushed: it takes every byte of input it is given (keeping
// what it cannot use yet) before it asks for more, and decodes into the
// caller's room. Its interface:
//
//   static constexpr const char* name;
//   Decoder(const Options&, const limits&) noexcept;
//   CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept;
//   errc error; const char* error_text;             // the failure, when decode says failed
//   uint64_t offset() const noexcept;               // the byte of the input where it stands
//   void reset() noexcept;                          // a new stream
namespace sgcl::inline v1::compress::detail {
    // The options of a format whose streams take none (Snappy)
    struct NoOptions {};

    enum class CodecStatus : uint8_t {
        done,         // the data ended, and nothing follows it
        need_input,   // every byte given was taken: more, please
        need_room,    // the room is full
        failed
    };

    // A whole decompress in memory through a pushed decoder (where the
    // format has no direct road of its own, or a case it does not take):
    // the result grows by doubling up to one byte past the limit, from the
    // guess (1 KiB at least: a floor of 64 KiB made 40 samples of a few
    // bytes decompressed with a dictionary take 5 MB)
    template<class Decoder>
    expected<vector<byte>, error> decompress_with(Decoder& d, const uint8_t* p, size_t n, const limits& l, size_t guess) noexcept {
        const uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        size_t capacity = size_t(std::min<uint64_t>(std::max<uint64_t>(guess, 1 << 10), ceiling));
        vector<byte> result;
        sgcl::detail::VectorOverwrite::resize(result, capacity);   // every byte written before it is returned: resize(pos) below
        const uint8_t* in = p;
        const uint8_t* end = p + n;
        size_t pos = 0;
        for (;;) {
            auto st = d.decode(in, end, true, reinterpret_cast<uint8_t*>(result.data()), pos, capacity);
            if (st == CodecStatus::done) {
                break;
            }
            if (st == CodecStatus::failed) {
                return unexpected<error>(error(d.error, d.offset(), d.error_text ? string(d.error_text) : string()));
            }
            if (st == CodecStatus::need_input) {   // final: the decoder fails rather than ask
                return unexpected<error>(error(errc::unexpected_end, n, string(std::string(Decoder::name) + ": unexpected end of data")));
            }
            if (capacity >= ceiling || pos > l.max_size) {
                return unexpected<error>(error(errc::too_large, d.offset(), string(std::string(Decoder::name) + ": decompressed data past the limit")));
            }
            capacity = size_t(std::min<uint64_t>(uint64_t(capacity) * 2, ceiling));
            vector<byte> grown;
            sgcl::detail::VectorOverwrite::resize(grown, capacity);
            sgcl::detail::copy_bytes(grown.data(), result.data(), pos);
            result = std::move(grown);
        }
        if (pos > l.max_size) {
            return unexpected<error>(error(errc::too_large, d.offset(), string(std::string(Decoder::name) + ": decompressed data past the limit")));
        }
        result.resize(pos);
        return result;
    }

    // The states of the streams below, the objects their handles share
    // (src/compress/detail/codec_stream_state.h, the library's alone)
    template<class Encoder, class Options>
    struct CodecWriterState;

    template<class Decoder, class Options>
    struct CodecReaderState;

    // What is written, compressed into out, a handle of one word (DESIGN
    // 872). The first failure — of out, of an option out of range, a write
    // or a flush after close — is kept: every write, flush and close after
    // it gives it at once and writes nothing, so a stream may be written
    // freely and checked once, at the close; close() ends the stream and
    // leaves out open. The encoder's memory is let go of at the close or
    // the first error. A copy is the same stream; a moved-from writer is
    // the same writer; a default-constructed one is empty: every operation
    // but operator bool and == throws std::logic_error at the call, an
    // async form before a task is made. The bodies are the library's,
    // instantiated for each format (Derived the public class)
    template<class Derived, class Encoder, class Options>
    class CodecWriter
    : public io::mixin::writer<Derived> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<Derived>::write;
        using io::mixin::writer<Derived>::async_write;

        CodecWriter() noexcept = default;

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        // Everything written so far, compressed and handed to out, so that
        // a reader can decode it now
        SGCL_API expected<void, io::error> flush() const;

        SGCL_API async::task<expected<void, io::error>> async_flush() const;

        // The end of the stream; out stays open. A second close does nothing.
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API bool is_closed() const;

        SGCL_API const optional<io::error>& last_error() const;

        // A new stream into out with the same options: the encoder's
        // memory kept (made again after a close), nothing of the old stream
        // carried over
        SGCL_API void reset(const io::writer& out) const;

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const Derived& a, const Derived& b) noexcept {
            return a._s == b._s;
        }

    protected:
        // The public class's constructors: an empty out is refused at the
        // call, in the constructor and in reset (DESIGN 782)
        SGCL_API CodecWriter(const io::writer& out, const Options& o);

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT CodecWriter(sgcl::detail::FromWord, const tracked_ptr<CodecWriterState<Encoder, Options>>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<CodecWriterState<Encoder, Options>>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<CodecWriterState<Encoder, Options>>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<CodecWriterState<Encoder, Options>>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<CodecWriterState<Encoder, Options>> _s;
    };

    // What the data read from in decompresses to, a handle of one word
    // (DESIGN 872). It reads its input up to 32 KB at a time (1 KB first,
    // then 8 KB and 32 KB after reads that fill it), so it may read past the
    // end of the data; a read decodes into the caller's room directly; the
    // task's form does it in portions of 64 KB with a yield between them. A
    // failure is the error of the read that reaches it and of every read
    // after, last_error() the whole of it. The decoder and the input are
    // let go of at the end of the data, the first error or the close. A
    // copy is the same stream; a moved-from reader is the same reader; a
    // default-constructed one is empty, as the writer's
    template<class Derived, class Decoder, class Options>
    class CodecReader
    : public io::mixin::reader<Derived> {
    public:
        using families = sgcl::families<io::family::reader>;

        CodecReader() noexcept = default;

        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // Closes in, as buffered_reader's close does; the decoder and the
        // input let go of, every later read io::errc::closed
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API const optional<error>& last_error() const;

        // A new stream from in: the decoder's memory kept (made again after
        // the end of the last stream)
        SGCL_API void reset(const io::reader& in) const;

        // Whether this handle holds a reader
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same reader: the same state
        SGCL_INLINE_HOT friend bool operator==(const Derived& a, const Derived& b) noexcept {
            return a._s == b._s;
        }

    protected:
        // The public class's constructors: an empty in is refused at the
        // call, in the constructor and in reset (DESIGN 782)
        SGCL_API CodecReader(const io::reader& in, const Options& o, const limits& l);

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT CodecReader(sgcl::detail::FromWord, const tracked_ptr<CodecReaderState<Decoder, Options>>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<CodecReaderState<Decoder, Options>>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<CodecReaderState<Decoder, Options>>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<CodecReaderState<Decoder, Options>>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<CodecReaderState<Decoder, Options>> _s;
    };
}

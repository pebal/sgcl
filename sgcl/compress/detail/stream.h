//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/adler32.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    using namespace sgcl::detail;

    SGCL_INLINE_HOT const uint8_t* bytes(span<const byte> s) noexcept {
        return reinterpret_cast<const uint8_t*>(s.data());
    }

    // The bytes of plain memory, for a thread's write that keeps nothing
    // of them (a task's goes through a managed block: OutputStage)
    SGCL_INLINE_HOT span<const byte> view(const std::vector<uint8_t>& v) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size());
    }

    // Whether a reader of the module that fills an input of its own reads
    // its source through io's bounce (a class with async_read alone, or a
    // wrapper over one: io::detail::reads_through_async): a read of such a
    // source on this thread would be given a managed block of the room's
    // size a call and copy out of it. The reader gives the source's
    // async_read its own managed input instead and waits for the task here
    // (read_waited), as io::buffered_reader refills its block; asked once
    // a refill, before it, with the room's size. `in` is not empty. So no
    // reader of the module reads through the bounce, and none answers io's
    // bounce question (io::detail::SourceBounce): its derived reads loop
    // over read on the calling thread, where a yes would run the reader's
    // async form on a scheduler thread, writing its state into an object
    // that may lie on the caller's stack (RULES 3.1; DESIGN 835)
    SGCL_INLINE_HOT bool source_bounces(const io::reader& in, size_t room) noexcept {
        return io::detail::reads_through_async(in, room);
    }

    // The source's async_read on the reader's managed room, spawned and
    // waited for on this thread; the slice holds the room while the task runs
    SGCL_API expected<size_t, io::error> read_waited(const io::reader& in, const slice<byte>& room);

    // The plain memory a whole compress gathers its output in (the coders
    // write into a std::vector), lent by the thread: a vector kept from one
    // call to the next, so that a compress in memory allocates its result
    // and not, again, the room it was written in (a malloc and its growth a
    // call before). Two are kept, for the second buffer of xz; a call made
    // while both are out gets one of its own. One grown past KeepBytes is
    // let go at the end of its call.
    class LentOutput {
    public:
        SGCL_API LentOutput() noexcept;

        LentOutput(const LentOutput&) = delete;
        LentOutput& operator=(const LentOutput&) = delete;

        SGCL_INLINE_HOT ~LentOutput() {
            if (_slot) {
                if (_out.capacity() <= KeepBytes) {
                    _out.clear();
                    _slot->room.swap(_out);
                }
                _slot->lent = false;
            }
        }

        SGCL_INLINE_HOT std::vector<uint8_t>& out() noexcept {
            return _out;
        }

    private:
        static constexpr size_t KeepBytes = size_t(4) << 20;

        struct Slot {
            std::vector<uint8_t> room;
            bool lent = false;
        };

        struct Kept {
            Slot slots[2];
        };

        SGCL_API static Kept& _kept() noexcept;

        std::vector<uint8_t> _out;
        Slot* _slot = nullptr;
    };

    // The Deflater of a whole compress in memory, lent by the thread as
    // LentOutput's room is: kept from one call to the next and reset to the
    // call's level, so that a small compress does not allocate and clear
    // its window and tables (some 0.9 MB at level 6) each time. The kept
    // one holds the largest tables of the levels the thread has used, for
    // the thread's life. A call made while it is out gets one of its own.
    // Only for a compress that ends within the call: a stream's Deflater
    // may live across a suspension or move to another thread.
    class LentDeflater {
    public:
        SGCL_API LentDeflater(int level, const uint8_t* dictionary, size_t dictionary_size, size_t input_size) noexcept;

        LentDeflater(const LentDeflater&) = delete;
        LentDeflater& operator=(const LentDeflater&) = delete;

        SGCL_INLINE_HOT ~LentDeflater() {
            if (_kept_by) {
                _kept_by->lent = false;
            }
        }

        SGCL_INLINE_HOT Deflater& operator*() const noexcept {
            return *_deflater;
        }

        SGCL_INLINE_HOT Deflater* operator->() const noexcept {
            return _deflater;
        }

        // the thread's own Deflater (not one made because it was out)
        SGCL_INLINE_HOT bool kept() const noexcept {
            return _kept_by != nullptr;
        }

    private:
        struct Kept : AfterRegistration {   // block.h: destroyed before the thread's registration
            std::unique_ptr<Deflater> deflater;
            bool lent = false;
        };

        SGCL_API static Kept& _kept() noexcept;

        Deflater* _deflater = nullptr;
        std::unique_ptr<Deflater> _own;
        Kept* _kept_by = nullptr;
    };

    // A stream's Deflater (DeflateWriter's), kept by the thread from one
    // stream to the next: given back at the stream's close, so that its
    // window and tables (some 0.9 MB at level 6) are neither made again for
    // the next stream nor left to wait for the collector with the writer
    // that held them. take: the kept one when it is of the level, started
    // afresh with the dictionary (reset: the tables kept, as a stream made
    // anew would make them); else a new one. give: kept when the thread
    // keeps none or one of another level (the level last closed is kept, so
    // that a first stream of another level does not hold the place for
    // good), else freed. One per thread, as LentDeflater's.
    SGCL_API std::unique_ptr<Deflater> take_stream_deflater(int level, const uint8_t* dictionary, size_t dictionary_size);
    SGCL_API void give_stream_deflater(std::unique_ptr<Deflater> d, int level) noexcept;

    // The bytes as a new vector: its room made with no element constructed
    // and filled by one copy (vector's constructor from a range constructs
    // the bytes one by one, a third of the speed of the copy: 18% of an LZ4
    // compress in memory)
    SGCL_INLINE_HOT vector<byte> to_vector(const uint8_t* p, size_t n) noexcept {
        vector<byte> v;
        VectorOverwrite::resize(v, n);   // every byte written below
        sgcl::detail::copy_bytes(v.data(), p, n);
        return v;
    }

    // ISO 8859-1 to UTF-8, and back (nullopt for a character past U+00FF
    // or text that is not UTF-8). The first takes a gzip header's text,
    // under its MaxHeader (1 MiB): at most twice that made, far under a
    // string's bound, so nothing is thrown
    SGCL_API string latin1_to_utf8(const uint8_t* p, size_t n) noexcept;

    SGCL_API optional<std::string> utf8_to_latin1(const string& text) noexcept;

    // A name or a comment of gzip's header as written: ISO 8859-1, as the
    // format has it (RFC 1952, 2.3.1), where every character fits and the
    // bytes cannot be taken for UTF-8 when read; else the text's own bytes,
    // as gzip(1) writes a file's name — UTF-8 past U+00FF, and a name that
    // is not UTF-8 as it is. Read (gzip_text), bytes that are UTF-8 are
    // taken as they are and others as ISO 8859-1, so whatever a program
    // writes reads back the same: é is E9, which is not UTF-8; Ã© would be
    // C3 A9, which is (é), so it goes as its UTF-8, C3 83 C2 A9
    SGCL_INLINE_HOT std::string gzip_text_bytes(const string& text) noexcept {
        auto latin1 = utf8_to_latin1(text);
        if (latin1 && !utf8::valid(*latin1)) {
            return std::move(*latin1);
        }
        return std::string(text.as_string_view());   // ASCII, or the UTF-8 (or other) bytes
    }

    // A header's text, under the header's MaxHeader (GzipFormat::header
    // refuses a longer one before it gets here)
    SGCL_INLINE_HOT string gzip_text(const uint8_t* p, size_t n) noexcept {
        std::string_view v(reinterpret_cast<const char*>(p), n);
        if (utf8::valid(v)) {
            return string(v);
        }
        return latin1_to_utf8(p, n);
    }

    template<class Out>
    SGCL_INLINE_HOT void put_le32(Out& out, uint32_t v) noexcept {
        uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)};
        out.insert(out.end(), b, b + 4);
    }

    template<class Out>
    SGCL_INLINE_HOT void put_be32(Out& out, uint32_t v) noexcept {
        uint8_t b[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
        out.insert(out.end(), b, b + 4);
    }

    SGCL_INLINE_HOT uint32_t le32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    }

    SGCL_INLINE_HOT uint32_t be32(const uint8_t* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
    }

    // What a header or a trailer parse says about the bytes it was given
    struct Parsed {
        enum : uint8_t { more, ok, failed } status = more;
        size_t size = 0;             // the bytes of the header or trailer when ok
        errc code = errc::invalid_header;
        const char* text = nullptr;

        SGCL_INLINE_HOT static Parsed need() noexcept {
            return {};
        }

        SGCL_INLINE_HOT static Parsed done(size_t n) noexcept {
            return {ok, n, errc::invalid_header, nullptr};
        }

        static Parsed fail(errc c, const char* t) noexcept {
            return {failed, 0, c, t};
        }
    };

    // The three wrappings of DEFLATE (gzip's GzipFormat in gzip.h): what
    // goes before the data and after it, and the checksum between. A
    // format is a value the stream keeps:
    //   name                       "gzip", for the messages
    //   start(out) / finish(out)   the writer's header and trailer; start gives what
    //                              is wrong with a header it cannot write (nullptr: written)
    //   refuses                    whether start may refuse a header
    //   header(p, n) / trailer(p, n)   the reader's, parsed from the bytes there are
    //   update(p, n)               the checksum over the data
    //   members                    whether another member may follow the trailer
    struct FlateFormat {
        static constexpr const char* name = "flate";
        static constexpr bool members = false;
        static constexpr bool refuses = false;

        template<class Out>
        SGCL_INLINE_HOT const char* start(Out&, int) noexcept {
            return nullptr;
        }

        SGCL_INLINE_HOT void update(const uint8_t*, size_t) noexcept {
        }

        template<class Out>
        SGCL_INLINE_HOT void finish(Out&) noexcept {
        }

        SGCL_INLINE_HOT Parsed header(const uint8_t*, size_t) noexcept {
            return Parsed::done(0);
        }

        SGCL_INLINE_HOT Parsed trailer(const uint8_t*, size_t) noexcept {
            return Parsed::done(0);
        }

        SGCL_INLINE_HOT void reset() noexcept {
        }
    };

    struct ZlibFormat {
        static constexpr const char* name = "zlib";
        static constexpr bool members = false;
        static constexpr bool refuses = false;
        optional<uint32_t> dictionary_id;   // of the dictionary given (the writer's), or the one the stream asks for (the reader's)
        hash::adler32 sum;

        template<class Out>
        const char* start(Out& out, int lvl) noexcept {
            // CMF: deflate, a window of 32 KB; FLG: the level's hint, FDICT, the check bits
            uint8_t cmf = 0x78;
            uint8_t hint = lvl == level::store || lvl == level::huffman_only || lvl == level::fastest ? 0 : lvl < level::standard ? 1 : lvl == level::standard ? 2 : 3;
            uint8_t flg = uint8_t(hint << 6);
            if (dictionary_id) {
                flg |= 0x20;
            }
            flg = uint8_t(flg | (31 - ((cmf * 256 + flg) % 31)) % 31);
            out.push_back(cmf);
            out.push_back(flg);
            if (dictionary_id) {
                put_be32(out, *dictionary_id);
            }
            return nullptr;
        }

        SGCL_INLINE_HOT void update(const uint8_t* p, size_t n) noexcept {
            sum.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
        }

        template<class Out>
        SGCL_INLINE_HOT void finish(Out& out) noexcept {
            put_be32(out, sum.value());
        }

        SGCL_API Parsed header(const uint8_t* p, size_t n) noexcept;

        SGCL_INLINE_HOT Parsed trailer(const uint8_t* p, size_t n) noexcept {
            if (n < 4) {
                return Parsed::need();
            }
            if (be32(p) != sum.value()) {
                return Parsed::fail(errc::checksum, "zlib: Adler-32 mismatch");
            }
            return Parsed::done(4);
        }

        SGCL_INLINE_HOT void reset() noexcept {
            sum = hash::adler32();
        }
    };

    // The states of the streams below, the objects their handles share
    // (src/compress/detail/stream_state.h, the library's alone)
    template<class Format>
    struct DeflateWriterState;

    template<class Format>
    struct InflateReaderState;

    // The compressing half of a stream, a handle of one word (DESIGN 872):
    // what is written is compressed, in pieces of 64 KB of input, and what
    // the pieces make is written to out as it comes. The task's forms yield
    // between the pieces, so that a large write keeps its worker without
    // starving the others. flush() makes everything so far decodable at
    // once (a sync flush); close() writes the last block and the trailer
    // and leaves out open. Every error given is kept for good (a failure of
    // out, and a write or a flush after close); the close gives it too. A
    // copy is the same stream (one encoder, one error); a moved-from writer
    // is the same writer. A default-constructed writer is empty: every
    // operation but operator bool and == throws std::logic_error at the
    // call, an async form before a task is made. The operations' bodies are
    // the library's, instantiated for each format (Derived the public class)
    template<class Derived, class Format>
    class DeflateWriter
    : public io::mixin::writer<Derived> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<Derived>::write;
        using io::mixin::writer<Derived>::async_write;

        DeflateWriter() noexcept = default;

        SGCL_API expected<size_t, io::error> write(span<const byte> data) const;

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;

        SGCL_API expected<void, io::error> flush() const;

        SGCL_API async::task<expected<void, io::error>> async_flush() const;

        // The last block and the trailer; out stays open. A second close
        // does nothing. The encoder's memory goes back to the thread here
        // (or at the first error)
        SGCL_API expected<void, io::error> close() const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API bool is_closed() const;

        // The first error given (a failure of out, a header the format
        // cannot write, a write or a flush after close), kept: every write,
        // flush and close after it gives it at once and writes nothing, so
        // a stream may be written freely and checked once, at the close
        // (as buffered_writer, tar::writer and zip::writer)
        SGCL_API const optional<io::error>& last_error() const;

        // A new stream into out with the same settings: the encoder's
        // memory kept (taken again after a close), nothing of the old
        // stream carried over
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
        // call (std::invalid_argument "sgcl::compress::<format>::writer: an
        // empty writer", DESIGN 782), in the constructor and in reset
        SGCL_API DeflateWriter(const io::writer& out, int level, const Format& format, span<const byte> dictionary);

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT DeflateWriter(sgcl::detail::FromWord, const tracked_ptr<DeflateWriterState<Format>>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<DeflateWriterState<Format>>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<DeflateWriterState<Format>>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<DeflateWriterState<Format>>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<DeflateWriterState<Format>> _s;
    };

    // The decompressing half, a handle of one word (DESIGN 872): a reader
    // of what the data read from in decompresses to. The data is read into
    // an input buffer and decoded into a window of 1 KB at first, doubling
    // as the stream decodes up to twice the history the back references
    // reach (64 KB, 128 KB for Deflate64) and a slack, its first half that
    // history; the decoded bytes go from the window to the caller (README
    // rule 4). The checksum is checked at the trailer,
    // and a gzip stream goes on into the members that follow unless it is
    // told to stop at the first. A failure is the error of the read that
    // reaches it and of every read after, last_error() the whole of it. The
    // decoder and the buffers are let go of when the stream's work ends:
    // the end of the data, the first error, the close. A copy is the same
    // stream (one position, one error); a moved-from reader is the same
    // reader; a default-constructed one is empty, as the writer's
    template<class Derived, class Format>
    class InflateReader
    : public io::mixin::reader<Derived> {
    public:
        using families = sgcl::families<io::family::reader>;

        InflateReader() noexcept = default;

        SGCL_API expected<size_t, io::error> read(span<byte> out) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;

        // Closes in, as buffered_reader's close does; the decoder and the
        // buffers let go of, every later read io::errc::closed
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
        SGCL_API InflateReader(const io::reader& in, span<const byte> dictionary, bool single_member = false);

    private:
        friend struct io::detail::HandleAccess;
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT InflateReader(sgcl::detail::FromWord, const tracked_ptr<InflateReaderState<Format>>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<InflateReaderState<Format>>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<InflateReaderState<Format>>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<InflateReaderState<Format>>& _stream_state() const noexcept {
            return _s;
        }

        tracked_ptr<InflateReaderState<Format>> _s;
    };

    // The whole of data compressed, in memory; only a gzip header can be
    // refused (std::invalid_argument)
    template<class Format>
    vector<byte> compress_all(const uint8_t* p, size_t n, int level, Format format, span<const byte> dictionary) noexcept(!Format::refuses) {
        LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(n / 2 + 64);
        // a header the format cannot write (a NUL in a gzip name)
        // is the program's mistake here: compress returns no error. Only
        // gzip's can be refused; flate's and zlib's start never fails
        auto wrong = format.start(out, level);
        if constexpr (Format::refuses) {
            if (wrong) {
                throw std::invalid_argument(std::string("compress::") + wrong);
            }
        }
        format.update(p, n);
        LentDeflater d(level, bytes(dictionary), dictionary.size(), n);
        d->write(p, n, out);
        d->finish(out);
        format.finish(out);
        return to_vector(out.data(), out.size());
    }

    // The whole of data decompressed, in memory, every member of a gzip
    // stream one after another, straight into the vector returned; the
    // limit checked as the output grows
    template<class Format>
    expected<vector<byte>, error> decompress_all(const uint8_t* p, size_t n, const limits& l, Format format, span<const byte> dictionary, size_t size_hint = 0) noexcept(noexcept(format.header(p, n))) {
        // a dictionary lies in front of the output as its history: room for
        // it past what the limit counts
        const size_t history_room = std::min<size_t>(dictionary.size(), WindowSize);
        const size_t slack = MaxMatch + 16 + history_room;
        // the room the limit allows past its size, saturated: limits{UINT64_MAX} is no limit
        const uint64_t ceiling = l.max_size > UINT64_MAX - slack ? UINT64_MAX : l.max_size + slack;
        // a hint from the data (gzip's length) is believed at once only as
        // far as 16 times the input and 64 KB (the ratios of ordinary data:
        // their output gets its exact size); doubling does the rest, so that
        // a trailer that lies costs no more than that, not the 1032 to 1
        // DEFLATE can reach
        uint64_t guess = size_hint ? std::min<uint64_t>(size_hint, uint64_t(n) * 16 + (uint64_t(64) << 10)) : uint64_t(n) * 4;
        guess = std::min<uint64_t>(guess, uint64_t(64) << 20);
        size_t capacity = size_t(std::min<uint64_t>(std::max<uint64_t>(guess, 1024) + slack, ceiling));
        // the room and the decoder's tables are made after the first
        // header: bytes that are no stream are refused with nothing set aside
        vector<byte> result;
        auto out = [&]() noexcept {
            return reinterpret_cast<uint8_t*>(result.data());
        };
        size_t total = 0;
        size_t at = 0;
        std::unique_ptr<InflateState> state;
        bool first = true;
        for (;;) {
            if (!first && (!Format::members || at == n)) {
                break;
            }
            first = false;
            auto h = format.header(p + at, n - at);
            if (h.status != Parsed::ok) {
                return unexpected<error>(error(h.status == Parsed::more ? errc::unexpected_end : h.code, at, h.text ? string(h.text) : string()));
            }
            at += h.size;
            if (!state) {
                result.resize(capacity);
                state = std::make_unique<InflateState>();
            }
            size_t member_start = total;
            size_t history = 0;
            if constexpr (requires { format.dictionary_id; }) {
                if (format.dictionary_id) {
                    hash::adler32 a;
                    a.update(dictionary);
                    if (dictionary.empty() || a.value() != *format.dictionary_id) {
                        return unexpected<error>(error(errc::dictionary_required, at, "zlib: the stream needs a preset dictionary"));
                    }
                }
            }
            // a dictionary is history in front of the output: laid there,
            // and taken off at the end (zlib's only when the stream asks)
            bool preset = !dictionary.empty();
            if constexpr (requires { format.dictionary_id; }) {
                preset = bool(format.dictionary_id);
            }
            if (preset) {
                history = history_room;
                sgcl::detail::copy_bytes(out() + total, bytes(dictionary) + dictionary.size() - history, history);
                total += history;
            }
            state->reset();
            const uint8_t* in = p + at;
            for (;;) {
                size_t before = total;
                // the member's own window: a member is a DEFLATE stream of
                // its own (RFC 1952, 2.2), so no match reaches into the one
                // before it, as the stream reader and zlib hold it (audit
                // compress-a 7); the dictionary laid at its start is its history
                size_t pos = total - member_start;
                auto st = inflate(*state, in, p + n, out() + member_start, pos, capacity - member_start);
                total = member_start + pos;
                format.update(out() + before, total - before);
                if (st == InflateStatus::done) {
                    break;
                }
                if (st == InflateStatus::failed) {
                    return unexpected<error>(error(state->error, uint64_t(in - p), state->error_text ? string(state->error_text) : string()));
                }
                if (st == InflateStatus::need_input) {
                    return unexpected<error>(error(errc::unexpected_end, n, "unexpected end of the compressed data"));
                }
                // need_room: grown, up to the limit
                if (capacity >= ceiling || capacity - slack >= l.max_size) {
                    return unexpected<error>(error(errc::too_large, uint64_t(in - p), "decompressed data past the limit"));
                }
                capacity = size_t(std::min<uint64_t>({uint64_t(capacity) * 2, ceiling, uint64_t(SIZE_MAX)}));
                result.resize(capacity);
            }
            if (history) {
                sgcl::detail::move_bytes(out() + member_start, out() + member_start + history, total - member_start - history);
                total -= history;
            }
            if (total > l.max_size) {
                return unexpected<error>(error(errc::too_large, uint64_t(in - p), "decompressed data past the limit"));
            }
            at = size_t(in - p);
            auto t = format.trailer(p + at, n - at);
            if (t.status != Parsed::ok) {
                return unexpected<error>(error(t.status == Parsed::more ? errc::unexpected_end : t.code, at, t.text ? string(t.text) : string()));
            }
            at += t.size;
            format.reset();
        }
        result.resize(total);
        give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }
}

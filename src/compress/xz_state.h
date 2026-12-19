//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of xz::writer and
// xz::reader, which the handles hold by one word (DESIGN 872)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/detail/xz_format.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/xz.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // A writer's engine: the LZMA2 encoder, the filters before it and the
    // encoder's sink, made and let go of together and counted as one
    // (CountedEngine). The range coder appends to the sink through the
    // address it holds of it (the engine's own interface), so the sink is
    // a std::vector beside the encoder in the same block; it is empty
    // between the calls once drained, kept up to the writer's KeepPending
    struct XzWriting {
        explicit XzWriting(const LzmaEncoderSettings& s) noexcept
        : encoder(s) {
        }

        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return encoder.held_bytes() + chain.held_bytes() + pending.capacity();
        }

        Lzma2Encoder encoder;
        FilterChain chain;   // at most four filter stages and Capacity (64 KB) of held bytes, with BCJ or delta
        std::vector<uint8_t> pending;
    };

    // A reader's engine: the LZMA2 decoder and the filters after it,
    // counted as one (CountedEngine)
    struct XzReading {
        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return decoder.held_bytes() + chain.held_bytes();
        }

        Lzma2Decoder decoder;
        FilterChain chain;   // at most four filter stages and Capacity (64 KB) of held bytes, with BCJ or delta
    };

    struct XzWriterState {
        static constexpr uint64_t Portion = uint64_t(64) << 10;
        static constexpr size_t KeepPending = size_t(64) << 10;

        XzWriterState(const io::writer& out, const xz::options& o) noexcept;

        expected<size_t, io::error> write(span<const byte> data) {
            if (auto e = _check_state("write")) {
                return io::detail::fail(*e);
            }
            _take(bytes(data), data.size(), 0);
            _engine.note();   // the window and the tables grow with the data
            if (auto e = _drain()) {
                return io::detail::fail(*e);
            }
            return data.size();
        }

        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<XzWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        // The task's forms: `keep` holds the state for the whole of the
        // task, which writes nothing but the state (DESIGN 866)
        async::task<expected<size_t, io::error>> co_write(tracked_ptr<XzWriterState> keep, slice<const byte> data) noexcept;

        expected<void, io::error> close();

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<XzWriterState>(this));
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<XzWriterState> keep) noexcept;

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            return _closed;
        }

        SGCL_INLINE_HOT const optional<io::error>& last_error() const noexcept {
            return _error;
        }

        void reset(const io::writer& out) noexcept;

        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_engine);
        }

        // The bytes the engine holds as counted (tests)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _engine.noted();
        }

    private:
        void _start() noexcept;

        optional<io::error> _check_state(const char* op) noexcept;

        // The first error kept, the encoder let go of with it
        const optional<io::error>& _failed(io::error e) noexcept;

        // The stream's work ended: the encoder, the filters and the output let go of
        void _release() noexcept;

        // What the encoder made, given back past KeepPending once written
        void _written() noexcept;

        SGCL_INLINE_HOT void _begin_block() noexcept {
            if (!_block_started) {
                _block_started = true;
                std::vector<uint8_t>& pending = _engine->pending;
                size_t before = pending.size();
                xz_format::block_header(pending, _setup->filters, _setup->count, UINT64_MAX, UINT64_MAX);
                _header_size = pending.size() - before;
            }
        }

        // Bytes of the data: through the filters into the encoder, the
        // encoder run as they come (without a bound when budget is 0)
        void _take(const uint8_t* p, size_t n, uint64_t budget) noexcept;

        void _feed(const uint8_t* p, size_t n, uint64_t budget) noexcept;

        SGCL_INLINE_HOT void _flush_filters() noexcept {
            FilterChain& chain = _engine->chain;
            if (chain.empty() || !_block_started) {
                return;
            }
            chain.run(true);
            size_t r = chain.ready_size();
            _feed(chain.ready(), r, 1);
            chain.take(r);
        }

        SGCL_INLINE_HOT LzmaRun _run(bool finish, uint64_t budget) noexcept {
            if (!_block_started) {
                return LzmaRun::done;
            }
            std::vector<uint8_t>& pending = _engine->pending;
            size_t before = pending.size();
            auto st = _engine->encoder.run(finish, pending, budget);
            _compressed += pending.size() - before;
            return st;
        }

        // The block's end, the index and the footer
        void _finish() noexcept;

        optional<io::error> _drain();

        async::task<optional<io::error>> _async_drain() noexcept;

        io::writer _out;
        std::unique_ptr<xz::Setup> _setup;   // plain: the options' settings and at most four filters (small): kept for reset
        // The engine: the encoder's plain memory (the window and the match
        // finder's tables, a few times the dictionary's size), the filters'
        // buffer (64 KB, with BCJ or delta) and the sink, at most
        // KeepPending between the calls; let go of at the close or the
        // first error. Counted plain memory (DESIGN 1417): a writer let go
        // of before then keeps it until the sweep, and holders let go of
        // bring their cycle (CompressCounted_Tests). Managed, it cost a
        // 256-byte stream 10 % (DESIGN 885)
        CountedEngine<XzWriting> _engine;
        xz_format::Check _check;
        tracked_ptr<io::detail::CopyBlock> _block;   // a task's write's bytes (managed)
        optional<io::error> _error;
        uint64_t _uncompressed = 0;
        uint64_t _compressed = 0;
        size_t _header_size = 0;
        bool _started = false;
        bool _block_started = false;
        bool _closed = false;
    };

    struct XzReaderState {
        static constexpr size_t InputBytes = size_t(32) << 10;   // the input buffer's size, at most (the largest block of whole pages)
        static constexpr size_t FirstInput = FirstInputBytes;   // its first size (block.h: 1 KB), a rung larger (8 KB, 32 KB) each time a read fills the room it was given
        static constexpr size_t Chunk = size_t(256) << 10;
        static constexpr size_t FirstWindow = size_t(1) << 10;   // the window's first size, at most: a short stream decodes into 1 KB, the window doubling as it decodes
        static constexpr size_t YieldEvery = size_t(64) << 10;

        XzReaderState(const io::reader& in, const limits& l) noexcept
        : _in(in)
        , _limits(l)
        , _input(FirstInput) {
            _engine.make();
        }

        expected<size_t, io::error> read(span<byte> out);

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<XzReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<XzReaderState> keep, slice<byte> out) noexcept;

        // Closes in; the decoder and the buffers let go of, every later
        // read io::errc::closed
        expected<void, io::error> close() {
            _closed = true;
            _let_go();
            return _in.close();
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            _closed = true;
            _let_go();
            return _in.async_close();
        }

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        void reset(const io::reader& in) noexcept;

        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_engine);
        }

        // The bytes the engine holds as counted, and the records' (tests)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _engine.noted() + _records.capacity() * sizeof(xz_format::Record);
        }

    private:
        enum class Phase : uint8_t {
            stream_header,
            block_start,
            block_data,
            block_end,
            index,
            footer,
            stream_padding
        };

        SGCL_INLINE_HOT uint64_t _offset() const noexcept {
            return _consumed + _in_begin;
        }

        void _fail(errc code, uint64_t at, const char* text) noexcept {
            _error = error(code, at, text ? string(text) : string());
        }

        // The stream's work ended (its end, its first error, its close):
        // the decoder, the filters, the window, the input and the records
        // let go of
        void _let_go() noexcept;

        size_t _hand_out(span<byte> out) noexcept;

        SGCL_INLINE_HOT bool _pending_out() const noexcept {
            const FilterChain& chain = _engine->chain;
            return chain.empty() ? _pos != _from : chain.ready_size() != 0;
        }

        // What there is of the input, and its end
        SGCL_INLINE_HOT const uint8_t* _at() noexcept {
            return _input.data() + _in_begin;
        }

        SGCL_INLINE_HOT size_t _have() const noexcept {
            return _in_end - _in_begin;
        }

        // A header's Parsed: true to go on, false with the error set or
        // with more input needed (need = true)
        bool _parsed(const Parsed& r, bool& need) noexcept;

        // Works on the input held; true when it needs more of it
        bool _advance() noexcept;

        // The window twice as large, up to its full size, the bytes decoded
        // kept (the matches reach back into them); the new size
        size_t _grow_window() noexcept;

        bool _start_block(uint64_t block_at) noexcept;

        // Decodes some of the block into the window (and through the
        // filters); true when it needs more input
        bool _decode() noexcept;

        // The input buffer a rung larger (block.h: up to InputBytes), what it holds kept
        void _grow_input() noexcept;

        // room for more input: what is left moved to the front; the buffer
        // grown when the last read filled the room it was given (a short
        // stream, or a source of small pieces, reads into a small one)
        SGCL_INLINE_HOT size_t _make_room() noexcept {
            if (_in_begin) {
                sgcl::detail::move_bytes(_input.data(), _input.data() + _in_begin, _in_end - _in_begin);
                _consumed += _in_begin;
                _in_end -= _in_begin;
                _in_begin = 0;
            }
            if (_room_filled && _input.size() < InputBytes) {
                _grow_input();
            }
            return _input.size() - _in_end;
        }

        SGCL_INLINE_HOT optional<io::error> _fill() {
            size_t room = _make_room();
            if (source_bounces(_in, room)) [[unlikely]] {
                return _fill_waited(room);
            }
            auto r = _in.read(_input.room(_in_end, room));
            return _took(r, r ? std::min(*r, room) : 0, room);
        }

        // A source that bounces: its task on the managed input, waited for
        optional<io::error> _fill_waited(size_t room);

        async::task<optional<io::error>> _async_fill() noexcept;

        SGCL_INLINE_HOT optional<io::error> _took(const expected<size_t, io::error>& r, size_t n, size_t room) noexcept {
            _room_filled = n == room;
            if (!r) {
                _error = error(r.error(), _consumed + _in_end);
                return r.error();
            }
            if (n == 0) {
                _source_ended = true;
            }
            _in_end += n;
            return nullopt;
        }

        io::reader _in;
        limits _limits;
        // The engine: the decoder's plain memory (its probabilities, 12 KB
        // at lc 3) and the filters' buffer (64 KB, with BCJ or delta), let
        // go of at the end of the data, the first error or the close.
        // Counted plain memory (DESIGN 1417): a reader let go of before then
        // keeps it until the sweep, counted (CompressCounted_Tests). Managed,
        // it cost a 256-byte stream 6.7 % (DESIGN 885)
        CountedEngine<XzReading> _engine;
        InputBuffer<InputBytes> _input;   // managed (block.h): 1 KB, by the rungs to 32 KB
        vector<uint8_t> _window;     // managed: the block's dictionary, round which pos goes, doubling up to the header's size
        size_t _window_capacity = 0;
        size_t _window_size = 0;
        size_t _pos = 0;          // the end of the decoded bytes in the window
        size_t _from = 0;         // the first not yet handed out (no filters)
        size_t _in_begin = 0;     // the input not yet taken: [_in_begin, _in_end)
        size_t _in_end = 0;
        uint64_t _consumed = 0;
        xz_format::Check _check;
        xz_format::BlockHeader _header;
        xz_format::IndexReader _index;
        // One a block of the stream, against its index: grown with the
        // blocks decoded, cleared at the next stream, given back with the
        // engine. Counted plain memory (DESIGN 1417; it was a managed vector,
        // rules_lint M5)
        sgcl::detail::CountedVector<xz_format::Record> _records;
        uint64_t _block_at = 0;
        uint64_t _block_out = 0;
        uint64_t _streams = 0;
        size_t _zeros = 0;
        uint8_t _check_type = 0;
        bool _room_filled = false;            // the last read filled its room: the buffer grows
        Phase _phase = Phase::stream_header;
        bool _decoded = false;    // the block's LZMA2 data ended
        bool _flushed = false;
        bool _source_ended = false;
        bool _ended = false;
        bool _closed = false;
        optional<error> _error;
        size_t _since_yield = 0;
    };
}

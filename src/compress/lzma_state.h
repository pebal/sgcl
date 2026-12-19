//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of lzma::writer and
// lzma::reader, which the handles hold by one word (DESIGN 872)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lzma.h>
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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // A writer's engine: the encoder and its sink, made and let go of
    // together and counted as one (CountedEngine). The range coder appends
    // to the sink through the address it holds of it (the engine's own
    // interface), so the sink is a std::vector beside the encoder in the
    // same block; it is empty between the calls once drained, kept up to
    // the writer's KeepPending
    struct LzmaWriting {
        explicit LzmaWriting(const LzmaEncoderSettings& s) noexcept
        : encoder(s) {
        }

        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return encoder.held_bytes() + pending.capacity();
        }

        LzmaEncoder encoder;
        std::vector<uint8_t> pending;
    };

    struct LzmaWriterState {
        static constexpr uint64_t Portion = uint64_t(64) << 10;
        static constexpr size_t KeepPending = size_t(64) << 10;

        LzmaWriterState(const io::writer& out, const lzma::options& o) noexcept;

        expected<size_t, io::error> write(span<const byte> data);

        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<LzmaWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        // The task's forms: `keep` holds the state for the whole of the
        // task, which writes nothing but the state (DESIGN 866)
        async::task<expected<size_t, io::error>> co_write(tracked_ptr<LzmaWriterState> keep, slice<const byte> data) noexcept;

        expected<void, io::error> close();

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<LzmaWriterState>(this));
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<LzmaWriterState> keep) noexcept;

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
        optional<io::error> _check(const char* op) noexcept;

        // The first error kept, the encoder let go of with it
        const optional<io::error>& _failed(io::error e) noexcept;

        // The stream's work ended: the encoder and its output let go of
        void _release() noexcept;

        // What the encoder made, given back past KeepPending once written
        void _written() noexcept;

        optional<io::error> _drain();

        async::task<optional<io::error>> _async_drain() noexcept;

        io::writer _out;
        LzmaEncoderSettings _settings;
        // The engine: the encoder's plain memory (the window and the
        // match finder's tables, a few times the dictionary's size) and its
        // sink, at most KeepPending between the calls; let go of at the
        // close or the first error. Counted plain memory (DESIGN 1417): a
        // writer let go of before then keeps it until the sweep, and holders
        // let go of bring their cycle (CompressCounted_Tests). Managed, it
        // cost a 256-byte stream 8.6 % (DESIGN 885)
        CountedEngine<LzmaWriting> _engine;
        tracked_ptr<io::detail::CopyBlock> _block;   // a task's write's bytes (managed)
        optional<io::error> _error;
        bool _started = false;
        bool _closed = false;
        bool _invalid = false;   // options out of range: no encoder, ever
    };

    struct LzmaReaderState {
        static constexpr size_t HeaderSize = lzma::HeaderSize;
        static constexpr size_t InputBytes = size_t(32) << 10;   // the input buffer's size, at most (the largest block of whole pages)
        static constexpr size_t FirstInput = FirstInputBytes;   // its first size (block.h: 1 KB), a rung larger (8 KB, 32 KB) each time a read fills the room it was given
        static constexpr size_t Chunk = size_t(256) << 10;   // decoded before a hand-out, at most
        static constexpr size_t YieldEvery = size_t(64) << 10;
        static constexpr size_t FirstWindow = size_t(1) << 10;   // the window's first size, at most: a short stream decodes into 1 KB, the window doubling as it decodes

        LzmaReaderState(const io::reader& in, const limits& l) noexcept
        : _in(in)
        , _limits(l)
        , _input(FirstInput) {
            _decoder.make();
        }

        expected<size_t, io::error> read(span<byte> out);

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<LzmaReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<LzmaReaderState> keep, slice<byte> out) noexcept;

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
            return bool(_decoder);
        }

        // The bytes the engine holds as counted (tests)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _decoder.noted();
        }

    private:
        SGCL_INLINE_HOT size_t _hand_out(span<byte> out) noexcept {
            size_t n = std::min(out.size(), _pos - _from);
            if (n) {
                sgcl::detail::copy_bytes(out.data(), _window.data() + _from, n);
                _from += n;
            }
            return n;
        }

        void _fail(errc code, uint64_t offset, const char* text) noexcept {
            _error = error(code, offset, text ? string(text) : string());
        }

        // The stream's work ended (its end, its first error, its close):
        // the decoder, the window and the input let go of
        void _let_go() noexcept;

        // Works on the input held; true when it needs more of it
        bool _advance() noexcept;

        // The window twice as large, up to its full size, the bytes decoded
        // kept (the matches reach back into them); the new size
        size_t _grow_window() noexcept;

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
                _error = error(r.error(), _started ? HeaderSize + _decoder->taken() : _consumed + _in_end);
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
        // The engine: the decoder's plain memory (its literal
        // probabilities, 1.5 KB << (lc + lp): 12 KB at the default lc 3),
        // let go of at the end of the data, the first error or the close.
        // Counted plain memory (DESIGN 1417): a reader let go of before then
        // keeps it until the sweep, counted (CompressCounted_Tests). Managed,
        // it cost a 256-byte stream 6.0 % (DESIGN 885)
        CountedEngine<LzmaDecoder> _decoder;
        InputBuffer<InputBytes> _input;   // managed (block.h): 1 KB, by the rungs to 32 KB
        vector<uint8_t> _window;     // managed: the dictionary, round which pos goes, doubling up to the header's size
        size_t _window_size = 0;  // its full size, round which pos goes
        size_t _window_cap = 0;   // its size so far (up to the full size, or twice it when kept)
        size_t _pos = 0;          // the end of the decoded bytes in the window
        size_t _from = 0;         // the first not yet handed out
        size_t _in_begin = 0;     // the input not yet decoded: [_in_begin, _in_end)
        size_t _in_end = 0;
        uint64_t _consumed = 0;
        bool _source_ended = false;
        bool _ended = false;
        bool _started = false;    // the header read
        bool _closed = false;
        bool _room_filled = false;            // the last read filled its room: the buffer grows
        optional<error> _error;
        size_t _since_yield = 0;
    };
}

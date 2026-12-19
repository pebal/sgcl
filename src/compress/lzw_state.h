//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of lzw::writer and
// lzw::reader, which the handles hold by one word (DESIGN 872)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    // A writer's engine: the encoder and its output of one piece (its own
    // interface writes into a std::vector), made and let go of together
    // and counted as one (CountedEngine); the output is drained after each
    // piece, at most a piece's codes
    struct LzwWriting {
        LzwWriting(bool msb, int literal_width) noexcept
        : encoder(msb, literal_width) {
        }

        SGCL_INLINE_HOT size_t held_bytes() const noexcept {
            return encoder.held_bytes() + pending.capacity();
        }

        LzwEncoder encoder;
        std::vector<uint8_t> pending;   // one piece's codes (64 KB of input, at most 96 KB at 12 bits a code)
    };

    struct LzwWriterState {
        static constexpr size_t Piece = size_t(64) << 10;

        LzwWriterState(const io::writer& out, lzw::order o, int literal_width) noexcept
        : _out(out)
        , _order(o)
        , _literal_width(literal_width) {
            _engine.make(o == lzw::order::msb, literal_width);
        }

        expected<size_t, io::error> write(span<const byte> data);

        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<LzwWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        // The task's forms: `keep` holds the state for the whole of the
        // task, which writes nothing but the state (DESIGN 866)
        async::task<expected<size_t, io::error>> co_write(tracked_ptr<LzwWriterState> keep, slice<const byte> data) noexcept;

        expected<void, io::error> close();

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<LzwWriterState>(this));
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<LzwWriterState> keep) noexcept;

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

        // The bytes the state holds as counted (the tests: the encoder and its pending codes)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _engine.noted();
        }

    private:
        SGCL_INLINE_HOT optional<io::error> _check(const char* op) noexcept {
            if (_error) {
                return _error;
            }
            if (_closed) {
                return _failed(io::error(io::errc::closed, op, "lzw"));   // kept as every error
            }
            return nullopt;
        }

        // The first error kept, the encoder let go of with it
        const optional<io::error>& _failed(io::error e) noexcept;

        optional<io::error> _invalid(const char* op) noexcept;

        // The stream's work ended: the encoder and its output let go of
        void _release() noexcept;

        optional<io::error> _drain();

        async::task<optional<io::error>> _async_drain() noexcept;

        io::writer _out;
        // The engine: the encoder's table (64 KB of plain memory) and its
        // output of one piece, let go of at the close or the first error.
        // Counted plain memory (DESIGN 1417): a writer let go of before then
        // keeps it until the sweep, counted (CompressCounted_Tests). Managed,
        // it cost a 256-byte stream 61 % (DESIGN 885)
        CountedEngine<LzwWriting> _engine;
        OutputStage _stage;   // the pending bytes for a task's write (managed, block.h)
        optional<io::error> _error;
        bool _closed = false;
        lzw::order _order;
        int _literal_width;
    };

    struct LzwReaderState {
        static constexpr size_t InputBytes = size_t(16) << 10;    // the input's size, at most
        static constexpr size_t OutputBytes = size_t(32) << 10;   // the output's size, at most
        static constexpr size_t FirstOutputBytes = 1024;          // its first size: a rung larger (8 KB, 32 KB) after a step that filled it
        static constexpr size_t YieldEvery = size_t(64) << 10;

        LzwReaderState(const io::reader& in, lzw::order o, int literal_width) noexcept
        : _in(in)
        , _input(FirstInputBytes)
        , _output(FirstOutputBytes)
        , _order(o)
        , _literal_width(literal_width) {
            _decoder.make(o == lzw::order::msb, literal_width);
        }

        expected<size_t, io::error> read(span<byte> out);

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<LzwReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<LzwReaderState> keep, slice<byte> out) noexcept;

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

        // The bytes the state holds as counted (the tests: the decoder)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _decoder.noted();
        }

    private:
        SGCL_INLINE_HOT size_t _hand_out(span<byte> out) noexcept {
            size_t n = std::min(out.size(), _pos - _from);
            if (n) {
                sgcl::detail::copy_bytes(out.data(), _output.data() + _from, n);
                _from += n;
                if (_from == _pos) {
                    _from = _pos = 0;
                }
            }
            return n;
        }

        // The stream's work ended (its end, its first error, its close):
        // the decoder and the buffers let go of
        void _let_go() noexcept;

        // Decodes into the empty output buffer; true when it needs more input
        bool _step() noexcept;

        // The input a rung larger (block.h: 1 KB, 8 KB, 16 KB) when the last
        // read filled it (a short stream reads into the first block alone)
        SGCL_INLINE_HOT void _grow_input() noexcept {
            if (_in_end == _input.size() && _in_end < InputBytes) {
                _input.resize(next_rung<InputBytes>(_in_end), 0);
            }
        }

        // The decoder takes every byte it is given before it asks for more
        SGCL_INLINE_HOT optional<io::error> _fill() {
            _grow_input();
            _in_begin = _in_end = 0;
            if (source_bounces(_in, _input.size())) [[unlikely]] {
                return _fill_waited();
            }
            auto r = _in.read(_input.room(0, _input.size()));
            return _took(r);
        }

        // A source that bounces: its task on the managed input, waited for
        optional<io::error> _fill_waited();

        async::task<optional<io::error>> _async_fill() noexcept;

        SGCL_INLINE_HOT optional<io::error> _took(const expected<size_t, io::error>& r) noexcept {
            if (!r) {
                _error = error(r.error(), _decoder->offset());
                return r.error();
            }
            if (*r == 0) {
                _source_ended = true;
            }
            _in_end = std::min(*r, _input.size());   // a source that answers past the room: within it (review F5)
            return nullopt;
        }

        io::reader _in;
        // The engine: the decoder's table (about 24 KB of plain memory),
        // let go of at the end of the data, the first error or the close.
        // Counted plain memory (DESIGN 1417): a reader let go of before then
        // keeps it until the sweep, counted (CompressCounted_Tests)
        CountedEngine<LzwDecoder> _decoder;
        InputBuffer<InputBytes> _input;   // managed (block.h): 1 KB first, by the rungs to 16 KB
        vector<uint8_t> _output;          // managed: the decoded bytes handed out from; 1 KB first, by the rungs to 32 KB
        size_t _pos = 0;          // the end of the decoded bytes in _output
        size_t _from = 0;         // the first not yet handed out
        size_t _in_begin = 0;     // the input not yet taken: [_in_begin, _in_end)
        size_t _in_end = 0;
        bool _source_ended = false;
        bool _ended = false;
        bool _closed = false;
        bool _output_full = false;   // the last step stopped for room: the next one grows the output a rung
        optional<error> _error;
        size_t _since_yield = 0;   // bytes handed out by the task's reads since it last let the worker go
        lzw::order _order;
        int _literal_width;
    };
}

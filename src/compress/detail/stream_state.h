//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of the streams of
// DEFLATE's three wrappings (flate, zlib, gzip), which the handles of
// sgcl/compress/detail/stream.h hold by one word (DESIGN 872), and the
// bodies of the handles' operations, instantiated once per format in the
// format's .cpp (flate.cpp, zlib.cpp, gzip.cpp)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/adler32.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // The window grown in managed memory: twice its room or `need`, at most
    // `most` (and its slack past that), the first `pos` bytes kept; the old
    // block let go of, its slot freed at the next sweep and counted until
    // then. The window is the reader's state's, managed: a reader let go of
    // keeps it until the sweep, counted by the collector (RULES 3.2)
    inline void grow_managed_window(vector<uint8_t>& w, size_t pos, size_t need, size_t most) noexcept {
        const size_t room = w.size() - WindowSlack;
        vector<uint8_t> g(std::min(most, std::max(2 * room, need)) + WindowSlack);
        sgcl::detail::copy_bytes(g.data(), w.data(), pos);
        w = std::move(g);
    }

    // The bytes of a vector of the state's own, for the coders that read plain pointers
    SGCL_INLINE_HOT const uint8_t* bytes_of(const vector<byte>& v) noexcept {
        return reinterpret_cast<const uint8_t*>(v.data());
    }

    // The state a DeflateWriter handle holds (stream.h): what is written is
    // compressed in pieces of 64 KB of input, and what the pieces make is
    // written to out as it comes; the task's forms yield between the pieces.
    // The Deflater is the stream's engine: given back to the thread (or
    // freed) when the stream's work ends — its close, its first error — and
    // taken again by reset (RULES 3.13, the coordinator's decision of
    // 2026-10-31, DESIGN 872)
    template<class Format>
    struct DeflateWriterState {
        static constexpr size_t Piece = size_t(64) << 10;

        DeflateWriterState(const io::writer& out, int level, const Format& format, span<const byte> dictionary) noexcept
        : _out(out)
        , _format(format)
        , _level(level)
        , _dictionary(to_vector(bytes(dictionary), dictionary.size()))
        , _deflater(take_stream_deflater(level, bytes(dictionary), dictionary.size())) {
        }

        expected<size_t, io::error> write(span<const byte> data) {
            if (auto e = _check("write")) {
                return io::detail::fail(*e);
            }
            auto p = bytes(data);
            size_t n = data.size();
            while (n) {
                size_t k = std::min(n, Piece);
                _format.update(p, k);
                _deflater->write(p, k, _pending);
                p += k;
                n -= k;
                if (auto e = _drain()) {
                    return io::detail::fail(*e);
                }
            }
            return data.size();
        }

        // The io value's async form (a value made of a handle binds the
        // state): the task holds the state, as the handle's own form does
        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<DeflateWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        // The task's form: `keep` holds the state for the whole of the task,
        // which writes nothing but the state (DESIGN 866)
        async::task<expected<size_t, io::error>> co_write(tracked_ptr<DeflateWriterState> keep, slice<const byte> data) noexcept {
            if (auto e = _check("write")) {
                co_return io::detail::fail(*e);
            }
            auto p = bytes(data);
            size_t n = data.size();
            while (n) {
                size_t k = std::min(n, Piece);
                _format.update(p, k);
                _deflater->write(p, k, _pending);
                p += k;
                n -= k;
                if (auto e = co_await _async_drain()) {
                    co_return io::detail::fail(*e);
                }
                if (n) {
                    co_await async::yield();
                }
            }
            co_return data.size();
        }

        expected<void, io::error> flush() {
            if (auto e = _check("flush")) {
                return io::detail::fail(*e);
            }
            _deflater->flush(_pending);
            if (auto e = _drain()) {
                return io::detail::fail(*e);
            }
            return {};
        }

        async::task<expected<void, io::error>> co_flush(tracked_ptr<DeflateWriterState> keep) noexcept {
            if (auto e = _check("flush")) {
                co_return io::detail::fail(*e);
            }
            _deflater->flush(_pending);
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            co_return expected<void, io::error>();
        }

        expected<void, io::error> close() {
            if (_closed && !_error) {
                return {};
            }
            if (auto e = _check("close")) {
                return io::detail::fail(*e);
            }
            _closed = true;
            _deflater->finish(_pending);
            _format.finish(_pending);
            _release();   // the stream ended: its encoder's memory back to the thread
            auto e = _drain();
            _pending = ManagedOutput();   // nothing more to write
            if (e) {
                return io::detail::fail(*e);
            }
            return {};
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<DeflateWriterState>(this));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<DeflateWriterState> keep) noexcept {
            if (_closed && !_error) {
                co_return expected<void, io::error>();
            }
            if (auto e = _check("close")) {
                co_return io::detail::fail(*e);
            }
            _closed = true;
            _deflater->finish(_pending);
            _format.finish(_pending);
            _release();   // before the drain's suspension: given back on this thread
            auto e = co_await _async_drain();
            _pending = ManagedOutput();
            if (e) {
                co_return io::detail::fail(*e);
            }
            co_return expected<void, io::error>();
        }

        SGCL_INLINE_HOT bool is_closed() const noexcept {
            return _closed;
        }

        SGCL_INLINE_HOT const optional<io::error>& last_error() const noexcept {
            return _error;
        }

        void reset(const io::writer& out) noexcept {
            _out = out;
            if (_deflater) {
                _deflater->reset(bytes_of(_dictionary), _dictionary.size());
            } else {
                _deflater = take_stream_deflater(_level, bytes_of(_dictionary), _dictionary.size());   // closed or failed: its encoder went back to the thread
            }
            _format.reset();
            _pending.clear();
            _started = false;
            _closed = false;
            _error = nullopt;
        }

        SGCL_INLINE_HOT Format& format() noexcept {
            return _format;
        }

        // Whether the encoder is held (the tests: let go of at the end of the work)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_deflater);
        }

        // The bytes the state holds as counted (the tests: none: the Deflater's tables are managed, its object goes to the thread's cache)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return 0;
        }

    private:
        // The encoder given back to the thread: the stream's work ended
        // (closed, or its first error kept)
        void _release() noexcept {
            if (_deflater) {
                give_stream_deflater(std::move(_deflater), _level);
            }
        }

        // The first error, kept; the encoder let go of with it
        const optional<io::error>& _failed(io::error e) noexcept {
            _error = std::move(e);
            _release();
            _pending = ManagedOutput();
            return _error;
        }

        // the header before the first bytes, and the errors that stop everything
        optional<io::error> _check(const char* op) noexcept {
            if (_error) {
                return _error;
            }
            if (_closed) {
                return _failed(io::error(io::errc::closed, op, Format::name));   // kept as every error
            }
            if (!_started) {
                _started = true;
                if (auto wrong = _format.start(_pending, _level)) {
                    // what is wrong with the header in the place of the format's name:
                    // "write gzip: a name with a NUL: invalid argument"
                    return _failed(io::error(make_error_code(errc::invalid_argument), op, string(wrong)));
                }
            }
            return nullopt;
        }

        optional<io::error> _drain() {
            if (_pending.empty()) {
                return nullopt;
            }
            auto w = _out.write(_pending.bytes());
            _pending.clear();
            if (!w) {
                return _failed(w.error());
            }
            return nullopt;
        }

        async::task<optional<io::error>> _async_drain() noexcept {
            if (_pending.empty()) {
                co_return nullopt;
            }
            auto w = co_await _out.async_write(_pending.bytes());   // a task's write may run on the pool: the bytes it is given are managed, the block's own
            _pending.clear();
            if (!w) {
                co_return _failed(w.error());
            }
            co_return nullopt;
        }

        io::writer _out;
        Format _format;
        int _level;
        vector<byte> _dictionary;   // the options' dictionary, copied: managed, as the state is
        // The engine: 1.5 KB of counters in plain memory; its window and
        // tables (about 0.9 MB at level 6) are managed (ManagedTable,
        // DESIGN 885), so a writer let go of before its close keeps only
        // the counters until the sweep. Taken from and given back to the
        // thread's kept stream Deflater (take_stream_deflater,
        // give_stream_deflater; the one-shot compress keeps another,
        // LentDeflater::Kept: two a thread that uses both forms), which is
        // why the object itself stays plain; let go of at the stream's
        // close or first error.
        std::unique_ptr<Deflater> _deflater;   // plain: 1.5 KB; its tables are managed (DESIGN 885), the object goes to the thread's cache
        ManagedOutput _pending;   // what the encoder made, in managed memory: given to the writes as it is (block.h)
        optional<io::error> _error;
        bool _started = false;
        bool _closed = false;
    };

    // The state an InflateReader handle holds (stream.h): the data read
    // from in into an input buffer and decoded into a window of 1 KB at
    // first (FirstWindowBytes), doubling as the stream decodes up to twice
    // the history the back references reach (64 KB, 128 KB for Deflate64)
    // and a slack (grow_managed_window), its first half that history; the
    // decoded bytes go from the window to the caller. The checksum is checked at
    // the trailer, and a gzip stream goes on into the members that follow
    // unless it is told to stop at the first. The decoder is the stream's
    // engine, let go of when the stream's work ends: the end of the data,
    // its first error, its close (DESIGN 872); the window and the input
    // are managed, let go of then too
    template<class Format>
    struct InflateReaderState {
        static constexpr size_t InputBytes = size_t(16) << 10;   // the input's size, at most (a header that needs more grows it past)
        static constexpr size_t YieldEvery = size_t(64) << 10;
        // The window's first size, its slack within: a short stream decodes
        // into a block of 1 KB; the window doubles as the stream decodes
        static constexpr size_t FirstWindowBytes = 1024;
        static_assert(FirstWindowBytes >= 2 * WindowSlack, "room for a match past the slack");

        InflateReaderState(const io::reader& in, span<const byte> dictionary, bool single_member) noexcept
        : _in(in)
        , _dictionary(to_vector(bytes(dictionary), dictionary.size()))
        , _window(FirstWindowBytes)
        , _input(FirstInputBytes)
        , _single(single_member) {
            _state.make();
            _state->reset();
        }

        expected<size_t, io::error> read(span<byte> out) {
            for (;;) {
                if (size_t n = _hand_out(out)) {
                    return n;
                }
                if (_closed) {
                    return io::detail::fail(io::error(io::errc::closed, "read", Format::name));
                }
                if (_error) {
                    _let_go();
                    return io::detail::fail(to_io_error(*_error, Format::name));
                }
                if (_ended || out.empty()) {
                    if (_ended) {
                        _let_go();
                    }
                    return 0;
                }
                if (_advance()) {
                    if (auto e = _fill()) {
                        _let_go();   // the first error ends the work
                        return io::detail::fail(*e);
                    }
                }
            }
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<InflateReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<InflateReaderState> keep, slice<byte> out) noexcept {
            for (;;) {
                if (size_t n = _hand_out(out)) {
                    // decoding is work, not a wait: every 64 KB handed out
                    // the task lets the worker go, so that a read of it all
                    // does not starve the other tasks
                    _since_yield += n;
                    if (_since_yield >= YieldEvery) {
                        _since_yield = 0;
                        co_await async::yield();
                    }
                    co_return n;
                }
                if (_closed) {
                    co_return io::detail::fail(io::error(io::errc::closed, "read", Format::name));
                }
                if (_error) {
                    _let_go();
                    co_return io::detail::fail(to_io_error(*_error, Format::name));
                }
                if (_ended || out.empty()) {
                    if (_ended) {
                        _let_go();
                    }
                    co_return 0;
                }
                if (_advance()) {
                    if (auto e = co_await _async_fill()) {
                        _let_go();   // the first error ends the work
                        co_return io::detail::fail(*e);
                    }
                }
            }
        }

        // Closes in, as buffered_reader's close does; the decoder and the
        // buffers let go of, every later read io::errc::closed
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

        void reset(const io::reader& in) noexcept {
            _in = in;
            if (!_state) {
                // let go of at the end of the last stream: made again
                _state.make();
            }
            if (_window.empty()) {
                _window = vector<uint8_t>(FirstWindowBytes);
            }
            _state->reset();
            _format.reset();
            _pos = _from = 0;
            _in_begin = _in_end = 0;
            _consumed = 0;
            _source_ended = false;
            _room_filled = false;
            _ended = false;
            _closed = false;
            _phase = Phase::header;
            _error = nullopt;
        }

        // The header of the current member, reading as far as it takes
        expected<Format*, error> header_now() {
            while (_phase == Phase::header && !_error && !_closed) {
                if (_advance()) {
                    if (auto e = _fill()) {
                        _let_go();   // the first error ends the work
                        return unexpected<error>(_error ? *_error : error(*e, _offset()));
                    }
                }
            }
            if (_error) {
                return unexpected<error>(*_error);
            }
            if (_closed && _phase == Phase::header) {
                return unexpected<error>(error(io::error(io::errc::closed, "read", Format::name), _offset()));
            }
            return &_format;
        }

        async::task<expected<Format*, error>> co_header_now(tracked_ptr<InflateReaderState> keep) noexcept {
            while (_phase == Phase::header && !_error && !_closed) {
                if (_advance()) {
                    if (auto e = co_await _async_fill()) {
                        _let_go();   // the first error ends the work
                        co_return unexpected<error>(_error ? *_error : error(*e, _offset()));
                    }
                }
            }
            if (_error) {
                co_return unexpected<error>(*_error);
            }
            if (_closed && _phase == Phase::header) {
                co_return unexpected<error>(error(io::error(io::errc::closed, "read", Format::name), _offset()));
            }
            co_return &_format;
        }

        SGCL_INLINE_HOT const Format& format() const noexcept {
            return _format;
        }

        // Before the first read: the data is Deflate64 (a zip entry of
        // method 9), its window growing to twice 64 KB
        SGCL_INLINE_HOT void use_deflate64() noexcept {
            _wide = true;
            _history = Window64Size;
        }

        // Before the first read: the input n bytes (the rung of 1 or 8 KB
        // that holds a zip entry's compressed data of up to 8 KB), so that
        // a small entry's reader reads it into one block (block.h:
        // managed_bytes)
        SGCL_INLINE_HOT void size_input(size_t n) noexcept {
            _input.resize(n, 0);
        }

        // Whether the decoder is held (the tests: let go of at the end of the work)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_state);
        }

        // The bytes the state holds as counted (the tests: the inflater)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _state.noted();
        }

    private:
        enum class Phase : uint8_t {
            header,
            data,
            trailer,
            between   // after a member's trailer: another, or the end
        };

        SGCL_INLINE_HOT uint64_t _offset() const noexcept {
            return _consumed + _in_begin;
        }

        // The stream's work ended (its end, its first error, its close):
        // the decoder, the window and the input let go of, everything
        // decoded handed out already (read hands out before it asks)
        void _let_go() noexcept {
            _state.reset();
            _window = vector<uint8_t>();
            _input.release();
            _input.resize(FirstInputBytes, 0);   // a reset's stream starts at the first rung again
            _room_filled = false;
            _pos = _from = 0;
            _in_begin = _in_end = 0;
        }

        void _fail(errc code, const char* text) noexcept {
            _error = error(code, _offset(), text ? string(text) : string());
        }

        // The decoded bytes not yet handed out, into out
        SGCL_INLINE_HOT size_t _hand_out(span<byte> out) noexcept {
            size_t n = std::min(out.size(), _pos - _from);
            if (n) {
                sgcl::detail::copy_bytes(out.data(), _window.data() + _from, n);
                _from += n;
            }
            return n;
        }

        // Works on the input held; true when it needs more of it
        bool _advance() noexcept {
            const uint8_t* base = _input.data();
            for (;;) {
                switch (_phase) {
                    case Phase::header: {
                        auto r = _format.header(base + _in_begin, _in_end - _in_begin);
                        if (r.status == Parsed::failed) {
                            _fail(r.code, r.text);
                            return false;
                        }
                        if (r.status == Parsed::more) {
                            if (_source_ended) {
                                _fail(errc::unexpected_end, "unexpected end in the header");
                                return false;
                            }
                            return true;
                        }
                        _in_begin += r.size;
                        if (!_start_data()) {
                            return false;
                        }
                        _phase = Phase::data;
                        break;
                    }
                    case Phase::data: {
                        if (_pos != _from) {
                            return false;   // hand out first
                        }
                        // the window grows with what the stream decodes, to
                        // twice the history; then everything handed out, the
                        // last 32 KB (Deflate64's 64 KB) stay as the history
                        size_t window_bytes = _window.size() - WindowSlack;
                        if (_pos + WindowSlack > window_bytes && window_bytes < 2 * _history) {
                            grow_managed_window(_window, _pos, _pos + WindowSlack, 2 * _history);
                            window_bytes = _window.size() - WindowSlack;
                        }
                        if (_pos + WindowSlack > window_bytes) {
                            size_t keep = std::min<size_t>(_pos, _history);
                            sgcl::detail::move_bytes(_window.data(), _window.data() + _pos - keep, keep);
                            _pos = _from = keep;
                        }
                        const uint8_t* in = base + _in_begin;
                        size_t before = _pos;
                        auto st = _wide ? inflate64(*_state, in, base + _in_end, _window.data(), _pos, window_bytes)
                                        : inflate(*_state, in, base + _in_end, _window.data(), _pos, window_bytes);
                        _in_begin = size_t(in - base);
                        _format.update(_window.data() + before, _pos - before);
                        if (st == InflateStatus::failed) {
                            _fail(_state->error, _state->error_text);
                            return false;
                        }
                        if (st == InflateStatus::done) {
                            _phase = Phase::trailer;
                            break;
                        }
                        if (st == InflateStatus::need_input && _pos == before) {
                            if (_source_ended) {
                                _fail(errc::unexpected_end, "unexpected end of the compressed data");
                                return false;
                            }
                            return true;
                        }
                        break;
                    }
                    case Phase::trailer: {
                        auto r = _format.trailer(base + _in_begin, _in_end - _in_begin);
                        if (r.status == Parsed::failed) {
                            _fail(r.code, r.text);
                            return false;
                        }
                        if (r.status == Parsed::more) {
                            if (_source_ended) {
                                _fail(errc::unexpected_end, "unexpected end in the trailer");
                                return false;
                            }
                            return true;
                        }
                        _in_begin += r.size;
                        _phase = Phase::between;
                        break;
                    }
                    case Phase::between: {
                        if (!Format::members || _single) {
                            _ended = true;
                            return false;
                        }
                        if (_in_begin == _in_end) {
                            if (_source_ended) {
                                _ended = true;
                                return false;
                            }
                            return true;
                        }
                        // another member: the last one's bytes handed out
                        // first (its window starts over), then its decoder
                        // afresh
                        if (_pos != _from) {
                            return false;
                        }
                        _state->reset();
                        _format.reset();
                        _phase = Phase::header;
                        break;
                    }
                }
            }
        }

        // The data of a member starts: a zlib stream that asks for a
        // dictionary gets the one given, when it is that one
        bool _start_data() noexcept {
            // a member's history is its own: none carried from the one before
            // (whose bytes were all handed out before its trailer led here)
            _pos = _from = 0;
            if constexpr (requires { _format.dictionary_id; }) {
                if (_format.dictionary_id) {
                    if (_dictionary.empty()) {
                        _fail(errc::dictionary_required, "zlib: the stream needs a preset dictionary");
                        return false;
                    }
                    hash::adler32 a;
                    a.update(span<const byte>(_dictionary.data(), _dictionary.size()));
                    if (a.value() != *_format.dictionary_id) {
                        _fail(errc::dictionary_required, "zlib: the dictionary given is not the one the stream needs");
                        return false;
                    }
                    _preload();
                }
            } else {
                if (!_dictionary.empty()) {
                    _preload();
                }
            }
            return true;
        }

        SGCL_INLINE_HOT void _preload() noexcept {
            size_t n = std::min<size_t>(_dictionary.size(), WindowSize);
            if (n + WindowSlack > _window.size() - WindowSlack) {
                grow_managed_window(_window, 0, n + WindowSlack, 2 * _history);
            }
            sgcl::detail::copy_bytes(_window.data(), bytes_of(_dictionary) + _dictionary.size() - n, n);
            _pos = _from = n;
        }

        // room for more input: what is left moved to the front; the buffer
        // grown by a rung (block.h: 1 KB, 8 KB, 16 KB) when the last read
        // filled the room it was given, so that a short stream reads into
        // the first block alone, and doubled past 16 KB when a header
        // needs more than it holds
        size_t _make_room() noexcept {
            if (_in_begin) {
                sgcl::detail::move_bytes(_input.data(), _input.data() + _in_begin, _in_end - _in_begin);
                _consumed += _in_begin;
                _in_end -= _in_begin;
                _in_begin = 0;
            }
            const size_t size = _input.size();
            if (_in_end == size || (_room_filled && size < InputBytes)) {
                _input.resize(size < InputBytes ? next_rung<InputBytes>(size) : 2 * size, _in_end);
                _room_filled = false;   // once a read (a source that bounces asks for the room twice)
            }
            return _input.size() - _in_end;
        }

        SGCL_INLINE_HOT optional<io::error> _fill() {
            size_t room = _make_room();
            if (source_bounces(_in, room)) [[unlikely]] {
                return _fill_waited();
            }
            auto r = _in.read(_input.room(_in_end, room));
            return _took(r, room);
        }

        // A source that bounces: its task on the managed input, waited for
        SGCL_NOINLINE optional<io::error> _fill_waited() {
            size_t room = _make_room();
            return _took(read_waited(_in, _input.managed_room(_in_end, room)), room);
        }

        async::task<optional<io::error>> _async_fill() noexcept {
            size_t room = _make_room();
            auto r = co_await _in.async_read(_input.managed_room(_in_end, room));   // the read may run on the pool: into managed memory, which the slice holds
            co_return _took(r, room);
        }

        SGCL_INLINE_HOT optional<io::error> _took(const expected<size_t, io::error>& r, size_t room) noexcept {
            if (!r) {
                _error = error(r.error(), _offset());
                return r.error();
            }
            if (*r == 0) {
                _source_ended = true;
            }
            const size_t n = std::min(*r, room);   // a source that answers more than the room: the room (review F5, DESIGN 885)
            _room_filled = n == room;
            _in_end += n;
            return nullopt;
        }

        io::reader _in;
        Format _format;
        vector<byte> _dictionary;   // the options' dictionary, copied: managed, as the state is
        // The engine: the decoder's tables (InflateState, some 13 KB, of a
        // fixed size), let go of at the end of the data, the first error or
        // the close. Counted plain memory (DESIGN 1417): a reader let go of
        // before then keeps them until the sweep, counted
        // (CompressCounted_Tests). As a managed object a stream's tables
        // were fresh pages every stream, the sweep's to give back; 256-byte
        // streams decoded 12-13 % slower (DESIGN 885)
        CountedEngine<InflateState> _state;
        vector<uint8_t> _window;        // managed: 1 KB first, grows with what the stream decodes, to twice the history and its slack
        size_t _history = WindowSize;   // how far back a match reaches
        bool _wide = false;             // Deflate64 (zip method 9)
        InputBuffer<InputBytes> _input;   // managed (block.h): 1 KB first, by the rungs to 16 KB
        size_t _pos = 0;          // the end of the decoded bytes in the window
        size_t _from = 0;         // the first not yet handed out
        size_t _in_begin = 0;     // the input not yet decoded: [_in_begin, _in_end)
        size_t _in_end = 0;
        uint64_t _consumed = 0;   // the input bytes before the buffer's start
        bool _single = false;
        bool _source_ended = false;
        bool _room_filled = false;   // the last read filled the room it was given: the input grows a rung
        bool _ended = false;
        bool _closed = false;
        Phase _phase = Phase::header;
        optional<error> _error;
        size_t _since_yield = 0;   // bytes handed out by the task's reads since it last let the worker go
    };

    // The handles' bodies (stream.h), each over the state its word holds:
    // an empty handle throws its logic_error at the call
    // (io::detail::held), an async form before its task is made
    template<class D, class F>
    DeflateWriter<D, F>::DeflateWriter(const io::writer& out, int level, const F& format, span<const byte> dictionary)
    : _s(make_tracked<DeflateWriterState<F>>(io::detail::kept_by_stream(out, "compress", F::name, "writer"), level, format, dictionary)) {
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->write(data);
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_write(s, std::move(data));
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::flush() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->flush();
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::async_flush() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_flush(s);
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::close() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->close();
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::async_close() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_close(s);
    }

    template<class D, class F>
    bool DeflateWriter<D, F>::is_closed() const {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->is_closed();
    }

    template<class D, class F>
    auto DeflateWriter<D, F>::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->last_error();
    }

    template<class D, class F>
    void DeflateWriter<D, F>::reset(const io::writer& out) const {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        s->reset(io::detail::kept_by_stream(out, "compress", F::name, "writer"));
    }

    template<class D, class F>
    InflateReader<D, F>::InflateReader(const io::reader& in, span<const byte> dictionary, bool single_member)
    : _s(make_tracked<InflateReaderState<F>>(io::detail::kept_by_stream(in, "compress", F::name, "reader"), dictionary, single_member)) {
    }

    template<class D, class F>
    auto InflateReader<D, F>::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->read(out);
    }

    template<class D, class F>
    auto InflateReader<D, F>::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_read(s, std::move(out));
    }

    template<class D, class F>
    auto InflateReader<D, F>::close() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->close();
    }

    template<class D, class F>
    auto InflateReader<D, F>::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->async_close();
    }

    template<class D, class F>
    auto InflateReader<D, F>::last_error() const -> const optional<error>& {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->last_error();
    }

    template<class D, class F>
    void InflateReader<D, F>::reset(const io::reader& in) const {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        s->reset(io::detail::kept_by_stream(in, "compress", F::name, "reader"));
    }
}

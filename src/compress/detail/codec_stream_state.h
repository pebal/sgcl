//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the states of the streams of
// LZ4, Snappy, zstd, brotli and bzip2's writer, which the handles of
// sgcl/compress/detail/codec_stream.h hold by one word (DESIGN 872), and
// the bodies of the handles' operations, instantiated once per format in
// the format's .cpp (lz4.cpp, snappy.cpp, zstd.cpp, brotli.cpp, bzip2.cpp)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // The state a CodecWriter handle holds: what is written is compressed
    // into out, in pieces of 64 KB. The first failure is kept. The encoder
    // is the stream's engine, let go of when the stream's work ends — its
    // close, its first error — and made again by reset (DESIGN 872)
    template<class Encoder, class Options>
    struct CodecWriterState {
        static constexpr size_t Piece = size_t(64) << 10;

        CodecWriterState(const io::writer& out, const Options& o) noexcept
        : _out(out)
        , _options(o)
        , _encoder() {
            _encoder.make(o);
        }

        expected<size_t, io::error> write(span<const byte> data) {
            if (auto e = _check("write")) {
                return io::detail::fail(*e);
            }
            const uint8_t* p = bytes(data);
            size_t n = data.size();
            while (n) {
                const size_t k = std::min(n, Piece);
                _encoder->write(p, k, _pending);
                _encoder.note();
                p += k;
                n -= k;
                if (auto e = _drain()) {
                    return io::detail::fail(*e);
                }
            }
            return data.size();
        }

        async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
            return co_write(tracked_ptr<CodecWriterState>(this), std::move(data));   // held by a tracked_ptr: a handle's state
        }

        // The task's form: `keep` holds the state for the whole of the task,
        // which writes nothing but the state (DESIGN 866)
        async::task<expected<size_t, io::error>> co_write(tracked_ptr<CodecWriterState> keep, slice<const byte> data) noexcept {
            if (auto e = _check("write")) {
                co_return io::detail::fail(*e);
            }
            const uint8_t* p = bytes(data);
            size_t n = data.size();
            while (n) {
                const size_t k = std::min(n, Piece);
                _encoder->write(p, k, _pending);
                _encoder.note();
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
            _encoder->flush(_pending);
            _encoder.note();
            if (auto e = _drain()) {
                return io::detail::fail(*e);
            }
            return {};
        }

        async::task<expected<void, io::error>> co_flush(tracked_ptr<CodecWriterState> keep) noexcept {
            if (auto e = _check("flush")) {
                co_return io::detail::fail(*e);
            }
            _encoder->flush(_pending);
            _encoder.note();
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
            _encoder->finish(_pending);
            _encoder.reset();   // the stream ended: its encoder's memory let go of
            auto e = _drain();
            _pending = ManagedOutput();   // nothing more to write
            if (e) {
                return io::detail::fail(*e);
            }
            return {};
        }

        async::task<expected<void, io::error>> async_close() noexcept {
            return co_close(tracked_ptr<CodecWriterState>(this));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<void, io::error>> co_close(tracked_ptr<CodecWriterState> keep) noexcept {
            if (_closed && !_error) {
                co_return expected<void, io::error>();
            }
            if (auto e = _check("close")) {
                co_return io::detail::fail(*e);
            }
            _closed = true;
            _encoder->finish(_pending);
            _encoder.reset();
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
            if (_encoder) {
                _encoder->reset();
                _encoder.note();
            } else {
                _encoder.make(_options);   // closed or failed: its encoder was let go of
            }
            _pending.clear();
            _started = false;
            _closed = false;
            _error = nullopt;
        }

        // Whether the encoder is held (the tests: let go of at the end of the work)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_encoder);
        }

        // The bytes the state holds as counted (the tests: the encoder)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _encoder.noted();
        }

    private:
        // The first error, kept; the encoder let go of with it
        const optional<io::error>& _failed(io::error e) noexcept {
            _error = std::move(e);
            _encoder.reset();
            _pending = ManagedOutput();
            return _error;
        }

        // the header before the first bytes, and the errors that stop everything
        optional<io::error> _check(const char* op) noexcept {
            if (_error) {
                return _error;
            }
            if (_closed) {
                return _failed(io::error(io::errc::closed, op, Encoder::name));
            }
            if (!_started) {
                _started = true;
                if (const char* wrong = _encoder->setup_error()) {
                    // "write zstd: a level of -131072..22: invalid argument"
                    std::string text = std::string(Encoder::name) + ": " + wrong;
                    return _failed(io::error(make_error_code(errc::invalid_argument), op, string(text)));
                }
                _encoder->start(_pending);
                _encoder.note();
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
            auto w = co_await _out.async_write(_pending.bytes());   // the block's own managed bytes: the write may run on the pool
            _pending.clear();
            if (!w) {
                co_return _failed(w.error());
            }
            co_return nullopt;
        }

        io::writer _out;
        Options _options;
        // The engine: the encoder's window, tables and block buffers, let
        // go of at the stream's close or first error; a writer let go of
        // before then keeps them until the sweep, counted (DESIGN 1417:
        // counted_engine.h, each call that may grow it noted). Not managed
        // by measurement (DESIGN 885): as managed objects the engines are
        // fresh pages every stream, the sweep's to give back, and a 256-byte
        // stream encoded 27-86 % slower (lz4 61 %, snappy 86 %, zstd 39 %,
        // brotli 27 %, and brotli's large 19 %); bzip2's tables managed cost
        // no time but left each one-shot's 8.8 MB to the sweep
        CountedEngine<Encoder> _encoder;
        ManagedOutput _pending;   // managed (block.h)
        optional<io::error> _error;
        bool _started = false;
        bool _closed = false;
    };

    // The state a CodecReader handle holds: the input read up to 32 KB at
    // a time (1 KB first, then 8 KB and 32 KB, a rung of block.h after a
    // read that fills it), each
    // read decoding into the caller's room directly; the task's form does
    // it in portions of 64 KB with a yield between them. The decoder is
    // the stream's engine, let go of when the stream's work ends — the end
    // of the data, its first error, its close — with the input (DESIGN 872)
    template<class Decoder, class Options>
    struct CodecReaderState {
        static constexpr size_t FirstInput = FirstInputBytes;            // the input's first size (block.h: 1 KB)
        static constexpr size_t InputBytes = size_t(32) << 10;           // at most: the largest block of whole pages
        static constexpr size_t Portion = size_t(64) << 10;

        CodecReaderState(const io::reader& in, const Options& o, const limits& l) noexcept
        : _in(in)
        , _options(o)
        , _limits(l)
        , _decoder()
        , _input(FirstInput) {
            _decoder.make(o, l);
        }

        // The decoder's figure is noted where the call leaves with the
        // decoder held and before the source is read, not after each step:
        // a stream that ends in its first read makes its window and gives it
        // back inside one call and moves the count by nothing (DESIGN 1417,
        // round 1)
        expected<size_t, io::error> read(span<byte> out) {
            size_t pos = 0;
            for (;;) {
                if (_closed) {
                    return io::detail::fail(io::error(io::errc::closed, "read", Decoder::name));
                }
                if (_error) {
                    if (pos) {
                        _decoder.note();
                        return pos;
                    }
                    _let_go();
                    return io::detail::fail(to_io_error(*_error, Decoder::name));
                }
                if (_ended || pos == out.size()) {
                    if (_ended) {
                        _let_go();
                    } else {
                        _decoder.note();
                    }
                    return pos;
                }
                if (_step(out, pos, out.size())) {
                    _decoder.note();
                    if (pos) {
                        return pos;
                    }
                    if (auto e = _fill()) {
                        _let_go();   // the first error ends the work
                        return io::detail::fail(*e);
                    }
                }
            }
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return co_read(tracked_ptr<CodecReaderState>(this), std::move(out));   // held by a tracked_ptr: a handle's state
        }

        async::task<expected<size_t, io::error>> co_read(tracked_ptr<CodecReaderState> keep, slice<byte> out) noexcept {
            size_t pos = 0;
            for (;;) {
                if (_closed) {
                    co_return io::detail::fail(io::error(io::errc::closed, "read", Decoder::name));
                }
                if (_error) {
                    if (pos) {
                        _decoder.note();
                        co_return pos;
                    }
                    _let_go();
                    co_return io::detail::fail(to_io_error(*_error, Decoder::name));
                }
                if (_ended || pos == out.size()) {
                    if (_ended) {
                        _let_go();
                    } else {
                        _decoder.note();
                    }
                    co_return pos;
                }
                const size_t before = pos;
                if (_step(out, pos, std::min(out.size(), pos + Portion))) {
                    _decoder.note();   // before the suspension: a task let go of there leaves its sweep nothing unnoted
                    if (pos) {
                        co_return pos;
                    }
                    if (auto e = co_await _async_fill()) {
                        _let_go();   // the first error ends the work
                        co_return io::detail::fail(*e);
                    }
                } else if (pos != before && pos != out.size()) {
                    _decoder.note();
                    co_await async::yield();   // a portion made: the worker's other tasks before the next
                }
            }
        }

        // Closes in, as buffered_reader's close does; the decoder and the
        // input let go of, every later read io::errc::closed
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
            if (_decoder) {
                _decoder->reset();
                _decoder.note();
            } else {
                _decoder.make(_options, _limits);   // let go of at the end of the last stream
            }
            _in_begin = _in_end = 0;
            _source_ended = false;
            _ended = false;
            _closed = false;
            _error = nullopt;
        }

        // Whether the decoder is held (the tests: let go of at the end of the work)
        SGCL_INLINE_HOT bool holds_engine() const noexcept {
            return bool(_decoder);
        }

        // The bytes the state holds as counted (the tests: the decoder)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _decoder.noted();
        }

    private:
        // The stream's work ended (its end, its first error, its close):
        // the decoder and the input let go of
        void _let_go() noexcept {
            _decoder.reset();
            _input.release();
            _input.resize(FirstInput, 0);   // a reset's stream starts at the first rung again
            _in_begin = _in_end = 0;
        }

        // Decodes what the input holds into out[pos, cap); true when it
        // needs more input
        bool _step(span<byte> out, size_t& pos, size_t cap) noexcept {
            const uint8_t* p = _input.data() + _in_begin;
            auto st = _decoder->decode(p, _input.data() + _in_end, _source_ended, reinterpret_cast<uint8_t*>(out.data()), pos, cap);
            _in_begin = size_t(p - _input.data());
            switch (st) {
                case CodecStatus::done:
                    _ended = true;
                    return false;
                case CodecStatus::failed:
                    _error = error(_decoder->error, _decoder->offset(), _decoder->error_text ? string(_decoder->error_text) : string());
                    return false;
                case CodecStatus::need_room:
                    return false;
                case CodecStatus::need_input:
                    break;
            }
            return true;
        }

        // The input buffer a rung larger (block.h: 1 KB, 8 KB, 32 KB) when
        // the last read filled it (a short stream reads into the first
        // block alone); the decoder has taken every byte of it
        SGCL_INLINE_HOT void _grow_input() noexcept {
            if (_in_end == _input.size() && _in_end < InputBytes) {
                _input.resize(next_rung<InputBytes>(_in_end), 0);
            }
        }

        // The decoder takes every byte it is given, so the buffer is empty
        // when it asks for more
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
        SGCL_NOINLINE optional<io::error> _fill_waited() {
            return _took(read_waited(_in, _input.managed_room(0, _input.size())));
        }

        async::task<optional<io::error>> _async_fill() noexcept {
            _grow_input();
            _in_begin = _in_end = 0;
            auto r = co_await _in.async_read(_input.managed_room(0, _input.size()));   // the read may run on the pool: into a managed block the slice holds
            co_return _took(r);
        }

        SGCL_INLINE_HOT optional<io::error> _took(const expected<size_t, io::error>& r) noexcept {
            if (!r) {
                _error = error(r.error(), _decoder->offset());
                return r.error();
            }
            if (*r == 0) {
                _source_ended = true;
            }
            _in_end = std::min(*r, _input.size());   // a source that answers more than the room: the room (review F5, DESIGN 885)
            return nullopt;
        }

        io::reader _in;
        Options _options;
        limits _limits;
        // The engine: the decoder's window and tables, let go of at the
        // end of the data, the first error or the close; a reader let go of
        // before then keeps them until the sweep, counted (DESIGN 1417:
        // counted_engine.h, each decode noted). Not managed by measurement
        // (DESIGN 885): as managed objects a 256-byte stream decoded 14-86 %
        // slower (lz4 81 %, snappy 86 %, zstd 33 %, bzip2 14 %)
        CountedEngine<Decoder> _decoder;
        InputBuffer<InputBytes> _input;   // managed (block.h): 1 KB first, by the rungs to 32 KB
        size_t _in_begin = 0;   // the input not yet taken: [_in_begin, _in_end)
        size_t _in_end = 0;
        bool _source_ended = false;
        bool _ended = false;
        bool _closed = false;
        optional<error> _error;
    };

    // The handles' bodies (codec_stream.h), each over the state its word
    // holds: an empty handle throws its logic_error at the call
    // (io::detail::held), an async form before its task is made
    template<class D, class E, class O>
    CodecWriter<D, E, O>::CodecWriter(const io::writer& out, const O& o)
    : _s(make_tracked<CodecWriterState<E, O>>(io::detail::kept_by_stream(out, "compress", E::name, "writer"), o)) {
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->write(data);
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_write(s, std::move(data));
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::flush() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->flush();
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::async_flush() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_flush(s);
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::close() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->close();
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::async_close() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_close(s);
    }

    template<class D, class E, class O>
    bool CodecWriter<D, E, O>::is_closed() const {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->is_closed();
    }

    template<class D, class E, class O>
    auto CodecWriter<D, E, O>::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->last_error();
    }

    template<class D, class E, class O>
    void CodecWriter<D, E, O>::reset(const io::writer& out) const {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        s->reset(io::detail::kept_by_stream(out, "compress", E::name, "writer"));
    }

    template<class D, class De, class O>
    CodecReader<D, De, O>::CodecReader(const io::reader& in, const O& o, const limits& l)
    : _s(make_tracked<CodecReaderState<De, O>>(io::detail::kept_by_stream(in, "compress", De::name, "reader"), o, l)) {
    }

    template<class D, class De, class O>
    auto CodecReader<D, De, O>::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->read(out);
    }

    template<class D, class De, class O>
    auto CodecReader<D, De, O>::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        return s->co_read(s, std::move(out));
    }

    template<class D, class De, class O>
    auto CodecReader<D, De, O>::close() const -> expected<void, io::error> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->close();
    }

    template<class D, class De, class O>
    auto CodecReader<D, De, O>::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->async_close();
    }

    template<class D, class De, class O>
    auto CodecReader<D, De, O>::last_error() const -> const optional<error>& {
        return io::detail::held(_s, io::detail::EmptyHandle<D>::name)->last_error();
    }

    template<class D, class De, class O>
    void CodecReader<D, De, O>::reset(const io::reader& in) const {
        const auto& s = io::detail::held(_s, io::detail::EmptyHandle<D>::name);
        s->reset(io::detail::kept_by_stream(in, "compress", De::name, "reader"));
    }
}

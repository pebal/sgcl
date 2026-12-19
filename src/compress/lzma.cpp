//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/lzma.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/lzma_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress {
    auto lzma::compress(span<const byte> data, const options& o) -> vector<byte> {
        auto s = _settings(o);
        if (!s) {
            throw std::invalid_argument(std::string("compress::lzma: ") + s.error());
        }
        auto enc = std::make_unique<detail::LzmaEncoder>(*s);
        const uint8_t* p = detail::bytes(data);
        enc->attach(p, data.size());
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(data.size() / 3 + 64);
        _header(out, s->props, enc->dictionary(), data.size());
        (void)enc->run(true, out);
        enc->finish(false, out);
        return detail::to_vector(out.data(), out.size());
    }

    auto lzma::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        const uint8_t* p = detail::bytes(data);
        const size_t n = data.size();
        detail::LzmaProperties props;
        uint64_t size;
        if (auto e = _parse_header(p, n, l, props, size)) {
            return unexpected<error>(*e);
        }
        using Decoder = detail::LzmaDecoder;
        // the output is the dictionary: a match reaches back into it
        const uint64_t ceiling = size != UINT64_MAX ? size : l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        // a size in the header is believed only as far as the output grows to it
        uint64_t guess = std::min<uint64_t>(std::max<uint64_t>(uint64_t(n) * 8, uint64_t(1) << 16), uint64_t(256) << 20);
        size_t capacity = size_t(std::min<uint64_t>(guess, ceiling));
        vector<byte> result;
        result.resize(capacity + Decoder::CopySlack);
        auto dec = std::make_unique<Decoder>();
        dec->reset(props, size);
        const uint8_t* in = p + HeaderSize;
        size_t pos = 0;
        for (;;) {
            auto out = reinterpret_cast<uint8_t*>(result.data());
            auto st = dec->decode<true>(out, capacity + Decoder::CopySlack, pos, capacity, in, p + n, true);
            if (st == detail::LzmaStatus::done) {
                break;
            }
            if (st == detail::LzmaStatus::failed) {
                return unexpected<error>(error(dec->error, HeaderSize + dec->taken(), dec->error_text ? string(dec->error_text) : string()));
            }
            // need_room: grown, up to the limit
            if (capacity >= ceiling || uint64_t(capacity) > l.max_size) {
                return unexpected<error>(error(errc::too_large, HeaderSize + dec->taken(), "lzma: decompressed data past the limit"));
            }
            capacity = size_t(std::min<uint64_t>({uint64_t(capacity) * 2, ceiling, uint64_t(SIZE_MAX) - Decoder::CopySlack}));
            result.resize(capacity + Decoder::CopySlack);
        }
        if (pos > l.max_size) {
            return unexpected<error>(error(errc::too_large, HeaderSize + dec->taken(), "lzma: decompressed data past the limit"));
        }
        result.resize(pos);
        detail::give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    auto lzma::_settings(const options& o) noexcept -> expected<detail::LzmaEncoderSettings, const char*> {
        int level = o.level.value();
        if (level < 0) {
            return unexpected<const char*>("a level of 0..9 (huffman_only is DEFLATE's)");
        }
        if (o.lc > 8 || o.lp > 4 || o.pb > 4) {
            return unexpected<const char*>("lc 0..8, lp 0..4, pb 0..4");
        }
        if (o.dictionary && (o.dictionary < detail::lzma_model::DictionaryMin || o.dictionary > MaxDictionary)) {
            return unexpected<const char*>("a dictionary of 4 KiB to 1.5 GiB");
        }
        auto s = detail::LzmaEncoderSettings::of(level, o.extreme);
        s.props.lc = o.lc;
        s.props.lp = o.lp;
        s.props.pb = o.pb;
        if (o.dictionary) {
            s.props.dictionary = o.dictionary;
        }
        return s;
    }

    auto lzma::_parse_header(const uint8_t* p, size_t n, const limits& l, detail::LzmaProperties& props, uint64_t& size) noexcept -> optional<error> {
        if (n < HeaderSize) {
            return error(errc::unexpected_end, n, "lzma: unexpected end in the header");
        }
        if (!detail::LzmaProperties::from_byte(p[0], props)) {
            return error(errc::invalid_header, 0, "lzma: properties byte past 224");
        }
        props.dictionary = detail::le32(p + 1);
        size = uint64_t(detail::le32(p + 5)) | uint64_t(detail::le32(p + 9)) << 32;
        if (_memory(props, size) > l.max_memory) {
            return error(errc::too_large, 0, "lzma: the dictionary needs more memory than the limit allows");
        }
        if (size != UINT64_MAX && size > l.max_size) {
            return error(errc::too_large, 0, "lzma: decompressed data past the limit");
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaReaderState::_async_fill() noexcept -> async::task<optional<io::error>> {
        size_t room = _make_room();
        auto r = co_await _in.async_read(_input.managed_room(_in_end, room));   // the read may run on the pool: into the managed input, which the slice holds
        co_return _took(r, r ? std::min(*r, room) : 0, room);   // never a byte past the room
    }

    auto detail::LzmaReaderState::_fill_waited(size_t room) -> optional<io::error> {
        auto r = detail::read_waited(_in, _input.managed_room(_in_end, room));
        return _took(r, r ? std::min(*r, room) : 0, room);
    }
}

namespace sgcl::inline v1::compress {
    void detail::LzmaReaderState::_grow_input() noexcept {
        _input.resize(detail::next_rung<InputBytes>(_input.size()), _in_end);
        _room_filled = false;   // once a read
    }
}

namespace sgcl::inline v1::compress {
    size_t detail::LzmaReaderState::_grow_window() noexcept {
        size_t cap = std::min(_window_size, std::max(_window_cap * 2, FirstWindow));
        vector<uint8_t> w;
        sgcl::detail::VectorOverwrite::resize(w, cap);   // every byte read from it is decoded into it first
        sgcl::detail::copy_bytes(w.data(), _window.data(), _pos);
        _window = std::move(w);
        _window_cap = cap;
        return cap;
    }
}

namespace sgcl::inline v1::compress {
    bool detail::LzmaReaderState::_advance() noexcept {
        if (!_started) {
            size_t have = _in_end - _in_begin;
            if (have < HeaderSize && !_source_ended) {
                return true;
            }
            detail::LzmaProperties props;
            uint64_t size;
            if (auto e = lzma::_parse_header(_input.data() + _in_begin, have, _limits, props, size)) {
                _error = *e;
                return false;
            }
            _in_begin += HeaderSize;
            uint64_t dictionary = std::max(props.dictionary, detail::lzma_model::DictionaryMin);
            size_t want = size_t(std::max<uint64_t>(std::min(dictionary, size), 1));
            // the window grows with what is decoded, doubling up to
            // want: the header's dictionary is believed only as far as
            // the data reaches (DESIGN 548 a); one twice too large, kept
            // from a stream before, is let go
            if (_window_cap > want * 2) {
                _window = vector<uint8_t>();
                _window_cap = 0;
            }
            if (!_window_cap) {
                _window_cap = std::min(want, FirstWindow);
                sgcl::detail::VectorOverwrite::resize(_window, _window_cap);   // every byte read from it is decoded into it first
            }
            _window_size = want;
            _decoder->reset(props, size);
            _decoder.note();   // its literal probabilities, by the header's lc and lp
            _started = true;
        }
        if (_pos != _from) {
            return false;   // hand out first
        }
        size_t ring = std::min(_window_cap, _window_size);
        if (_pos == ring) {
            if (ring < _window_size) {
                ring = _grow_window();   // not round yet: it goes round only at its full size
            } else {
                _pos = _from = 0;
            }
        }
        const uint8_t* in = _input.data() + _in_begin;
        size_t limit = std::min(ring, _pos + Chunk);
        auto st = _decoder->decode<false>(_window.data(), ring, _pos, limit, in, _input.data() + _in_end, _source_ended);
        _in_begin = size_t(in - _input.data());
        switch (st) {
            case detail::LzmaStatus::done:
                _ended = true;
                return false;
            case detail::LzmaStatus::failed:
                _fail(_decoder->error, HeaderSize + _decoder->taken(), _decoder->error_text);
                return false;
            case detail::LzmaStatus::need_room:
                return false;
            case detail::LzmaStatus::need_input:
                break;
        }
        return _pos == _from;
    }
}

namespace sgcl::inline v1::compress {
    void detail::LzmaReaderState::reset(const io::reader& in) noexcept {
        _in = in;
        if (!_decoder) {
            _decoder.make();   // let go of at the end of the last stream
        }
        _in_begin = _in_end = 0;
        _consumed = 0;
        _pos = _from = 0;
        _source_ended = false;
        _room_filled = false;
        _ended = false;
        _started = false;
        _closed = false;
        _error = nullopt;
        _since_yield = 0;
    }

    void detail::LzmaReaderState::_let_go() noexcept {
        _decoder.reset();
        _window = vector<uint8_t>();
        _window_cap = 0;
        _input.release();
        _input.resize(FirstInput, 0);   // a reset's stream starts at the first rung again
        _pos = _from = 0;
        _in_begin = _in_end = 0;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaReaderState::co_read(tracked_ptr<LzmaReaderState> keep, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        for (;;) {
            if (size_t n = _hand_out(out)) {
                // decoding is work, not a wait: every 64 KB handed out
                // the task lets the worker go
                _since_yield += n;
                if (_since_yield >= YieldEvery) {
                    _since_yield = 0;
                    co_await async::yield();
                }
                co_return n;
            }
            if (_closed) {
                co_return io::detail::fail(io::error(io::errc::closed, "read", "lzma"));
            }
            if (_error) {
                _let_go();
                co_return io::detail::fail(detail::to_io_error(*_error, "lzma"));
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
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaReaderState::read(span<byte> out) -> expected<size_t, io::error> {
        for (;;) {
            if (size_t n = _hand_out(out)) {
                return n;
            }
            if (_closed) {
                return io::detail::fail(io::error(io::errc::closed, "read", "lzma"));
            }
            if (_error) {
                _let_go();
                return io::detail::fail(detail::to_io_error(*_error, "lzma"));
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
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::_async_drain() noexcept -> async::task<optional<io::error>> {
        size_t at = 0;
        while (at < _engine->pending.size()) {
            if (!_block) {
                _block = make_tracked<io::detail::CopyBlock>();
            }
            const std::vector<uint8_t>& pending = _engine->pending;
            size_t k = std::min(pending.size() - at, _block->size());
            sgcl::detail::copy_bytes(_block->data(), pending.data() + at, k);
            auto w = co_await _out.async_write(slice<const byte>(_block, _block->data(), k));
            if (!w) {
                co_return _failed(w.error());
            }
            at += k;
        }
        _written();
        co_return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::_drain() -> optional<io::error> {
        if (_engine->pending.empty()) {
            return nullopt;
        }
        auto w = _out.write(detail::view(_engine->pending));
        if (!w) {
            return _failed(w.error());
        }
        _written();
        return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::_check(const char* op) noexcept -> optional<io::error> {
        if (_error) {
            return _error;
        }
        if (_closed) {
            return _failed(io::error(io::errc::closed, op, "lzma"));   // kept as every error
        }
        if (!_engine) {
            return _failed(io::error(make_error_code(errc::invalid_argument), op, "lzma"));
        }
        if (!_started) {
            _started = true;
            lzma::_header(_engine->pending, _settings.props, _engine->encoder.dictionary(), UINT64_MAX);
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    void detail::LzmaWriterState::reset(const io::writer& out) noexcept {
        _out = out;
        if (_engine) {
            _engine->encoder.restart();
            _engine->pending.clear();
            _engine.note();
        } else if (!_invalid) {
            _engine.make(_settings);   // let go of at the end of the last stream
        }
        _started = false;
        _closed = false;
        _error = nullopt;
    }

    detail::LzmaWriterState::LzmaWriterState(const io::writer& out, const lzma::options& o) noexcept
    : _out(out) {
        auto s = lzma::_settings(o);
        if (s) {
            _settings = *s;
            _engine.make(_settings);
        } else {
            _invalid = true;
        }
    }

    auto detail::LzmaWriterState::_failed(io::error e) noexcept -> const optional<io::error>& {
        _error = std::move(e);
        _release();
        return _error;
    }

    void detail::LzmaWriterState::_release() noexcept {
        _engine.reset();   // the encoder and its sink, given back to the count
        _block = nullptr;
    }

    void detail::LzmaWriterState::_written() noexcept {
        std::vector<uint8_t>& pending = _engine->pending;
        pending.clear();
        if (pending.capacity() > KeepPending) {
            std::vector<uint8_t>().swap(pending);   // the same object: the encoder's sink stays its address
        }
        _engine.note();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::co_close(tracked_ptr<LzmaWriterState> keep) noexcept -> async::task<expected<void, io::error>> {
        if (_closed && !_error) {
            co_return expected<void, io::error>();
        }
        if (auto e = _check("close")) {
            co_return io::detail::fail(*e);
        }
        _closed = true;
        while (_engine->encoder.run(true, _engine->pending, Portion) != detail::LzmaRun::done) {
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            co_await async::yield();
        }
        _engine->encoder.finish(true, _engine->pending);
        if (auto e = co_await _async_drain()) {
            co_return io::detail::fail(*e);
        }
        _release();   // the stream ended
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::close() -> expected<void, io::error> {
        if (_closed && !_error) {
            return {};
        }
        if (auto e = _check("close")) {
            return io::detail::fail(*e);
        }
        _closed = true;
        (void)_engine->encoder.run(true, _engine->pending);
        _engine->encoder.finish(true, _engine->pending);
        if (auto e = _drain()) {
            return io::detail::fail(*e);
        }
        _release();   // the stream ended
        return {};
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::co_write(tracked_ptr<LzmaWriterState> keep, slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        if (auto e = _check("write")) {
            co_return io::detail::fail(*e);
        }
        const uint8_t* p = detail::bytes(data);
        size_t n = data.size();
        for (;;) {
            size_t k = _engine->encoder.append(p, n);
            p += k;
            n -= k;
            // the work in portions, the worker let go between them
            while (_engine->encoder.run(false, _engine->pending, Portion) != detail::LzmaRun::done) {
                if (auto e = co_await _async_drain()) {
                    co_return io::detail::fail(*e);
                }
                co_await async::yield();
            }
            _engine.note();   // the window and the tables grow with the data
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            if (!n) {
                co_return data.size();
            }
        }
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzmaWriterState::write(span<const byte> data) -> expected<size_t, io::error> {
        if (auto e = _check("write")) {
            return io::detail::fail(*e);
        }
        const uint8_t* p = detail::bytes(data);
        size_t n = data.size();
        for (;;) {
            size_t k = _engine->encoder.append(p, n);
            p += k;
            n -= k;
            (void)_engine->encoder.run(false, _engine->pending);
            _engine.note();   // the window and the tables grow with the data
            if (auto e = _drain()) {
                return io::detail::fail(*e);
            }
            if (!n) {
                return data.size();
            }
        }
    }
}


namespace sgcl::inline v1::compress {
    // The handles: each operation over the state its word holds, an empty
    // handle's logic_error at the call (an async form's before its task)
    lzma::writer::writer(const io::writer& out, const options& o)
    : _s(make_tracked<detail::LzmaWriterState>(io::detail::kept_by_stream(out, "compress", "lzma", "writer"), o)) {
    }

    auto lzma::writer::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::lzma::writer")->write(data);
    }

    auto lzma::writer::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzma::writer");
        return s->co_write(s, std::move(data));
    }

    auto lzma::writer::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::lzma::writer")->close();
    }

    auto lzma::writer::async_close() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzma::writer");
        return s->co_close(s);
    }

    bool lzma::writer::is_closed() const {
        return io::detail::held(_s, "compress::lzma::writer")->is_closed();
    }

    auto lzma::writer::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, "compress::lzma::writer")->last_error();
    }

    void lzma::writer::reset(const io::writer& out) const {
        const auto& s = io::detail::held(_s, "compress::lzma::writer");
        s->reset(io::detail::kept_by_stream(out, "compress", "lzma", "writer"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }

    lzma::reader::reader(const io::reader& in, const limits& l)
    : _s(make_tracked<detail::LzmaReaderState>(io::detail::kept_by_stream(in, "compress", "lzma", "reader"), l)) {
    }

    auto lzma::reader::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::lzma::reader")->read(out);
    }

    auto lzma::reader::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzma::reader");
        return s->co_read(s, std::move(out));
    }

    auto lzma::reader::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::lzma::reader")->close();
    }

    auto lzma::reader::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, "compress::lzma::reader")->async_close();
    }

    auto lzma::reader::last_error() const -> const optional<error>& {
        return io::detail::held(_s, "compress::lzma::reader")->last_error();
    }

    void lzma::reader::reset(const io::reader& in) const {
        const auto& s = io::detail::held(_s, "compress::lzma::reader");
        s->reset(io::detail::kept_by_stream(in, "compress", "lzma", "reader"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::LzmaWriterState>() noexcept {
        return make_writer_table<compress::detail::LzmaWriterState>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::LzmaReaderState>() noexcept {
        return make_reader_table<compress::detail::LzmaReaderState>();
    }
}

namespace sgcl::inline v1::compress {
    auto lzma::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto lzma::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }
}

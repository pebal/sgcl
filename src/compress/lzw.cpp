//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/lzw.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lzw.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/lzw_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    void LzwBitWriter::put(uint32_t code, uint32_t width, std::vector<uint8_t>& out) noexcept {
        if (msb) {
            bits = bits << width | code;
            count += width;
            while (count >= 8) {
                count -= 8;
                out.push_back(uint8_t(bits >> count));
            }
        } else {
            bits |= code << count;
            count += width;
            while (count >= 8) {
                out.push_back(uint8_t(bits));
                bits >>= 8;
                count -= 8;
            }
        }
    }

    bool LzwEncoder::write(const uint8_t* p, size_t n, std::vector<uint8_t>& out) noexcept {
        if (!_started) {
            _started = true;
            _out.put(_clear, _width, out);
        }
        const uint32_t limit = _clear;
        uint32_t* const slots = _slots.get();
        uint32_t current = _current;
        uint32_t next = _next;
        size_t i = 0;
        if (current == None && n > 0) {
            if (p[0] >= limit) {
                return false;
            }
            current = p[0];
            i = 1;
        }
        uint16_t codes[Block + BlockClears];
        bool taken = true;
        while (i < n && taken) {
            const size_t end = std::min(n, i + Block);
            size_t made = 0;
            for (; i < end; ++i) {
                const uint32_t b = p[i];
                if (b >= limit) [[unlikely]] {
                    taken = false;
                    break;
                }
                const uint32_t key = current << 8 | b;
                uint32_t slot = _hash(key);
                uint32_t found;
                while ((found = slots[slot]) != 0 && (found >> LzwMaxWidth) != key) {
                    slot = (slot + 1) & (Slots - 1);
                }
                // not found: the string's code out, a new code for it
                // and b, and b the string; found: its code the string
                const uint32_t miss = found == 0;
                codes[made] = uint16_t(current);
                made += miss;
                slots[slot] = miss ? (key << LzwMaxWidth | next) : found;
                next += miss;
                current = miss ? b : (found & (LzwCodes - 1));
                if (next == LzwCodes) [[unlikely]] {
                    // 4095 was the code just made: a clear code in its
                    // place, the table started over
                    codes[made++] = ClearMark;
                    std::memset(slots, 0, Slots * sizeof(uint32_t));
                    next = _clear + 2;
                }
            }
            _emit(codes, made, out);
        }
        _current = current;
        return taken;
    }

    void LzwEncoder::finish(std::vector<uint8_t>& out) noexcept {
        if (!_started) {
            _started = true;
            _out.put(_clear, _width, out);
        }
        if (_current != None) {
            uint16_t codes[2] = {uint16_t(_current), ClearMark};
            // the code made after it the last (4095): a clear code in
            // its place
            const bool full = _next == LzwCodes - 1;
            _emit(codes, full ? 2 : 1, out);
            if (full) {
                std::memset(_slots.get(), 0, Slots * sizeof(uint32_t));
            }
            _current = None;
        }
        _out.put(_clear + 1, _width, out);
        _out.flush(out);
    }

    void LzwEncoder::_emit(const uint16_t* codes, size_t n, std::vector<uint8_t>& out) noexcept {
        const size_t base = out.size();
        out.resize(base + 2 * n + 8);   // 12 bits a code at most, and 4 bytes a store
        uint8_t* o = out.data() + base;
        const bool msb = _out.msb;
        uint64_t bits = _out.bits;
        uint32_t count = _out.count;
        uint32_t width = _width;
        uint32_t next = _next;
        for (size_t i = 0; i < n; ++i) {
            uint32_t c = codes[i];
            const uint32_t w = width;
            if (c == ClearMark) [[unlikely]] {
                c = _clear;
                width = _literal_width + 1;
                next = _clear + 2;
            } else {
                width += next == (1u << width);
                ++next;
            }
            bits = msb ? bits << w | c : bits | uint64_t(c) << count;
            count += w;
            if (count >= 32) {
                const uint32_t v = msb ? uint32_t(bits >> (count - 32)) : uint32_t(bits);
                if (msb) {
                    o[0] = uint8_t(v >> 24);
                    o[1] = uint8_t(v >> 16);
                    o[2] = uint8_t(v >> 8);
                    o[3] = uint8_t(v);
                } else {
                    o[0] = uint8_t(v);
                    o[1] = uint8_t(v >> 8);
                    o[2] = uint8_t(v >> 16);
                    o[3] = uint8_t(v >> 24);
                    bits >>= 32;
                }
                o += 4;
                count -= 32;
            }
        }
        // whole bytes out, fewer than 8 bits kept, as LzwBitWriter keeps them
        while (count >= 8) {
            count -= 8;
            if (msb) {
                *o++ = uint8_t(bits >> count);
            } else {
                *o++ = uint8_t(bits);
                bits >>= 8;
            }
        }
        _out.bits = uint32_t(bits);
        _out.count = count;
        _width = width;
        _next = next;
        out.resize(size_t(o - out.data()));
    }

    void LzwDecoder::reset() noexcept {
        for (uint32_t c = 0; c < _clear; ++c) {
            _prefix[c] = 0;
            _suffix[c] = uint8_t(c);
            _first[c] = uint8_t(c);
            _length[c] = 1;
        }
        _start_over();
        _bits = 0;
        _count = 0;
        _pulled = 0;
        _done = false;
        _failed = false;
        error = errc::corrupt;
        error_text = nullptr;
    }

    auto LzwDecoder::decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept -> LzwStatus {
        if (_failed) {
            return LzwStatus::failed;
        }
        if (_done) {
            return LzwStatus::done;
        }
        for (;;) {
            while (_count <= 56 && in < end) {
                uint64_t b = *in++;
                _bits = _msb ? _bits << 8 | b : _bits | b << _count;
                _count += 8;
                ++_pulled;
            }
            if (_count < _width) {
                if (final) {
                    return _fail(errc::unexpected_end, "lzw: unexpected end of the data (no end code)");
                }
                return LzwStatus::need_input;
            }
            uint32_t mask = (1u << _width) - 1;
            uint32_t code = _msb ? uint32_t(_bits >> (_count - _width)) & mask : uint32_t(_bits) & mask;
            uint32_t length;
            if (code < _clear) {
                length = 1;
            } else if (code == _clear) {
                _take();
                _start_over();
                continue;
            } else if (code == _clear + 1) {
                _take();
                _done = true;
                return LzwStatus::done;
            } else if (code < _next) {
                length = _length[code];
            } else if (code == _next && _previous != None) {
                length = _length[_previous] + 1u;   // the string of the code before and its own first byte
            } else {
                return _fail(errc::corrupt, "lzw: a code past the table");
            }
            if (cap - pos < length) {
                return LzwStatus::need_room;
            }
            _take();
            if (_previous != None && _next < LzwCodes) {
                uint32_t n = _next++;
                _prefix[n] = uint16_t(_previous);
                _first[n] = _first[_previous];
                _suffix[n] = code == n ? _first[_previous] : _first[code];
                _length[n] = uint16_t(_length[_previous] + 1);
                if (_next == (1u << _width) && _width < LzwMaxWidth) {
                    ++_width;
                }
            }
            uint8_t* at = out + pos + length;
            for (uint32_t c = code; at != out + pos;) {
                *--at = _suffix[c];
                c = _prefix[c];
            }
            pos += length;
            _previous = code;
        }
    }

    auto LzwDecoder::_fail(errc code, const char* text) noexcept -> LzwStatus {
        error = code;
        error_text = text;
        _failed = true;
        return LzwStatus::failed;
    }
}

namespace sgcl::inline v1::compress {
    auto lzw::compress(span<const byte> data, order o, int literal_width) -> vector<byte> {
        detail::lzw_check_width(literal_width);
        detail::LzwEncoder e(o == order::msb, literal_width);
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(data.size() / 2 + 16);
        if (!e.write(detail::bytes(data), data.size(), out)) {
            throw std::invalid_argument("compress::lzw: a byte past the literal width");
        }
        e.finish(out);
        return detail::to_vector(out.data(), out.size());
    }

    auto lzw::decompress(span<const byte> data, order o, int literal_width, const limits& l) -> expected<vector<byte>, error> {
        detail::lzw_check_width(literal_width);
        auto d = std::make_unique<detail::LzwDecoder>(o == order::msb, literal_width);
        const uint8_t* p = detail::bytes(data);
        const uint8_t* end = p + data.size();
        size_t capacity = size_t(std::min<uint64_t>(std::max<uint64_t>(uint64_t(data.size()) * 3, 1 << 12), l.max_size));
        std::unique_ptr<uint8_t[]> out(new uint8_t[std::max<size_t>(capacity, 1)]);
        size_t total = 0;
        for (;;) {
            auto st = d->decode(p, end, true, out.get(), total, capacity);
            if (st == detail::LzwStatus::done) {
                break;
            }
            if (st == detail::LzwStatus::failed) {
                return unexpected<error>(error(d->error, d->offset(), string(d->error_text)));
            }
            // need_room: the next string passes the output
            if (capacity >= l.max_size) {
                return unexpected<error>(error(errc::too_large, d->offset(), "lzw: decompressed data past the limit"));
            }
            size_t grown = size_t(std::min<uint64_t>({uint64_t(capacity) * 2 + detail::LzwCodes, l.max_size, uint64_t(SIZE_MAX)}));
            std::unique_ptr<uint8_t[]> bigger(new uint8_t[grown]);
            sgcl::detail::copy_bytes(bigger.get(), out.get(), total);
            out = std::move(bigger);
            capacity = grown;
        }
        return detail::to_vector(out.get(), total);
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwReaderState::_async_fill() noexcept -> async::task<optional<io::error>> {
        _grow_input();
        _in_begin = _in_end = 0;
        auto r = co_await _in.async_read(_input.managed_room(0, _input.size()));   // the read may run on the pool: into managed memory, which the slice holds
        co_return _took(r);
    }

    auto detail::LzwReaderState::_fill_waited() -> optional<io::error> {
        return _took(detail::read_waited(_in, _input.managed_room(0, _input.size())));
    }
}

namespace sgcl::inline v1::compress {
    bool detail::LzwReaderState::_step() noexcept {
        // every decoded byte handed out (_pos == 0): after a step that
        // stopped for room, the output a rung larger, so that a short
        // stream decodes into the first block alone and a string longer
        // than the output (a code's string reaches 4096 bytes) fits the next
        if (_output_full && _output.size() < OutputBytes) {
            _output = vector<uint8_t>(next_rung<OutputBytes>(_output.size()));
        }
        _output_full = false;
        const uint8_t* p = _input.data() + _in_begin;
        auto st = _decoder->decode(p, _input.data() + _in_end, _source_ended, _output.data(), _pos, _output.size());
        _in_begin = size_t(p - _input.data());
        switch (st) {
            case detail::LzwStatus::done:
                _ended = true;
                return false;
            case detail::LzwStatus::failed:
                _error = error(_decoder->error, _decoder->offset(), string(_decoder->error_text));
                return false;
            case detail::LzwStatus::need_room:
                _output_full = true;
                return false;
            case detail::LzwStatus::need_input:
                return _pos == 0;
        }
        return false;
    }
}

namespace sgcl::inline v1::compress {
    void detail::LzwReaderState::reset(const io::reader& in) noexcept {
        _in = in;
        if (_decoder) {
            _decoder->reset();
        } else {
            // let go of at the end of the last stream
            _decoder.make(_order == lzw::order::msb, _literal_width);
        }
        if (_output.empty()) {
            _output = vector<uint8_t>(FirstOutputBytes);
        }
        _output_full = false;
        _pos = _from = 0;
        _in_begin = _in_end = 0;
        _source_ended = false;
        _ended = false;
        _closed = false;
        _error = nullopt;
    }

    void detail::LzwReaderState::_let_go() noexcept {
        _decoder.reset();
        _output = vector<uint8_t>();
        _input.release();
        _input.resize(FirstInputBytes, 0);   // a reset's stream starts at the first rung again
        _pos = _from = 0;
        _in_begin = _in_end = 0;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwReaderState::co_read(tracked_ptr<LzwReaderState> keep, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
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
                co_return io::detail::fail(io::error(io::errc::closed, "read", "lzw"));
            }
            if (_error) {
                _let_go();
                co_return io::detail::fail(detail::to_io_error(*_error, "lzw"));
            }
            if (_ended || out.empty()) {
                if (_ended) {
                    _let_go();
                }
                co_return 0;
            }
            if (_step()) {
                if (auto e = co_await _async_fill()) {
                    _let_go();   // the first error ends the work
                    co_return io::detail::fail(*e);
                }
            }
        }
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwReaderState::read(span<byte> out) -> expected<size_t, io::error> {
        for (;;) {
            if (size_t n = _hand_out(out)) {
                return n;
            }
            if (_closed) {
                return io::detail::fail(io::error(io::errc::closed, "read", "lzw"));
            }
            if (_error) {
                _let_go();
                return io::detail::fail(detail::to_io_error(*_error, "lzw"));
            }
            if (_ended || out.empty()) {
                if (_ended) {
                    _let_go();
                }
                return 0;
            }
            if (_step()) {
                if (auto e = _fill()) {
                    _let_go();   // the first error ends the work
                    return io::detail::fail(*e);
                }
            }
        }
    }
}


namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::_async_drain() noexcept -> async::task<optional<io::error>> {
        if (_engine->pending.empty()) {
            co_return nullopt;
        }
        auto w = co_await _out.async_write(_stage.stage(_engine->pending));   // a task's write may run on the pool: the bytes it is given are managed
        _engine->pending.clear();
        if (!w) {
            co_return _failed(w.error());
        }
        co_return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::_drain() -> optional<io::error> {
        if (_engine->pending.empty()) {
            return nullopt;
        }
        auto w = _out.write(detail::view(_engine->pending));
        _engine->pending.clear();
        if (!w) {
            return _failed(w.error());
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::_invalid(const char* op) noexcept -> optional<io::error> {
        return _failed(io::error(make_error_code(errc::invalid_argument), op, "lzw"));
    }
}

namespace sgcl::inline v1::compress {
    void detail::LzwWriterState::reset(const io::writer& out) noexcept {
        _out = out;
        if (_engine) {
            _engine->encoder.reset();
            _engine->pending.clear();
        } else {
            _engine.make(_order == lzw::order::msb, _literal_width);   // let go of at the end of the last stream
        }
        _closed = false;
        _error = nullopt;
    }

    auto detail::LzwWriterState::_failed(io::error e) noexcept -> const optional<io::error>& {
        _error = std::move(e);
        _release();
        return _error;
    }

    void detail::LzwWriterState::_release() noexcept {
        _engine.reset();   // the encoder and its output, given back to the count
        _stage = detail::OutputStage();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::co_close(tracked_ptr<LzwWriterState> keep) noexcept -> async::task<expected<void, io::error>> {
        if (_closed && !_error) {
            co_return expected<void, io::error>();
        }
        if (auto e = _check("close")) {
            co_return io::detail::fail(*e);
        }
        _closed = true;
        _engine->encoder.finish(_engine->pending);
        if (auto e = co_await _async_drain()) {
            co_return io::detail::fail(*e);
        }
        _release();   // the stream ended
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::close() -> expected<void, io::error> {
        if (_closed && !_error) {
            return {};
        }
        if (auto e = _check("close")) {
            return io::detail::fail(*e);
        }
        _closed = true;
        _engine->encoder.finish(_engine->pending);
        if (auto e = _drain()) {
            return io::detail::fail(*e);
        }
        _release();   // the stream ended
        return {};
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::co_write(tracked_ptr<LzwWriterState> keep, slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        if (auto e = _check("write")) {
            co_return io::detail::fail(*e);
        }
        auto p = detail::bytes(data);
        size_t n = data.size();
        while (n) {
            size_t k = std::min(n, Piece);
            bool ok = _engine->encoder.write(p, k, _engine->pending);
            _engine.note();   // the output's room, at most a piece's codes
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            if (!ok) {
                co_return io::detail::fail(*_invalid("write"));
            }
            p += k;
            n -= k;
            if (n) {
                co_await async::yield();
            }
        }
        co_return data.size();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::LzwWriterState::write(span<const byte> data) -> expected<size_t, io::error> {
        if (auto e = _check("write")) {
            return io::detail::fail(*e);
        }
        auto p = detail::bytes(data);
        size_t n = data.size();
        while (n) {
            size_t k = std::min(n, Piece);
            bool ok = _engine->encoder.write(p, k, _engine->pending);
            _engine.note();   // the output's room, at most a piece's codes
            if (auto e = _drain()) {
                return io::detail::fail(*e);
            }
            if (!ok) {
                return io::detail::fail(*_invalid("write"));
            }
            p += k;
            n -= k;
        }
        return data.size();
    }
}


namespace sgcl::inline v1::compress {
    // The handles: each operation over the state its word holds, an empty
    // handle's logic_error at the call (an async form's before its task)
    lzw::writer::writer(const io::writer& out, order o, int literal_width)
    : _s(((void)io::detail::kept_by_stream(out, "compress", "lzw", "writer"), detail::lzw_check_width(literal_width), make_tracked<detail::LzwWriterState>(out, o, literal_width))) {   // an empty out, then a width out of range: refused at the call, in this order
    }

    auto lzw::writer::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::lzw::writer")->write(data);
    }

    auto lzw::writer::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzw::writer");
        return s->co_write(s, std::move(data));
    }

    auto lzw::writer::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::lzw::writer")->close();
    }

    auto lzw::writer::async_close() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzw::writer");
        return s->co_close(s);
    }

    bool lzw::writer::is_closed() const {
        return io::detail::held(_s, "compress::lzw::writer")->is_closed();
    }

    auto lzw::writer::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, "compress::lzw::writer")->last_error();
    }

    void lzw::writer::reset(const io::writer& out) const {
        const auto& s = io::detail::held(_s, "compress::lzw::writer");
        s->reset(io::detail::kept_by_stream(out, "compress", "lzw", "writer"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }

    lzw::reader::reader(const io::reader& in, order o, int literal_width)
    : _s(((void)io::detail::kept_by_stream(in, "compress", "lzw", "reader"), detail::lzw_check_width(literal_width), make_tracked<detail::LzwReaderState>(in, o, literal_width))) {   // an empty in, then a width out of range: refused at the call, in this order
    }

    auto lzw::reader::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::lzw::reader")->read(out);
    }

    auto lzw::reader::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::lzw::reader");
        return s->co_read(s, std::move(out));
    }

    auto lzw::reader::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::lzw::reader")->close();
    }

    auto lzw::reader::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, "compress::lzw::reader")->async_close();
    }

    auto lzw::reader::last_error() const -> const optional<error>& {
        return io::detail::held(_s, "compress::lzw::reader")->last_error();
    }

    void lzw::reader::reset(const io::reader& in) const {
        const auto& s = io::detail::held(_s, "compress::lzw::reader");
        s->reset(io::detail::kept_by_stream(in, "compress", "lzw", "reader"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::LzwWriterState>() noexcept {
        return make_writer_table<compress::detail::LzwWriterState>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::LzwReaderState>() noexcept {
        return make_reader_table<compress::detail::LzwReaderState>();
    }
}

namespace sgcl::inline v1::compress {
    auto lzw::decompress(span<const byte> data, order o, int literal_width) -> expected<vector<byte>, error> {
        return decompress(data, o, literal_width, limits{});
    }
}

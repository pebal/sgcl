//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/xz.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/bcj.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/lzma2.h>
#include <sgcl/compress/detail/lzma_decoder.h>
#include <sgcl/compress/detail/lzma_encoder.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/detail/xz_format.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/xz.h>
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
#include <src/compress/xz_state.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress {
    auto xz::compress(span<const byte> data, const options& o) -> vector<byte> {
        auto s = _setup(o);
        if (!s) {
            throw std::invalid_argument(std::string("compress::xz: ") + s.error());
        }
        const uint8_t* p = detail::bytes(data);
        const size_t n = data.size();
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(n / 3 + 128);
        detail::xz_format::stream_header(out, s->check);
        std::vector<detail::xz_format::Record> records;
        if (n) {
            std::vector<uint8_t> plain;
            const uint8_t* coded = p;
            if (!s->chain.empty()) {
                plain.assign(p, p + n);
                s->chain.apply(plain.data(), n);
                coded = plain.data();
            }
            auto enc = std::make_unique<detail::Lzma2Encoder>(s->lzma);
            enc->attach(coded, n);
            detail::LentOutput lent_body;   // the block's own room, the thread's second
            std::vector<uint8_t>& body = lent_body.out();
            body.reserve(n / 3 + 64);
            (void)enc->run(true, body);
            enc->finish(body);
            s->filters[s->count - 1].value = enc->dictionary();
            size_t before = out.size();
            detail::xz_format::block_header(out, s->filters, s->count, body.size(), n);
            size_t header = out.size() - before;
            out.insert(out.end(), body.begin(), body.end());
            while ((out.size() - before) % 4) {
                out.push_back(0);
            }
            detail::xz_format::Check c;
            c.reset(s->check);
            c.update(p, n);
            uint8_t sum[64];
            c.value(sum);
            size_t cs = detail::xz_format::check_size(s->check);
            out.insert(out.end(), sum, sum + cs);
            records.push_back({header + body.size() + cs, n});
        }
        detail::xz_format::index_and_footer(out, records, s->check);
        return detail::to_vector(out.data(), out.size());
    }

    auto xz::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        namespace f = detail::xz_format;
        using detail::Parsed;
        const uint8_t* p = detail::bytes(data);
        const size_t n = data.size();
        const size_t slack = detail::LzmaDecoder::CopySlack;
        const uint64_t ceiling = l.max_size == UINT64_MAX ? UINT64_MAX : l.max_size + 1;
        uint64_t guess = std::min<uint64_t>(std::max<uint64_t>(uint64_t(n) * 8, uint64_t(1) << 16), uint64_t(256) << 20);
        size_t capacity = size_t(std::min<uint64_t>(guess, ceiling));
        vector<byte> result;   // its room made at the first block, not before a header said this is a stream
        auto out = [&]() noexcept {
            return reinterpret_cast<uint8_t*>(result.data());
        };
        auto fail = [](errc code, uint64_t at, const char* text) noexcept {
            return unexpected<error>(error(code, at, text ? string(text) : string()));
        };
        size_t total = 0;
        size_t at = 0;
        std::unique_ptr<detail::Lzma2Decoder> dec;
        detail::FilterChain chain;
        std::vector<f::Record> records;
        for (bool first = true;; first = false) {
            if (!first && at == n) {
                break;
            }
            uint8_t check;
            auto sh = f::parse_stream_header(p + at, n - at, check);
            if (sh.status != Parsed::ok) {
                return fail(sh.status == Parsed::more ? errc::unexpected_end : sh.code, at, sh.text);
            }
            at += sh.size;
            records.clear();
            const size_t cs = f::check_size(check);
            for (;;) {
                if (at >= n) {
                    return fail(errc::unexpected_end, n, "xz: unexpected end before the index");
                }
                if (p[at] == 0) {
                    break;
                }
                f::BlockHeader h;
                auto bh = f::parse_block_header(p + at, n - at, h);
                if (bh.status != Parsed::ok) {
                    return fail(bh.status == Parsed::more ? errc::unexpected_end : bh.code, at, bh.text);
                }
                const size_t block_at = at;
                at += h.size;
                uint32_t dictionary = h.filters[h.count - 1].value;
                if (_memory(dictionary, h.uncompressed) > l.max_memory) {
                    return fail(errc::too_large, block_at, "xz: the dictionary needs more memory than the limit allows");
                }
                if (h.uncompressed != UINT64_MAX && total + h.uncompressed > l.max_size) {
                    return fail(errc::too_large, block_at, "xz: decompressed data past the limit");
                }
                if (!dec) {
                    dec = std::make_unique<detail::Lzma2Decoder>();
                    detail::VectorOverwrite::resize(result, capacity + slack);   // every byte written before it is returned: resize(total) below
                }
                dec->reset(dictionary);
                const uint8_t* in = p + at;
                const uint8_t* end = p + n;
                if (h.compressed != UINT64_MAX && h.compressed < uint64_t(n - at)) {
                    end = in + h.compressed;
                }
                size_t pos = 0;
                for (;;) {
                    // no further than the size the block's header gives,
                    // when it gives one: data that goes on past it is
                    // corrupt there, not decoded to the limit first
                    // (xz-file-format 3.1.4; audit compress-b 9)
                    const size_t room = capacity - total;
                    const bool bounded = h.uncompressed != UINT64_MAX && h.uncompressed <= room;
                    auto st = dec->decode<true>(out() + total, capacity + slack - total, pos, bounded ? size_t(h.uncompressed) : room, in, end, true);
                    if (st == detail::LzmaStatus::done) {
                        break;
                    }
                    if (st == detail::LzmaStatus::failed) {
                        return fail(dec->error, at + dec->taken(), dec->error_text);
                    }
                    if (bounded) {
                        return fail(errc::corrupt, block_at, "xz: a block's data goes on past the size its header gives");
                    }
                    if (capacity >= ceiling || uint64_t(capacity) > l.max_size) {
                        return fail(errc::too_large, at + dec->taken(), "xz: decompressed data past the limit");
                    }
                    capacity = size_t(std::min<uint64_t>({uint64_t(capacity) * 2, ceiling, uint64_t(SIZE_MAX) - slack}));
                    detail::VectorOverwrite::resize(result, capacity + slack);
                }
                uint64_t compressed = dec->taken();
                if ((h.compressed != UINT64_MAX && h.compressed != compressed) || (h.uncompressed != UINT64_MAX && h.uncompressed != pos)) {
                    return fail(errc::corrupt, block_at, "xz: a block's sizes differ from its header's");
                }
                if (total + pos > l.max_size) {
                    return fail(errc::too_large, at + compressed, "xz: decompressed data past the limit");
                }
                f::decoding_chain(h, chain);
                chain.apply(out() + total, pos);
                at += size_t(compressed);
                for (size_t pad = size_t((4 - (h.size + compressed) % 4) % 4); pad; --pad, ++at) {
                    if (at >= n) {
                        return fail(errc::unexpected_end, n, "xz: unexpected end in a block's padding");
                    }
                    if (p[at]) {
                        return fail(errc::corrupt, at, "xz: block padding not zero");
                    }
                }
                if (n - at < cs) {
                    return fail(errc::unexpected_end, n, "xz: unexpected end in a block's check");
                }
                if (cs) {
                    f::Check c;
                    c.reset(check);
                    c.update(out() + total, pos);
                    uint8_t sum[64];
                    c.value(sum);
                    if (std::memcmp(sum, p + at, cs) != 0) {
                        return fail(errc::checksum, at, "xz: the block's check does not match its data");
                    }
                }
                at += cs;
                records.push_back({h.size + compressed + cs, pos});
                total += pos;
            }
            // the index, then the footer
            f::IndexReader index;
            index.start();
            size_t used;
            auto ix = index.step(p + at + 1, n - at - 1, records, used);
            if (ix.status != Parsed::ok) {
                return fail(ix.status == Parsed::more ? errc::unexpected_end : ix.code, at, ix.text);
            }
            at += 1 + used;
            auto ft = f::parse_footer(p + at, n - at, index.size(), check);
            if (ft.status != Parsed::ok) {
                return fail(ft.status == Parsed::more ? errc::unexpected_end : ft.code, at, ft.text);
            }
            at += ft.size;
            // stream padding: zeros in fours
            size_t zeros = 0;
            while (at < n && p[at] == 0) {
                ++at;
                ++zeros;
            }
            if (zeros % 4) {
                return fail(errc::corrupt, at, "xz: stream padding not a multiple of four bytes");
            }
        }
        result.resize(total);
        detail::give_back_room(result, n);   // a room past twice the result and 8 times the input given back (DESIGN 1016)
        return result;
    }

    uint64_t xz::_filter_id(xz::filter k) noexcept {
        switch (k) {
            case filter::x86: return 0x04;
            case filter::powerpc: return 0x05;
            case filter::ia64: return 0x06;
            case filter::arm: return 0x07;
            case filter::armt: return 0x08;
            case filter::sparc: return 0x09;
            case filter::arm64: return 0x0A;
            case filter::riscv: return 0x0B;
        }
        return 0;
    }

    auto xz::_setup(const options& o) noexcept -> expected<Setup, const char*> {
        int level = o.level.value();
        if (level < 0) {
            return unexpected<const char*>("a level of 0..9 (huffman_only is DEFLATE's)");
        }
        if (o.dictionary && (o.dictionary < detail::lzma_model::DictionaryMin || o.dictionary > MaxDictionary)) {
            return unexpected<const char*>("a dictionary of 4 KiB to 1.5 GiB");
        }
        uint8_t c = uint8_t(o.check);
        if (!detail::xz_format::check_supported(c)) {
            return unexpected<const char*>("check none, crc32, crc64 or sha256");
        }
        if (o.delta > 256) {
            return unexpected<const char*>("a Delta distance of 1..256");
        }
        if (o.bcj && _filter_id(*o.bcj) == 0) {
            return unexpected<const char*>("an unknown branch converter");
        }
        Setup s;
        s.lzma = detail::LzmaEncoderSettings::of(level, o.extreme);
        if (o.dictionary) {
            s.lzma.props.dictionary = o.dictionary;
        }
        s.check = c;
        if (o.bcj) {
            uint64_t id = _filter_id(*o.bcj);
            s.filters[s.count++] = {id, 0};
            detail::SimpleKind kind;
            detail::xz_format::simple_kind(id, kind);
            detail::SimpleFilter f;
            f.init(kind, true);
            s.chain.add(f);
        }
        if (o.delta) {
            s.filters[s.count++] = {detail::xz_format::FilterDelta, o.delta};
            detail::SimpleFilter f;
            f.init(detail::SimpleKind::delta, true, 0, o.delta);
            s.chain.add(f);
        }
        s.filters[s.count++] = {detail::xz_format::FilterLzma2, s.lzma.props.dictionary};
        return s;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzReaderState::_async_fill() noexcept -> async::task<optional<io::error>> {
        size_t room = _make_room();
        auto r = co_await _in.async_read(_input.managed_room(_in_end, room));   // the read may run on the pool: into the managed input, which the slice holds
        co_return _took(r, r ? std::min(*r, room) : 0, room);   // never a byte past the room
    }

    auto detail::XzReaderState::_fill_waited(size_t room) -> optional<io::error> {
        auto r = detail::read_waited(_in, _input.managed_room(_in_end, room));
        return _took(r, r ? std::min(*r, room) : 0, room);
    }
}

namespace sgcl::inline v1::compress {
    bool detail::XzReaderState::_decode() noexcept {
        size_t ring = std::min(_window_capacity, _window_size);
        if (_pos == ring) {
            if (ring < _window_size) {
                ring = _grow_window();   // not round yet: it goes round only at its full size
            } else {
                _pos = _from = 0;
            }
        }
        size_t limit = std::min(ring, _pos + Chunk);
        if (!_engine->chain.empty()) {
            limit = std::min(limit, _pos + _engine->chain.room());
        }
        // no further than the size the block's header gives: no byte
        // past it is handed out (audit compress-b 9)
        const bool sized = _header.uncompressed != UINT64_MAX;
        if (sized && _header.uncompressed - _block_out < limit - _pos) {
            limit = _pos + size_t(_header.uncompressed - _block_out);
        }
        const uint8_t* in = _at();
        const uint8_t* end = _input.data() + _in_end;
        bool ended = _source_ended;
        if (_header.compressed != UINT64_MAX) {
            uint64_t left = _header.compressed - std::min(_header.compressed, _engine->decoder.taken());
            if (left <= uint64_t(end - in)) {
                end = in + left;
                ended = true;
            }
        }
        size_t before = _pos;
        auto st = _engine->decoder.decode<false>(_window.data(), ring, _pos, limit, in, end, ended);
        _in_begin = size_t(in - _input.data());
        size_t made = _pos - before;
        _block_out += made;
        _engine.note();   // the probabilities come with the first chunk's properties, not the block's header
        if (made && !_engine->chain.empty()) {
            _engine->chain.push(_window.data() + before, made);
            _engine->chain.run(false);
            _from = _pos;
        }
        switch (st) {
            case detail::LzmaStatus::done:
                _decoded = true;
                return false;
            case detail::LzmaStatus::failed:
                _fail(_engine->decoder.error, _block_at + _header.size + _engine->decoder.taken(), _engine->decoder.error_text);
                return false;
            case detail::LzmaStatus::need_room:
                if (sized && _block_out == _header.uncompressed) {
                    _fail(errc::corrupt, _block_at, "xz: a block's data goes on past the size its header gives");
                }
                return false;
            case detail::LzmaStatus::need_input:
                return made == 0;
        }
        return false;
    }
}

namespace sgcl::inline v1::compress {
    bool detail::XzReaderState::_parsed(const detail::Parsed& r, bool& need) noexcept {
        need = false;
        if (r.status == detail::Parsed::failed) {
            _fail(r.code, _offset(), r.text);
            return false;
        }
        if (r.status == detail::Parsed::more) {
            if (_source_ended) {
                _fail(errc::unexpected_end, _offset() + _have(), "xz: unexpected end of the data");
            } else {
                need = true;
            }
            return false;
        }
        _in_begin += r.size;
        return true;
    }
}

namespace sgcl::inline v1::compress {
    size_t detail::XzReaderState::_hand_out(span<byte> out) noexcept {
        if (_phase != Phase::block_data || !_engine) {
            return 0;   // nothing decoded is held once the work ended
        }
        const uint8_t* src;
        size_t n;
        if (_engine->chain.empty()) {
            src = _window.data() + _from;
            n = std::min(out.size(), _pos - _from);
            _from += n;
        } else {
            src = _engine->chain.ready();
            n = std::min(out.size(), _engine->chain.ready_size());
            _engine->chain.take(n);
        }
        if (n) {
            sgcl::detail::copy_bytes(out.data(), src, n);
            _check.update(src, n);
        }
        return n;
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzReaderState::reset(const io::reader& in) noexcept {
        _in = in;
        if (!_engine) {
            _engine.make();   // let go of at the end of the last stream
        }
        _in_begin = _in_end = 0;
        _consumed = 0;
        _pos = _from = 0;
        _source_ended = false;
        _room_filled = false;
        _ended = false;
        _closed = false;
        _phase = Phase::stream_header;
        _streams = 0;
        _error = nullopt;
        _since_yield = 0;
    }

    void detail::XzReaderState::_let_go() noexcept {
        _engine.reset();   // the decoder and the filters, given back to the count
        _window = vector<uint8_t>();
        _window_capacity = 0;
        _input.release();
        _input.resize(FirstInput, 0);   // a reset's stream starts at the first rung again
        sgcl::detail::CountedVector<detail::xz_format::Record>().swap(_records);
        _pos = _from = 0;
        _in_begin = _in_end = 0;
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzReaderState::co_read(tracked_ptr<XzReaderState> keep, slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        for (;;) {
            if (size_t n = _hand_out(out)) {
                _since_yield += n;
                if (_since_yield >= YieldEvery) {
                    _since_yield = 0;
                    co_await async::yield();
                }
                co_return n;
            }
            if (_closed) {
                co_return io::detail::fail(io::error(io::errc::closed, "read", "xz"));
            }
            if (_error) {
                _let_go();
                co_return io::detail::fail(detail::to_io_error(*_error, "xz"));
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
    auto detail::XzReaderState::read(span<byte> out) -> expected<size_t, io::error> {
        for (;;) {
            if (size_t n = _hand_out(out)) {
                return n;
            }
            if (_closed) {
                return io::detail::fail(io::error(io::errc::closed, "read", "xz"));
            }
            if (_error) {
                _let_go();
                return io::detail::fail(detail::to_io_error(*_error, "xz"));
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
    auto detail::XzWriterState::_async_drain() noexcept -> async::task<optional<io::error>> {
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
    auto detail::XzWriterState::_drain() -> optional<io::error> {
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
    void detail::XzWriterState::_finish() noexcept {
        std::vector<detail::xz_format::Record> records;
        if (_block_started) {
            size_t before = _engine->pending.size();
            _engine->encoder.finish(_engine->pending);
            _compressed += _engine->pending.size() - before;
            _engine->pending.insert(_engine->pending.end(), (4 - (_header_size + _compressed) % 4) % 4, uint8_t(0));
            size_t cs = detail::xz_format::check_size(_setup->check);
            uint8_t sum[64];
            _check.value(sum);
            _engine->pending.insert(_engine->pending.end(), sum, sum + cs);
            records.push_back({_header_size + _compressed + cs, _uncompressed});
        }
        detail::xz_format::index_and_footer(_engine->pending, records, _setup->check);
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzWriterState::_feed(const uint8_t* p, size_t n, uint64_t budget) noexcept {
        for (;;) {
            size_t k = _engine->encoder.append(p, n);
            p += k;
            n -= k;
            if (!n) {
                if (!budget) {
                    (void)_run(false, 0);
                }
                return;
            }
            (void)_run(false, 0);
        }
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzWriterState::_take(const uint8_t* p, size_t n, uint64_t budget) noexcept {
        if (!n) {
            return;
        }
        _begin_block();
        _check.update(p, n);
        _uncompressed += n;
        if (_engine->chain.empty()) {
            _feed(p, n, budget);
            return;
        }
        while (n) {
            size_t k = std::min(n, _engine->chain.room());
            _engine->chain.push(p, k);
            p += k;
            n -= k;
            _engine->chain.run(false);
            size_t r = _engine->chain.ready_size();
            _feed(_engine->chain.ready(), r, budget);
            _engine->chain.take(r);
        }
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzWriterState::_check_state(const char* op) noexcept -> optional<io::error> {
        if (_error) {
            return _error;
        }
        if (_closed) {
            return _failed(io::error(io::errc::closed, op, "xz"));   // kept as every error
        }
        if (!_engine) {
            return _failed(io::error(make_error_code(errc::invalid_argument), op, "xz"));
        }
        if (!_started) {
            _started = true;
            detail::xz_format::stream_header(_engine->pending, _setup->check);
        }
        return nullopt;
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzWriterState::_start() noexcept {
        _engine->chain = _setup->chain;
        _engine.note();
        _check.reset(_setup->check);
        _started = false;
        _block_started = false;
        _uncompressed = 0;
        _compressed = 0;
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzWriterState::reset(const io::writer& out) noexcept {
        _out = out;
        if (!_engine && _setup) {
            _engine.make(_setup->lzma);   // let go of at the end of the last stream
            _start();
        } else if (_engine) {
            _engine->encoder.restart();
            _engine->pending.clear();
            _start();
        }
        _closed = false;
        _error = nullopt;
    }

    detail::XzWriterState::XzWriterState(const io::writer& out, const xz::options& o) noexcept
    : _out(out) {
        auto s = xz::_setup(o);
        if (s) {
            _setup = std::make_unique<xz::Setup>(std::move(*s));
            _engine.make(_setup->lzma);
            _start();
        }
    }

    auto detail::XzWriterState::_failed(io::error e) noexcept -> const optional<io::error>& {
        _error = std::move(e);
        _release();
        return _error;
    }

    void detail::XzWriterState::_release() noexcept {
        _engine.reset();   // the encoder, the filters and the sink, given back to the count
        _block = nullptr;
    }

    void detail::XzWriterState::_written() noexcept {
        std::vector<uint8_t>& pending = _engine->pending;
        pending.clear();
        if (pending.capacity() > KeepPending) {
            std::vector<uint8_t>().swap(pending);   // the same object: the encoder's sink stays its address
        }
        _engine.note();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzWriterState::co_close(tracked_ptr<XzWriterState> keep) noexcept -> async::task<expected<void, io::error>> {
        if (_closed && !_error) {
            co_return expected<void, io::error>();
        }
        if (auto e = _check_state("close")) {
            co_return io::detail::fail(*e);
        }
        _closed = true;
        _flush_filters();
        while (_run(true, Portion) != detail::LzmaRun::done) {
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            co_await async::yield();
        }
        _finish();
        if (auto e = co_await _async_drain()) {
            co_return io::detail::fail(*e);
        }
        _release();   // the stream ended
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzWriterState::close() -> expected<void, io::error> {
        if (_closed && !_error) {
            return {};
        }
        if (auto e = _check_state("close")) {
            return io::detail::fail(*e);
        }
        _closed = true;
        _flush_filters();
        (void)_run(true, 0);
        _finish();
        if (auto e = _drain()) {
            return io::detail::fail(*e);
        }
        _release();   // the stream ended
        return {};
    }
}

namespace sgcl::inline v1::compress {
    auto detail::XzWriterState::co_write(tracked_ptr<XzWriterState> keep, slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        if (auto e = _check_state("write")) {
            co_return io::detail::fail(*e);
        }
        const uint8_t* p = detail::bytes(data);
        size_t n = data.size();
        // the work in portions, the worker let go between them
        while (n) {
            size_t k = std::min<size_t>(n, Portion);
            _take(p, k, Portion);
            p += k;
            n -= k;
            while (_run(false, Portion) != detail::LzmaRun::done) {
                if (auto e = co_await _async_drain()) {
                    co_return io::detail::fail(*e);
                }
                co_await async::yield();
            }
            _engine.note();   // the window and the tables grow with the data
            if (auto e = co_await _async_drain()) {
                co_return io::detail::fail(*e);
            }
            if (n) {
                co_await async::yield();
            }
        }
        co_return data.size();
    }
}


namespace sgcl::inline v1::compress {
    bool detail::XzReaderState::_advance() noexcept {
        namespace f = detail::xz_format;
        for (;;) {
            bool need = false;
            switch (_phase) {
                case Phase::stream_header: {
                    if (_streams > 0 && _have() == 0 && _source_ended) {
                        _ended = true;
                        return false;
                    }
                    if (!_parsed(f::parse_stream_header(_at(), _have(), _check_type), need)) {
                        return need;
                    }
                    ++_streams;
                    _records.clear();
                    _phase = Phase::block_start;
                    break;
                }
                case Phase::block_start: {
                    if (_have() == 0) {
                        if (_source_ended) {
                            _fail(errc::unexpected_end, _offset(), "xz: unexpected end before the index");
                            return false;
                        }
                        return true;
                    }
                    if (_at()[0] == 0) {
                        ++_in_begin;
                        _index.start();
                        _phase = Phase::index;
                        break;
                    }
                    uint64_t block_at = _offset();
                    if (!_parsed(f::parse_block_header(_at(), _have(), _header), need)) {
                        return need;
                    }
                    if (!_start_block(block_at)) {
                        return false;
                    }
                    _phase = Phase::block_data;
                    break;
                }
                case Phase::block_data: {
                    if (_pending_out()) {
                        return false;   // hand out first
                    }
                    if (_decoded) {
                        if (!_engine->chain.empty() && !_flushed) {
                            _flushed = true;
                            _engine->chain.run(true);
                            if (_pending_out()) {
                                return false;
                            }
                        }
                        if ((_header.compressed != UINT64_MAX && _header.compressed != _engine->decoder.taken()) ||
                            (_header.uncompressed != UINT64_MAX && _header.uncompressed != _block_out)) {
                            _fail(errc::corrupt, _block_at, "xz: a block's sizes differ from its header's");
                            return false;
                        }
                        _phase = Phase::block_end;
                        break;
                    }
                    if (_decode()) {
                        return true;
                    }
                    if (_error) {
                        return false;
                    }
                    break;
                }
                case Phase::block_end: {
                    uint64_t compressed = _engine->decoder.taken();
                    size_t pad = size_t((4 - (_header.size + compressed) % 4) % 4);
                    size_t cs = f::check_size(_check_type);
                    if (_have() < pad + cs) {
                        if (_source_ended) {
                            _fail(errc::unexpected_end, _offset() + _have(), "xz: unexpected end in a block's check");
                            return false;
                        }
                        return true;
                    }
                    for (size_t i = 0; i < pad; ++i) {
                        if (_at()[i]) {
                            _fail(errc::corrupt, _offset() + i, "xz: block padding not zero");
                            return false;
                        }
                    }
                    if (cs) {
                        uint8_t sum[64];
                        _check.value(sum);
                        if (std::memcmp(sum, _at() + pad, cs) != 0) {
                            _fail(errc::checksum, _offset() + pad, "xz: the block's check does not match its data");
                            return false;
                        }
                    }
                    _in_begin += pad + cs;
                    _records.push_back({_header.size + compressed + cs, _block_out});
                    _phase = Phase::block_start;
                    break;
                }
                case Phase::index: {
                    size_t used;
                    auto r = _index.step(_at(), _have(), _records, used);
                    if (r.status == detail::Parsed::more) {
                        // what it read is taken: the index goes on in the next bytes
                        _in_begin += used;
                        if (_source_ended) {
                            _fail(errc::unexpected_end, _offset(), "xz: unexpected end in the index");
                            return false;
                        }
                        return true;
                    }
                    if (r.status == detail::Parsed::failed) {
                        _fail(r.code, _offset(), r.text);
                        return false;
                    }
                    _in_begin += used;
                    _phase = Phase::footer;
                    break;
                }
                case Phase::footer: {
                    if (!_parsed(f::parse_footer(_at(), _have(), _index.size(), _check_type), need)) {
                        return need;
                    }
                    _zeros = 0;
                    _phase = Phase::stream_padding;
                    break;
                }
                case Phase::stream_padding: {
                    while (_have() && _at()[0] == 0) {
                        ++_in_begin;
                        ++_zeros;
                    }
                    if (!_have()) {
                        if (!_source_ended) {
                            return true;
                        }
                        if (_zeros % 4) {
                            _fail(errc::corrupt, _offset(), "xz: stream padding not a multiple of four bytes");
                            return false;
                        }
                        _ended = true;
                        return false;
                    }
                    if (_zeros % 4) {
                        _fail(errc::corrupt, _offset(), "xz: stream padding not a multiple of four bytes");
                        return false;
                    }
                    _phase = Phase::stream_header;
                    break;
                }
            }
        }
    }
}

namespace sgcl::inline v1::compress {
    void detail::XzReaderState::_grow_input() noexcept {
        _input.resize(detail::next_rung<InputBytes>(_input.size()), _in_end);
        _room_filled = false;   // once a read
    }

    size_t detail::XzReaderState::_grow_window() noexcept {
        size_t cap = std::min(_window_size, std::max(_window_capacity * 2, FirstWindow));
        vector<uint8_t> w;
        sgcl::detail::VectorOverwrite::resize(w, cap);   // every byte read from it is decoded into it first
        sgcl::detail::copy_bytes(w.data(), _window.data(), _pos);
        _window = std::move(w);
        _window_capacity = cap;
        return cap;
    }

    bool detail::XzReaderState::_start_block(uint64_t block_at) noexcept {
        uint32_t dictionary = _header.filters[_header.count - 1].value;
        if (xz::_memory(dictionary, _header.uncompressed) > _limits.max_memory) {
            _fail(errc::too_large, block_at, "xz: the dictionary needs more memory than the limit allows");
            return false;
        }
        uint64_t d = std::max(dictionary, detail::lzma_model::DictionaryMin);
        size_t want = size_t(std::max<uint64_t>(std::min(d, _header.uncompressed), 1));
        // the window grows with what is decoded, doubling up to want:
        // the header's dictionary is believed only as far as the data
        // reaches (DESIGN 548 a); one twice too large, kept from a
        // block before, is let go
        if (_window_capacity > want * 2) {
            _window = vector<uint8_t>();
            _window_capacity = 0;
        }
        if (!_window_capacity) {
            _window_capacity = std::min(want, FirstWindow);
            sgcl::detail::VectorOverwrite::resize(_window, _window_capacity);   // every byte read from it is decoded into it first
        }
        _window_size = want;
        _pos = _from = 0;
        _engine->decoder.reset(dictionary);
        detail::xz_format::decoding_chain(_header, _engine->chain);
        _engine.note();   // the filters' buffer (the probabilities follow at the first chunk, noted by _decode)
        _check.reset(_check_type);
        _block_at = block_at;
        _block_out = 0;
        _decoded = false;
        _flushed = false;
        return true;
    }
}


namespace sgcl::inline v1::compress {
    // The handles: each operation over the state its word holds, an empty
    // handle's logic_error at the call (an async form's before its task)
    xz::writer::writer(const io::writer& out, const options& o)
    : _s(make_tracked<detail::XzWriterState>(io::detail::kept_by_stream(out, "compress", "xz", "writer"), o)) {
    }

    auto xz::writer::write(span<const byte> data) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::xz::writer")->write(data);
    }

    auto xz::writer::async_write(slice<const byte> data) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::xz::writer");
        return s->co_write(s, std::move(data));
    }

    auto xz::writer::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::xz::writer")->close();
    }

    auto xz::writer::async_close() const -> async::task<expected<void, io::error>> {
        const auto& s = io::detail::held(_s, "compress::xz::writer");
        return s->co_close(s);
    }

    bool xz::writer::is_closed() const {
        return io::detail::held(_s, "compress::xz::writer")->is_closed();
    }

    auto xz::writer::last_error() const -> const optional<io::error>& {
        return io::detail::held(_s, "compress::xz::writer")->last_error();
    }

    void xz::writer::reset(const io::writer& out) const {
        const auto& s = io::detail::held(_s, "compress::xz::writer");
        s->reset(io::detail::kept_by_stream(out, "compress", "xz", "writer"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }

    xz::reader::reader(const io::reader& in, const limits& l)
    : _s(make_tracked<detail::XzReaderState>(io::detail::kept_by_stream(in, "compress", "xz", "reader"), l)) {
    }

    auto xz::reader::read(span<byte> out) const -> expected<size_t, io::error> {
        return io::detail::held(_s, "compress::xz::reader")->read(out);
    }

    auto xz::reader::async_read(slice<byte> out) const -> async::task<expected<size_t, io::error>> {
        const auto& s = io::detail::held(_s, "compress::xz::reader");
        return s->co_read(s, std::move(out));
    }

    auto xz::reader::close() const -> expected<void, io::error> {
        return io::detail::held(_s, "compress::xz::reader")->close();
    }

    auto xz::reader::async_close() const -> async::task<expected<void, io::error>> {
        return io::detail::held(_s, "compress::xz::reader")->async_close();
    }

    auto xz::reader::last_error() const -> const optional<error>& {
        return io::detail::held(_s, "compress::xz::reader")->last_error();
    }

    void xz::reader::reset(const io::reader& in) const {
        const auto& s = io::detail::held(_s, "compress::xz::reader");
        s->reset(io::detail::kept_by_stream(in, "compress", "xz", "reader"));   // an empty one refused, the stream unchanged (DESIGN 782)
    }
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::XzWriterState>() noexcept {
        return make_writer_table<compress::detail::XzWriterState>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::XzReaderState>() noexcept {
        return make_reader_table<compress::detail::XzReaderState>();
    }
}

namespace sgcl::inline v1::compress {
    auto xz::compress(span<const byte> data) noexcept -> vector<byte> {
        return compress(data, options{});
    }

    auto xz::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, limits{});
    }
}

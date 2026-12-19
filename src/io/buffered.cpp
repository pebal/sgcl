//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/buffered.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/buffered.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/coroutine.h>
#include <sgcl/async/generator.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>   // IWYU pragma: keep (needed by the simulation variant)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/slice.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <src/core/detail/counted_memory.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

namespace sgcl::inline v1::io {
    namespace detail {
        auto BufferedReaderState::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, error>> {
            if (out.empty()) {
                co_return 0;
            }
            if (buffered() == 0) {
                if (out.size() >= config::io_buffer_size) {
                    co_return co_await _reader.async_read(out);
                }
                auto r = co_await _async_fill();
                if (!r) {
                    co_return r;
                }
                if (*r == 0) {
                    co_return 0;
                }
            }
            co_return _take(out);
        }

        auto BufferedReaderState::peek(size_t n) -> expected<slice<const byte>, error> {
            n = std::min(n, config::io_buffer_size);
            while (buffered() < n) {
                auto r = _fill_tail();
                if (!r) {
                    return detail::fail(r);
                }
                if (*r == 0) {
                    break;
                }
            }
            return _block_slice(_begin, std::min(n, buffered()));
        }

        auto BufferedReaderState::discard(size_t n) -> expected<size_t, error> {
            size_t skipped = 0;
            while (skipped < n) {
                if (buffered() == 0) {
                    auto r = _fill();
                    if (!r) {
                        return r;
                    }
                    if (*r == 0) {
                        break;
                    }
                }
                size_t k = std::min(n - skipped, buffered());
                _begin += k;
                skipped += k;
            }
            return skipped;
        }

        auto BufferedReaderState::lines() noexcept -> generator<string_slice> {
            _error = nullopt;
            for (;;) {
                auto r = _block_read_line();
                if (!r) {
                    _error = r.error();
                    co_return;
                }
                if (!*r) {
                    co_return;
                }
                co_yield **r;
            }
        }

        auto BufferedReaderState::async_lines() noexcept -> async::generator<string_slice> {
            _error = nullopt;
            for (;;) {
                auto r = co_await _co_read_line();
                if (!r) {
                    _error = r.error();
                    co_return;
                }
                if (!*r) {
                    co_return;
                }
                co_yield **r;
            }
        }

        auto BufferedReaderState::close() -> expected<void, error> {
            _drop();
            return _reader.close();
        }

        auto BufferedReaderState::async_close() -> async::task<expected<void, error>> {
            _drop();
            return _reader.async_close();
        }

        auto BufferedReaderState::_read_block_waited(size_t from) -> expected<size_t, error> {
            return async::spawn(_reader.async_read(_block_room(from))).wait();
        }

        auto BufferedReaderState::_read_full_rest(span<byte> out) -> expected<size_t, error> {
            size_t n = _take(out);
            while (n < out.size()) {
                // the block is empty here: _take emptied it, or the read
                // below did (a read that left bytes gave the whole rest)
                if (out.size() - n >= config::io_buffer_size && detail::reads_through_async(_reader, out.size() - n)) [[unlikely]] {
                    return detail::read_full_through_async(_reader, out, n);
                }
                auto got = read(out.subspan(n));
                if (!got) {
                    return got;
                }
                if (*got == 0) {
                    if (n == 0) {
                        return 0;   // the end before the first byte: the end of the stream, Go's io.EOF
                    }
                    return detail::fail(error(errc::unexpected_eof, "read", {}, n));   // part way: Go's ErrUnexpectedEOF, n beside it
                }
                n += *got;
            }
            return n;
        }

        auto BufferedReaderState::_async_fill() noexcept -> async::task<expected<size_t, error>> {
            _begin = _end = 0;
            _scan_at = NoScan;
#if SGCL_SIMULATION
            auto room = _block_room(0);
            if (room.size() > 7 && buggify_value(fault::small_buffers, false, true)) {
                room = room.first(1 + size_t(sim::detail::draw_next(sim::detail::KeyTemp ^ 0x6275660000ull) % 7));   // a run's small buffers: parsers meet every boundary
            }
            auto r = co_await _reader.async_read(room);
#else
            auto r = co_await _reader.async_read(_block_room(0));
#endif
            if (r) {
                _end = *r;
            }
            co_return r;
        }

        auto BufferedReaderState::_async_fill_tail() noexcept -> async::task<expected<size_t, error>> {
            _make_room();
#if SGCL_SIMULATION
            auto room = _block_room(_end);
            if (room.size() > 7 && buggify_value(fault::small_buffers, false, true)) {
                room = room.first(1 + size_t(sim::detail::draw_next(sim::detail::KeyTemp ^ 0x6275660000ull) % 7));
            }
            auto r = co_await _reader.async_read(room);
#else
            auto r = co_await _reader.async_read(_block_room(_end));
#endif
            if (r) {
                _end += *r;
            }
            co_return r;
        }

        const byte* BufferedReaderState::_find_lf() noexcept {
            size_t at = _begin;
            for (;;) {
                if (at - _scan_at >= 64) {   // no mask covers `at` (NoScan never does)
                    if (_end - at < 64) {
                        _scan_at = NoScan;
                        return static_cast<const byte*>(std::memchr(_data + at, '\n', _end - at));
                    }
                    const char* p = reinterpret_cast<const char*>(_data + at);
                    _scan_at = at;
#if defined(SGCL_TEXT_SIMD)
                    using sgcl::detail::text_simd::Bytes16;
                    _scan_mask = sgcl::detail::text_simd::mask64(Bytes16::load(p).eq('\n'), Bytes16::load(p + 16).eq('\n'),
                                                                 Bytes16::load(p + 32).eq('\n'), Bytes16::load(p + 48).eq('\n'));
#else
                    _scan_mask = 0;
                    for (unsigned i = 0; i < 64; ++i) {
                        _scan_mask |= uint64_t(p[i] == '\n') << i;
                    }
#endif
                }
                if (const uint64_t m = _scan_mask & (~uint64_t(0) << (at - _scan_at))) {
                    return _data + _scan_at + std::countr_zero(m);
                }
                at = _scan_at + 64;   // at most _end: a mask is made of 64 bytes there are
            }
        }

        auto BufferedReaderState::_find(char delimiter, bool keep) noexcept -> expected<optional<string_slice>, error> {
            auto first = _data + _begin;
            auto last = _data + _end;
            auto p = delimiter == '\n' ? _find_lf() : static_cast<const byte*>(std::memchr(first, delimiter, last - first));
            if (p) {
                size_t n = p - first;
                _begin += n + 1;
                if (_long.empty()) {
                    if (_max_line && n > _max_line) {
                        return detail::fail(error(errc::line_too_long, "read_line"));
                    }
                    return optional<string_slice>(_block_text(_begin - n - 1, n + keep));
                }
                _long.insert(_long.end(), first, first + n + keep);
                if (_max_line && _long.size() - keep > _max_line) {
                    return detail::fail(error(errc::line_too_long, "read_line"));
                }
                return optional<string_slice>(_long_text());
            }
            return optional<string_slice>();
        }

        bool BufferedReaderState::_skip_to(char delimiter) noexcept {
            auto first = _data + _begin;
            auto p = static_cast<const byte*>(std::memchr(first, delimiter, _end - _begin));
            if (p) {
                _begin += (p - first) + 1;
                return true;
            }
            _begin = _end;
            return false;
        }

        auto BufferedReaderState::_block_skip_token(char delimiter) -> expected<optional<string_slice>, error> {
            _drop();
            for (;;) {
                auto r = _fill();
                if (!r) {
                    return detail::fail(r);
                }
                if (*r == 0 || _skip_to(delimiter)) {
                    return detail::fail(error(errc::line_too_long, "read_line"));
                }
            }
        }

        auto BufferedReaderState::_co_skip_token(char delimiter) noexcept -> async::task<expected<optional<string_slice>, error>> {
            _drop();
            for (;;) {
                auto r = co_await _async_fill();
                if (!r) {
                    co_return detail::fail(r);
                }
                if (*r == 0 || _skip_to(delimiter)) {
                    co_return detail::fail(error(errc::line_too_long, "read_line"));
                }
            }
        }

        auto BufferedReaderState::_rest() noexcept -> optional<string_slice> {
            if (_long.empty()) {
                if (buffered() == 0) {
                    return nullopt;
                }
                auto v = _block_text(_begin, buffered());
                _begin = _end;
                return v;
            }
            _long.insert(_long.end(), _data + _begin, _data + _end);
            _begin = _end;
            return _long_text();
        }

        auto BufferedReaderState::_block_read_until(char delimiter, bool keep) -> expected<optional<string_slice>, error> {
            _clear_long();
            for (;;) {
                auto found = _find(delimiter, keep);
                if (!found) {
                    return detail::fail(found);
                }
                if (*found) {
                    return **found;
                }
                if (_past_max_line()) {
                    return _block_skip_token(delimiter);
                }
                auto r = _fill_tail();
                if (!r) {
                    return detail::fail(r);
                }
                if (*r == 0) {
                    return _rest();
                }
            }
        }

        auto BufferedReaderState::_co_read_until(char delimiter, bool keep) noexcept -> async::task<expected<optional<string_slice>, error>> {
            _clear_long();
            for (;;) {
                auto found = _find(delimiter, keep);
                if (!found) {
                    co_return detail::fail(found);
                }
                if (*found) {
                    co_return **found;
                }
                if (_past_max_line()) {
                    co_return co_await _co_skip_token(delimiter);
                }
                auto r = co_await _async_fill_tail();
                if (!r) {
                    co_return detail::fail(r);
                }
                if (*r == 0) {
                    co_return _rest();
                }
            }
        }

        byte* CountedIoBlock::_take() noexcept {
            return static_cast<byte*>(sgcl::detail::counted_alloc(config::io_buffer_size));
        }

        void CountedIoBlock::reset() noexcept {
            if (byte* p = std::exchange(_p, nullptr)) {
                sgcl::detail::counted_free(p, config::io_buffer_size);
            }
        }

        auto BufferedWriterState::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, error>> {
            if (auto e = _check()) {
                co_return detail::fail(*e);
            }
            _to_managed();
            size_t written = 0;
            while (written < data.size()) {
                size_t rest = data.size() - written;
                if (_size == 0 && rest >= config::io_buffer_size) {
                    auto r = co_await _writer.async_write(data.subspan(written));
                    if (!r) {
                        co_return detail::fail(_failed(r.error()));
                    }
                    co_return data.size();
                }
                size_t n = std::min(rest, available());
                sgcl::detail::copy_bytes(_data + _size, data.data() + written, n);
                _size += n;
                written += n;
                if (available() == 0) {
                    auto r = co_await _co_flush();
                    if (!r) {
                        co_return detail::fail(r);
                    }
                }
            }
            co_return data.size();
        }

        auto BufferedWriterState::close() -> expected<void, error> {
            if (_closed) {
                return _kept();
            }
            _block_flush();   // a failure kept, the result below
            _closed = true;
            _let_go();
            if (auto cc = _writer.close(); !cc) {
                _failed(cc.error());
            }
            return _kept();
        }

        auto BufferedWriterState::async_close() noexcept -> async::task<expected<void, error>> {
            if (_closed) {
                co_return _kept();
            }
            co_await _co_flush();
            _closed = true;
            _let_go();
            if (auto cc = co_await _writer.async_close(); !cc) {
                _failed(cc.error());
            }
            co_return _kept();
        }

        auto BufferedWriterState::_failed(const error& e) noexcept -> const error& {
            if (!_error) {
                _error = e;
                _let_go();
            }
            return *_error;
        }

        void BufferedWriterState::_let_go() noexcept {
            if (!_managed) {
                _data = nullptr;   // never read again: every operation from here on stops at the error or the close
            }
            _plain.reset();
        }

        auto BufferedWriterState::_write_all(span<const byte> data) -> expected<size_t, error> {
            if (auto e = _check()) {
                return detail::fail(*e);
            }
            size_t written = 0;
            while (written < data.size()) {
                size_t rest = data.size() - written;
                if (_size == 0 && rest >= config::io_buffer_size) {
                    auto r = _writer.write(data.subspan(written));
                    if (!r) {
                        return detail::fail(_failed(r.error()));
                    }
                    return data.size();
                }
                size_t n = std::min(rest, available());
                sgcl::detail::copy_bytes(_data + _size, data.data() + written, n);
                _size += n;
                written += n;
                if (available() == 0) {
                    auto r = _block_flush();
                    if (!r) {
                        return detail::fail(r);
                    }
                }
            }
            return data.size();
        }

        auto BufferedWriterState::_block_flush() -> expected<void, error> {
            if (_error) {
                return detail::fail(*_error);
            }
            if (_size) {
                auto r = _writer.write(span<const byte>(_data, _size));
                if (!r) {
                    return detail::fail(_failed(r.error()));
                }
                _size = 0;
            }
            return {};
        }

        auto BufferedWriterState::_co_flush() noexcept -> async::task<expected<void, error>> {
            if (_error) {
                co_return detail::fail(*_error);
            }
            _to_managed();
            if (_size) {
                auto r = co_await _writer.async_write(slice<const byte>(_managed, _data, _size));
                if (!r) {
                    co_return detail::fail(_failed(r.error()));
                }
                _size = 0;
            }
            co_return expected<void, error>();
        }
    }
}

namespace sgcl::inline v1::io {
    namespace detail {
        auto BufferedReaderState::_co_read_line() noexcept -> async::task<expected<optional<string_slice>, error>> {
            if (const byte* p = _lf_in_block()) [[likely]] {
                co_return _block_line(p);   // no named local: the frame keeps the promise and little else
            }
            co_return _line(co_await _co_read_until('\n', false));
        }
    }
}

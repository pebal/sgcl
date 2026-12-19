//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/stream.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <src/io/pool.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::io {
    constinit discard_writer discard;

    namespace detail {
        async::task<expected<size_t, error>> read_at_on_pool(random_source self, slice<byte> buffer, uint64_t offset) noexcept {
            co_return co_await read_via_pool(buffer, [self, offset](span<byte> b) mutable { return self.read_at(b, offset); });
        }
    }

    // The derived operations of a stream: its halves'
    expected<size_t, error> stream::read_full(span<byte> buffer) const {
        return as_reader().read_full(buffer);
    }

    async::task<expected<size_t, error>> stream::async_read_full(const slice<byte>& buffer) const {
        return as_reader().async_read_full(buffer);
    }

    expected<vector<byte>, error> stream::read_all() const {
        return as_reader().read_all();
    }

    async::task<expected<vector<byte>, error>> stream::async_read_all() const {
        return as_reader().async_read_all();
    }

    expected<string, error> stream::read_all_text() const {
        return as_reader().read_all_text();
    }

    async::task<expected<string, error>> stream::async_read_all_text() const {
        return as_reader().async_read_all_text();
    }

    expected<size_t, error> stream::copy_to(const writer& w) const {
        return io::copy(w, as_reader());
    }

    async::task<expected<size_t, error>> stream::async_copy_to(writer w) const {
        return io::async_copy(std::move(w), as_reader());
    }

    expected<size_t, error> stream::copy_from(const reader& r) const {
        return io::copy(as_writer(), r);
    }

    async::task<expected<size_t, error>> stream::async_copy_from(reader r) const {
        return io::async_copy(as_writer(), std::move(r));
    }

    namespace detail {
        expected<uint64_t, error> stream_size_by_seek(const random_source& self) {
            auto here = self.seek(0, seek_from::current);
            if (!here) {
                return here;
            }
            auto end = self.seek(0, seek_from::end);
            if (!end) {
                return end;
            }
            auto back = self.seek(static_cast<int64_t>(*here), seek_from::begin);
            if (!back) {
                return back;
            }
            return end;
        }
    }

    expected<uint64_t, error> random_source::tell() const {
        return seek(0, seek_from::current);
    }

    expected<void, error> random_source::rewind() const {
        auto r = seek(0, seek_from::begin);
        if (!r) {
            return detail::fail(r);
        }
        return {};
    }

    auto limit_reader::async_read(slice<byte> buffer) noexcept -> async::task<expected<size_t, error>> {
        if (_remaining == 0 || buffer.empty()) {
            co_return 0;
        }
        auto r = co_await _reader.async_read(buffer.first(static_cast<size_t>(std::min<uint64_t>(buffer.size(), _remaining))));
        if (r) {
            _remaining -= *r;
        }
        co_return r;
    }

    auto tee_reader::async_read(slice<byte> buffer) noexcept -> async::task<expected<size_t, error>> {
        auto r = co_await _reader.async_read(buffer);
        if (r && *r) {
            auto w = co_await _writer.async_write(buffer.first(*r));
            if (!w) {
                co_return detail::fail(w);
            }
        }
        co_return r;
    }

    auto multi_reader::async_read(slice<byte> buffer) noexcept -> async::task<expected<size_t, error>> {
        while (_current < _readers.size()) {
            auto r = co_await _readers[_current].async_read(buffer);
            if (!r || *r || buffer.empty()) {
                co_return r;
            }
            ++_current;
        }
        co_return 0;
    }

    auto multi_writer::write(span<const byte> data) -> expected<size_t, error> {
        for (auto& w : _writers) {
            auto r = w.write(data);
            if (!r) {
                return r;
            }
        }
        return data.size();
    }

    auto multi_writer::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, error>> {
        for (auto& w : _writers) {
            auto r = co_await w.async_write(data);
            if (!r) {
                co_return r;
            }
        }
        co_return data.size();
    }

    auto discard_writer::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, error>> {
        co_return data.size();
    }

    namespace detail {
        auto BufferState::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, error>> {
            co_return read(out);
        }

        auto BufferState::seek(int64_t offset, seek_from from) noexcept -> expected<uint64_t, error> {
            int64_t base = from == seek_from::begin ? 0 : from == seek_from::current ? int64_t(_at_end ? size() : _put) : int64_t(size());
            int64_t at;
            if (__builtin_add_overflow(base, offset, &at)) {
                return detail::fail(error(std::make_error_code(std::errc::value_too_large), "seek", "buffer"));
            }
            if (at < 0) {
                return detail::fail(error(std::make_error_code(std::errc::invalid_argument), "seek", "buffer"));
            }
            _put = size_t(at);
            _at_end = _put == size();
            return uint64_t(at);
        }

        auto BufferState::async_write(slice<const byte> in) noexcept -> async::task<expected<size_t, error>> {
            co_return write(in);
        }

        auto BufferState::async_write_to(io::writer w) noexcept -> async::task<expected<size_t, error>> {
            auto r = co_await w.async_write(data());
            if (r) {
                _consume(*r);
            }
            co_return r;
        }

        auto BufferState::_write_at(span<const byte> in) -> expected<size_t, error> {
            size_t at = _read + _put;
            if (at > _data.max_size() || in.size() > _data.max_size() - at) {
                throw length_error("sgcl::io::buffer");
            }
            const auto first = reinterpret_cast<uintptr_t>(_data.data());
            const auto from = reinterpret_cast<uintptr_t>(in.data());
            // the whole block, not only what is held: past the size lie bytes
            // a slice data() gave before a clear() still views, which the
            // gap's zeros and the append in place overwrite
            if (!in.empty() && from < first + _data.capacity() && from + in.size() > first) {
                vector<byte> aside(in.begin(), in.end());
                return _write_at(aside.as_span());
            }
            if (at > _data.size()) {
                _data.resize(at);   // the gap a seek past the end left: zeros
            }
            size_t over = std::min(in.size(), _data.size() - at);
            if (over) {
                sgcl::detail::copy_bytes(_data.data() + at, in.data(), over);
            }
            _data.insert(_data.end(), in.begin() + over, in.end());
            _put += in.size();
            return in.size();
        }

        auto BufferState::_slide_append(span<const byte> in) -> expected<size_t, error> {
            const size_t live = size();
            if (in.size() > _data.max_size() - live) {
                throw length_error("sgcl::io::buffer");
            }
            // room for one more of the larger of the two past what is
            // held: the next slide comes after at least that much more is
            // written, so a byte is copied at most a few times (a slide
            // copies the live bytes, at most twice the room it leaves)
            const size_t need = live + in.size();
            const size_t more = std::max(live, in.size());
            vector<byte> d;
            d.reserve(need <= _data.max_size() - more ? need + more : need);
            d.insert(d.end(), _data.begin() + _read, _data.end());
            d.insert(d.end(), in.begin(), in.end());   // `in` may be bytes of the old vector: still there
            _data = std::move(d);
            _read = 0;
            return in.size();
        }

        void BufferState::_move_within(size_t held, span<const byte> in) noexcept {
            sgcl::detail::move_bytes(_data.data() + held, in.data(), in.size());
        }

        void BufferState::_consume(size_t n) noexcept {
            n = std::min(n, size());
            _read += n;
            if (!_at_end) {
                _put = _put > n ? _put - n : 0;
            }
            if (_read == _data.size()) {
                bool at_end = _at_end;
                size_t put = _put;
                clear();
                _at_end = at_end;
                _put = put;
            }
        }
    }
}

namespace sgcl::inline v1::io {
    expected<size_t, error> multi_reader::read(span<byte> buffer) {
        while (_current < _readers.size()) {
            auto r = _readers[_current].read(buffer);
            if (!r || *r || buffer.empty()) {
                return r;
            }
            ++_current;
        }
        return 0;
    }
}


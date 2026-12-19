//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/imap/detail/deflate_conn.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/deflate.h>
#include <sgcl/compress/detail/inflate.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <src/net/connection_state.h>
#include <src/net/imap/detail/deflate_conn.h>
#include <src/net/detail/lent.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>

namespace sgcl::inline v1::net::imap::detail {
    class DeflateConn final : public net::detail::ConnImpl {
    public:
        static constexpr size_t History = compress::detail::WindowSize;
        static constexpr size_t Room = size_t(64) << 10;
        static constexpr size_t InputSize = size_t(16) << 10;

        // over the connection given; `pending` the bytes already read
        // from it after the command (compressed already)
        DeflateConn(const net::connection& inner, std::string_view pending)
        : _inner(inner)
        , _deflater(6)
        , _state(std::make_unique<compress::detail::InflateState>())
        , _window(History + Room)
        , _in(pending.begin(), pending.end()) {
            _state->reset();
        }

        expected<size_t, io::error> raw_read(span<byte> buffer) override {
            for (;;) {
                if (auto n = _take(buffer)) {
                    return n;
                }
                auto step = _inflate();
                if (!step) {
                    return unexpected(step.error());
                }
                if (*step) {
                    continue;
                }
                if (_ended) {
                    return size_t(0);
                }
                _in.resize(InputSize);
                _in_pos = 0;
                auto r = net::detail::lent_read(_inner, span<byte>(reinterpret_cast<byte*>(_in.data()), _in.size()));
                if (!r) {
                    _in.clear();
                    return unexpected(r.error());
                }
                _in.resize(*r);
                if (*r == 0) {
                    return size_t(0);
                }
            }
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept override {
            for (;;) {
                if (auto n = _take(buffer)) {
                    co_return n;
                }
                auto step = _inflate();
                if (!step) {
                    co_return unexpected(step.error());
                }
                if (*step) {
                    continue;
                }
                if (_ended) {
                    co_return size_t(0);
                }
                _in.resize(InputSize);
                _in_pos = 0;
                auto r = co_await net::detail::async_lent_read(_inner, span<byte>(reinterpret_cast<byte*>(_in.data()), _in.size()));
                if (!r) {
                    _in.clear();
                    co_return unexpected(r.error());
                }
                _in.resize(*r);
                if (*r == 0) {
                    co_return size_t(0);
                }
            }
        }

        expected<size_t, io::error> raw_write(span<const byte> data) override {
            _compress(data);
            auto r = net::detail::lent_write(_inner, span<const byte>(reinterpret_cast<const byte*>(_out.data()), _out.size()));
            if (!r) {
                return unexpected(r.error());
            }
            return data.size();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
            _compress(data);
            auto r = co_await net::detail::async_lent_write(_inner, span<const byte>(reinterpret_cast<const byte*>(_out.data()), _out.size()));
            if (!r) {
                co_return unexpected(r.error());
            }
            co_return data.size();
        }

        expected<void, io::error> close() noexcept override {
            return _inner.close();
        }

        async::task<expected<void, io::error>> async_close() noexcept override {
            co_return co_await _inner.async_close();
        }

        bool is_closed() const noexcept override {
            return _inner.is_closed();
        }

        expected<void, io::error> close_write() override {
            return _inner.close_write();
        }

        async::task<expected<void, io::error>> async_close_write() noexcept override {
            co_return co_await _inner.async_close_write();   // the inner one's: TLS awaits its close_notify
        }

        void set_deadline(int dir, time_point t) noexcept override {
            net::detail::ConnectionAccess::impl(_inner).set_deadline(dir, t);
        }

        time_point deadline(int dir) const noexcept override {
            return net::detail::ConnectionAccess::impl(_inner).deadline(dir);
        }

        endpoint local_endpoint() const noexcept override {
            return _inner.local_endpoint();
        }

        endpoint remote_endpoint() const noexcept override {
            return _inner.remote_endpoint();
        }

        string path() const noexcept override {
            return _inner.path();
        }

        string describe() const noexcept override {
            return string("deflate ") + net::detail::ConnectionAccess::impl(_inner).describe();
        }

    private:
        // What the window holds and the caller has not taken
        size_t _take(span<byte> buffer) noexcept {
            const size_t n = std::min(buffer.size(), _produced - _given);
            if (n) {
                sgcl::detail::copy_bytes(buffer.data(), _window.data() + _given, n);
                _given += n;
            }
            return n;
        }

        // The input inflated into the window: whether bytes came
        expected<bool, io::error> _inflate() noexcept {
            if (_in_pos >= _in.size() || _ended) {
                return false;
            }
            if (_produced > History + Room - (compress::detail::MaxMatch + 16)) {
                // keep the history a back reference may reach
                std::memmove(_window.data(), _window.data() + _produced - History, History);
                _produced = History;
                _given = History;
            }
            const uint8_t* in = _in.data() + _in_pos;
            const uint8_t* end = _in.data() + _in.size();
            size_t pos = _produced;
            auto st = compress::detail::inflate_blocks<false>(*_state, in, end, _window.data(), pos, _window.size());
            _in_pos = size_t(in - _in.data());
            const bool came = pos > _produced;
            _produced = pos;
            if (st == compress::detail::InflateStatus::failed) {
                return unexpected(io::error(std::make_error_code(std::errc::illegal_byte_sequence), "read", describe()));
            }
            if (st == compress::detail::InflateStatus::done) {
                _ended = true;
            }
            return came || st == compress::detail::InflateStatus::need_room;
        }

        void _compress(span<const byte> data) noexcept {
            _out.clear();
            _deflater.write(reinterpret_cast<const uint8_t*>(data.data()), data.size(), _out);
            _deflater.flush(_out);
        }

        net::connection _inner;
        compress::detail::Deflater _deflater;   // plain: the compressor's counters, its tables managed (DESIGN 885) (DESIGN 886)
        std::vector<uint8_t> _out;   // plain: the compressor's output before it is written, one write's (DESIGN 886)
        std::unique_ptr<compress::detail::InflateState> _state;
        std::vector<uint8_t> _window;   // plain: the decompressor's window, twice the 32 KB history (DESIGN 886)
        size_t _produced = 0;
        size_t _given = 0;
        std::vector<uint8_t> _in;   // plain: the compressed bytes read and not yet decompressed, one read's (DESIGN 886)
        size_t _in_pos = 0;
        bool _ended = false;
    };
}

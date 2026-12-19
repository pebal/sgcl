//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A connection for tests and fuzz harnesses whose reads give the bytes it
// was made with in pieces of at most `piece` bytes (0: all a read asks
// for), then its end; writes taken and dropped. It reads the frameless
// way too, as a socket does (ConnImpl::try_read, DESIGN 756): try_raw_read
// answers the next piece at once and raw_readable() is supported, so a
// reader written as the library's are (the AMQP reader, the HTTP wire,
// the JSON-RPC link: a try, and a wait on the readiness only when the try
// gave nothing) allocates no coroutine frame a read over it. A feed whose
// transport could not be tried made every read of such a reader take the
// waiting way, the connection's frame and the feed's own (1120 B a read):
// the memory of the amqp and jsonrpc harnesses on inputs read in pieces
// of one or two bytes (4.3 MB for 2764 bytes), the feed's, not the
// library's. The readiness is never awaited: a try never says "it would
// wait" (every byte is here, the end is 0), and the descriptor it names
// answers supported() alone.
//
//   tracked_ptr<sgcl_test::FeedConnection> feed = make_tracked<sgcl_test::FeedConnection>(bytes, 1);
//   net::connection c = net::detail::ConnectionAccess::make(tracked_ptr<net::detail::ConnImpl>(feed));
#pragma once

#include <sgcl/net/connection.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/connection_state.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <string>

namespace sgcl_test {
    class FeedConnection final : public sgcl::net::detail::ConnImpl {
    public:
        FeedConnection(std::string bytes, size_t piece)
        : _bytes(std::move(bytes)), _piece(piece) {
        }

        // how many reads took bytes
        size_t reads() const noexcept {
            return _reads;
        }

        sgcl::expected<size_t, sgcl::io::error> raw_read(sgcl::span<sgcl::byte> out) override {
            return _read(out);
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> awaited_raw_read(sgcl::span<sgcl::byte> out) noexcept override {
            co_return _read(out);
        }

        sgcl::expected<sgcl::optional<size_t>, sgcl::io::error> try_raw_read(sgcl::span<sgcl::byte> out) noexcept override {
            return sgcl::optional<size_t>(_read(out));
        }

        sgcl::net::detail::Readiness raw_readable() noexcept override {
            return sgcl::net::detail::Readiness(_never_awaited, *this);
        }

        sgcl::expected<size_t, sgcl::io::error> raw_write(sgcl::span<const sgcl::byte> data) override {
            return data.size();
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> awaited_raw_write(sgcl::span<const sgcl::byte> data) noexcept override {
            co_return data.size();
        }

        sgcl::expected<void, sgcl::io::error> close() noexcept override {
            _closed = true;
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed;
        }

        sgcl::expected<void, sgcl::io::error> close_write() override {
            return {};
        }

        void set_deadline(int, sgcl::time_point) noexcept override {
        }

        sgcl::time_point deadline(int) const noexcept override {
            return sgcl::time_point();
        }

        sgcl::string describe() const noexcept override {
            return sgcl::string("feed");
        }

    private:
        size_t _read(sgcl::span<sgcl::byte> out) noexcept {
            size_t n = std::min(out.size(), _bytes.size() - _at);
            if (_piece) {
                n = std::min(n, _piece);
            }
            std::copy_n(_bytes.data() + _at, n, reinterpret_cast<char*>(out.data()));
            _at += n;
            _reads += n != 0;
            return n;
        }

        std::string _bytes;
        size_t _piece;
        size_t _at = 0;
        size_t _reads = 0;
        std::atomic<bool> _closed{false};
        sgcl::io::detail::Descriptor _never_awaited{-1, false};   // no descriptor: supported() alone (above)
    };
}

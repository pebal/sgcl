//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/ssh/detail/channel_io.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/ip.h>
#include <src/net/connection_state.h>
#include <src/net/ssh/detail/channel_io.h>
#include <src/net/ssh/detail/conn.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::ssh::detail {
    class ChannelConn final : public net::detail::ConnImpl {
    public:
        SGCL_INLINE_HOT ChannelConn(const tracked_ptr<ChannelImpl>& c, endpoint local, endpoint remote, const string& what) noexcept
        : _c(c)
        , _local(local)
        , _remote(remote)
        , _what(what) {
        }

        expected<size_t, io::error> raw_read(span<byte> b) override {
            return SshConn::co_channel_read(_c->conn, _c, 0, b).wait();
        }

        async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
            return SshConn::co_channel_read(_c->conn, _c, 0, b);
        }

        expected<size_t, io::error> raw_write(span<const byte> d) override {
            expected<size_t, io::error> r;
            if (SshConn::try_channel_write_now(_c->conn, _c, 0, d, r)) {   // no hop to a worker (DESIGN 1056)
                return r;
            }
            return SshConn::co_channel_write(_c->conn, _c, 0, d).wait();
        }

        async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> d) noexcept override {
            return SshConn::co_channel_write(_c->conn, _c, 0, d);
        }

        // The idle bound's timer goes too (RULES 3.13)
        expected<void, io::error> close() noexcept override {
            async::detail::QuietWakes quiet;   // noexcept, as a descriptor's close: the waits woken quietly (DESIGN 1119, 1130)
            _c->conn->close_channel(_c);
            _c->idle_drop();
            return {};
        }

        bool is_closed() const noexcept override {
            std::lock_guard<std::mutex> g(_c->m);
            return _c->close_out || _c->conn_gone;
        }

        // Our EOF: the peer reads the end, this side still reads
        expected<void, io::error> close_write() override {
            if (is_closed()) {
                return fail(io::error(io::errc::closed, "close_write", describe()));
            }
            _c->conn->eof_soon(_c);   // never waits: a task's close_write too
            _c->idle_drop();          // no write waits for the window from here on
            return {};
        }

        void set_deadline(int dir, time_point t) noexcept override {
            {
                std::lock_guard<std::mutex> g(_c->m);
                _c->deadlines[dir == net::detail::Descriptor::Read ? 0 : 1] = t;
            }
            async::detail::QuietWakes quiet;   // noexcept, as a descriptor's deadline: the waits woken quietly (DESIGN 1119, 1130)
            _c->wake();
        }

        time_point deadline(int dir) const noexcept override {
            std::lock_guard<std::mutex> g(_c->m);
            return _c->deadlines[dir == net::detail::Descriptor::Read ? 0 : 1];
        }

        // The write's idle bound (an HTTP server's write_idle_timeout over a
        // connection of ssh::client::listen, DESIGN 1246, 1276): a write
        // waiting for the peer's window fails ETIMEDOUT, marked for
        // take_write_idle_cut, once it waited the bound since its first
        // wait or since the last room a window adjust gave it; an adjust of
        // zero bytes, the connection's keep-alive and anything else the
        // peer sends start nothing. The write deadline still bounds it as a
        // whole, and ends it unmarked. The wait of a packet already sealed
        // for the connection's transport is the SSH connection's, under no
        // bound of the channel's. Read by the write's next look
        void set_write_idle(duration idle) noexcept override {
            _c->write_idle.store(idle > duration::zero() ? idle : duration::zero(), std::memory_order_relaxed);
        }

        bool take_write_idle_cut() noexcept override {
            return _c->idle_cut.exchange(false, std::memory_order_relaxed);
        }

        endpoint local_endpoint() const noexcept override {
            return _local;
        }

        endpoint remote_endpoint() const noexcept override {
            return _remote;
        }

        string describe() const noexcept override {
            return _what;
        }

        SGCL_INLINE_HOT const tracked_ptr<ChannelImpl>& channel() const noexcept {
            return _c;
        }

    private:
        tracked_ptr<ChannelImpl> _c;
        endpoint _local;
        endpoint _remote;
        string _what;
    };
}
namespace sgcl::inline v1::net::ssh::detail {
    class ForwardListener final : public net::detail::ListenerImpl {
    public:
        ForwardListener(const tracked_ptr<SshConn>& conn, std::string_view address, uint32_t port, endpoint local) noexcept
        : conn(conn)
        , address(address)
        , port(port)
        , _local(local)
        , _ready(16) {
        }

        tracked_ptr<SshConn> conn;
        // plain: a name (the forwarding's address as asked) (DESIGN 886)
        const std::string address;   // as asked, the server's name for it
        const uint32_t port;         // as the server bound it

        expected<net::connection, io::error> _block_accept() override {
            auto c = _ready.receive().wait();
            if (!c) {
                return fail(net::detail::closed_error("accept", describe()));
            }
            return *c;
        }

        async::task<expected<net::connection, io::error>> _co_accept() noexcept override {
            auto c = co_await _ready.receive();
            if (!c) {
                co_return fail(net::detail::closed_error("accept", describe()));
            }
            co_return *c;
        }

        // A connection the server forwarded; false when the listener is
        // closed or its queue full (the channel is then closed)
        bool offer(const net::connection& c) {
            return _ready.try_send(c);
        }

        expected<void, io::error> close() noexcept override {
            if (_closed.exchange(true)) {
                return {};
            }
            // The wakes quiet (DESIGN 1130): an accept waiting, and the
            // flusher on_close's cancel may start; where the workers cannot
            // start, a wake would end the program through the noexcept, and
            // the tasks are queued for their next start
            async::detail::QuietWakes quiet;
            _ready.close();
            while (auto c = _ready.try_receive()) {
                (void)c->close();
            }
            if (on_close) {
                on_close();
            }
            return {};
        }

        bool is_closed() const noexcept override {
            return _closed.load();
        }

        endpoint local_endpoint() const noexcept override {
            return _local;
        }

        string describe() const noexcept override {
            return string("ssh " + conn->describe() + " forward " + address + ":" + std::to_string(port));
        }

        // The forwarding cancelled at the server (set by the client)
        function<void()> on_close;

    private:
        endpoint _local;
        async::channel<net::connection> _ready;
        std::atomic<bool> _closed{false};
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/net/ssh/detail/conn.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

// A channel as the rest of the library reads and writes it: one of a
// session's streams as an io stream (its standard input to write, its
// output and error to read), and a forwarded channel (direct-tcpip,
// forwarded-tcpip, an agent's) as a net::connection, with deadlines,
// close_write as the channel's EOF and close as its CLOSE.
namespace sgcl::inline v1::net::ssh::detail {
    // One stream of a channel: 0 the data, 1 stderr's extended data; read,
    // or written (the writer's close sends EOF)
    class ChannelStream {
    public:
        using families = sgcl::families<io::family::closer, io::family::reader, io::family::writer>;

        SGCL_INLINE_HOT ChannelStream(const tracked_ptr<ChannelImpl>& c, int stream) noexcept
        : _c(c)
        , _stream(stream) {
        }

        // The synchronous forms lend the caller's memory to the coroutine
        // they wait for (DESIGN 825 point 2, 833); the async forms' frames
        // hold the slice, its owner with it
        SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte> b) {
            return SshConn::co_channel_read(_c->conn, _c, _stream, b).wait();
        }

        SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_read(const slice<byte>& b) noexcept {
            return SshConn::co_channel_read(_c->conn, _c, _stream, b);
        }

        SGCL_INLINE_HOT expected<size_t, io::error> write(span<const byte> d) {
            expected<size_t, io::error> r;
            if (SshConn::try_channel_write_now(_c->conn, _c, _stream, d, r)) {   // no hop to a worker (DESIGN 1056)
                return r;
            }
            return SshConn::co_channel_write(_c->conn, _c, _stream, d).wait();
        }

        SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_write(const slice<const byte>& d) noexcept {
            return SshConn::co_channel_write(_c->conn, _c, _stream, d);
        }

        // A writer's close: the channel's EOF (a reader's: nothing)
        SGCL_INLINE_HOT expected<void, io::error> close() {
            if (_stream != 0) {
                return {};
            }
            return SshConn::co_channel_eof(_c->conn, _c).wait();
        }

        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_close() noexcept {
            return _co_close(_c, _stream);
        }

    private:
        static async::task<expected<void, io::error>> _co_close(tracked_ptr<ChannelImpl> c, int stream) noexcept {
            if (stream != 0) {
                co_return expected<void, io::error>();
            }
            co_return co_await SshConn::co_channel_eof(c->conn, c);
        }

        tracked_ptr<ChannelImpl> _c;
        int _stream;
    };

    SGCL_INLINE_HOT io::reader reader_of(const tracked_ptr<ChannelImpl>& c, int stream) {
        return io::reader(tracked_ptr<ChannelStream>(make_tracked<ChannelStream>(c, stream)));
    }

    SGCL_INLINE_HOT io::writer writer_of(const tracked_ptr<ChannelImpl>& c, int stream) {
        return io::writer(tracked_ptr<ChannelStream>(make_tracked<ChannelStream>(c, stream)));
    }

    // A forwarded channel as a connection: the data stream both ways
    class ChannelConn;   // src/net/ssh/detail/channel_io_state.h (the library's alone)

    // An endpoint of "host" and a port when the host is an address; the
    // empty one otherwise
    SGCL_API endpoint endpoint_of(std::string_view host, uint32_t port) noexcept;

    SGCL_API net::connection connection_of(const tracked_ptr<ChannelImpl>& c, endpoint local, endpoint remote, const string& what);

    // Two connections copied into each other until both ends are done:
    // what a forwarded channel and the socket it stands for do (each
    // direction's end the other's close_write, both closed at the last)
    inline async::task<void> co_pipe_one(net::connection from, net::connection to) noexcept {
        (void)co_await from.async_copy_to(to);
        (void)co_await to.async_close_write();   // a socket and a channel end their half at once; TLS awaits its close_notify
    }

    SGCL_API async::task<void> co_pipe(net::connection a, net::connection b) noexcept;

    // A listener whose connections are channels the peer opens to an
    // address of ours (tcpip-forward's forwarded-tcpip, RFC 4254 §7.1); its
    // close cancels the forwarding
    class ForwardListener;   // src/net/ssh/detail/channel_io_state.h (the library's alone)
}

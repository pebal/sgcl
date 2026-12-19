//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <system_error>

// WebSocket (RFC 6455), both sides: a client (ws:// and wss://, through the
// HTTP client's dial, so its proxies, TLS settings and dial function
// apply) and a server's upgrade from a handler, over one connection type
// that sends and receives messages. permessage-deflate (RFC 7692) when both
// sides agree to it. Not over HTTP/2 (RFC 8441): the client asks for
// HTTP/1.1 by ALPN, and the server's accept of an HTTP/2 request fails.
//
//   auto ws = net::http::websocket::connect("wss://example.com/chat");
//   ws->send("hello");
//   auto m = ws->receive();
namespace sgcl::inline v1::net::http {
    class websocket;

    namespace detail {
        // RFC 6455 §5.2
        enum class WsOpcode : uint8_t { continuation = 0x0, text = 0x1, binary = 0x2, close = 0x8, ping = 0x9, pong = 0xA };

        struct WsImpl;            // src/net/http/websocket_state.h (the library's alone)
        struct WsDeflateParams;   // src/net/http/detail/websocket.h

        // One frame out: the header, the payload (masked by a client into
        // the scratch), as one write; under the write lock
        SGCL_API async::task<expected<void, io::error>> ws_write_frame(tracked_ptr<WsImpl> s, WsOpcode op, slice<const byte> payload, bool data_frame) noexcept;

        // The close handshake of this side (§7.1.2): the close frame, then
        // the peer's awaited (read here when no receive is under way,
        // else by that receive) for at most WsCloseWait, then the
        // connection closed
        SGCL_API async::task<expected<void, io::error>> ws_close(tracked_ptr<WsImpl> s, uint16_t code, string reason) noexcept;

        struct WebSocketAccess;
    }

    // A WebSocket connection (RFC 6455): messages of text or bytes both
    // ways over one connection, made by websocket::connect (a client) or
    // websocket::accept (a server's handler). A handle of one word: copies
    // are the same connection. One receive at a time and any number of
    // sends (each message one frame, written whole); a ping is answered by
    // receive on its way, and so is the peer's close, after which every
    // call is the error net::errc::websocket_closed with the peer's code
    // in close_status(). A text message is checked to be UTF-8; a message
    // past options::max_message_bytes ends the connection (close 1009).
    class websocket {
    public:
        // The settings of a connection
        struct options {
            vector<string> subprotocols;            // offered by a client, in order; taken by a server, its preference first
            http::headers headers;                  // a client's request fields (Origin, Authorization, Cookie), a server's 101 fields
            vector<string> origins;                 // a server's: the Origin hosts taken beside the request's own; "*" every one
            size_t max_message_bytes = size_t(32) << 20;
            // A ping each interval; the connection closed (ETIMEDOUT, "no
            // answer to a ping") when a receive has waited in one read from
            // the moment a ping was written to a look one interval later,
            // and nothing of the peer (a pong, a frame, a frame's bytes)
            // came. A ping waiting behind this side's own message is judged
            // from its write. Limits: while no receive waits nothing is
            // judged (a peer gone silent under a side that only sends is
            // ended by the writes' own bounds or by close()); a written ping
            // still waits behind what both systems' buffers hold (here up
            // to 1.4 MB), so a peer reading less than that within an
            // interval can be closed while it reads. Zero: none
            duration ping_interval = 30 * second;
            duration handshake_timeout = 30 * second;      // a client's dial and handshake
            bool compression = false;               // permessage-deflate offered (a client) or taken (a server)
            async::stop_token stop;                 // closes the connection (1001) when stopped
        };

        // A message received: text (UTF-8, checked) or bytes
        struct message {
            bool binary = false;
            vector<byte> data;

            SGCL_INLINE_HOT string text() const noexcept {
                return string(std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
            }
        };

        // No connection: operator bool is false and == compares; every
        // other operation throws std::logic_error at the call, an async
        // form before a task is made (DESIGN 1002, as net::connection's)
        websocket() noexcept = default;

        // A client's connection to url, ws:// or wss:// (http:// and
        // https:// taken as the same), through a client of the process's
        // default settings (http::download's): the environment's proxy, the
        // system's roots. client::websocket goes through a client's own
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<websocket, io::error> connect(const string& url);
        SGCL_API static expected<websocket, io::error> connect(const string& url, const options& o);
        SGCL_API static async::task<expected<websocket, io::error>> async_connect(string url) noexcept;
        SGCL_API static async::task<expected<websocket, io::error>> async_connect(string url, options o) noexcept;

        // A server's: the request's upgrade answered with 101 and the
        // connection taken over from the server, after the checks of
        // §4.2.1, the origin and the subprotocol; a request refused is
        // answered (400, 403, 405, 426) and the error returned
        // `accept(...)` on this thread, `co_await async_accept(...)` in a task
        SGCL_API static expected<websocket, io::error> accept(const request& r, const response_writer& w);
        SGCL_API static expected<websocket, io::error> accept(const request& r, const response_writer& w, const options& o);
        SGCL_API static async::task<expected<websocket, io::error>> async_accept(request r, response_writer w) noexcept;
        SGCL_API static async::task<expected<websocket, io::error>> async_accept(request r, response_writer w, options o) noexcept;

        // A message of text. The thread's form reads the text where it lies,
        // lent to the write until it ends (DESIGN 973): a string, a text slice,
        // a literal, a std::string, a view — a string_view beside the bytes'
        // span, which no text converts to; a char* or a char array is read to
        // its NUL, as std reads one into a view. The task's form holds its text
        // `send(...)` on this thread, `co_await async_send(...)` in a task
        SGCL_API expected<void, io::error> send(string_view text) const;

        SGCL_API async::task<expected<void, io::error>> async_send(const string& text) const;

        // A message of bytes
        // `send(...)` on this thread, `co_await async_send(...)` in a task
        SGCL_API expected<void, io::error> send(span<const byte> data) const;

        SGCL_API async::task<expected<void, io::error>> async_send(const slice<const byte>& data) const;

        // A literal, a character array, a std::string_view, a text slice, a std::string given to the task's
        // form: a message of text, as the string's overload sends it (a text of char is text; bytes go as a
        // slice of bytes, a message of bytes; DESIGN 642). A slice that is the whole of a string sends that
        // string's object (any length, DESIGN 679), any other text a string made of it
        template<sgcl::detail::TextArgument T>
        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_send(const T& text) const {
            return async_send(string(text));
        }

        // The next message, its frames put together
        // `receive(...)` on this thread, `co_await async_receive(...)` in a task
        SGCL_API expected<message, io::error> receive() const;

        SGCL_API async::task<expected<message, io::error>> async_receive() const;

        // A ping, with up to 125 bytes; its pong is read by receive
        // `ping(...)` on this thread, `co_await async_ping(...)` in a task
        SGCL_API expected<void, io::error> ping(span<const byte> data = {}) const;

        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_ping(const slice<const byte>& data = {}) const {
            const tracked_ptr<detail::WsImpl>& s = _get();
            if (data.size() > 125) {
                return _co_error(io::error(std::make_error_code(std::errc::invalid_argument), "websocket", "a ping of more than 125 bytes"));
            }
            return detail::ws_write_frame(s, detail::WsOpcode::ping, data, false);
        }

        // The close handshake (§7.1.2): a close frame of the code (1000,
        // normal, by default) and reason, the peer's awaited (5 s at most),
        // the connection closed. A code that may not be sent or a reason
        // past 123 bytes or not UTF-8 is EINVAL, and nothing is sent
        // `close(...)` on this thread, `co_await async_close(...)` in a task
        SGCL_API expected<void, io::error> close() const;

        SGCL_API expected<void, io::error> close(uint16_t code, const string& reason) const;

        SGCL_API async::task<expected<void, io::error>> async_close() const;

        SGCL_API async::task<expected<void, io::error>> async_close(uint16_t code, const string& reason) const;

        // The subprotocol the server chose; empty for none
        SGCL_API string subprotocol() const;

        // Whether permessage-deflate was agreed
        SGCL_API bool compression() const;

        // The code of the peer's close frame, 1005 for one without; 0 while
        // none has come
        SGCL_API uint16_t close_status() const;

        SGCL_API string close_reason() const;

        // Whether the connection under it is closed
        SGCL_API bool is_closed() const;

        // The connection under it: the endpoints, the deadlines
        SGCL_API net::connection connection() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const websocket& a, const websocket& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::WebSocketAccess;

        SGCL_INLINE_HOT explicit websocket(const tracked_ptr<detail::WsImpl>& s) noexcept
        : _s(s) {
        }

        SGCL_API static async::task<expected<void, io::error>> _co_send(tracked_ptr<detail::WsImpl> s, string text, detail::WsOpcode op) noexcept;

        SGCL_API static async::task<expected<message, io::error>> _co_receive(tracked_ptr<detail::WsImpl> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_error(io::error e) noexcept;

        // The connection, or the logic_error of an empty handle: the one
        // test of the word every operation loads (DESIGN 1002)
        SGCL_API const tracked_ptr<detail::WsImpl>& _get() const;

        tracked_ptr<detail::WsImpl> _s;
    };

    namespace detail {
        struct WebSocketAccess {
            // A connection after its handshake: the bytes read past it
            // first, the watchers started
            SGCL_API static websocket make(const net::connection& c, bool client, std::string_view rest, const websocket::options& o, string subprotocol,
                                  const optional<WsDeflateParams>& deflate) noexcept;

            // The state, for the library's lent send (src/net/detail/lent.h)
            SGCL_INLINE_HOT static const tracked_ptr<WsImpl>& impl(const websocket& w) noexcept {
                return w._s;
            }
        };

        SGCL_API async::task<expected<websocket, io::error>> ws_upgrade(request r, response_writer w, websocket::options o) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::websocket) == 8);
    static_assert(alignof(sgcl::net::http::websocket) == 8);
    static_assert(sizeof(sgcl::net::http::websocket::options) == 112);
    static_assert(alignof(sgcl::net::http::websocket::options) == 8);
    static_assert(sizeof(sgcl::net::http::websocket::message) == 32);
    static_assert(alignof(sgcl::net::http::websocket::message) == 8);
}
#endif
// ABI layout end

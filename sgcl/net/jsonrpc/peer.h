//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/io/error.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/jsonrpc/methods.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/websocket.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/jsonrpc_caller.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/ingress_string.h>
#include <sgcl/core/array.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

// A peer of JSON-RPC 2.0 over a byte stream (LSP's Content-Length framing,
// or one JSON a line) or a WebSocket: calls go out, requests come in to the
// methods, both at once
namespace sgcl::inline v1::net::jsonrpc {
    class peer;

    // How messages are cut out of a byte stream: LSP's head of
    // "Content-Length: N" before each, or one JSON a line
    enum class framing : uint8_t { content_length, line };

    // A call's waits: the reply waited for at most timeout; the stop token
    // cancels it (the other side told, ECANCELED at once)
    struct call_options {
        duration timeout = std::chrono::seconds(30);
        async::stop_token stop;
    };

    // One of a batch: a call, or a notification (no answer)
    struct batch_entry {
        string method;
        json params;            // null: none sent
        bool notification = false;
    };

    namespace detail {
        // The messages of one transport: read whole, written whole
        class RpcLink {
        public:
            virtual ~RpcLink() = default;
            virtual async::task<expected<optional<string>, io::error>> read() noexcept = 0;   // none: the end
            virtual async::task<expected<void, io::error>> write(string text) noexcept = 0;
            virtual expected<void, io::error> close() noexcept = 0;
        };

        // The message at the buffer's front: 1 with where its text starts,
        // its length and the bytes it takes; 0 when it is not whole yet; -1
        // for bytes that break the framing (why says how). LSP's head is
        // header lines ("Content-Length: N", any others passed over) and an
        // empty line; a line's message ends at LF, a CR before it dropped.
        // The limits hold however the bytes came: a line's LF past `max`
        // and a head past 64 KiB are refused when they are found in one
        // piece too. `scanned` is how many bytes at the front a call before
        // searched for the end without finding it (a stream's buffer that
        // grew since): the search goes on from there, so a long message is
        // searched once, not once a read; the call sets it to what it
        // searched. With `bodies`, a head whole before its body is 2, with
        // where the body starts and its length (a stream reads the body
        // into a string of its own)
        SGCL_API int rpc_frame(std::string_view b, framing f, size_t max, size_t& from, size_t& length, size_t& used, const char*& why, size_t& scanned,
                             bool bodies = false) noexcept;

        SGCL_API int rpc_frame(std::string_view b, framing f, size_t max, size_t& from, size_t& length, size_t& used, const char*& why) noexcept;

        // A stream link's bytes not framed yet (RpcStreamLink::_buf), in
        // counted plain memory (src/core/detail/counted_memory.h, DESIGN
        // 1399, 1402): the link's alone, grown by doubling and given back by
        // the link itself, and counted by the collector's wake rule while
        // the link holds them, so that links let go of with their bytes
        // bring their cycle. The growth and the release lie in the library
        // (peer.cpp), where the counted allocator is
        class RpcStreamBuffer {
        public:
            RpcStreamBuffer() noexcept = default;
            RpcStreamBuffer(const RpcStreamBuffer&) = delete;
            RpcStreamBuffer& operator=(const RpcStreamBuffer&) = delete;

            ~RpcStreamBuffer() {
                let_go();
            }

            char* data() noexcept {
                return _data;
            }

            size_t size() const noexcept {
                return _size;
            }

            // The bytes the block holds room for (0 without a block)
            size_t capacity() const noexcept {
                return _capacity;
            }

            // The first n bytes kept (n <= size())
            void truncate(size_t n) noexcept {
                _size = n;
            }

            // n bytes at the end, the block grown to hold them: twice its
            // room, or what they need
            SGCL_API void append(const char* p, size_t n) noexcept;

            // The room past the bytes held given back: a block of their
            // size, none when there are none
            SGCL_API void shrink() noexcept;

            // Emptied and the block given back (in the library: rare, at a
            // large message's end and at the reading's end)
            SGCL_API void let_go() noexcept;

        private:
            char* _data = nullptr;
            size_t _size = 0;
            size_t _capacity = 0;
        };

        // A byte stream cut by the framing. Its vtable and typeinfo are the
        // library's, visible (SGCL_TYPE_VISIBLE): peer::connect makes one in
        // the program's code, and a hidden type's vtable would be missing
        // from the shared library's exports (DESIGN 931)
        class SGCL_TYPE_VISIBLE RpcStreamLink final : public RpcLink {
        public:
            RpcStreamLink(const net::connection& c, framing f, size_t max) noexcept
            : _c(c), _framing(f), _max(max) {
            }

            // A message: cut from the bytes buffered (a line, or a head with
            // its body), the search for its end going on where the last read
            // left it; a Content-Length body that has not come whole is
            // read into a string of its own, grown as its bytes come
            // (IngressString), never gathered in the buffer and copied out.
            // The buffer's room past 64 KiB is given back once it is read
            // out (DESIGN 561): a link keeps 64 KiB between messages,
            // whatever the largest was; the read's end (the stream's, an
            // error, a message refused) gives all of it back (DESIGN 1388).
            // The connection is read the
            // frameless way (ConnImpl::try_read, its readiness awaited in
            // this frame): no coroutine frame a read over a socket, however
            // the peer cuts the bytes; the waiting way (async_read) only
            // over a transport that cannot be tried (DESIGN 756)
            SGCL_API async::task<expected<optional<string>, io::error>> read() noexcept override;

            // A message past WriteWhole bytes is written as it is (its head,
            // the text, its LF: two writes), not copied behind its head
            static constexpr size_t WriteWhole = size_t(64) << 10;

            SGCL_API async::task<expected<void, io::error>> write(string text) noexcept override;

            SGCL_API expected<void, io::error> close() noexcept override;

        private:
            // `used` bytes at the buffer's front taken; the search begins anew
            SGCL_API void _consumed(size_t used) noexcept;

            // The read's end: the buffer emptied and its room given back
            SGCL_API void _let_go() noexcept;

            // A body of `length` bytes whose first ones (`have`) are at the
            // buffer's end: the rest read into the message's own string,
            // bytes past the body kept in the buffer for the next message
            SGCL_API async::task<expected<optional<string>, io::error>> _read_body(std::string_view have, size_t length) noexcept;

            net::connection _c;
            framing _framing;
            size_t _max;
            // plain: counted (DESIGN 1402): the stream's bytes not yet
            // framed, one message at most (_max, 64 MiB by default) and a
            // read's block (16 KiB) past it, before any authentication;
            // back to BufferKeep (64 KB) after a large one, given back whole
            // at every end of read() (the stream's, an error, a message
            // refused). A link the program let go of while the other side
            // sends keeps its bytes to the sweep, counted by the collector's
            // trigger meanwhile (uncounted, 100 links each left inside a
            // message of 1 MiB held 44.7 MB for one cycle: probe 1385);
            // JsonRpcDroppedPlain.ALinkEndedInsideAMessageLeavesNoPlainMemory,
            // ALinkInsideAMessageHoldsNoPlainMemory
            RpcStreamBuffer _buf;
            size_t _at = 0;
            size_t _scanned = 0;   // the bytes from _at searched for a message's end without finding it
            sgcl::detail::IngressString _body;   // a Content-Length body read past the buffer
            tracked_ptr<array<std::byte, 16384>> _block = make_tracked<array<std::byte, 16384>>();
            async::mutex _write_lock;
        };

        // A WebSocket: a message of text a JSON-RPC message. Its vtable and
        // typeinfo are the library's, visible (SGCL_TYPE_VISIBLE):
        // peer::connect makes one in the program's code, and a hidden type's
        // vtable would be missing from the shared library's exports (DESIGN 931)
        class SGCL_TYPE_VISIBLE RpcWsLink final : public RpcLink {
        public:
            explicit RpcWsLink(const http::websocket& ws) noexcept
            : _ws(ws) {
            }

            SGCL_API async::task<expected<optional<string>, io::error>> read() noexcept override;

            SGCL_API async::task<expected<void, io::error>> write(string text) noexcept override;

            SGCL_API expected<void, io::error> close() noexcept override;

        private:
            SGCL_API static async::task<> _close(http::websocket ws) noexcept;

            http::websocket _ws;
        };

        struct RpcPending {
            async::promise<bool> done;
            json response;
        };

        struct RpcPeerState;   // src/net/jsonrpc/peer_state.h (the library's alone)

        SGCL_API io::error rpc_ended(RpcPeerState& s);

        SGCL_API void rpc_end(RpcPeerState& s, const io::error& e);

        // An error without an id (§5: a request the other side could not
        // read, or a batch it refused whole, past its limit of a batch): the
        // calls of the batch awaited given it when one batch alone is
        // awaited; with more, which one it answers cannot be told, and their
        // timeouts end them
        SGCL_API void rpc_batch_refused(RpcPeerState& s, const json& msg);

        // A response that came: to the call of its id
        SGCL_API void rpc_response_in(RpcPeerState& s, const json& msg);

        // A request that came: dispatched under a stop source of its own,
        // its response written when there is one
        SGCL_API async::task<> rpc_serve_one(tracked_ptr<RpcPeerState> s, json msg) noexcept;

        SGCL_API async::task<> rpc_serve_batch(tracked_ptr<RpcPeerState> s, string text) noexcept;

        // The cancel notification of a request that came: its stop requested
        SGCL_API bool rpc_cancel_in(RpcPeerState& s, const json& msg);

        // The answer to a request (or each call of a batch) past
        // max_in_flight: -32000 "Server busy" (a server error, §5.1) with its
        // id; none for a notification
        SGCL_API optional<string> rpc_busy(const json& msg);

        // The reader: each message a response to a call of this side, or a
        // request (a batch) to serve in a task of its own. A request to a
        // method that waits takes a place of max_in_flight first (a batch
        // one place); past it, it is answered "Server busy" at once and not
        // served (a notification dropped). The reader never waits for a
        // place: what comes next may be the response one of the tasks here
        // waits for (a method that calls the other side back, as LSP's
        // servers do)
        SGCL_API async::task<> rpc_read_loop(tracked_ptr<RpcPeerState> s) noexcept;

        SGCL_API json rpc_request(int64_t id, const string& method, const json& params, bool notification);

        // A response's outcome: its result, or its error object as an error
        SGCL_API expected<json, io::error> rpc_outcome(const json& response, const string& method);
    }

    // A connection of JSON-RPC 2.0 over a byte stream or a WebSocket, both
    // ways at once, as LSP's: this side's calls go out and wait for their
    // responses, the other side's requests go to the methods, each in a
    // task of its own, their responses written as they finish. A handle of
    // one word: a copy is the same connection.
    //
    //     auto p = net::jsonrpc::peer::connect(c, {.framing = net::jsonrpc::framing::content_length});
    //     auto r = p.call("initialize", json::object({{"processId", json(nullptr)}}));
    class peer
    : public mixin::jsonrpc_caller<peer> {
    public:
        using families = sgcl::families<net::family::jsonrpc_caller>;

        struct options {
            jsonrpc::framing framing = jsonrpc::framing::content_length;   // over a stream
            jsonrpc::methods methods;                                       // what the other side may call; an empty table by default
            string cancel_method = string("$/cancelRequest");               // sent with {"id"} when a call is cancelled; empty: none
            size_t max_message = size_t(64) << 20;                          // a message past it ends the connection
            size_t max_in_flight = 64;                                      // the other side's requests to methods that wait served at once (a batch one); past it "Server busy" (-32000); zero: no limit
            function<void(const string&)> on_error;                         // a method's exception (the request answered -32603); a line on stderr by default
        };

        // No peer: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        peer() noexcept = default;

        // JSON-RPC over the connection, framed as the options say: read from
        // now on (the requests that come served by the options' methods)
        static peer connect(const net::connection& c) {
            return connect(c, options());
        }

        static peer connect(const net::connection& c, const options& o) {
            return _start(make_tracked<detail::RpcStreamLink>(io::detail::checked(c), o.framing, o.max_message), o);   // an empty connection: the logic_error at the call (DESIGN 782)
        }

        // JSON-RPC over the WebSocket: a message of text each
        static peer connect(const http::websocket& ws) {
            return connect(ws, options());
        }

        static peer connect(const http::websocket& ws, const options& o) {
            return _start(make_tracked<detail::RpcWsLink>(ws), o);
        }

        // A call and its result: the error object of a refusal as an error
        // of the category "jsonrpc" (error_of reads it back); ETIMEDOUT past
        // the timeout; ECANCELED when the stop token is stopped (the other
        // side then sent the cancel notification)
        // `call(...)` on this thread, `co_await async_call(...)` in a task
        expected<json, io::error> call(const string& method, const json& params = json(), const call_options& o = {}) const {
            return async_call(method, params, o).wait();
        }

        async::task<expected<json, io::error>> async_call(string method, json params = json(), call_options o = {}) const {
            return _co_call(_state(), std::move(method), std::move(params), std::move(o));
        }

        // A notification: written, nothing answered
        // `notify(...)` on this thread (from mixin::jsonrpc_caller), `co_await
        // async_notify(...)` in a task
        async::task<expected<void, io::error>> async_notify(string method, json params = json()) const {
            return _co_notify(_state(), std::move(method), std::move(params));
        }

        // A batch (§6): its calls' outcomes in the order of the calls (the
        // notifications have none); the batch's own failure (the connection,
        // the timeout) as the error
        // `batch(...)` on this thread, `co_await async_batch(...)` in a task
        expected<vector<expected<json, io::error>>, io::error> batch(const vector<batch_entry>& entries, const call_options& o = {}) const {
            return async_batch(entries, o).wait();
        }

        async::task<expected<vector<expected<json, io::error>>, io::error>> async_batch(vector<batch_entry> entries, call_options o = {}) const {
            return _co_batch(_state(), std::move(entries), std::move(o));
        }

        // Until the connection ends: the error that ended it, nothing for a
        // close of either side
        // `wait()` on this thread, `co_await async_wait()` in a task
        expected<void, io::error> wait() const {
            return async_wait().wait();
        }

        async::task<expected<void, io::error>> async_wait() const {
            return _co_wait(_state());
        }

        // The connection closed: the calls waiting fail, the requests running
        // are stopped
        SGCL_API expected<void, io::error> close() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const peer& a, const peer& b) noexcept {
            return a._s == b._s;
        }

    private:
        explicit peer(tracked_ptr<detail::RpcPeerState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::RpcPeerState>& _state() const {
            return io::detail::held(_s, "net::jsonrpc::peer");
        }

        SGCL_API static peer _start(tracked_ptr<detail::RpcLink> link, const options& o);

        SGCL_API static async::task<expected<json, io::error>> _co_call(tracked_ptr<detail::RpcPeerState> s, string method, json params, call_options o) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_notify(tracked_ptr<detail::RpcPeerState> s, string method, json params) noexcept;

        SGCL_API static async::task<expected<vector<expected<json, io::error>>, io::error>> _co_batch(tracked_ptr<detail::RpcPeerState> s, vector<batch_entry> entries,
                                                                                              call_options o) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_wait(tracked_ptr<detail::RpcPeerState> s) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT peer(sgcl::detail::FromWord, const tracked_ptr<detail::RpcPeerState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::RpcPeerState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RpcPeerState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RpcPeerState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::jsonrpc::call_options) == 16);
    static_assert(alignof(sgcl::net::jsonrpc::call_options) == 8);
    static_assert(sizeof(sgcl::net::jsonrpc::batch_entry) == 40);
    static_assert(alignof(sgcl::net::jsonrpc::batch_entry) == 8);
    static_assert(sizeof(sgcl::net::jsonrpc::peer) == 8);
    static_assert(alignof(sgcl::net::jsonrpc::peer) == 8);
    static_assert(sizeof(sgcl::net::jsonrpc::peer::options) == 72);
    static_assert(alignof(sgcl::net::jsonrpc::peer::options) == 8);
}
#endif
// ABI layout end

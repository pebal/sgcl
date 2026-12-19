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
#include <sgcl/io/error.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/jsonrpc/peer.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/jsonrpc_caller.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <utility>

// JSON-RPC 2.0 over HTTP: each call a POST of application/json
namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        struct RpcClientState;   // src/net/jsonrpc/client_state.h (the library's alone)
    }

    // A client of a JSON-RPC service over HTTP: a call is a POST of the
    // request to the URL, its response the reply; a batch one POST of all
    // of them. A handle of one word: copies share the HTTP client.
    //
    //     net::jsonrpc::client rpc("http://localhost:8080/rpc");
    //     auto sum = rpc.call("sum", json::array({1, 2}));
    class client
    : public mixin::jsonrpc_caller<client> {
    public:
        using families = sgcl::families<net::family::jsonrpc_caller>;

        // No client: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        client() noexcept = default;

        // A client of the URL through an HTTP client of the default settings,
        // the handle's own: close() closes it
        SGCL_API explicit client(const string& url);

        // The same through the program's HTTP client (its TLS, its proxy,
        // its timeouts, its pool): its settings taken now, its credentials
        // among them; close() ends the handle's use of it, the program's
        // client staying open
        SGCL_API client(const string& url, const http::client& h);

        // The work ended, for every copy of the handle: the copy of the HTTP
        // client's credentials zeroed, the pool's spaces answered with them
        // dropped; an HTTP client the handle made closed (http::client::
        // close: a call in flight ends with io::errc::closed), one the
        // program gave left open, its idle connections closed. A call after
        // it answers io::errc::closed; a second close() does nothing more.
        // Throws std::logic_error on an empty handle
        SGCL_API void close() const;

        // A call and its result, as peer::call: the error object of a
        // refusal as an error of the category "jsonrpc"; an HTTP status
        // other than 200 as net::errc::http_status
        // `call(...)` on this thread, `co_await async_call(...)` in a task
        expected<json, io::error> call(const string& method, const json& params = json()) const {
            return async_call(method, params).wait();
        }

        async::task<expected<json, io::error>> async_call(string method, json params = json()) const {
            return _co_call(_state(), std::move(method), std::move(params));
        }

        // A notification: posted, the service's 204 (or 200) taken
        // `notify(...)` on this thread (from mixin::jsonrpc_caller), `co_await
        // async_notify(...)` in a task
        async::task<expected<void, io::error>> async_notify(string method, json params = json()) const {
            return _co_notify(_state(), std::move(method), std::move(params));
        }

        // A batch in one POST: the outcomes of its calls in their order
        // `batch(...)` on this thread, `co_await async_batch(...)` in a task
        expected<vector<expected<json, io::error>>, io::error> batch(const vector<batch_entry>& entries) const {
            return async_batch(entries).wait();
        }

        async::task<expected<vector<expected<json, io::error>>, io::error>> async_batch(vector<batch_entry> entries) const {
            return _co_batch(_state(), std::move(entries));
        }

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The state, or std::logic_error for an empty handle (DESIGN 777, 782)
        const tracked_ptr<detail::RpcClientState>& _state() const {
            return io::detail::held(_s, "net::jsonrpc::client");
        }

        SGCL_API static async::task<expected<string, io::error>> _post(tracked_ptr<detail::RpcClientState> s, string body, string op, bool empty_ok) noexcept;

        SGCL_API static async::task<expected<json, io::error>> _co_call(tracked_ptr<detail::RpcClientState> s, string method, json params) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_notify(tracked_ptr<detail::RpcClientState> s, string method, json params) noexcept;

        SGCL_API static async::task<expected<vector<expected<json, io::error>>, io::error>> _co_batch(tracked_ptr<detail::RpcClientState> s, vector<batch_entry> entries) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::RpcClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::RpcClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::RpcClientState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::RpcClientState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::jsonrpc::client) == 8);
    static_assert(alignof(sgcl::net::jsonrpc::client) == 8);
}
#endif
// ABI layout end

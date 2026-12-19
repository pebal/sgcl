//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/jsonrpc/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <utility>

// The methods of JSON-RPC 2.0 that a peer or an HTTP route serves, and the
// dispatch of a request, a notification or a batch to them
namespace sgcl::inline v1::net::jsonrpc {
    class methods;

    namespace detail {
        struct RpcMethodsAccess;

        using RpcSync = function<expected<json, error>(const json&)>;
        using RpcAsync = function<async::task<expected<json, error>>(json, async::stop_token)>;
        using RpcNote = function<void(const json&)>;

        struct RpcMethod {
            RpcSync sync;
            RpcAsync wait;
            RpcNote note;
        };

        struct RpcMethodsState;   // src/net/jsonrpc/methods_state.h (the library's alone)

        SGCL_API json rpc_error_object(const error& e);

        inline json rpc_response_error(const json& id, const error& e) {
            return json::object({{string("jsonrpc"), json("2.0")}, {string("id"), id}, {string("error"), rpc_error_object(e)}});
        }

        inline json rpc_response(const json& id, const json& result) {
            return json::object({{string("jsonrpc"), json("2.0")}, {string("id"), id}, {string("result"), result}});
        }

        // Whether a value may be a request's id: a string, a number, null
        inline bool rpc_id_valid(const json& id) noexcept {
            return id.is_string() || id.is_number() || id.is_null();
        }

        // A request checked (§4): its id, its method's entry and params; the
        // error response when it is not a request, or none for a
        // notification that needs no answer
        struct RpcCall {
            bool has_id = false;
            json id;
            json params;
            RpcMethod entry;
            bool found = false;
            optional<json> answer;   // set: the request is answered with this (or, for a notification, done)
            bool done = false;
        };

        SGCL_API RpcCall rpc_check(RpcMethodsState& m, const json& msg);

        // The response of a call whose method waited: none for a
        // notification (its method ran, its result unsent, §4.1)
        SGCL_API optional<json> rpc_answer(const RpcCall& c, const expected<json, error>& r);

        // One request or notification (an element of a batch, or the
        // message itself): its response, none for a notification. stop is
        // the request's own (stopped when the other side cancels it)
        SGCL_API async::task<optional<json>> rpc_dispatch(tracked_ptr<RpcMethodsState> m, json msg, async::stop_token stop) noexcept;

        // A checked call whose method waits, run (a batch's element)
        SGCL_API async::task<optional<json>> rpc_run(RpcCall c, async::stop_token stop) noexcept;

        // The one answer to a batch past max_batch (§6: the batch as a
        // whole is an invalid request), its elements left unread
        SGCL_API json rpc_batch_too_large(const RpcMethodsState& m);

        // A message's text answered without a task when every method it
        // calls answers at once: the answer (an empty optional inside for
        // nothing to answer), or none when a method waits
        SGCL_API optional<optional<string>> rpc_handle_sync(RpcMethodsState& m, const string& text);

        // A whole message's text: a request, a notification or a batch;
        // the response's text, none when there is nothing to answer
        SGCL_API async::task<optional<string>> rpc_handle_text(tracked_ptr<RpcMethodsState> m, string text, async::stop_token stop) noexcept;
    }

    // The methods a peer or an HTTP route serves, by name: a handler that
    // answers at once, one that waits (a task, given the call's stop token,
    // stopped when the caller cancels), or one of a notification. A handle
    // of one word: copies share the table, which may change while it serves.
    //
    //     net::jsonrpc::methods m;
    //     m.add("sum", [](const json& p) -> expected<json, net::jsonrpc::error> {
    //         return json(p[0].as_int(0) + p[1].as_int(0));
    //     });
    class methods {
    public:
        // The limits of a batch (§6): how many requests one may hold, and
        // how many of its requests to methods that wait run at once
        struct options {
            size_t max_batch = 1000;          // past it the batch is answered by one Invalid Request; zero: no limit
            size_t batch_concurrency = 32;    // a batch's requests to add_task methods running at once; zero: one
        };

        methods()
        : methods(options()) {
        }

        SGCL_API explicit methods(const options& o);

        // A method that answers at once: its params (an array, an object,
        // or null when the call has none), its result or an error object
        SGCL_API methods& add(const string& name, function<expected<json, error>(const json& params)> f);

        // A method that waits: a task of the params and the call's stop token
        SGCL_API methods& add_task(const string& name, function<async::task<expected<json, error>>(json params, async::stop_token stop)> f);

        // A notification: its params, nothing answered
        SGCL_API methods& add_notification(const string& name, function<void(const json& params)> f);

        // The method of the name taken out
        SGCL_API methods& remove(string_view name);

        // A message's text (a request, a notification or a batch) and the
        // response's text; none when there is nothing to answer: the
        // methods on a transport of the program's own
        // `handle(...)` on this thread, `co_await async_handle(...)` in a task
        SGCL_API optional<string> handle(const string& text) const;

        async::task<optional<string>> async_handle(string text) const noexcept {
            return detail::rpc_handle_text(_s, std::move(text), async::stop_token());
        }

        // The methods as an HTTP handler: a POST's body handled, its response
        // the reply (application/json), 204 for notifications only, 405 for
        // another method
        //
        //     srv.route("POST /rpc", [m](http::request r, http::response_writer w) { return m.async_serve(r, w); });
        // rules-lint: ok never empty: every constructor makes the state (the default one through methods(options), src/net/jsonrpc/methods.cpp), and a move copies the word (H3 cannot see that body)
        async::task<> async_serve(http::request r, http::response_writer w) const noexcept {
            return _co_serve(_s, std::move(r), std::move(w));
        }

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const methods& a, const methods& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::RpcMethodsAccess;

        SGCL_API static async::task<> _co_serve(tracked_ptr<detail::RpcMethodsState> s, http::request r, http::response_writer w) noexcept;

        tracked_ptr<detail::RpcMethodsState> _s;
    };

    namespace detail {
        struct RpcMethodsAccess {
            static const tracked_ptr<RpcMethodsState>& state(const methods& m) noexcept {
                return m._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::jsonrpc::methods) == 8);
    static_assert(alignof(sgcl::net::jsonrpc::methods) == 8);
    static_assert(sizeof(sgcl::net::jsonrpc::methods::options) == 16);
    static_assert(alignof(sgcl::net::jsonrpc::methods::options) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/server.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstddef>
#include <cstdint>

// The Idempotency-Key request field (draft-ietf-httpapi-idempotency-key-
// header-07): a POST a client repeats after a broken connection gets the
// response of its first run, never a second charge.
namespace sgcl::inline v1::net::http {
    struct idempotency_options {
        bool required = false;                                          // a request of the methods without the field: 400 (a problem)
        vector<string> methods = {string("POST"), string("PATCH")};    // others pass untouched
        duration keep = std::chrono::hours(24);                         // how long a key's response is kept
        size_t max_keys = 100000;                                       // the keys kept at most (the least recently used dropped first)
        size_t max_keys_per_client = 1000;                              // a client's (scope's) answered keys at most, and as much of max_bytes (max_bytes / max_keys each): past it its own oldest dropped
        uint64_t max_bytes = uint64_t(256) << 20;                       // the kept responses' bytes together
        uint64_t max_response = uint64_t(1) << 20;                      // a larger response is not kept: the key let go of, a repeat runs again
        function<string(const request&)> scope;                         // whose key it is; none: the Authorization field's SHA-256, else the remote address
        string documentation;                                           // the URI of the program's idempotency documentation: the problems' type and a Link (draft-07 §2.7); empty: about:blank
    };

    namespace detail {
        struct IdempotencyState;   // src/net/http/idempotency.cpp (the library's alone)
    }

    // The middleware (draft-07 §2.6, §2.7). A key is an sf-String
    // (Idempotency-Key: "8e03978e-…"), 1 to 255 printable characters, its
    // parameters ignored; anything else is 400 (a bare token too). Keys are
    // per scope (two clients' equal keys never meet) and per operation (the
    // method and the request-target). The first request with a key runs: its
    // body read whole (within the route's limit) for the fingerprint, its
    // SHA-256, and handed to the handler as it came; its response (status,
    // fields but Set-Cookie and Date, body) kept for `keep`. A repeat with
    // the same payload gets the kept response with Idempotent-Replayed: true,
    // the handler not run; a repeat while the first still runs, 409 with
    // Retry-After: 1; another payload under the key, 422; a missing key
    // where it is required, 400 — problems (problem.h) with the draft's
    // titles, typed by `documentation` with a Link to it. Not kept (the key
    // let go of, so a retry runs again): a 5xx (the draft asks for an error
    // replayed too; a 5xx is most often what a retry should get past), a 401
    // or 403 (refused as unauthenticated or forbidden: a retry with
    // credentials runs), a streamed (flushed) response, one past
    // max_response. The store is in memory, per middleware value. max_bytes
    // bounds what the answered keys weigh together, an entry its response's
    // bytes (body and fields) plus max_bytes / max_keys, so max_keys is the
    // count of keys with small responses (fewer with large ones), the least
    // recently used given up first. Each client (scope) holds at most
    // max_keys_per_client answered keys and that share of max_bytes, its
    // own oldest given up past it; the clients' accounts hold no response
    // (a key and two numbers per answered key, compacted as the store gives
    // entries up: past 2 x max_keys + 64 records, or past twice the bytes of
    // the live ones and max_bytes / 8, at least 64 KiB). Running keys are
    // apart, as many as requests run, never given up (a retry is 409 until
    // the answer).
    // The share protects only a client with a stable identity: one that
    // changes its Authorization value (or address) is a new client each
    // time, and many clients together share the store's least recently
    // used. So the middleware belongs after authentication (a refused
    // request never reaches the store; `scope` the authenticated user),
    // and behind a reverse proxy `scope` is required: without it every
    // client lacking Authorization is the proxy's address, one client with
    // one share. A route whose body
    // streams without a bound (an upload) does not use it: the body is read
    // into memory
    //
    //     srv.route("POST /payments", net::http::idempotency({.required = true}).wrap(pay));
    class idempotency {
    public:
        SGCL_API explicit idempotency(const idempotency_options& o = {});

        // The keys kept now (running or answered)
        SGCL_API size_t keys() const noexcept;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

        // The same store of keys: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const idempotency& a, const idempotency& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT idempotency(sgcl::detail::FromWord, const tracked_ptr<detail::IdempotencyState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::IdempotencyState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::IdempotencyState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::IdempotencyState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::idempotency_options) == 112);
    static_assert(alignof(sgcl::net::http::idempotency_options) == 8);
    static_assert(sizeof(sgcl::net::http::idempotency) == 8);
    static_assert(alignof(sgcl::net::http::idempotency) == 8);
}
#endif
// ABI layout end

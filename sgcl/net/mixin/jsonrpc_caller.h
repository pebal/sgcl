//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/string.h>
#include <sgcl/encoding/json.h>   // the default argument of notify: every member includes it anyway (jsonrpc/methods.h)

#include <type_traits>
#include <utility>

namespace sgcl::inline v1::net::mixin {
    // The provider of the sides that call the methods of a JSON-RPC 2.0
    // service (net::family::jsonrpc_caller: jsonrpc::client over HTTP,
    // jsonrpc::peer over a stream or a WebSocket; MIXINS.md §6):
    // call(method, params) a call and its result, notify(method, params) a
    // notification, batch(entries) the outcomes of a batch, each with its
    // async_ form for a task, every failure an io::error. D's own are the
    // async forms and the forms for a thread of call and batch (peer's take
    // call_options, client's do not); what it carries is the form of notify
    // for a thread, the same body in both: its async form waited for, the
    // writing on the scheduler and the thread waiting for it (never from a
    // worker, which would wait for itself).
    template<class D>
    class jsonrpc_caller {
    public:
        jsonrpc_caller() = default;

        // A notification: sent, nothing answered (client: posted, the
        // service's 204 or 200 taken; peer: written)
        template<class S = D>
        auto notify(const string& method, const encoding::json& params = encoding::json()) const
            -> std::remove_cvref_t<decltype(std::declval<const S&>().async_notify(method, params).wait())> {
            return self().async_notify(method, params).wait();
        }

    protected:
        jsonrpc_caller(const jsonrpc_caller&) = default;
        jsonrpc_caller& operator=(const jsonrpc_caller&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}

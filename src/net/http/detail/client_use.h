//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the requests of a holder of an
// http::client (a gRPC channel, an event source, an S3 client, a reverse
// proxy) whose close() zeroes the client's credentials (RULES 3.17; package
// 1340, DESIGN 1101's form). The holder takes the client's settings once
// (ClientAccess::settings), when it is made, and leaves no other copy of the
// credentials; its exchanges share those settings, each copying the
// credentials under a use of their gate (settings_credentials). Its close()
// closes them through close_settings, which also drops the pool's
// protection spaces answered with those credentials.

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>

namespace sgcl::inline v1::net::http::detail {
    // The request's exchange, with the settings a holder took once; nothing
    // once the holder's close() closed them
    SGCL_API optional<async::task<expected<response, io::error>>> send_with(const tracked_ptr<ClientSettings>& cfg, const tracked_ptr<Pool>& pool, const request& r);

    // The end of a holder's work with its settings (RULES 3.17): under the
    // pool's lock, the pool's spaces answered with the settings' credentials
    // (the password compared in constant time, then the user) closed and
    // dropped, then the settings closed: their credentials zeroed at once or
    // by the exchange copying them beside this. A space an exchange in flight
    // answers afterwards is not kept (keep_space reads the settings closed
    // under the same lock). A client sharing the pool with the same
    // credentials answers its next 401 again
    SGCL_API void close_settings(Pool& pool, ClientSettings& cfg) noexcept;

    // The pool's spaces answered with these credentials closed and dropped,
    // under the pool's lock, the credentials left as they are: for a holder
    // whose own copy of them is no settings of a client (the options an ACME
    // manager makes its clients from; acme::manager::close)
    SGCL_API void drop_spaces_of(Pool& pool, const http::credentials& c) noexcept;
}

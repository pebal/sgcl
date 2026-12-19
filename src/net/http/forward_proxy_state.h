//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/forward_proxy.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/url.h>

#include <sgcl/net/http/forward_proxy.h>
#include <src/net/http/reverse_proxy_state.h>
#include <string_view>

#include <cstdint>
#include <system_error>

namespace sgcl::inline v1::net::http {
    namespace detail {
        using ForwardDial = function<async::task<expected<net::connection, io::error>>(string target, async::stop_token stop)>;

        enum class ForwardKind : uint8_t { none, connect, absolute };

        // What a request is to a proxy: a CONNECT, a request in absolute
        // form (HTTP/1.x: HTTP/2 has no such form), or neither (the
        // server's own)
        SGCL_API ForwardKind forward_kind(const RequestImpl& r) noexcept;

        // "host:port" of an absolute target, the scheme's port when none is
        // written, an IPv6 host in brackets (as a CONNECT names it)
        SGCL_API string forward_target_of(const net::url& u);

        // A CONNECT's target: "host:port", the port in 1..65535
        SGCL_API bool connect_target_valid(std::string_view t) noexcept;

        // The status of a connection out that failed: 403 when allow_address
        // refused every address of the target (EACCES), 504 for a timeout,
        // 502 for the rest
        SGCL_INLINE_HOT int forward_status_of(const io::error& e) noexcept {
            if (e.code() == std::errc::permission_denied) {
                return status::forbidden;
            }
            return e.is_timeout() ? status::gateway_timeout : status::bad_gateway;
        }

        // The credentials and the rules, before anything goes out; false:
        // answered here (407, 403)
        SGCL_API bool forward_admitted(const ForwardState& s, request& r, response_writer& w, const string& target);

        SGCL_API async::task<> forward_connect(tracked_ptr<ForwardState> s, request r, response_writer w);

        SGCL_API async::task<> forward_absolute(tracked_ptr<ForwardState> s, request r, response_writer w);

        SGCL_API optional<async::task<>> forward_step(const tracked_ptr<ForwardState>& s, request& r, response_writer& w);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct ForwardState {
            reverse_proxy relay;   // absolute-form requests: reverse_proxy's machinery, the target the request's URL
            function<bool(const string&, string_view)> authenticate;
            string challenge;      // Proxy-Authenticate's value
            function<bool(const endpoint&, const string&)> allow;
            function<bool(const endpoint&)> allow_address;
            ForwardDial dial;
            bool connect = true;
            bool allow_anonymous = false;   // without authenticate: false answers 407 to every proxy request
            duration timeout;
            duration idle_timeout;
            tracked_ptr<TunnelSet> tunnels;   // CONNECT's and the upgrades', for tunnels() and close(); the relay's too

            ForwardState(const reverse_proxy& r) noexcept
            : relay(r)
            , tunnels(make_tracked<TunnelSet>()) {
            }
        };
    }
}

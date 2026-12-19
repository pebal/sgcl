//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/request_check.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/request_check.h>
#include <src/net/http/detail/parser.h>

#include <cstddef>
#include <string_view>

namespace sgcl::inline v1::net::http::detail::h2 {
    ErrorCode check_request(const headers& fields, bool end_stream, RequestHead& out) noexcept {
        bool regular = false;
        for (auto& f : HeadersAccess::fields(fields)) {
            auto n = f.first.as_string_view();
            if (n.empty() || has_upper(n)) {
                return ErrorCode::protocol_error;
            }
            if (n[0] == ':') {
                // §8.3: pseudo-fields first, each once, only the request's
                if (regular) {
                    return ErrorCode::protocol_error;
                }
                const RequestField** slot = n == ":method" ? &out.method : n == ":scheme" ? &out.scheme : n == ":authority" ? &out.authority : n == ":path" ? &out.path : nullptr;
                if (!slot || *slot) {
                    return ErrorCode::protocol_error;
                }
                *slot = &f;
                continue;
            }
            regular = true;
            ++out.regulars;
            if (!lower_field_valid(n, f.second.as_string_view()) || connection_specific(n)) {
                return ErrorCode::protocol_error;
            }
            if (n == "te" && f.second.as_string_view() != "trailers") {
                return ErrorCode::protocol_error;
            }
        }
        if (!out.method || !sgcl::detail::is_token(out.method->second.as_string_view())) {
            return ErrorCode::protocol_error;
        }
        if (out.authority) {
            const std::string_view a = out.authority->second.as_string_view();
            if (a.empty() || a.front() == ':' || !valid_host(a)) {   // a host before any port
                return ErrorCode::protocol_error;
            }
        } else if (const size_t hosts = HeadersAccess::count(fields, "host")) {
            if (hosts > 1 || !valid_host(*HeadersAccess::find(fields, "host"))) {
                return ErrorCode::protocol_error;
            }
        }
        const std::string_view method = out.method->second.as_string_view();
        if (method == "CONNECT") {
            // §8.5: :authority only
            if (out.scheme || out.path || !out.authority) {
                return ErrorCode::protocol_error;
            }
        } else if (!out.scheme || !out.path || !scheme_valid(out.scheme->second.as_string_view()) || !path_valid(out.path->second.as_string_view(), method == "OPTIONS")) {
            return ErrorCode::protocol_error;
        }
        if (HeadersAccess::count(fields, "content-length")) {
            if (!content_length(fields, out.content_length)) {
                return ErrorCode::protocol_error;
            }
            // §8.1.1: a length no DATA may match
            if (end_stream && out.content_length && *out.content_length > 0) {
                return ErrorCode::protocol_error;
            }
        }
        return ErrorCode::no_error;
    }

    ErrorCode check_trailers(const headers& fields) noexcept {
        for (auto& f : HeadersAccess::fields(fields)) {
            auto n = f.first.as_string_view();
            if (n.empty() || n[0] == ':' || !field_valid(n, f.second.as_string_view()) || connection_specific(n)) {
                return ErrorCode::protocol_error;
            }
        }
        return ErrorCode::no_error;
    }
}

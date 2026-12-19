//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/jsonrpc/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <sgcl/net/jsonrpc/error.h>
#include <string_view>

#include <cstddef>
#include <string>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::jsonrpc {
    const std::error_category& category() noexcept {
        static const detail::JsonrpcCategory instance;
        return instance;
    }

    optional<error> error_of(const io::error& e) {
        if (e.code().category() != category() || e.code().value() == int(errc::malformed)) {
            return nullopt;
        }
        error r;
        r.code = e.code().value();
        std::string_view p = e.path().as_string_view();
        size_t nl = p.find('\n');
        r.message = string(p.substr(0, nl));
        if (nl != std::string_view::npos) {
            auto d = json::parse(string(p.substr(nl + 1)));
            if (d) {
                r.data = *d;
            }
        }
        return r;
    }
}

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        auto JsonrpcCategory::message(int c) const noexcept -> std::string {
            switch (c) {
                case -32700: return "parse error";
                case -32600: return "invalid request";
                case -32601: return "method not found";
                case -32602: return "invalid params";
                case -32603: return "internal error";
                case -32800: return "request cancelled";
                case 1: return "malformed JSON-RPC message";
            }
            if (c <= -32000 && c >= -32099) {
                return "server error";
            }
            return "JSON-RPC error";
        }
    }

    error::error(int code, const string& message, optional<json> data)
    : code(code), message(message), data(std::move(data)) {
    }

    error::error(errc code, const string& message, optional<json> data)
    : code(int(code)), message(message), data(std::move(data)) {
    }

    namespace detail {
        io::error rpc_error(const error& e, const string& op) noexcept {
            std::string p(e.message.as_string_view());
            if (e.data) {
                p += '\n';
                p.append(e.data->to_string().as_string_view());
            }
            return io::error(error_code(e.code, category()), op, string(p));
        }

        io::error rpc_error(errc e, const string& op, const string& what) noexcept {
            return io::error(make_error_code(e), op, what);
        }
    }
}

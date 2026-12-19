//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/error.h>

#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::jsonrpc {
    using encoding::json;

    // The error codes of JSON-RPC 2.0 (§5.1) by their values, and LSP's
    // request_cancelled; a code a handler gives of its own is kept as it
    // is in the error's value. malformed is the client's: a response that
    // breaks the specification.
    enum class SGCL_TYPE_VISIBLE errc {
        parse_error = -32700,
        invalid_request = -32600,
        method_not_found = -32601,
        invalid_params = -32602,
        internal_error = -32603,
        request_cancelled = -32800,
        malformed = 1
    };

    namespace detail {
        class JsonrpcCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "jsonrpc";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "jsonrpc"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }

    // An error object (§5.1): what a handler returns to refuse a call, and
    // what error_of reads back from a call's error
    struct SGCL_TYPE_VISIBLE error {
        int code = 0;
        string message;
        optional<json> data;    // none: no data member

        error() = default;

        SGCL_API error(int code, const string& message, optional<json> data = nullopt);

        SGCL_API error(errc code, const string& message, optional<json> data = nullopt);
    };
}

template<>
struct std::is_error_code_enum<sgcl::net::jsonrpc::errc> : std::true_type {};

namespace sgcl::inline v1::net::jsonrpc {
    namespace detail {
        // An error object as an io::error: its code the value, the path its
        // message, then a line of its data's JSON when it has data
        SGCL_API io::error rpc_error(const error& e, const string& op) noexcept;

        SGCL_API io::error rpc_error(errc e, const string& op, const string& what = {}) noexcept;
    }

    // The error object a call's error carries: the code, the message, the
    // data; none for an error of another category, or the client's own
    // (errc::malformed)
    SGCL_API optional<error> error_of(const io::error& e);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::jsonrpc::error) == 48);
    static_assert(alignof(sgcl::net::jsonrpc::error) == 8);
}
#endif
// ABI layout end

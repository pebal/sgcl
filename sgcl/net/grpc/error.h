//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/family.h>

#include <string_view>

namespace sgcl::inline v1::net::grpc {
    // The codes a gRPC call ends with (gRPC's doc/statuscodes.md, Go's
    // codes.Code): ok, or why it did not end well
    enum class code : int {
        ok = 0,
        cancelled = 1,
        unknown = 2,
        invalid_argument = 3,
        deadline_exceeded = 4,
        not_found = 5,
        already_exists = 6,
        permission_denied = 7,
        resource_exhausted = 8,
        failed_precondition = 9,
        aborted = 10,
        out_of_range = 11,
        unimplemented = 12,
        internal = 13,
        unavailable = 14,
        data_loss = 15,
        unauthenticated = 16
    };

    // The code's name as gRPC writes it: "NOT_FOUND"; "CODE(n)" for a
    // number no code has
    SGCL_API string to_string(code c);

    // What a call ends with when it does not end OK: the code, the text of
    // grpc-message, and the details of grpc-status-details-bin (a
    // google.rpc.Status in the wire format, as it came; empty for none).
    // A handler returns one to end its call with it; a client gets one for
    // a call that failed, on the server or on the way (a connection lost is
    // unavailable, a deadline passed deadline_exceeded)
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        error() noexcept = default;   // unknown, no text

        SGCL_INLINE_HOT error(grpc::code c, const string& description) noexcept
        : _code(c), _description(description) {
        }

        SGCL_INLINE_HOT error(grpc::code c, const string& description, const vector<byte>& details) noexcept
        : _code(c), _description(description), _details(details) {
        }

        SGCL_INLINE_HOT grpc::code code() const noexcept {
            return _code;
        }

        // grpc-message: the text the side that ended the call gave
        SGCL_INLINE_HOT string description() const noexcept {
            return _description;
        }

        // The code and the text: "NOT_FOUND: no such user"; the code alone
        // when there is no text
        SGCL_API string message() const;

        SGCL_INLINE_HOT vector<byte> details() const noexcept {
            return _details;
        }

    private:
        grpc::code _code = grpc::code::unknown;
        string _description;
        vector<byte> _details;
    };

    namespace detail {
        // The code of a response that has no grpc-status, from its HTTP
        // status (gRPC's doc/http-grpc-status-mapping.md)
        SGCL_INLINE_HOT code code_of_http(int status) noexcept {
            switch (status) {
                case 400: return code::internal;
                case 401: return code::unauthenticated;
                case 403: return code::permission_denied;
                case 404: return code::unimplemented;
                case 429:
                case 502:
                case 503:
                case 504: return code::unavailable;
                default: return code::unknown;
            }
        }

        SGCL_INLINE_HOT char hex_digit(unsigned v) noexcept {
            return "0123456789ABCDEF"[v & 15];
        }

        SGCL_INLINE_HOT int hex_value(char c) noexcept {
            if (c >= '0' && c <= '9') {
                return c - '0';
            }
            if (c >= 'a' && c <= 'f') {
                return c - 'a' + 10;
            }
            if (c >= 'A' && c <= 'F') {
                return c - 'A' + 10;
            }
            return -1;
        }

        // grpc-message as it goes (PROTOCOL-HTTP2: Status-Message): every
        // byte outside the printable ASCII, and '%', as %XX
        SGCL_API string encode_message(std::string_view text);

        // And back, leniently as the protocol asks: a % that does not begin
        // two hexadecimal digits is kept as it is
        SGCL_API string decode_message(std::string_view text);

        // grpc-timeout as it goes: at most eight digits and a unit, the
        // finest unit that holds the span (rounded up to it, so that a
        // deadline is never sent earlier than it is)
        SGCL_API string encode_timeout(duration d);

        // A grpc-timeout read: 1 to 8 digits and one of H M S m u n;
        // nullopt for anything else (the call is then without a deadline,
        // as gRPC's servers take a malformed one)
        SGCL_API optional<duration> parse_timeout(std::string_view s) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::grpc::error) == 40);
    static_assert(alignof(sgcl::net::grpc::error) == 8);
}
#endif
// ABI layout end

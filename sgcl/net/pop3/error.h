//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::net::pop3 {
    // The failures of POP3 that neither errno nor io names: what a server
    // answered (-ERR), told apart by the response code it gave (RFC 2449
    // §8, RFC 3206: IN-USE, LOGIN-DELAY, SYS/TEMP, SYS/PERM, AUTH), a reply
    // that breaks RFC 1939, an authentication refused, a STLS the client
    // requires and the server does not offer, a command the server lacks,
    // a message number that is not there
    enum class SGCL_TYPE_VISIBLE errc {
        err = 1,                 // a -ERR without a response code of its own
        malformed_response,      // a reply that breaks RFC 1939
        authentication_failed,   // the credentials refused ([AUTH] or none)
        starttls_unavailable,    // TLS required and STLS not offered
        not_supported,           // the server lacks what the call needs (TOP, UIDL, APOP, SASL PLAIN)
        in_use,                  // [IN-USE]: the maildrop is held by another session
        login_delay,             // [LOGIN-DELAY]: too soon after the last login
        sys_temp,                // [SYS/TEMP]: the server failed for now
        sys_perm,                // [SYS/PERM]: the server failed for good
        no_such_message          // a number not in the maildrop, or marked deleted
    };

    namespace detail {
        class Pop3Category
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "pop3";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "pop3"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::pop3::errc> : std::true_type {};

namespace sgcl::inline v1::net::pop3::detail {
    inline io::error pop3_error(errc e, const string& op, const string& what = {}) noexcept {
        return io::error(make_error_code(e), op, what);
    }

    // The code of a -ERR's text: its response code in brackets (RFC 2449
    // §8), else fallback
    SGCL_API errc code_of_reply(std::string_view text, errc fallback) noexcept;
}

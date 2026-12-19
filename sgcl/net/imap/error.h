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

namespace sgcl::inline v1::net::imap {
    // The failures of IMAP that neither errno nor io names: what a server
    // answered (a tagged NO or BAD, a BYE), told apart by the response
    // code it gave (RFC 9051 §7.1: NONEXISTENT, ALREADYEXISTS, OVERQUOTA
    // ...), a response that breaks the grammar, an authentication refused,
    // a STARTTLS the client requires and the server does not offer, a
    // capability a call needs and the server lacks. A server's backend
    // reports with the same codes, and the server answers with the
    // response code each stands for.
    enum class SGCL_TYPE_VISIBLE errc {
        no = 1,                  // a tagged NO without a code of its own
        bad,                     // a tagged BAD: the command not understood or not allowed now
        bye,                     // the server ended the connection (BYE)
        malformed_response,      // a response that breaks RFC 9051's grammar
        authentication_failed,   // the credentials refused
        starttls_unavailable,    // STARTTLS required and not offered
        not_supported,           // the server lacks the capability the call needs
        nonexistent,             // NONEXISTENT, TRYCREATE: no such mailbox
        already_exists,          // ALREADYEXISTS
        over_quota,              // OVERQUOTA
        too_big,                 // TOOBIG: a message or a literal past the server's limit; a response past the client's (a THREAD deeper than 1000 levels)
        cannot,                  // CANNOT: the operation can never succeed (a name the store refuses)
        limit,                   // LIMIT: past a limit of the server's (a command too long, too many connections)
        in_use,                  // INUSE: the mailbox is held by another
        no_perm,                 // NOPERM: not allowed to the user
        expunged,                // EXPUNGEISSUE: a message asked for was expunged
        unavailable,             // UNAVAILABLE: the server cannot now (the store failed)
        privacy_required,        // PRIVACYREQUIRED, a LOGINDISABLED server: TLS before the credentials
        validity_changed,        // a backend's: the mailbox's UIDVALIDITY is not the one asked for (deleted and made again)
    };

    namespace detail {
        class ImapCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "imap";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    // The category of errc, named "imap"
    SGCL_API const std::error_category& category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::net::imap::errc> : std::true_type {};

namespace sgcl::inline v1::net::imap::detail {
    inline io::error imap_error(errc e, const string& op, const string& what = {}) noexcept {
        return io::error(make_error_code(e), op, what);
    }

    // The code a response code stands for (RFC 9051 §7.1, RFC 5530), for
    // a tagged NO; errc::no for none or one of no meaning here
    SGCL_API errc code_of(std::string_view rc, bool bad) noexcept;

    // The response code a server answers an error of its backend with,
    // nullptr for one without
    SGCL_API const char* response_code_of(const io::error& e) noexcept;
}

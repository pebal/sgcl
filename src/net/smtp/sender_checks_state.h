//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/smtp/sender_checks.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/smtp/authentication_results.h>

#include <src/net/detail/mail_auth.h>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::smtp {
    namespace detail {
        // From's domain: the one domain of its addresses; "" for no From,
        // more than one From, or addresses of more than one domain
        SGCL_API std::string from_domain(const vector<net::detail::MailHeaderField>& fields);

        // The stops of claimed_authserv_id's run: RFC 2045's specials, and
        // those authentication_results::parse ends a token at
        inline constexpr std::string_view Rfc2045Specials = "()<>@,;:\\\"/[]?=";
        inline constexpr std::string_view ParseSpecials = "();=\"";

        // The authserv-id a field's value starts with, read leniently: the
        // comments and folding before it passed over, then a quoted string
        // (its folding taken out) or a run up to a control, a space or one
        // of `specials`; whatever follows is not read, so a field that
        // claims the id and breaks RFC 8601 later (an unknown version, an
        // unbalanced comment) is still found (§5: a reader may take such a
        // field leniently)
        SGCL_API std::string claimed_authserv_id(std::string_view s, std::string_view specials);

        // The message with the field put first, the fields that claim the
        // same authserv-id taken out, whether or not the rest of them parses
        // (RFC 8601 §5, net-mail-cloud 19)
        SGCL_API std::string with_results(std::string_view message, const authentication_results& r);

        // The same as a string of its exact size, the message copied into it
        // once (the server's hand-off: the message adopts it)
        SGCL_API string with_results_string(std::string_view message, const authentication_results& r);
    }
}

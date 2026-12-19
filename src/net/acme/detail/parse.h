//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>

#include <string_view>

// The objects of RFC 8555 §7.1 read from the JSON of a response: what the
// RFC requires of each is required (a field of the wrong kind or a status of
// another set is errc::malformed_response), what it leaves optional may be
// missing, and a field no version of the RFC has is passed over.
namespace sgcl::inline v1::net::acme::detail {
    using encoding::json;

    inline io::error malformed(const char* what, const char* op = "acme") noexcept {
        return acme_error(errc::malformed_response, op, string(what));
    }

    // A string field: the value, or nullopt for one absent; false for one
    // of another kind
    SGCL_API bool text_field(const json& o, const char* key, string& out, bool required) noexcept;

    SGCL_API bool time_field(const json& o, const char* key, optional<time::datetime>& out) noexcept;

    SGCL_API bool strings_field(const json& o, const char* key, vector<string>& out, bool required) noexcept;

    SGCL_API optional<status> status_of(std::string_view s) noexcept;

    SGCL_API bool status_field(const json& o, status& out) noexcept;

    inline bool identifier_of(const json& v, identifier& out) noexcept {
        return v.is_object() && text_field(v, "type", out.type, true) && text_field(v, "value", out.value, true);
    }

    // A problem document (RFC 7807): a type ("about:blank" when absent,
    // §4.2 of RFC 7807), the detail, the status, the instance, an
    // identifier and subproblems (RFC 8555 §6.7.1)
    SGCL_API expected<problem, io::error> parse_problem(const json& v) noexcept;

    SGCL_API bool problem_field(const json& o, const char* key, optional<problem>& out) noexcept;

    // The directory (§7.1.1): newNonce, newAccount and newOrder required
    SGCL_API expected<directory, io::error> parse_directory(const json& v) noexcept;

    // An account (§7.1.2): its status required; contact and
    // termsOfServiceAgreed when given
    SGCL_API expected<account, io::error> parse_account(const json& v, const string& url) noexcept;

    // A token of §8.3: base64url without padding, at least 128 bits of
    // entropy, so 22 characters at least (net-mail-cloud 16); it goes into
    // the http-01 path, the key authorization and the dns-01 value
    SGCL_API bool token_ok(std::string_view t) noexcept;

    // The types of §8, which have a token
    inline bool has_token(const string& type) noexcept {
        return type == "http-01" || type == "dns-01" || type == "tls-alpn-01";
    }

    // A challenge's fields (§7.1.5): type, url and status required, each
    // field of its kind, the type and the url not empty (an empty one names
    // nothing to answer or to post to); the token not checked
    SGCL_API expected<challenge, io::error> challenge_fields(const json& v) noexcept;

    // A challenge (§7.1.5) as the CA answers for it alone: its fields and a
    // token for the types of §8 that have one, of base64url's alphabet and
    // 22 characters at least
    SGCL_API expected<challenge, io::error> parse_challenge(const json& v) noexcept;

    // An authorization (§7.1.4): identifier, status and challenges required;
    // a challenge of §8 whose token is missing or not 22 or more characters
    // of base64url left out of it, the others kept (§7.1.4: the client
    // fulfils one of them, and one valid makes the authorization valid)
    SGCL_API expected<authorization, io::error> parse_authorization(const json& v, const string& url) noexcept;

    // An order (§7.1.3): status, identifiers, authorizations and finalize
    // required
    SGCL_API expected<order, io::error> parse_order(const json& v, const string& url) noexcept;

    // The renewal information of a certificate (RFC 9773 §4.2): the
    // suggested window, its start not after its end
    SGCL_API expected<renewal_info, io::error> parse_renewal_info(const json& v) noexcept;

    // A text of a response parsed as JSON, the error the parse's
    SGCL_API expected<json, io::error> parse_json(const string& text) noexcept;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/secret.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// What the authentications of HTTP read and compute (RFC 9110 §11): the
// challenges of WWW-Authenticate and the credentials of Authorization (an
// auth-scheme and its token68 or auth-params), Basic (RFC 7617) and Digest
// (RFC 7616: MD5, SHA-256 and SHA-512/256, their -sess forms, qop auth and
// auth-int, userhash, username* of RFC 8187). MD5 (crypto::md5) is here
// for Digest's legacy servers alone.
namespace sgcl::inline v1::net::http::detail {
    // The algorithms of Digest (RFC 7616 §3.2), the -sess forms with a flag
    enum class DigestHash : uint8_t { md5, sha256, sha512_256 };

    struct DigestAlgorithm {
        DigestHash hash = DigestHash::md5;
        bool sess = false;
    };

    // "MD5", "SHA-256-sess"... without case (the RFC's tokens are compared
    // so by the implementations); nullopt for another
    SGCL_API optional<DigestAlgorithm> digest_algorithm(std::string_view a) noexcept;

    SGCL_API std::string_view digest_algorithm_name(DigestAlgorithm a) noexcept;

    SGCL_API void append_hex_bytes(std::string& out, const unsigned char* p, size_t n);

    // H(data) of the algorithm in lower-case hex (RFC 7616 §3.4.1, the
    // KD and H of the RFC)
    SGCL_API std::string digest_hex(DigestHash h, std::string_view data);

    // What Digest's response is computed of (RFC 7616 §3.4.1-§3.4.3)
    struct DigestInput {
        DigestAlgorithm algorithm;
        std::string_view user;        // the name as it is (userhash applies to the field, not here)
        std::string_view realm;
        std::string_view password;
        std::string_view method;
        std::string_view uri;         // the request-target as sent
        std::string_view nonce;
        std::string_view cnonce;
        std::string_view nc;          // 8 hex digits
        std::string_view qop;         // "auth", "auth-int", or "" (RFC 2069's form)
        std::string_view body_hash;   // H(entity-body), for auth-int
    };

    // HA1: H(user:realm:password), or for -sess H(that:nonce:cnonce), in
    // hex; a secret_bytes, since HA1 is password-equivalent for its realm
    // (RFC 7616 §5.2, RULES 3.17)
    SGCL_API crypto::secret_bytes digest_ha1(const DigestInput& in);

    // The response: KD(HA1, nonce:nc:cnonce:qop:HA2), HA2 = H(method:uri)
    // or, for auth-int, H(method:uri:H(body)); without qop, H(HA1:nonce:HA2)
    SGCL_API std::string digest_response(const DigestInput& in);

    // One challenge of WWW-Authenticate, or the credentials of
    // Authorization: the scheme, and its token68 or its parameters (names in
    // lower case, values unquoted)
    struct AuthChallenge {
        std::string scheme;
        std::string token68;
        std::vector<std::pair<std::string, std::string>> params;

        SGCL_API const std::string* param(std::string_view name) const noexcept;
    };

    SGCL_INLINE_HOT constexpr bool token68_char(char c) noexcept {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
               c == '~' || c == '+' || c == '/';
    }

    // A quoted-string at s (s[0] == '"'), unescaped (RFC 9110 §5.6.4): its
    // value and the length read; nullopt when it does not end
    SGCL_API optional<std::string> read_quoted(std::string_view s, size_t& used);

    // The challenges of a field value, in their order (RFC 9110 §11.6.1:
    // challenge = auth-scheme [ 1*SP ( token68 / #auth-param ) ], several in
    // one field separated by commas). A challenge read wrong ends the list:
    // what was read before it is given
    SGCL_API std::vector<AuthChallenge> parse_challenges(std::string_view v);

    // A value as a quoted-string: '"' and '\' escaped
    SGCL_API void append_quoted(std::string& out, std::string_view v);

    // RFC 8187's ext-value of UTF-8 text: UTF-8''%XX... of everything but
    // attr-char
    SGCL_API std::string encode_ext_value(std::string_view v);

    // An ext-value read back, of UTF-8 alone (RFC 7616 §3.4.4 allows no
    // other); nullopt for anything else
    SGCL_API optional<std::string> decode_ext_value(std::string_view v);

    // Basic's credentials (RFC 7617): "Basic " and the base64 of
    // user:password, the whole field's value a secret written once at its
    // exact size; the pair gathered in a secret_bytes of the call, zeroed
    // as it returns (DESIGN 769, 1033)
    SGCL_API crypto::secret_text basic_credentials(std::string_view user, std::string_view password) noexcept;

    // Basic's credentials of an Authorization value read back (RFC 7617
    // §2: the first colon parts them): the user, and the password in a
    // crypto::secret_text, the base64 decoded into a buffer zeroed as the
    // call returns
    struct BasicCredentials {
        std::string user;
        crypto::secret_text password;
    };

    // nullopt for another scheme or a token that is not base64 of one
    SGCL_API optional<BasicCredentials> read_basic(std::string_view v);
}

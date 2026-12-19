//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/server.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>

#include <chrono>
#include <cstdint>
#include <utility>

// The authentications of a server (middlewares): Basic (RFC 7617) with a
// function of the program's that verifies a user and a password, and
// Digest (RFC 7616: SHA-256, SHA-512/256, MD5 for legacy clients, their
// -sess forms, qop auth and auth-int) with one that gives a user's
// password. The user let in is the request's authenticated_user().
namespace sgcl::inline v1::net::http {
    namespace detail {

        struct BasicAuthState;   // src/net/http/auth_state.h (the library's alone)

        // What a digest_auth keeps: its options, its key (the nonces' HMAC),
        // and the counts of the nonces in use (replay of a count refused)
        struct DigestAuthState;   // src/net/http/auth_state.h (the library's alone)
    }

    // Basic authentication of a server (RFC 7617), a middleware: a request
    // whose Authorization: Basic the program's verify takes goes on, its
    // user the request's authenticated_user(); any other is 401 with WWW-Authenticate:
    // Basic realm="...", charset="UTF-8". The password goes in clear text:
    // over https alone. verify runs on the worker as the handler would; a
    // slow hash (bcrypt, argon2) is the program's to call there. It reads
    // the password as a view (RULES 4 "Text in"): the server holds the
    // decoded bytes in a crypto::secret_text for the hook's time and zeroes
    // them as it answers (DESIGN 761 Q10); a program that keeps the
    // password past the hook writes crypto::secret_text(p)
    //
    //     srv.use(net::http::basic_auth("admin", [](const string& u, string_view p) { return check(u, p); }));
    //
    // A handle of one word: copies share the settings
    class basic_auth {
    public:
        SGCL_API basic_auth(const string& realm, function<bool(const string& user, string_view password)> verify);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::BasicAuthState> _s;
    };

    // Digest authentication of a server (RFC 7616), a middleware: the
    // password never crosses the network, only a hash of it with a nonce of
    // the server's and one of the client's. A 401 offers one challenge an
    // algorithm (SHA-256 and MD5 by default: MD5 for the clients of before
    // 2015; SHA-512/256 and the -sess forms when asked), qop auth (and
    // auth-int, when asked: the body hashed too, read whole before the
    // handler), a nonce of 5 minutes (stateless: its time and an HMAC of
    // it), stale=true for the right password on an old nonce. The counts
    // of a nonce must grow: a request replayed is refused. The user let in
    // is the request's authenticated_user(). The password function gives a
    // user's password as a crypto::secret_text (a literal, or a clone() of
    // one the program holds), nullopt for a user who is not one; the
    // server reads it for the request's HA1 and drops it with the request
    //
    //     srv.use(net::http::digest_auth("files", [](const string& user) { return password_of(user); }));
    //
    // A handle of one word: copies share the settings and the nonces' key
    class digest_auth {
    public:
        enum class algorithm : uint8_t {
            md5,
            md5_sess,
            sha256,
            sha256_sess,
            sha512_256,
            sha512_256_sess,
        };

        struct options {
            vector<algorithm> algorithms = {algorithm::sha256, algorithm::md5};   // the challenges of a 401, in this order
            bool auth_int = false;                     // qop auth-int offered beside auth: the body read whole first
            duration nonce_lifetime = std::chrono::minutes(5);   // a nonce older is stale: a new one, the same password
        };

        digest_auth(const string& realm, function<optional<crypto::secret_text>(const string& user)> password)
        : digest_auth(realm, std::move(password), options()) {
        }

        // invalid_argument for options without an algorithm
        SGCL_API digest_auth(const string& realm, function<optional<crypto::secret_text>(const string& user)> password, const options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::DigestAuthState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::basic_auth) == 8);
    static_assert(alignof(sgcl::net::http::basic_auth) == 8);
    static_assert(sizeof(sgcl::net::http::digest_auth) == 8);
    static_assert(alignof(sgcl::net::http::digest_auth) == 8);
    static_assert(sizeof(sgcl::net::http::digest_auth::options) == 40);
    static_assert(alignof(sgcl::net::http::digest_auth::options) == 8);
}
#endif
// ABI layout end

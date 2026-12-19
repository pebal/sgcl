//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/chacha20_poly1305.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/time/datetime.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// Sessions of a server (net::http::sessions, a middleware, and
// net::http::session, the session of one request): string values by name
// kept between the requests of one client by a cookie, either sealed in the
// cookie itself (XChaCha20-Poly1305 under the program's key) or on the
// server, in memory, by a random id the cookie carries.
namespace sgcl::inline v1::net::http {
    namespace detail {
        // The session of one request: its values as loaded, what the
        // handler did to them, and where they came from
        struct SessionState;   // src/net/http/session_state.h (the library's alone)

        // A session kept on the server
        struct MemorySession;   // src/net/http/session_state.h (the library's alone)

        // What a sessions middleware keeps: its options, its keys (in plain
        // memory, zeroed when the state goes) or its sessions
        struct SessionsState;   // src/net/http/session_state.h (the library's alone)

        inline constexpr char SessionKey = 0;   // the address the request's session hangs on

        // The session a request carries (its middleware hung it there)
        SGCL_API tracked_ptr<SessionState> session_of(const request& req);

        inline int64_t session_now() noexcept {
            return time::now().unix_seconds();
        }

        // The cookie store's plaintext: a version byte, the start and the
        // last use (8 bytes each, little-endian), then each pair as two
        // lengths (4 bytes) and their bytes
        SGCL_API std::string pack_session(const SessionState& s, int64_t touched);

        // What pack_session made, read back: false for anything else (the
        // tag held, so only a key of ours made it; a version of another
        // build is no session)
        SGCL_API bool unpack_session(std::string_view in, SessionState& s, int64_t& touched);

        // A random id of 128 bits, base64url without padding (22
        // characters): a bearer secret (whoever shows it is the session),
        // so a crypto::secret_text, the random bytes and the text in
        // storage zeroed when it goes (RULES 3.17, DESIGN 973)
        SGCL_API crypto::secret_text session_id();

        // The session of a request loaded from its cookie: the memory
        // store's by its id (expired ones dropped), the cookie store's
        // opened by any of the keys (the cookie's name the associated data)
        // and checked against the times; a new session otherwise
        SGCL_API tracked_ptr<SessionState> load_session(SessionsState& st, const RequestImpl& req);

        // The Set-Cookie of a session: its value and Max-Age (zero: the
        // cookie expired), the options' attributes
        SGCL_API void set_session_cookie(const SessionsState& st, WriterImpl& w, const string& value, optional<int64_t> max_age);

        // The session saved as the head is about to be made: a cookie for a
        // session changed, renewed, new with values, or (an idle timeout)
        // used; an expired cookie for one destroyed that the client had; in
        // memory, the values written back and an old id dropped, only while
        // the store still holds the session loaded (a logout or a renew of
        // another request ended it: the save dropped, DESIGN 1002). A
        // session new and empty sets nothing: no cookie for every visitor
        SGCL_API void save_session(SessionsState& st, SessionState& s, WriterImpl& w);
    }

    // The session of a request, as the sessions middleware loaded it:
    // string values by name. A handle of one word over the request's own
    // state: what the handler sets is saved as the response's head is made
    // (a cookie, or the server's store), so a handler that streams keeps its
    // session too. One request's session is its handler's: not to be
    // changed by two tasks at once
    class session {
    public:
        // The session of the request; invalid_argument when no sessions
        // middleware ran for it
        SGCL_API explicit session(const request& req);

        // The value of the key, "" when there is none
        SGCL_API string get(string_view key) const noexcept;

        SGCL_API bool contains(string_view key) const noexcept;

        SGCL_API void set(const string& key, const string& value);

        SGCL_API void erase(string_view key);

        // Every value gone; the session goes on (destroy() ends it)
        SGCL_API void clear() noexcept;

        // The server store's id, empty for the cookie store and for a
        // session not yet saved: a bearer secret (whoever shows it is the
        // session), so a copy in a crypto::secret_text, read where it is
        // used through as_string_view() and cleared by its holder. The
        // session's own copy is zeroed when the session ends (destroy()),
        // when it is renewed (renew()) and when its request has ended: a
        // hijacked one's (a WebSocket's accept) once its handler's task has
        // ended, a recorder's also when its handler throws; the server's
        // store keeps no id, only an HMAC of it (DESIGN 973)
        SGCL_API crypto::secret_text id() const noexcept;

        // Whether the request came without a session (or with one past its
        // time)
        SGCL_API bool is_new() const noexcept;

        // A new identity for the same values, after a login, so that an id
        // an attacker planted before it is worth nothing (session fixation):
        // a new id in the server's store, the old one dropped; a cookie
        // sealed anew
        SGCL_API void renew() noexcept;

        // The session ended: its values gone, its cookie expired, a server
        // store's entry dropped
        SGCL_API void destroy() noexcept;

    private:
        tracked_ptr<detail::SessionState> _s;
    };

    // The sessions of a server's requests (a middleware, server::use): each
    // request's session loaded from its cookie before the handler, saved as
    // the head is made. Values in the cookie itself, sealed under the
    // program's key (in_cookie), or on the server in memory by a random id
    // (in_memory). Secure defaults: the cookie __Host-session, Secure,
    // HttpOnly, SameSite=Lax, Path=/, 24 hours from the session's start.
    // A handle of one word: copies share the store
    class sessions {
    public:
        struct options {
            string cookie = "__Host-session";          // the cookie's name; a __Host- name needs secure, path "/" and no domain
            duration max_age = std::chrono::hours(24);   // from the session's start; the cookie's Max-Age; zero: a cookie of the browser's session
            duration idle_timeout = duration::zero();  // from its last request; zero: none
            string path = "/";
            string domain;                             // "" for the host alone
            bool secure = true;                        // Secure: over https alone (browsers allow it on localhost)
            bool http_only = true;                     // HttpOnly: no script reads it
            string same_site = "Lax";                  // Lax, Strict, None (None needs secure) or "" for none
            size_t max_sessions = 100000;              // the memory store's sessions at most (at least 1): past it the least recently used ends
        };

        // Values sealed in the cookie (XChaCha20-Poly1305, a random nonce,
        // the cookie's name as associated data, the start and the last use
        // inside) under a key of 32 bytes. A sealed session past about 4 KB
        // is not set (the values are a cookie's: a few small strings), and
        // an error goes to slog. invalid_argument for a key of another
        // length, or options a browser would refuse
        SGCL_API static sessions in_cookie(const crypto::secret_bytes& key);

        SGCL_API static sessions in_cookie(const crypto::secret_bytes& key, const options& o);

        // The same, cookies sealed under the previous key opened too: a key
        // rotated without ending every session at once
        SGCL_API static sessions in_cookie(const crypto::secret_bytes& key, const crypto::secret_bytes& previous, const options& o);

        // Values on the server, in memory, by an id of 128 random bits in
        // the cookie. At most options::max_sessions: a new session past it
        // ends the least recently used one (a flood of new sessions forces
        // logins again rather than refusing them). Sessions past their time
        // are dropped as they are met, and as each save looks at the least
        // recently used end of the store (idle ones first: with an
        // idle_timeout that end is the order of their deadlines). They end
        // with the process
        static sessions in_memory() {
            return sessions(options());
        }

        static sessions in_memory(const options& o) {
            return sessions(o);
        }

        // How many sessions the server's store holds (0 for the cookie store)
        SGCL_API size_t size() const;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API explicit sessions(const options& o);

        SGCL_API static crypto::xchacha20_poly1305 _key(const crypto::secret_bytes& k);

        SGCL_API detail::Step _wrap(detail::Step next) const;

        tracked_ptr<detail::SessionsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::session) == 8);
    static_assert(alignof(sgcl::net::http::session) == 8);
    static_assert(sizeof(sgcl::net::http::sessions) == 8);
    static_assert(alignof(sgcl::net::http::sessions) == 8);
    static_assert(sizeof(sgcl::net::http::sessions::options) == 64);
    static_assert(alignof(sgcl::net::http::sessions::options) == 8);
}
#endif
// ABI layout end

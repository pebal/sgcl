//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>

// The server of POP3 (RFC 1939, RFC 2449, RFC 2595, RFC 5034): the
// INBOX of each user of an imap::backend, as POP3 sees a maildrop
namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        struct Pop3ServerSettings;   // src/net/pop3/detail/session.h (the library's alone)
        struct Pop3ServerImpl;       // src/net/pop3/server_state.h (the library's alone)
        struct ServerAccess;         // src/net/pop3/server_state.h: the state of a server, for the library and its tests
    }

    // A POP3 server (RFC 1939 with RFC 2449's CAPA, RESP-CODES and
    // PIPELINING, STLS of RFC 2595, AUTH PLAIN of RFC 5034, APOP): the
    // INBOX of each user of an imap::backend, the store an imap::server
    // serves too. Copies share the connections (one word of state); the
    // fields beside it are each copy's own, read when serve() is called,
    // so the server is no one-word handle.
    //
    //     net::imap::memory_backend mail;
    //     mail.add_user("alice", "secret");
    //     net::pop3::server srv;
    //     srv.backend = mail;
    //     srv.serve(":110");
    //
    // A session sees the INBOX as it was at its login; DELE marks, QUIT
    // removes what was marked; a connection that ends without QUIT removes
    // nothing. One session per user at a time ([IN-USE]).
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server() noexcept;

        server(const server&) = default;
        server& operator=(const server&) = default;

        // Listens on the address (":110") and serves until shutdown() or
        // close(): then net::errc::server_closed. STLS is offered when tls
        // is set
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const {
            return _co_serve_address(_impl, _settings(), address);
        }

        // Listens over TLS from the first byte (port 995, RFC 8314)
        async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const {
            return _co_serve_tls(_impl, _settings(), address, c);
        }

        // The connections of a listener the program made (a TLS listener's
        // are taken as TLS from the start)
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // Gracefully: the listeners closed, the sessions waiting for a
        // command closed, the others after the command they are in; returns
        // when all have ended
        async::task<> async_shutdown() const noexcept {
            return _co_shutdown(_impl);
        }

        // At once: every listener and connection closed
        SGCL_API void close() const;

        // The number of connections being served
        SGCL_API size_t connections() const noexcept;

        imap::backend backend;                                         // the users' INBOX; a memory_backend of the server's own by default
        function<bool(const string&, string_view)> check_password;     // USER/PASS and AUTH PLAIN: the user and the password as sent, a view read for the call (the server zeroes the bytes after it; a program keeping it writes crypto::secret_text(password)); empty: the backend's authenticate
        function<optional<string>(const string&)> apop_secret;         // a user's shared secret for APOP; APOP offered when set
        // The stored keys of AUTH SCRAM-SHA-256 and SCRAM-SHA-1 (RFC 5802,
        // RFC 7677; their -PLUS over TLS, bound to the channel): the user's
        // credentials of the hash asked for, nullopt for a user without
        // them; SCRAM offered when set
        function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;
        optional<net::tls::config> tls;                                // STLS offered; credentials refused before it
        bool allow_insecure_auth = false;                              // credentials before STLS all the same
        duration idle_timeout = 10 * minute;                           // a silent connection closed (RFC 1939 §3: at least 10 minutes)
        size_t max_connections = 1000;                                 // past it -ERR [SYS/TEMP] and the end; zero: none
        int max_auth_failures = 3;                                     // failed logins before the connection is closed; zero: none
        string greeting = string("POP3 server ready");                 // the greeting's text
        string hostname;                                               // APOP's timestamp's host; empty: this host's name
        function<void(const string&)> on_error;                        // a backend's failure, an accept's; a line on stderr by default
        size_t max_connections_per_address = 100;                      // the connections of one peer address at once, past it -ERR [SYS/TEMP] and the end; zero: none

    private:
        SGCL_API tracked_ptr<detail::Pop3ServerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, net::listener l) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_tls(tracked_ptr<detail::Pop3ServerImpl> impl, tracked_ptr<detail::Pop3ServerSettings> cfg, string address,
                                                                    net::tls::config c) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::Pop3ServerImpl> impl) noexcept;

        tracked_ptr<detail::Pop3ServerImpl> _impl;

        friend struct detail::ServerAccess;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::pop3::server) == 776);
    static_assert(alignof(sgcl::net::pop3::server) == 8);
}
#endif
// ABI layout end

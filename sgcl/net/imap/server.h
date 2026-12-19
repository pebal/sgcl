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
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/connection.h>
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
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstddef>

namespace sgcl::inline v1::net::imap {
    namespace detail {
        struct ServerSettings;   // src/net/imap/detail/server_state.h (the library's alone)
        struct ServerImpl;       // src/net/imap/detail/server_state_state.h
        struct ServerAccess;     // src/net/imap/detail/server_state_state.h: the state of a server, for the library and its tests
    }

    // An IMAP server (RFC 9051, IMAP4rev2 with IMAP4rev1's clients): the
    // protocol and its extensions over a backend that keeps the mail.
    // Copies share the connections and the open mailboxes (one word of
    // state); the fields beside it are each copy's own, read when serve()
    // is called, so the server is no one-word handle.
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server();

        server(const server&) = default;
        server& operator=(const server&) = default;

        // Listens on the address (":143") and serves until shutdown() or
        // close(): then net::errc::server_closed. STARTTLS is offered when
        // tls is set. serve() blocks the thread, the connections served on
        // the scheduler; in a task `co_await s.async_serve(":143")`
        SGCL_API async::task<expected<void, io::error>> async_serve(const string& address) const;

        // Listens over TLS from the first byte (port 993, RFC 8314) with
        // the config, and serves
        SGCL_API async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const;

        // The connections of a listener the program made (a TLS listener's
        // are taken as TLS from the start)
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // Gracefully: the listeners closed, each session told BYE after its
        // current command (an idle one at once); returns when all have ended
        SGCL_API async::task<> async_shutdown() const noexcept;

        // At once: every listener and connection closed
        SGCL_API void close() const;

        // The number of connections being served
        SGCL_API size_t connections() const noexcept;

        imap::backend backend;                                      // where the mail is; a memory_backend of the server's own by default
        // The credentials of LOGIN and AUTHENTICATE PLAIN and LOGIN: the
        // user and the password as the client sent it, a view the hook
        // reads and does not keep (the server holds the bytes for the
        // call and zeroes them after it; a program that keeps the password
        // writes crypto::secret_text(password)); empty: the backend's
        // authenticate (a memory_backend's add_user), else every login
        // refused
        function<bool(const string&, string_view)> check_password;
        // The bearer token of AUTHENTICATE XOAUTH2 and OAUTHBEARER (RFC
        // 7628): the user and the token, a view as above; empty: neither
        // offered
        function<bool(const string&, string_view)> check_token;
        // The stored keys of AUTHENTICATE SCRAM-SHA-256 and SCRAM-SHA-1
        // (RFC 5802, RFC 7677; their -PLUS over TLS, bound to the channel):
        // the user's credentials of the hash asked for, nullopt for a user
        // without them; empty: SCRAM not offered
        function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;
        // STARTTLS offered with this config; while it is set, LOGIN and
        // AUTHENTICATE are refused before TLS (LOGINDISABLED)
        optional<net::tls::config> tls;
        duration idle_timeout = std::chrono::minutes(30);           // an authenticated connection silent this long is closed (RFC 9051 §5.4: at least 30 minutes)
        duration login_timeout = std::chrono::seconds(60);          // the same before authentication
        duration poll_interval = std::chrono::seconds(10);          // an idling session asks the backend for changes from outside this often; zero: never
        size_t max_literal_bytes = size_t(64) << 20;                // the largest literal once logged in, a message appended (APPENDLIMIT); before the login at most max_command_bytes too
        size_t max_command_bytes = size_t(64) << 10;                // the longest command line; a whole command, its lines and literals together, is at most this past its literal limit
        size_t max_connections = 1000;                              // past it a connection is told BYE; zero: none
        int max_auth_failures = 3;                                  // failed logins before the connection is closed; zero: none
        bool compress = true;                                       // COMPRESS=DEFLATE (RFC 4978) offered
        vector<pair<string, string>> id = {{string("name"), string("sgcl")}};   // the server's answer to ID (RFC 2971)
        string greeting = string("IMAP4rev2 server ready");         // the text of the greeting
        function<void(const string&)> on_error;                     // a backend's failure or exception, a session ended by an exception, an accept's failure; a line on stderr by default
        size_t max_connections_per_address = 100;                   // the connections of one peer address at once, past it told BYE; zero: none

    private:
        SGCL_API tracked_ptr<detail::ServerSettings> _settings() const;

        SGCL_API static void _watch(const tracked_ptr<detail::ServerImpl>& impl, const tracked_ptr<detail::ServerSettings>& cfg);

        tracked_ptr<detail::ServerImpl> _impl;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, net::listener l) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_tls(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address,
                                                                    net::tls::config c) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::ServerImpl> impl, tracked_ptr<detail::ServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::ServerImpl> impl) noexcept;

        friend struct detail::ServerAccess;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::imap::server) == 816);
    static_assert(alignof(sgcl::net::imap::server) == 8);
}
#endif
// ABI layout end

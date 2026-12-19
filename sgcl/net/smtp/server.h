//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/net/smtp/sender_checks.h>
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

// The server of SMTP: a handler per message, as http::server has one per
// request; no relaying and no queue — what is done with a message is the
// handler's
namespace sgcl::inline v1::net::smtp {
    class message;
    class server;

    namespace detail {
        struct MessageState;   // src/net/smtp/server_state.h (the library's alone)

        struct MessageAccess;

        struct ServerHandler {
            function<smtp::reply(smtp::message)> plain;
            function<async::task<smtp::reply>(smtp::message)> awaited;
        };

        struct SmtpServerImpl;   // src/net/smtp/server_state.h (the library's alone)
        struct SmtpServerSettings;   // src/net/smtp/server_state.h (the library's alone)
        struct ServerAccess;         // src/net/smtp/server_state.h: the state of a server, for the library and its tests
    }

    // A message a server received, as its handler gets it: the envelope
    // and the bytes of the message (its dots taken off, line breaks CRLF),
    // read whole before the handler runs, at most server::max_message_bytes.
    // A reader of those bytes, and the message parsed in one call. A handle:
    // a copy is the same message and reads on from where it is.
    class message : public io::mixin::reader<message> {
    public:
        using families = sgcl::families<io::family::reader>;

        // No message: operator bool is false; every other operation throws
        // std::logic_error at the call, an async form before a task is made
        // (DESIGN 782)
        message() noexcept = default;

        SGCL_API const smtp::envelope& envelope() const;

        // The next bytes of the message; 0 at its end
        SGCL_API expected<size_t, io::error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;

        // The size in bytes
        SGCL_API size_t size() const;

        // The whole message, wherever the reading is
        SGCL_API vector<byte> bytes() const;

        // What the server's checks found (server::sender_checks set):
        // SPF, DKIM and DMARC of the message; nullopt without checks
        SGCL_API const optional<smtp::sender_verdict>& sender_verdict() const;

        // The message parsed (encoding::email::parse)
        SGCL_API expected<encoding::email, encoding::error> email() const;

        SGCL_API expected<encoding::email, encoding::error> email(const encoding::email::limits& l) const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same message (state identity): a copy equals its original,
        // two empty messages are equal
        friend bool operator==(const message& a, const message& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::MessageAccess;
        friend struct sgcl::detail::HandleWord;

        explicit message(tracked_ptr<detail::MessageState> s) noexcept
        : _s(std::move(s)) {
        }

        // The atomic protocol (core/detail/handle_word.h): the word made a
        // handle again, and the word itself
        SGCL_INLINE_HOT message(sgcl::detail::FromWord, const tracked_ptr<detail::MessageState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MessageState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MessageState>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or the logic_error of an empty handle
        SGCL_API detail::MessageState& _get() const;

        SGCL_API static async::task<expected<size_t, io::error>> _co_read(smtp::message m, slice<byte> buffer) noexcept;

        tracked_ptr<detail::MessageState> _s;
    };

    namespace detail {
        struct MessageAccess {
            SGCL_API static smtp::message make(const smtp::envelope& env, string data, optional<smtp::sender_verdict> auth = nullopt);
        };
    }

    // An SMTP server with a handler per message (in the manner of
    // http::server). Copies share the handler and the connections (one
    // word of state); the fields beside it are each copy's own, read when
    // serve() is called, so the server is no one-word handle.
    //
    //     net::smtp::server srv;
    //     srv.handle([](net::smtp::message m) { save(m.envelope(), m.email()); });
    //     srv.serve(":2525");
    //
    // The handler takes the message and returns void (accepted, 250),
    // smtp::reply (a code of 400 or more refuses it, a code of 0 accepts),
    // or async::task<> or async::task<smtp::reply> for one that waits. The
    // session offers PIPELINING, SIZE, 8BITMIME, SMTPUTF8, CHUNKING,
    // BINARYMIME, DSN and ENHANCEDSTATUSCODES; STARTTLS with starttls
    // set; AUTH PLAIN and LOGIN with auth set, over TLS only unless
    // allow_insecure_auth says otherwise. on_sender and on_recipient
    // decide MAIL and RCPT (a reply of 0 takes the address).
    class server
    : public net::mixin::server<server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server() noexcept;

        server(const server&) = default;
        server& operator=(const server&) = default;

        template<class Handler>
        server& handle(Handler h) {
            detail::ServerHandler out;
            using R = std::invoke_result_t<Handler&, message>;
            if constexpr (std::is_void_v<R>) {
                out.plain = function<reply(message)>([h = std::move(h)](message m) mutable {
                    h(m);
                    return reply();
                });
            } else if constexpr (std::is_same_v<R, reply>) {
                out.plain = function<reply(message)>(std::move(h));
            } else if constexpr (std::is_same_v<R, async::task<>>) {
                out.awaited = function<async::task<reply>(message)>([h = std::move(h)](message m) mutable { return _awaited_void(h(m)); });
            } else {
                static_assert(std::is_same_v<R, async::task<reply>>, "a handler returns void, smtp::reply, async::task<> or async::task<smtp::reply>");
                out.awaited = function<async::task<reply>(message)>(std::move(h));
            }
            _set_handler(std::move(out));
            return *this;
        }

        // Listens on the address (":2525") and serves until shutdown() or
        // close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const noexcept {
            return _co_serve_address(_impl, _settings(), address);
        }

        // Listens over TLS from the first byte (port 465, RFC 8314)
        async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const noexcept {
            return _co_serve_tls(_impl, _settings(), address, c);
        }

        // The connections of a listener the program made (a TLS one serves
        // as implicit TLS)
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // Gracefully: the listeners closed, the sessions waiting for a
        // command closed, the others after the command they are in (421);
        // returns when all of them have
        async::task<> async_shutdown() const noexcept {
            return _co_shutdown(_impl);
        }

        // At once: every listener and connection closed
        SGCL_API void close() const;

        string hostname;                                         // the greeting's and EHLO's name; empty: this host's name
        optional<net::tls::config> starttls;                     // STARTTLS offered, with this config
        function<bool(const string&, string_view)> auth;         // a user and a password checked, the password as sent, a view read for the call (the server zeroes its bytes after it; a program keeping it writes crypto::secret_text(password)); AUTH PLAIN and LOGIN offered when set
        // The stored keys of AUTH SCRAM-SHA-256 and SCRAM-SHA-1 (RFC 5802,
        // RFC 7677; their -PLUS over TLS, bound to the channel): the user's
        // credentials of the hash asked for, nullopt for a user without
        // them; SCRAM offered when set
        function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;
        bool allow_insecure_auth = false;                        // AUTH offered without TLS too
        function<reply(const envelope&)> on_sender;              // MAIL decided: a code of 0 takes it
        function<reply(const envelope&, const string&)> on_recipient;   // RCPT decided: a code of 0 takes it
        optional<smtp::sender_checks> sender_checks;         // SPF, DKIM and DMARC checked after DATA, the results to the handler
        uint64_t max_message_bytes = uint64_t(32) << 20;         // SIZE announced; a message past it 552
        size_t max_recipients = 100;                             // RCPT past it 452
        size_t max_line_bytes = 2048;                            // a command past it 500
        size_t max_errors = 10;                                  // refused commands before 421 and the end
        size_t max_junk_commands = 100;                          // NOOP, RSET, VRFY, HELP, EHLO between messages before 421
        duration timeout = 5 * minute;                           // the wait for each command and each piece of data
        function<void(const string&)> on_error;                  // a handler's or a hook's exception, an accept's failure; a line on stderr by default
        size_t max_connections = 1000;                           // past it 421 4.3.2 and the end; zero: none
        size_t max_connections_per_address = 100;                // the connections of one peer address at once, past it 421 4.3.2 and the end; zero: none

    private:
        SGCL_API void _set_handler(detail::ServerHandler out);

        SGCL_API static async::task<reply> _awaited_void(async::task<> t) noexcept;

        SGCL_API tracked_ptr<detail::SmtpServerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg, net::listener l,
                                                                bool implicit_tls) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg,
                                                                        string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_tls(tracked_ptr<detail::SmtpServerImpl> impl, tracked_ptr<detail::SmtpServerSettings> cfg, string address,
                                                                    net::tls::config c) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::SmtpServerImpl> impl) noexcept;

        tracked_ptr<detail::SmtpServerImpl> _impl;

        friend struct detail::ServerAccess;
    };
}

// An empty message: the forms of mixin::reader throw at the call, as its own
// operations do (DESIGN 782)
namespace sgcl::inline v1::io::detail {
    template<>
    struct EmptyHandle<net::smtp::message> {
        static constexpr const char* name = "net::smtp::message";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::smtp::message) == 8);
    static_assert(alignof(sgcl::net::smtp::message) == 8);
    static_assert(sizeof(sgcl::net::smtp::server) == 912);
    static_assert(alignof(sgcl::net::smtp::server) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the settings, the connection
// node and the session state machine of sgcl/net/pop3/server.h, which the
// programs see declared only (RULES 5 "The compiled library", DESIGN 1006;
// as imap's src/net/imap/detail/session.h)
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/net/pop3/server.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/imap/backend.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <src/core/detail/counted_memory.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::pop3 {
    namespace detail {
        struct Pop3ServerSettings {
            // The server's backend, given here: a default one would make a
            // store of its own only to be replaced
            explicit Pop3ServerSettings(const imap::backend& b) noexcept
            : backend(b) {
            }

            imap::backend backend;
            function<bool(const string&, string_view)> check_password;
            function<optional<string>(const string&)> apop_secret;
            function<optional<sasl::scram_credentials>(const string&, sasl::scram_hash)> scram_credentials;
            optional<net::tls::config> tls;
            bool allow_insecure_auth = false;
            duration idle_timeout = 10 * minute;
            size_t max_connections = 0;
            size_t max_connections_per_address = 0;   // zero: none
            int max_auth_failures = 3;
            string greeting;
            string hostname;
            function<void(const string&)> on_error;

            SGCL_API void report(const string& what) const;
        };

        struct Pop3ServerConn {
            enum : int { active = 0, idle = 1, closed = 2 };
            net::connection c;
            std::atomic<int> state = {active};
            tracked_ptr<Pop3ServerConn> prev;
            tracked_ptr<Pop3ServerConn> next;

            explicit Pop3ServerConn(net::connection conn) noexcept
            : c(std::move(conn)) {
            }
        };

        struct Pop3ServerImpl;   // src/net/pop3/server_state.h (the library's alone)

        // One session's state machine (RFC 1939 §3–§6): commands in, replies
        // out, the backend asked on the way; the task around it reads,
        // writes, upgrades to TLS and closes
        struct Pop3Session {
            enum class State : uint8_t { authorization, transaction, done };
            enum class Step : uint8_t { more, starttls, close };

            struct Message {
                uint32_t uid = 0;
                uint64_t size = 0;
                bool deleted = false;
            };

            tracked_ptr<Pop3ServerSettings> cfg;
            tracked_ptr<Pop3ServerImpl> server;
            State state = State::authorization;
            bool tls = false;
            bool sasl_plain = false;     // AUTH PLAIN waits for its response line
            bool wipe_line = false;      // the line just taken held a password (PASS, AUTH, AUTH PLAIN's answer; refused too): the driver zeroes it
            optional<sasl::scram_server> scram;   // a SCRAM exchange in progress
            bool scram_plus = false;
            int scram_round = 0;
            vector<byte> cb_exporter;    // the channel's binding data once TLS is up
            vector<byte> cb_end_point;
            bool locked = false;
            int failures = 0;
            // plain: a name of the session (a USER argument, a line of at most 512 bytes) (DESIGN 886)
            std::string pending_user;    // USER's name, for PASS
            // plain: a name of the session (the user logged in) (DESIGN 886)
            std::string user;            // the user logged in
            // plain: a name of the session (APOP's greeting timestamp, made by the server) (DESIGN 886)
            std::string timestamp;       // APOP's "<...>" of the greeting
            uint32_t uid_validity = 1;
            // The maildrop's listing for the session, a size and a UID a
            // message (24 bytes each, as many as the backend's INBOX holds):
            // counted (DESIGN 1413), given back by release() at QUIT and at
            // every end of the session (a client gone without QUIT, an
            // error, the server's shutdown), never left to the sweep
            // (Pop3DroppedPlain.SessionsLetGoOfWithoutQuitLeaveNoPlainMemory)
            sgcl::detail::CountedVector<Message> messages;
            std::string out;   // plain: one reply being made (a listing, a body in parts of BodyPart), cleared after its write, the room past BufferKeep (64 KB) given back (DESIGN 561, 886), all of it at the session's end (DESIGN 1413; Pop3DroppedPlain.SessionsLetGoOfWithAListingUnreadLeaveNoPlainMemory, DESIGN 1423)
            // A RETR's or TOP's body being written: the backend's text (a
            // string of its own: nothing copied), the part written so far
            // and whether the next byte starts a line. Written in parts of
            // BodyPart bytes, each sent before the next is made: the reply
            // is never whole in out, whatever the message's size
            static constexpr size_t BodyPart = size_t(64) << 10;
            string body;
            size_t body_end = 0;
            size_t body_at = 0;
            bool body_line_start = true;
            bool body_open = false;

            // The next part of the body into out; the body let go once written
            SGCL_API void put_body();

            SGCL_API Pop3Session(tracked_ptr<Pop3ServerSettings> c, tracked_ptr<Pop3ServerImpl> s, bool implicit_tls);

            // The maildrop let go at the session's end (never left to the
            // collector: the next login must not wait for a sweep), its
            // listing given back with it (DESIGN 1413)
            SGCL_API void release();

            bool clear_text_refused() const noexcept {
                return cfg->tls && !tls && !cfg->allow_insecure_auth;
            }

            SGCL_API void ok(std::string_view text);

            SGCL_API void err(std::string_view text);

            SGCL_API void greet();

            SGCL_API void capabilities();

            // The SCRAM mechanisms offered: none without credentials, -PLUS over TLS
            SGCL_API std::string scram_list() const;

            // A line of a SCRAM exchange (RFC 5802 over RFC 5034): the
            // client-first, the client-final, the empty answer to the server-final
            SGCL_API Step scram_line(std::string_view line);

            // The password as the client sent it, a view of bytes the
            // session holds and zeroes once the hook or the backend answered
            SGCL_API bool password_ok(const std::string& u, std::string_view p);

            // The maildrop taken: locked, the INBOX read
            SGCL_API Step login(const std::string& u);

            SGCL_API Step failed_login();

            // A message number of the session: 1..n, not marked deleted
            SGCL_API Message* number(std::string_view arg);

            std::string uid_of(const Message& m) const {
                return std::to_string(uid_validity) + "." + std::to_string(m.uid);
            }

            SGCL_API Step sasl_response(std::string_view line);

            SGCL_API Step command(std::string_view line);
        };

        // The channel's binding data, for SCRAM's -PLUS, once TLS is up
        SGCL_API void bind_channel(Pop3Session& session, const net::connection& c);

        SGCL_API async::task<> pop3_serve_connection(tracked_ptr<Pop3ServerImpl> s, tracked_ptr<Pop3ServerSettings> cfg, net::connection c, bool implicit_tls) noexcept;
    }

}

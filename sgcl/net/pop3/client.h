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
#include <sgcl/io/error.h>
#include <sgcl/net/pop3/error.h>
#include <sgcl/net/pop3/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The client of POP3 (RFC 1939) with CAPA and PIPELINING (RFC 2449), STLS
// (RFC 2595), AUTH PLAIN (RFC 5034), APOP, TOP and UIDL
namespace sgcl::inline v1::net::pop3 {
    class client;

    namespace detail {
        inline constexpr size_t MaxReplyLine = 8192;
        inline constexpr size_t MaxMessage = size_t(1) << 30;

        struct Pop3ClientState;   // src/net/pop3/client_state.h (the library's alone)

        struct Pop3Reply {
            bool ok = false;
            bool challenge = false;   // "+ " of a SASL challenge, not "+OK"
            std::string text;      // after "+OK " or "-ERR "
        };

        SGCL_API time_point pop3_deadline(const Pop3ClientState& s) noexcept;

        SGCL_API io::error pop3_broken(const Pop3ClientState& s) noexcept;

        // One status line: +OK or -ERR (or "+ " of a SASL challenge, taken as +OK)
        SGCL_API async::task<expected<Pop3Reply, io::error>> pop3_reply(tracked_ptr<Pop3ClientState> s, const char* op) noexcept;

        // The body of a multi-line response
        SGCL_API async::task<expected<std::string, io::error>> pop3_body(tracked_ptr<Pop3ClientState> s, const char* op) noexcept;

        SGCL_API async::task<expected<void, io::error>> pop3_send(tracked_ptr<Pop3ClientState> s, std::string text) noexcept;

        inline io::error pop3_refused(errc fallback, const char* op, const std::string& text) noexcept {
            return pop3_error(code_of_reply(text, fallback), string::concat("pop3 ", op), string(text));
        }

        // A command and its status line; a -ERR is the error
        SGCL_API async::task<expected<std::string, io::error>> pop3_command(tracked_ptr<Pop3ClientState> s, std::string line, const char* op, errc refusal = errc::err) noexcept;

        // A command whose +OK a multi-line body follows
        SGCL_API async::task<expected<std::string, io::error>> pop3_multi(tracked_ptr<Pop3ClientState> s, std::string line, const char* op, errc refusal = errc::err) noexcept;

        SGCL_API bool pop3_has(const Pop3ClientState& s, std::string_view cap) noexcept;

        // Whether CAPA's SASL line names the mechanism
        SGCL_API bool pop3_sasl_has(const Pop3ClientState& s, std::string_view mech) noexcept;

        inline bool pop3_sasl_plain(const Pop3ClientState& s) noexcept {
            return pop3_sasl_has(s, "PLAIN");
        }

        SGCL_API async::task<expected<void, io::error>> pop3_capa(tracked_ptr<Pop3ClientState> s) noexcept;

        // The words of a line: "1 4096", "1 uid"
        SGCL_API bool pop3_two(std::string_view v, uint64_t& n, std::string_view& rest) noexcept;

        SGCL_API bool pop3_number(std::string_view v, uint64_t& n) noexcept;

        struct Pop3Login {
            string user;
            crypto::secret_text password;   // the options' or the URL's, moved in; zeroed when the login ends (the frame of pop3_login)
            mechanism how = mechanism::automatic;
        };

        SGCL_API async::task<expected<void, io::error>> pop3_login(tracked_ptr<Pop3ClientState> s, Pop3Login l) noexcept;

        struct ClientAccess;
    }

    // A session with a POP3 server: the greeting, STLS, the login, then
    // the maildrop's messages listed, read and marked for deletion, QUIT
    // to remove them. A handle of one word, as a connection is: a copy is
    // the same session. One command at a time; a batch of retrieve is
    // pipelined when the server says PIPELINING.
    //
    //     auto c = net::pop3::client::connect("pop3s://alice:secret@mail.example.com");
    //     for (auto& m : *c->list()) {
    //         string text = *c->retrieve(m.number);
    //         c->remove(m.number);
    //     }
    //     c->quit();
    class client {
    public:
        // How a client talks to its server. The credentials come from here
        // or from the URL's user and password
        struct options {
            string user;                                     // the login; from the URL's user name when it has one
            crypto::secret_text password;                    // from the URL's password; read for the login, zeroed when it ends
            pop3::mechanism mechanism = pop3::mechanism::automatic;
            pop3::security security = pop3::security::automatic;
            net::tls::config tls;                            // pop3s:// and STLS; the server's name the address's host when none is set
            duration timeout = std::chrono::seconds(30);     // the connect and the login together; then each reply's wait; zero: none
            async::stop_token stop;                          // the connect cancelled
        };

        client() noexcept = default;   // no session: every operation but operator bool and == throws std::logic_error

        // A session with the server of the address: "host[:port]" (110;
        // 995 with security::tls) or a pop3:// or pop3s:// URL with the
        // user and the password; logged in when there are credentials
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& address) {
            return async_connect(address, options()).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string address) noexcept {
            return _co_connect(std::move(address), net::connection(), options());
        }

        static expected<client, io::error> connect(const string& address, const options& o) {
            return async_connect(address, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string address, options o) noexcept {
            return _co_connect(std::move(address), net::connection(), std::move(o));
        }

        // The same over a connection there is (a test's pipe in memory, a
        // tunnel); TLS as the options say
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(net::connection transport, options o) {
            return _co_connect(string(), io::detail::checked(transport), std::move(o));   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        }

        // The greeting's text ("POP3 server ready <1896.697170952@host>")
        SGCL_API string greeting() const;

        // CAPA's lines ("TOP", "UIDL", "SASL PLAIN", "PIPELINING"); empty
        // for a server of RFC 1939 alone
        SGCL_API vector<string> capabilities() const;

        // Whether CAPA named the capability (its first word)
        SGCL_API bool has(string_view capability) const;

        // Whether the session runs over TLS (pop3s://, or after STLS)
        SGCL_API bool is_tls() const;

        // STAT: the messages not marked deleted, and their size
        // `status()` on this thread, `co_await async_status()` in a task
        expected<mailbox_status, io::error> status() const {
            return async_status().wait();
        }

        async::task<expected<mailbox_status, io::error>> async_status() const {
            return _co_status(_held());
        }

        // LIST joined with UIDL (when the server has it): every message
        // not marked deleted, or the one of the number
        // `list(...)` on this thread, `co_await async_list(...)` in a task
        expected<vector<message_info>, io::error> list() const {
            return async_list().wait();
        }

        async::task<expected<vector<message_info>, io::error>> async_list() const {
            return _co_list(_held());
        }

        expected<message_info, io::error> list(uint32_t number) const {
            return async_list(number).wait();
        }

        async::task<expected<message_info, io::error>> async_list(uint32_t number) const {
            return _co_list_one(_held(), number);
        }

        // RETR: the message of the number, its dots undone, CRLF line
        // breaks; several, pipelined when the server says PIPELINING
        // `retrieve(...)` on this thread, `co_await async_retrieve(...)` in a task
        expected<string, io::error> retrieve(uint32_t number) const {
            return async_retrieve(number).wait();
        }

        async::task<expected<string, io::error>> async_retrieve(uint32_t number) const {
            return _co_retrieve(_held(), number);
        }

        expected<vector<string>, io::error> retrieve(const vector<uint32_t>& numbers) const {
            return async_retrieve(numbers).wait();
        }

        async::task<expected<vector<string>, io::error>> async_retrieve(vector<uint32_t> numbers) const {
            return _co_retrieve_all(_held(), std::move(numbers));
        }

        // TOP: the head of the message and its first lines
        // `top(...)` on this thread, `co_await async_top(...)` in a task
        expected<string, io::error> top(uint32_t number, size_t lines = 0) const {
            return async_top(number, lines).wait();
        }

        async::task<expected<string, io::error>> async_top(uint32_t number, size_t lines = 0) const {
            return _co_top(_held(), number, lines);
        }

        // DELE: the message marked, removed at quit()
        // `remove(...)` on this thread, `co_await async_remove(...)` in a task
        expected<void, io::error> remove(uint32_t number) const {
            return async_remove(number).wait();
        }

        async::task<expected<void, io::error>> async_remove(uint32_t number) const {
            return _co_simple(_held(), "DELE " + std::to_string(number), "DELE", errc::no_such_message);
        }

        // RSET: the marks taken off
        expected<void, io::error> reset() const {
            return async_reset().wait();
        }

        async::task<expected<void, io::error>> async_reset() const {
            return _co_simple(_held(), "RSET", "RSET", errc::err);
        }

        // NOOP: the session kept alive
        expected<void, io::error> noop() const {
            return async_noop().wait();
        }

        async::task<expected<void, io::error>> async_noop() const {
            return _co_simple(_held(), "NOOP", "NOOP", errc::err);
        }

        // QUIT: the marked messages removed, then the connection closed
        expected<void, io::error> quit() const {
            return async_quit().wait();
        }

        async::task<expected<void, io::error>> async_quit() const {
            return _co_quit(_held());
        }

        // The connection closed without QUIT: nothing removed
        SGCL_API expected<void, io::error> close() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ClientAccess;
        friend struct sgcl::detail::HandleWord;

        explicit client(tracked_ptr<detail::Pop3ClientState> s) noexcept
        : _s(std::move(s)) {
        }

        // The atomic protocol (core/detail/handle_word.h): the word made a
        // handle again, and the word itself
        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::Pop3ClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::Pop3ClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::Pop3ClientState>& _handle_word() const noexcept {
            return _s;
        }

        // The session, or the logic_error of an empty client at the call
        // (DESIGN 782): one test of the word every operation loads anyway
        const tracked_ptr<detail::Pop3ClientState>& _held() const {
            return io::detail::held(_s, "net::pop3::client");
        }

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string address, net::connection transport, options o) noexcept;

        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        SGCL_API static async::task<expected<mailbox_status, io::error>> _co_status(tracked_ptr<detail::Pop3ClientState> s) noexcept;

        SGCL_API static async::task<expected<vector<message_info>, io::error>> _co_list(tracked_ptr<detail::Pop3ClientState> s) noexcept;

        SGCL_API static async::task<expected<message_info, io::error>> _co_list_one(tracked_ptr<detail::Pop3ClientState> s, uint32_t number) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_retrieve(tracked_ptr<detail::Pop3ClientState> s, uint32_t number) noexcept;

        SGCL_API static async::task<expected<vector<string>, io::error>> _co_retrieve_all(tracked_ptr<detail::Pop3ClientState> s, vector<uint32_t> numbers) noexcept;

        SGCL_API static async::task<expected<string, io::error>> _co_top(tracked_ptr<detail::Pop3ClientState> s, uint32_t number, size_t lines) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_simple(tracked_ptr<detail::Pop3ClientState> s, std::string line, const char* op, errc refusal) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_quit(tracked_ptr<detail::Pop3ClientState> s) noexcept;

        tracked_ptr<detail::Pop3ClientState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::pop3::client) == 8);
    static_assert(alignof(sgcl::net::pop3::client) == 8);
    static_assert(sizeof(sgcl::net::pop3::client::options) == 672);
    static_assert(alignof(sgcl::net::pop3::client::options) == 8);
}
#endif
// ABI layout end

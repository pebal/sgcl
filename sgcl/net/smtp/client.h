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
#include <sgcl/net/smtp/envelope.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/email.h>
#include <sgcl/io/detail/bind.h>

#include <cstdint>
#include <string_view>
#include <utility>

// The client of SMTP (RFC 5321) with the extensions a submission and a
// relay use: STARTTLS (RFC 3207), implicit TLS (RFC 8314), AUTH PLAIN,
// LOGIN and XOAUTH2 (RFC 4954, RFC 4616), PIPELINING (RFC 2920), 8BITMIME
// (RFC 6152), SMTPUTF8 (RFC 6531), SIZE (RFC 1870), DSN (RFC 3461),
// CHUNKING (RFC 3030) and the enhanced status codes (RFC 2034, RFC 3463)
namespace sgcl::inline v1::net::smtp {
    class client;

    namespace detail {
        using net::detail::fail;


        struct ClientState;   // src/net/smtp/client_state.h (the library's alone)

        SGCL_API const string* extension(const ClientState& s, std::string_view keyword) noexcept;

        // What a stop leaves to the task it stopped: the work's result
        // sent here, room for it so that a send never waits
        template<class T>
        struct StopResult {
            async::detail::ChannelState<expected<T, io::error>> done{1};
        };

        template<class T>
        async::task<void> run_into(tracked_ptr<StopResult<T>> r, async::task<expected<T, io::error>> work) noexcept {
            auto got = co_await std::move(work);
            r->done.try_send(std::move(got));
        }

        // The work, ended by the stop: the connection closed (the work
        // then fails at once) and ECANCELED returned
        // What stoppable, a template, reads of the client's state (the
        // library's alone, DESIGN 571): the stop of its options, the cut
        // of its connection, the error of a stop
        SGCL_API async::stop_token client_stop(const tracked_ptr<ClientState>& s) noexcept;

        SGCL_API void client_cancel(const tracked_ptr<ClientState>& s) noexcept;

        SGCL_API io::error client_cancelled(const tracked_ptr<ClientState>& s) noexcept;

        template<class T>
        async::task<expected<T, io::error>> stoppable(async::task<expected<T, io::error>> work, tracked_ptr<ClientState> s) noexcept {
            async::stop_token stop = client_stop(s);
            if (!stop.stop_possible()) {
                co_return co_await std::move(work);
            }
            auto cancel = [&] { client_cancel(s); };
            if (stop.stop_requested()) {
                cancel();
                co_return fail(client_cancelled(s));
            }
            tracked_ptr r = make_tracked<StopResult<T>>();
            async::go(run_into<T>(r, std::move(work)));
            bool stopped = false;
            optional<expected<T, io::error>> result;
            co_await sgcl::async::select(r->done.on_receive([&](optional<expected<T, io::error>> x) { result = std::move(x); }),
                                        stop.on_stop([&] { stopped = true; }));
            if (stopped || !result) {
                cancel();
                co_return fail(client_cancelled(s));
            }
            co_return std::move(*result);
        }

        // A transaction: MAIL, RCPT for each recipient, the data by DATA
        // or BDAT; pipelined when the server says PIPELINING. The envelope
        // checked first (envelope_checked) unless the caller checked it
        // once for every transaction it makes (deliver, before its lookups)
        SGCL_API async::task<expected<smtp::receipt, io::error>> transact(tracked_ptr<ClientState> s, smtp::envelope e, string data, bool checked = false) noexcept;

        SGCL_API async::task<expected<smtp::receipt, io::error>> send_mail(tracked_ptr<ClientState> s, smtp::envelope e, encoding::email m) noexcept;

        // A message sent by its own envelope, refused without a sender
        SGCL_API async::task<expected<smtp::receipt, io::error>> send_message(tracked_ptr<ClientState> s, encoding::email m) noexcept;

        SGCL_API async::task<expected<smtp::reply, io::error>> simple(tracked_ptr<ClientState> s, string line, string op) noexcept;

        SGCL_API async::task<expected<void, io::error>> quit(tracked_ptr<ClientState> s) noexcept;

        SGCL_API async::task<expected<smtp::receipt, io::error>> one_shot(string url, encoding::email m, smtp::options o) noexcept;

        struct ClientAccess;
    }

    // A session with an SMTP server, for several messages over one
    // connection: Python's smtplib.SMTP, Go's smtp.Client. A handle of one
    // word, as a connection is: a copy is the same session. One operation
    // at a time: a session is a conversation in turn.
    //
    //     auto c = net::smtp::client::connect("smtp://user:pw@mail.example.com:587");
    //     c->send(m1);
    //     c->send(m2);
    //     c->quit();
    class client {
    public:
        client() noexcept = default;   // no session: every operation but operator bool and == throws std::logic_error

        // A session opened with the server of the URL ("smtp://host:587",
        // "smtps://user:password@host"): the connection, the greeting, EHLO,
        // STARTTLS, AUTH, as the options say. Options whose dkim holds an
        // empty signer: std::invalid_argument at the call, an async form's
        // before its task is made
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& url, const options& o = {}) {
            return async_connect(url, o).wait();
        }

        SGCL_API static async::task<expected<client, io::error>> async_connect(string url, options o = {});

        // The message to the recipients of its To, Cc and Bcc, from its
        // From (Sender when it has one), its Bcc left out of what is sent;
        // a message with neither is refused before anything is sent unless
        // the session's options say null_sender. Or to the envelope given
        // (its from as the program set it, "" the null path); or bytes of
        // a message the program made itself. The recipients the server refused while it took
        // others are in the receipt; none taken is the error of the last
        // refusal
        // `send(...)` on this thread, `co_await async_send(...)` in a task
        expected<receipt, io::error> send(const encoding::email& m) const {
            return async_send(m).wait();
        }

        async::task<expected<receipt, io::error>> async_send(const encoding::email& m) const {
            return detail::stoppable(detail::send_message(_held(), m), _s);   // _held() throws for an empty client before a task is made
        }

        expected<receipt, io::error> send(const encoding::email& m, const envelope& e) const {
            return async_send(m, e).wait();
        }

        async::task<expected<receipt, io::error>> async_send(const encoding::email& m, const envelope& e) const {
            return detail::stoppable(detail::send_mail(_held(), e, m), _s);
        }

        expected<receipt, io::error> send(const envelope& e, const string& data) const {
            return async_send(e, data).wait();
        }

        async::task<expected<receipt, io::error>> async_send(const envelope& e, const string& data) const {
            return detail::stoppable(detail::transact(_held(), e, data), _s);
        }

        // VRFY: what the server says of an address (most say 252, "cannot
        // verify"); a refusal is the error
        // `verify(...)` on this thread, `co_await async_verify(...)` in a
        // task; the address is read into the command before the task is made
        [[nodiscard]] expected<reply, io::error> verify(string_view address) const {
            return async_verify(address).wait();
        }

        SGCL_API async::task<expected<reply, io::error>> async_verify(string_view address) const;

        // RSET: the transaction the server holds dropped
        expected<void, io::error> reset() const {
            return async_reset().wait();
        }

        async::task<expected<void, io::error>> async_reset() const {
            return _co_void(detail::stoppable(detail::simple(_held(), "RSET", "RSET"), _s));
        }

        // NOOP: the session kept alive, the server asked whether it is there
        expected<void, io::error> noop() const {
            return async_noop().wait();
        }

        async::task<expected<void, io::error>> async_noop() const {
            return _co_void(detail::stoppable(detail::simple(_held(), "NOOP", "NOOP"), _s));
        }

        // QUIT, then the connection closed
        expected<void, io::error> quit() const {
            return async_quit().wait();
        }

        async::task<expected<void, io::error>> async_quit() const {
            return detail::quit(_held());
        }

        // The connection closed without QUIT
        SGCL_API expected<void, io::error> close() const;

        // The text of the server's greeting ("mail.example.com ESMTP ready")
        SGCL_API string greeting() const;

        // EHLO's extensions, one a line as the server named them: the
        // keyword upper-cased and its parameters ("PIPELINING", "SIZE
        // 35882577", "AUTH PLAIN LOGIN"); empty for a server that took only
        // HELO
        SGCL_API vector<string> capabilities() const;

        // Whether EHLO named the extension ("PIPELINING", "SIZE"), in any
        // case, and its parameters ("35882577" of SIZE, "PLAIN LOGIN" of
        // AUTH; "" for none); a server that took only HELO names none
        SGCL_API bool has(string_view keyword) const;

        SGCL_API string extension(string_view keyword) const;

        // The largest message SIZE allows, 0 when the server names none or
        // a number past 2^64 - 1
        SGCL_API uint64_t max_size() const;

        // Whether the session runs over TLS (smtps://, or after STARTTLS)
        SGCL_API bool is_tls() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ClientAccess;
        friend struct sgcl::detail::HandleWord;

        explicit client(tracked_ptr<detail::ClientState> s) noexcept
        : _s(std::move(s)) {
        }

        // The atomic protocol (core/detail/handle_word.h): the word made a
        // handle again, and the word itself
        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::ClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::ClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::ClientState>& _handle_word() const noexcept {
            return _s;
        }

        // The session, or the logic_error of an empty client at the call
        // (DESIGN 782): one test of the word every operation loads anyway
        const tracked_ptr<detail::ClientState>& _held() const {
            return io::detail::held(_s, "net::smtp::client");
        }

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string url, options o) noexcept;

        // A call refused before anything is sent
        SGCL_API static async::task<expected<reply, io::error>> _co_refused(io::error e) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_void(async::task<expected<reply, io::error>> t) noexcept;

        tracked_ptr<detail::ClientState> _s;
    };

    // The message sent in one line: a session opened with the server of
    // the URL, the message sent to the recipients of its To, Cc and Bcc,
    // QUIT. Options whose dkim holds an empty signer: std::invalid_argument
    // at the call, an async form's before its task is made
    // `send(...)` on this thread, `co_await async_send(...)` in a task
    SGCL_API expected<receipt, io::error> send(const string& url, const encoding::email& m, const options& o = {});

    SGCL_API async::task<expected<receipt, io::error>> async_send(string url, encoding::email m, options o = {});

    namespace detail {

        SGCL_API async::task<expected<smtp::receipt, io::error>> deliver_all(encoding::email m, smtp::options o) noexcept;
    }

    // The message to its recipients' own servers, without a server of
    // one's own between: each domain's recipients to the exchangers of its
    // MX records on port 25, the next exchanger on a failure, STARTTLS when
    // offered. A domain's MTA-STS policy (RFC 8461) is applied unless
    // o.mta_sts is false: under enforce only its exchangers, only over
    // verified TLS, else smtp_tls_required for that domain's recipients;
    // every session recorded in o.tls_report when it is set (RFC 8460). What a domain refused or could not take is a rejection
    // with its reply (code 0 and the error's text where there was none);
    // nothing taken anywhere is the error. Options whose dkim holds an empty
    // signer: std::invalid_argument at the call, an async form's before its
    // task is made
    // `deliver(...)` on this thread, `co_await async_deliver(...)` in a task
    SGCL_API expected<receipt, io::error> deliver(const encoding::email& m, const options& o = {});

    SGCL_API async::task<expected<receipt, io::error>> async_deliver(encoding::email m, options o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::smtp::client) == 8);
    static_assert(alignof(sgcl::net::smtp::client) == 8);
}
#endif
// ABI layout end

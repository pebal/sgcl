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
#include <sgcl/net/nats/error.h>   // IWYU pragma: export (API: the client's failures are io::errors of the nats category)
#include <sgcl/net/nats/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>   // held: an empty handle's logic_error

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// The client of NATS: publish, subscribe with wildcards and queue groups,
// request and reply over one inbox, headers, flush, drain; user and
// password, a token, an nkey (with a JWT), TLS
namespace sgcl::inline v1::net::nats {
    class client;
    class subscription;

    namespace detail {
        using NatsBlock = array<std::byte, 32768>;

        struct NatsSubState;   // src/net/nats/client_state.h (the library's alone)

        struct NatsRequest;   // src/net/nats/client_state.h (the library's alone; DESIGN 1427)

        struct NatsState;   // src/net/nats/client_state.h (the library's alone)

        inline constexpr size_t NatsOutboxLimit = size_t(4) << 20;

        SGCL_API io::error nats_ended(NatsState& s);

        SGCL_API void nats_end(NatsState& s, const io::error& e);

        // The rest of a write the caller began, over the bytes of the
        // caller's frame, then what came meanwhile: true when written to
        // its end, false when the write failed and ended the state. The
        // caller awaits it before its bytes go; it never runs on its own
        SGCL_API async::task<bool> nats_finish(tracked_ptr<NatsState> s, async::task<expected<size_t, io::error>> rest) noexcept;

        // The bytes written in the order of the calls. A publication
        // (buffered) is appended to the outbox and the flusher rung, which
        // writes everything appended meanwhile in one piece: a stream of
        // publications costs an append each, as NATS's clients buffer. The
        // rest (a request, a reply, a subscription, a PING) is written by
        // the caller itself when no write is in progress, with no hop to
        // the flusher, and appended behind the writes in progress otherwise.
        // Past the outbox's limit, a promise the caller waits on until the
        // flusher made room. `rest` is set when the socket took a part of
        // the bytes where they lie: the caller, whose frame holds them,
        // awaits it (nats_finish) before they go
        SGCL_API expected<tracked_ptr<async::promise<bool>>, io::error> nats_send(const tracked_ptr<NatsState>& sp, std::string_view bytes, bool buffered,
                                                                                 optional<async::task<bool>>& rest);

        // `bytes` written at once (buffered: appended to the outbox beside
        // the next publications, as a publication is)
        SGCL_API async::task<expected<void, io::error>> nats_write(tracked_ptr<NatsState> s, std::string bytes, bool buffered = false) noexcept;

        // The flusher: the outbox written, in one write each time it is
        // taken, until it is empty
        SGCL_API async::task<> nats_flusher(tracked_ptr<NatsState> s) noexcept;

        // The text of an -ERR as its error: the kinds the server names
        SGCL_API io::error nats_server_error(std::string_view text);

        // A message for the subscription of its sid, or the request of its
        // inbox token
        SGCL_API void nats_deliver(NatsState& s, int64_t sid, message m);


        // PING every interval; past max_pings_out unanswered, the connection
        // is stale and ends
        SGCL_API async::task<> nats_pinger(tracked_ptr<NatsState> s) noexcept;
    }

    // A subscription's messages, in the order the server sent them;
    // receive waits for the next. A handle of two words, the
    // subscription's state and its client's: a copy shares both, the same
    // subscription.
    class subscription {
    public:
        // No subscription: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        subscription() noexcept = default;

        // `receive()` on this thread, `co_await async_receive()` in a task
        expected<message, io::error> receive() const {
            return async_receive().wait();
        }

        async::task<expected<message, io::error>> async_receive() const {
            return _co_receive(_state());
        }

        SGCL_API optional<message> try_receive() const;

        SGCL_API string subject() const;

        SGCL_API string queue_group() const;

        // The messages dropped because the queue was full (a slow consumer)
        SGCL_API uint64_t dropped() const;

        // UNSUB: no more messages, or after max more of them; those
        // received already stay to be read
        // `unsubscribe(...)` on this thread, `co_await async_unsubscribe(...)` in a task
        expected<void, io::error> unsubscribe(uint64_t max = 0) const {
            return async_unsubscribe(max).wait();
        }

        async::task<expected<void, io::error>> async_unsubscribe(uint64_t max = 0) const {
            return _co_unsubscribe(_c, _state(), max);
        }

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const subscription& a, const subscription& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend class client;

        subscription(tracked_ptr<detail::NatsSubState> s, tracked_ptr<detail::NatsState> c) noexcept
        : _s(std::move(s)), _c(std::move(c)) {
        }

        // The state, or std::logic_error for an empty subscription
        const tracked_ptr<detail::NatsSubState>& _state() const {
            return io::detail::held(_s, "net::nats::subscription");
        }

        SGCL_API static async::task<expected<message, io::error>> _co_receive(tracked_ptr<detail::NatsSubState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_unsubscribe(tracked_ptr<detail::NatsState> c, tracked_ptr<detail::NatsSubState> s, uint64_t max) noexcept;

        tracked_ptr<detail::NatsSubState> _s;
        tracked_ptr<detail::NatsState> _c;
    };

    // A connection to a NATS server: publish, subscribe, request. A handle
    // of one word: a copy is the same connection; every call may come from
    // any task at once.
    //
    //     auto nc = net::nats::client::connect("nats://localhost:4222").value();
    //     auto sub = nc.subscribe("orders.>").value();
    //     nc.publish("orders.new", "{\"id\":1}");
    //     auto m = sub.receive().value();
    class client {
    public:
        struct options {
            string user;                                    // with password; empty: the URL's
            crypto::secret_text password;                   // read for the CONNECT line, zeroed once it is written
            crypto::secret_text token;                      // auth_token; empty: the URL's user alone when it has no password; the same
            crypto::secret_text nkey_seed;                  // a user's seed "SU...": the server's nonce signed with it; the same
            string jwt;                                     // a user JWT beside the nkey (decentralized authentication)
            string name;                                    // the connection's name the server shows
            net::tls::config tls;                           // tls://, a server that requires TLS; set up here, TLS required of the server; the server's name the URL's host when none is set
            duration ping_interval = std::chrono::minutes(2);
            int max_pings_out = 2;                          // PINGs unanswered before the connection counts as stale
            duration timeout = std::chrono::seconds(30);    // the dial, TLS and CONNECT, then flush's wait
            size_t queue = 65536;                           // messages kept per subscription until received; past it they are dropped
            async::stop_token stop;                         // the connect cancelled
        };

        // No connection: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777, 782)
        client() noexcept = default;

        // A connection to the server of the URL: nats://[user:password@]host[:4222],
        // nats://token@host, tls://host[:4222], or host[:port]
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        static expected<client, io::error> connect(const string& url) {
            return async_connect(url, options()).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url) noexcept {
            return _co_connect(std::move(url), net::connection(), options());
        }

        static expected<client, io::error> connect(const string& url, const options& o) {
            return async_connect(url, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(string url, options o) noexcept {
            return _co_connect(std::move(url), net::connection(), std::move(o));
        }

        // The same over a connection there is
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(net::connection transport, options o) {
            return _co_connect(string(), io::detail::checked(transport), std::move(o));   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        }

        // PUB: the data to the subject, written and gone (NATS's core is at
        // most once). errc::invalid_subject for a subject that may not be
        // published to, errc::max_payload past the server's limit. The data
        // is bytes: of an object that gives them (family::bytes: a string, a
        // string_slice, a vector<byte>, a slice<const byte>, a class of the
        // program), kept with its owner, no copy; of a span or a text
        // without an owner (a literal, a std::string, a view), copied once.
        // An asynchronous form shares a vector<byte> until it ends: not a
        // snapshot.
        // `publish(...)` on this thread, `co_await async_publish(...)` in a task
        expected<void, io::error> publish(const string& subject, const req::declares<sgcl::family::bytes> auto& data) const {
            return publish(subject, span<const byte>(data.as_span()));   // lent: no slice, no copy but the frame's
        }

        // An expected of such an object, passed whole (publish(s,
        // io::read_file(p))), is taken as its value: read as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // publish(s, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        expected<void, io::error> publish(const string& subject, const expected<B, E>& data) const {
            return publish(subject, data.value());
        }

        SGCL_API expected<void, io::error> publish(const string& subject, span<const byte> data) const;

        SGCL_API expected<void, io::error> publish(const string& subject, string_view data) const;

        expected<void, io::error> publish(const string& subject, std::nullptr_t) const = delete;

        async::task<expected<void, io::error>> async_publish(const string& subject, const req::declares<sgcl::family::bytes> auto& data) const {
            return _async_publish(subject, slice<const byte>(data));
        }

        // An expected of such an object, passed whole (async_publish(s,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // async_publish(s, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        async::task<expected<void, io::error>> async_publish(const string& subject, const expected<B, E>& data) const {
            return async_publish(subject, data.value());
        }

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& subject, span<const byte> data) const;

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& subject, string_view data) const;

        async::task<expected<void, io::error>> async_publish(const string& subject, std::nullptr_t) const = delete;

        // The same of a whole message: its reply subject and its headers (HPUB)
        expected<void, io::error> publish(const message& m) const {
            return async_publish(m).wait();
        }

        async::task<expected<void, io::error>> async_publish(const message& m) const {
            return _co_publish(_state(), m);
        }

        // SUB: the messages of the subject ("*" a token, ">" the rest); with
        // a queue group, each message to one member of the group
        // `subscribe(...)` on this thread, `co_await async_subscribe(...)` in a task
        expected<subscription, io::error> subscribe(const string& subject, const string& queue_group = {}) const {
            return async_subscribe(subject, queue_group).wait();
        }

        async::task<expected<subscription, io::error>> async_subscribe(string subject, string queue_group = {}) const {
            return _co_subscribe(_state(), std::move(subject), std::move(queue_group));
        }

        // A request and its first reply: the data published with a reply
        // subject under this client's inbox. errc::no_responders when no
        // one subscribes to the subject (servers of headers), ETIMEDOUT
        // past the timeout.
        // The data as publish takes it.
        // `request(...)` on this thread, `co_await async_request(...)` in a task
        expected<message, io::error> request(const string& subject, const req::declares<sgcl::family::bytes> auto& data, duration timeout = std::chrono::seconds(2)) const {
            return _request(subject, slice<const byte>(data), timeout);
        }

        // An expected of such an object, passed whole (request(s,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // request(s, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        expected<message, io::error> request(const string& subject, const expected<B, E>& data, duration timeout = std::chrono::seconds(2)) const {
            return request(subject, data.value(), timeout);
        }

        SGCL_API expected<message, io::error> request(const string& subject, span<const byte> data, duration timeout = std::chrono::seconds(2)) const;

        SGCL_API expected<message, io::error> request(const string& subject, string_view data, duration timeout = std::chrono::seconds(2)) const;

        expected<message, io::error> request(const string& subject, std::nullptr_t, duration timeout = std::chrono::seconds(2)) const = delete;

        async::task<expected<message, io::error>> async_request(const string& subject, const req::declares<sgcl::family::bytes> auto& data,
                                                                duration timeout = std::chrono::seconds(2)) const {
            return _async_request(subject, slice<const byte>(data), timeout);
        }

        // An expected of such an object, passed whole (async_request(s,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // async_request(s, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        async::task<expected<message, io::error>> async_request(const string& subject, const expected<B, E>& data,
                                                                duration timeout = std::chrono::seconds(2)) const {
            return async_request(subject, data.value(), timeout);
        }

        SGCL_API async::task<expected<message, io::error>> async_request(const string& subject, span<const byte> data, duration timeout = std::chrono::seconds(2)) const;

        SGCL_API async::task<expected<message, io::error>> async_request(const string& subject, string_view data, duration timeout = std::chrono::seconds(2)) const;

        async::task<expected<message, io::error>> async_request(const string& subject, std::nullptr_t, duration timeout = std::chrono::seconds(2)) const = delete;

        expected<message, io::error> request(const message& m, duration timeout = std::chrono::seconds(2)) const {
            return async_request(m, timeout).wait();
        }

        async::task<expected<message, io::error>> async_request(const message& m, duration timeout = std::chrono::seconds(2)) const {
            return _co_request(_state(), m, timeout);
        }

        // A reply to a message received: the data, as publish takes it, to
        // its reply subject
        // `respond(...)` on this thread, `co_await async_respond(...)` in a task
        expected<void, io::error> respond(const message& to, const req::declares<sgcl::family::bytes> auto& data) const {
            return respond(to, span<const byte>(data.as_span()));
        }

        // An expected of such an object, passed whole (respond(m,
        // io::read_file(p))), is taken as its value: read as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // respond(m, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        expected<void, io::error> respond(const message& to, const expected<B, E>& data) const {
            return respond(to, data.value());
        }

        SGCL_API expected<void, io::error> respond(const message& to, span<const byte> data) const;

        SGCL_API expected<void, io::error> respond(const message& to, string_view data) const;

        expected<void, io::error> respond(const message& to, std::nullptr_t) const = delete;

        async::task<expected<void, io::error>> async_respond(const message& to, const req::declares<sgcl::family::bytes> auto& data) const {
            return _async_respond(to, slice<const byte>(data));
        }

        // An expected of such an object, passed whole (async_respond(m,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // async_respond(m, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        async::task<expected<void, io::error>> async_respond(const message& to, const expected<B, E>& data) const {
            return async_respond(to, data.value());
        }

        SGCL_API async::task<expected<void, io::error>> async_respond(const message& to, span<const byte> data) const;

        SGCL_API async::task<expected<void, io::error>> async_respond(const message& to, string_view data) const;

        async::task<expected<void, io::error>> async_respond(const message& to, std::nullptr_t) const = delete;

        // PING, and its PONG waited for: everything written before it was read
        // by the server
        // `flush()` on this thread, `co_await async_flush()` in a task
        expected<void, io::error> flush() const {
            return async_flush().wait();
        }

        async::task<expected<void, io::error>> async_flush() const {
            return _co_flush(_state());
        }

        // Every subscription unsubscribed, what the server sent until then
        // left to be received, the connection closed
        // `drain()` on this thread, `co_await async_drain()` in a task
        expected<void, io::error> drain() const {
            return async_drain().wait();
        }

        async::task<expected<void, io::error>> async_drain() const {
            return _co_drain(_state());
        }

        // The connection closed at once
        SGCL_API expected<void, io::error> close() const;

        // The server's id and the largest message it takes (INFO)
        SGCL_API string server_id() const;

        SGCL_API size_t max_payload() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        explicit client(tracked_ptr<detail::NatsState> s) noexcept
        : _s(std::move(s)) {
        }

        // The state, or std::logic_error for an empty client
        const tracked_ptr<detail::NatsState>& _state() const {
            return io::detail::held(_s, "net::nats::client");
        }

        // The entries of the family forms that keep the payload past the
        // call (DESIGN 1037): the slice the form made of the member, its
        // bytes and their owner. The synchronous publish and respond read
        // the member's as_span() through the span form instead (DESIGN 1022)
        SGCL_API async::task<expected<void, io::error>> _async_publish(const string& subject, const slice<const byte>& data) const;
        SGCL_API expected<message, io::error> _request(const string& subject, const slice<const byte>& data, duration timeout) const;
        SGCL_API async::task<expected<message, io::error>> _async_request(const string& subject, const slice<const byte>& data, duration timeout) const;
        SGCL_API async::task<expected<void, io::error>> _async_respond(const message& to, const slice<const byte>& data) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::NatsState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::NatsState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::NatsState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static async::task<expected<void, io::error>> _co_fail(io::error e) noexcept;

        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        // A message checked before its PUB or HPUB is written: its header
        // fields (CR, LF or a ':' in a name: malformed; a server that takes
        // no headers: server_error) and max_payload, which covers the
        // header block and the data (HPUB's total), checked before the data
        // is copied; the header block made into `block` (empty without headers)
        SGCL_API static optional<io::error> _pub_check(const tracked_ptr<detail::NatsState>& s, const message& m, size_t data_size, const char* op, std::string& block);

        // A synchronous publication (publish, respond): the caller's bytes,
        // which its frame holds until the call returns, lent to the PUB
        // written here, no message made and nothing of them copied but into
        // the PUB (DESIGN 1037 Q2: measured, the cheaper form)
        SGCL_API expected<void, io::error> _publish_lent(const string& subject, span<const byte> data, bool buffered) const;

        SGCL_API static async::task<expected<void, io::error>> _co_publish(tracked_ptr<detail::NatsState> s, message m, bool buffered = true) noexcept;

        SGCL_API static async::task<expected<subscription, io::error>> _co_subscribe(tracked_ptr<detail::NatsState> s, string subject, string queue) noexcept;

        SGCL_API static async::task<expected<message, io::error>> _co_request(tracked_ptr<detail::NatsState> s, message m, duration timeout) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_flush(tracked_ptr<detail::NatsState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_drain(tracked_ptr<detail::NatsState> s) noexcept;

        // Whether the options set TLS up: any field of the config other than
        // a default config's (a server's fields too, which a client never
        // sets; ticket_keys alone cannot be told, a default making keys of
        // its own): the connection is then TLS, whatever the server's INFO
        // says. A field added to tls::config is added here
        SGCL_API static bool _tls_configured(const net::tls::config& c);

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string url, net::connection transport, options o) noexcept;

        tracked_ptr<detail::NatsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::nats::subscription) == 16);
    static_assert(alignof(sgcl::net::nats::subscription) == 8);
    static_assert(sizeof(sgcl::net::nats::client) == 8);
    static_assert(alignof(sgcl::net::nats::client) == 8);
    static_assert(sizeof(sgcl::net::nats::client::options) == 880);
    static_assert(alignof(sgcl::net::nats::client::options) == 8);
}
#endif
// ABI layout end

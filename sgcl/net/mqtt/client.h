//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/mqtt/error.h>   // IWYU pragma: export (API: the client's failures are io::errors of the mqtt category)
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/tls.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// The client of MQTT (5.0 and 3.1.1): a session with a broker over TCP,
// TLS or a WebSocket, publications of every QoS, subscriptions, the
// messages that come as a stream to receive()
namespace sgcl::inline v1::net::mqtt {
    class client;

    namespace detail {

        struct MqttClientState;   // src/net/mqtt/client_state.h (the library's alone)
    }

    // A session with an MQTT broker (5.0 or 3.1.1): connect makes it, then
    // publish, subscribe, unsubscribe, and receive takes the messages of the
    // subscriptions in the order they came. A handle of one word: a copy is
    // the same session; safe from many tasks and threads at once — every
    // call waits only for its own acknowledgement.
    //
    //     auto c = net::mqtt::client::connect("mqtt://broker.example.com");
    //     c->subscribe("sensors/+/temp", net::mqtt::qos::at_least_once);
    //     c->publish("sensors/kitchen/temp", "21.5");
    //     auto m = c->receive();
    //     c->disconnect();
    //
    // A reader task takes every packet off the connection: the messages to
    // a queue receive() reads (max_received of them; past it the reader
    // waits, and the broker's flow control holds the rest), the
    // acknowledgements to the calls waiting on them; a keep-alive task
    // sends PINGREQ when the session is quiet. QoS 1 and 2 publications
    // wait for their PUBACK, or PUBREC and PUBCOMP; a message received at
    // QoS 2 is given to receive() once. There is no reconnect: a session
    // that ends is connected again by the program (clean_start false and
    // a session_expiry keep its subscriptions and queued messages at the
    // broker).
    class client {
    public:
        // How a client connects and what it asks of the broker
        struct options {
            string client_id;                               // empty: the broker assigns one (v5), one made here (3.1.1)
            string user;                                    // from the URL's user name when it has one
            crypto::secret_text password;                   // from the URL's password; written into CONNECT, zeroed once the packet is encoded
            mqtt::version version = mqtt::version::v5;
            bool clean_start = true;
            duration session_expiry = {};                   // v5: how long the broker keeps the session after the connection; zero: none
            duration keep_alive = 60 * second;              // zero: none
            optional<message> will;                         // published by the broker when the connection ends without disconnect()
            duration will_delay = {};                       // v5
            uint16_t receive_maximum = 65535;               // QoS 1 and 2 messages the broker may have in flight to us
            uint32_t maximum_packet_size = 16 << 20;        // the largest packet taken (CONNACK included); 0: no limit
            uint16_t topic_alias_maximum = 16;              // aliases the broker may use toward us
            bool topic_aliases = true;                      // aliases used toward the broker, as many as it allows
            size_t max_received = 10000;                    // messages kept until receive(); past it the reader waits
            net::tls::config tls;                           // mqtts:// and wss://; the server's name the URL's host when none is set
            duration timeout = 30 * second;                 // the connection and CONNACK; then each acknowledgement's wait; zero: none
            async::stop_token stop;                         // the connect cancelled
        };

        // No session: operator bool is false, == compares; every other
        // operation on it throws std::logic_error (DESIGN 777)
        client() noexcept = default;

        // A session with the broker of the URL: mqtt://host[:1883],
        // mqtts://host[:8883], ws://host[:80]/path or wss://host[:443]/path
        // (subprotocol "mqtt"), its user and password the credentials when
        // the options have none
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

        // The same over a connection there is (a tunnel, a pipe in memory)
        static expected<client, io::error> connect(const net::connection& transport, const options& o) {
            return async_connect(transport, o).wait();
        }

        static async::task<expected<client, io::error>> async_connect(net::connection transport, options o) {
            return _co_connect(string(), io::detail::checked(transport), std::move(o));   // an empty transport: the logic_error at the call, before the task (DESIGN 782)
        }

        // A message to the topic: QoS 0 written and gone, QoS 1 waited for
        // until PUBACK, QoS 2 until PUBCOMP. A topic with a wildcard or
        // none is errc::topic_invalid; a QoS or a retain the broker does not
        // take is errc::publish_refused (0x9B, 0x9A) without a packet sent.
        // The payload is bytes: of an object that gives them (family::bytes:
        // a string, a string_slice, a vector<byte>, a slice<const byte>, a
        // class of the program), kept with its owner, no copy; of a span or
        // a text without an owner (a literal, a std::string, a view), copied
        // once. An asynchronous form shares a vector<byte> until it ends:
        // not a snapshot.
        // `publish(...)` on this thread, `co_await async_publish(...)` in a task
        expected<void, io::error> publish(const string& topic, const req::declares<sgcl::family::bytes> auto& payload, mqtt::qos q = mqtt::qos::at_most_once,
                                          bool retain = false) const {
            return publish(topic, span<const byte>(payload.as_span()), q, retain);   // lent: no slice, no copy but the packet's
        }

        // An expected of such an object, passed whole (publish(t,
        // io::read_file(p))), is taken as its value: read as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // publish(t, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        expected<void, io::error> publish(const string& topic, const expected<B, E>& payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const {
            return publish(topic, payload.value(), q, retain);
        }

        SGCL_API expected<void, io::error> publish(const string& topic, span<const byte> payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;

        SGCL_API expected<void, io::error> publish(const string& topic, string_view payload, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;

        expected<void, io::error> publish(const string& topic, std::nullptr_t, mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const = delete;

        async::task<expected<void, io::error>> async_publish(const string& topic, const req::declares<sgcl::family::bytes> auto& payload,
                                                             mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const {
            return _async_publish(topic, slice<const byte>(payload), q, retain);
        }

        // An expected of such an object, passed whole (async_publish(t,
        // io::read_file(p))), is taken as its value: kept as the object is;
        // without a value, bad_expected_access<E> with the error's message, as
        // async_publish(t, *e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        async::task<expected<void, io::error>> async_publish(const string& topic, const expected<B, E>& payload, mqtt::qos q = mqtt::qos::at_most_once,
                                                             bool retain = false) const {
            return async_publish(topic, payload.value(), q, retain);
        }

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& topic, span<const byte> payload, mqtt::qos q = mqtt::qos::at_most_once,
                                                                      bool retain = false) const;

        SGCL_API async::task<expected<void, io::error>> async_publish(const string& topic, string_view payload, mqtt::qos q = mqtt::qos::at_most_once,
                                                                      bool retain = false) const;

        async::task<expected<void, io::error>> async_publish(const string& topic, std::nullptr_t, mqtt::qos q = mqtt::qos::at_most_once,
                                                             bool retain = false) const = delete;

        expected<void, io::error> publish(const message& m) const {
            return async_publish(m).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_publish(const message& m) const;

        // A subscription, and the QoS the broker granted; several in one
        // SUBSCRIBE (one per identifier when they differ), the granted QoS
        // of each; a filter refused is errc::subscribe_refused (its reason
        // code), the others staying subscribed
        // `subscribe(...)` on this thread, `co_await async_subscribe(...)` in a task
        expected<mqtt::qos, io::error> subscribe(const string& filter, mqtt::qos q = mqtt::qos::at_most_once) const {
            return async_subscribe(filter, q).wait();
        }

        async::task<expected<mqtt::qos, io::error>> async_subscribe(const string& filter, mqtt::qos q = mqtt::qos::at_most_once) const {
            return _co_subscribe_one(_session(), filter, q);
        }

        expected<vector<mqtt::qos>, io::error> subscribe(const vector<subscription>& s) const {
            return async_subscribe(s).wait();
        }

        async::task<expected<vector<mqtt::qos>, io::error>> async_subscribe(vector<subscription> s) const {
            return _co_subscribe(_session(), std::move(s));
        }

        // The subscriptions of the filters ended
        // `unsubscribe(...)` on this thread, `co_await async_unsubscribe(...)` in a task
        expected<void, io::error> unsubscribe(const string& filter) const {
            return async_unsubscribe(filter).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_unsubscribe(const string& filter) const;

        expected<void, io::error> unsubscribe(const vector<string>& filters) const {
            return async_unsubscribe(filters).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_unsubscribe(vector<string> filters) const;

        // The next message of the subscriptions, waited for; the session's
        // end (its error: errc::disconnected with the broker's reason, the
        // connection's) once the messages before it are taken
        // `receive()` on this thread, `co_await async_receive()` in a task
        expected<message, io::error> receive() const {
            return async_receive().wait();
        }

        async::task<expected<message, io::error>> async_receive() const {
            return _co_receive(_session());
        }

        // The next message when one is there, at once
        SGCL_API optional<message> try_receive() const;

        // DISCONNECT (normal: the will dropped), then the connection closed
        // `disconnect()` on this thread, `co_await async_disconnect()` in a task
        expected<void, io::error> disconnect() const {
            return async_disconnect().wait();
        }

        async::task<expected<void, io::error>> async_disconnect() const {
            return _co_disconnect(_session());
        }

        // The connection closed without DISCONNECT: the broker publishes the will
        SGCL_API expected<void, io::error> close() const;

        // Whether the broker had a session of the client id (clean_start false)
        SGCL_API bool session_present() const;

        // The client id: the options', or the one the broker assigned
        SGCL_API string client_id() const;

        // Whether the session goes on: not disconnected, closed or ended
        SGCL_API bool is_connected() const;

        explicit operator bool() const noexcept {
            return bool(_s);
        }

        friend bool operator==(const client& a, const client& b) noexcept {
            return a._s == b._s;
        }

    private:
        explicit client(tracked_ptr<detail::MqttClientState> s) noexcept
        : _s(std::move(s)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT client(sgcl::detail::FromWord, const tracked_ptr<detail::MqttClientState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MqttClientState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MqttClientState>& _handle_word() const noexcept {
            return _s;
        }

        SGCL_API static io::error _ended(const tracked_ptr<detail::MqttClientState>& s);

        // The session, or std::logic_error for a client with none (DESIGN 777)
        const tracked_ptr<detail::MqttClientState>& _session() const {
            return _s ? _s : _no_session();
        }

        [[noreturn]] SGCL_API static const tracked_ptr<detail::MqttClientState>& _no_session();

        SGCL_API static async::task<expected<client, io::error>> _co_connect(string url, net::connection transport, options o) noexcept;

        SGCL_API static async::task<void> _link_stop(async::stop_token from, async::stop_source to) noexcept;

        // A publication; with `lent`, its payload the bytes of a synchronous
        // caller, whose frame holds them until this task has ended (m a head
        // without a payload)
        SGCL_API static async::task<expected<void, io::error>> _co_publish(tracked_ptr<detail::MqttClientState> s, message m,
                                                                           optional<span<const byte>> lent = nullopt) noexcept;

        // A synchronous publication: the caller's bytes lent to the PUBLISH
        // (DESIGN 1037 Q2: measured, the cheaper form)
        SGCL_API expected<void, io::error> _publish_lent(const string& topic, span<const byte> payload, mqtt::qos q, bool retain) const;

        // The entry of the asynchronous family form (DESIGN 1037): the
        // payload as the slice the form made, its bytes and their owner. The
        // synchronous publish reads the member's as_span() through the span
        // form instead (DESIGN 1022)
        SGCL_API async::task<expected<void, io::error>> _async_publish(const string& topic, const slice<const byte>& payload, mqtt::qos q, bool retain) const;

        SGCL_API static async::task<expected<mqtt::qos, io::error>> _co_subscribe_one(tracked_ptr<detail::MqttClientState> s, string filter, mqtt::qos q) noexcept;

        SGCL_API static async::task<expected<vector<mqtt::qos>, io::error>> _co_subscribe(tracked_ptr<detail::MqttClientState> s, vector<subscription> subs) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_unsubscribe(tracked_ptr<detail::MqttClientState> s, vector<string> filters) noexcept;

        SGCL_API static async::task<expected<message, io::error>> _co_receive(tracked_ptr<detail::MqttClientState> s) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_disconnect(tracked_ptr<detail::MqttClientState> s) noexcept;

        tracked_ptr<detail::MqttClientState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::mqtt::client) == 8);
    static_assert(alignof(sgcl::net::mqtt::client) == 8);
    static_assert(sizeof(sgcl::net::mqtt::client::options) == 880);
    static_assert(alignof(sgcl::net::mqtt::client::options) == 8);
}
#endif
// ABI layout end

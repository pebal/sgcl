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
#include <sgcl/net/mqtt/error.h>   // IWYU pragma: export (API: the broker's refusals are io::errors of the mqtt category)
#include <sgcl/net/mqtt/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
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
#include <cstdint>
#include <utility>

// The broker of MQTT (5.0 and 3.1.1): sessions kept in memory, the
// messages routed from publishers to subscribers by their filters
namespace sgcl::inline v1::net::mqtt {
    namespace detail {
        struct BrokerSettings;   // src/net/mqtt/broker_state.h (the library's alone)

        struct BrokerImpl;   // src/net/mqtt/broker_state.h (the library's alone)

        struct BrokerAccess;   // the tests' reading of the state (tests/net/mqtt/client_shares.cpp)
    }

    // An MQTT broker (5.0 and 3.1.1): clients connect, subscribe and
    // publish; each message goes to the sessions whose filters match its
    // topic, at the lower of its QoS and the subscription's. Sessions
    // live in memory with their expiry, retained messages too; wills are
    // published when a connection ends without DISCONNECT (after their
    // delay); shared subscriptions get each message once per group. Its
    // fields lie inline (240 bytes), its sessions behind one word: a copy
    // copies the fields and shares the sessions, the retained messages and
    // the connections being served. The fields are read when serve() is
    // called.
    //
    //     net::mqtt::broker b;
    //     b.authenticate = check;   // or b.allow_anonymous = true: every client
    //     b.serve(":1883");
    class broker
    : public net::mixin::server<broker> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API broker() noexcept;

        broker(const broker&) = default;
        broker& operator=(const broker&) = default;

        // Listens on the address (":1883") and serves until shutdown() or
        // close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const noexcept {
            return _co_serve_address(_impl, _settings(), address);
        }

        // Listens over TLS from the first byte (port 8883)
        async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const noexcept {
            return _co_serve_tls(_impl, _settings(), address, c);
        }

        // The connections of a listener the program made
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // A WebSocket upgrade of an http::server's request (subprotocol
        // "mqtt", MQTT 5 §6), served until the connection ends; a request
        // that is no upgrade is answered and its error returned; one past
        // max_connections or max_connections_per_address has its connection
        // closed once upgraded, nothing of MQTT read, and returns
        // errc::quota_exceeded
        // `accept(...)` on this thread, `co_await async_accept(...)` in a task
        expected<void, io::error> accept(const http::request& r, const http::response_writer& w) const {
            return async_accept(r, w).wait();
        }

        async::task<expected<void, io::error>> async_accept(http::request r, http::response_writer w) const noexcept {
            return _co_accept(_impl, _settings(), std::move(r), std::move(w));
        }

        // A message to the subscribers of its topic, as from a client
        // (retained when it says so); errc::topic_invalid for a topic that
        // is none, errc::packet_too_large for a field past 65535 bytes,
        // errc::quota_exceeded for a retained message past max_retained or
        // max_retained_bytes (nothing sent then)
        SGCL_API expected<void, io::error> publish(const message& m) const;

        // Gracefully: the listeners closed, every connection told DISCONNECT
        // (0x8B, server shutting down) and closed; returns when all have ended
        async::task<> async_shutdown() const noexcept {
            return _co_shutdown(_impl);
        }

        // At once: every listener and connection closed
        SGCL_API void close() const;

        // The connections being served
        SGCL_API size_t connections() const noexcept;

        // empty: no client, unless allow_anonymous. The password is the CONNECT packet's, held by the
        // broker in a crypto::secret_text for the hook's call and zeroed once
        // it answers (a program that keeps it writes crypto::secret_text(password))
        function<bool(const string& client_id, const string& user, string_view password)> authenticate;
        function<bool(const string& client_id, const string& user, const string& topic, bool subscribe)> authorize;   // empty: everything
        mqtt::qos maximum_qos = mqtt::qos::exactly_once;   // the most QoS taken and granted
        bool retain_available = true;                      // retained messages kept
        uint32_t maximum_packet_size = 1 << 20;            // the largest packet taken
        uint16_t receive_maximum = 1024;                   // QoS 2 publications a client may have in flight to the broker
        uint16_t topic_alias_maximum = 64;                 // aliases a client may use
        duration max_session_expiry = 24 * hour;           // the longest a session is kept after its connection
        duration max_keep_alive = {};                      // the longest keep alive taken; zero: the client's
        size_t max_queued = 1000;                          // messages queued per session while it is offline or slow
        size_t max_queued_bytes = size_t(16) << 20;        // bytes per session queued and in flight; past it the expired ones, then the oldest QoS 0 ones make room, else the new one is dropped; zero: no limit
        size_t max_sessions = 10000;                       // sessions, offline ones included; a CONNECT of a new one past it is refused (0x97); zero: no limit
        size_t max_retained = 10000;                       // retained messages; a new one past it is refused (PUBACK 0x97); zero: no limit
        size_t max_retained_bytes = size_t(64) << 20;      // bytes of the retained messages, the same way; zero: no limit
        size_t max_subscriptions = 1000;                   // subscriptions per session; a new one past it is refused (SUBACK 0x97); zero: no limit
        size_t max_connections = 10000;                    // at once; one past them is closed at once at its accept, nothing read; zero: no limit
        function<void(const string&)> on_error;            // a hook's exception, an accept's failure; a line on stderr by default
        // The connections one peer address holds at once (the connection's
        // remote address without its port, a WebSocket's that of its HTTP
        // connection; an IPv4-mapped one as its IPv4 address; a Unix
        // socket's counts in none): one past them is closed at once at its
        // accept, as one past max_connections, checked after it. Zero: none,
        // the default: a broker behind a load balancer or a proxy sees every
        // connection from the proxy's address; through a listener of
        // proxy_protocol::listen the address is the client's
        size_t max_connections_per_address = 0;
        // An authenticated user's retained messages at most, and as much
        // of max_retained_bytes (max_retained_bytes x the share /
        // max_retained, a tenth by default): one past it is refused as one
        // past max_retained (PUBACK 0x97). Counted only where authenticate
        // is set, by the user name as the peer sent it (the clients without
        // a name are one user; an authenticate that lets in any name gives a
        // peer a share a name); without authenticate it counts nothing
        // (DESIGN 1314). A message is its publisher's until another client
        // replaces it; one cleared or expired gives its place back; a will's
        // counts for its connection's user; broker::publish counts in none.
        // A user's row in the table of the shares costs about 140 bytes (its
        // key at most 67: a name past 64 bytes as its SHA-256). Zero: none
        size_t max_retained_per_client = 1000;
        // An authenticated user's sessions at most, offline ones included,
        // each counted for the user whose CONNECT made it until it ends (its
        // expiry, a clean start in its place): a CONNECT of a new one past
        // it is refused as one past max_sessions (0x97). Counted as
        // max_retained_per_client, and like it only where authenticate is
        // set. Zero: none
        size_t max_sessions_per_client = 1000;
        // One peer address's sessions at most, the address as
        // max_connections_per_address reads it, whether or not authenticate
        // is set, refused as one past max_sessions (0x97); with a share by
        // user too, both apply. Zero, the default: none, so that without
        // authenticate one peer can take every session until the program
        // sets it; behind a load balancer or a WebSocket proxy every client
        // is the proxy's address, one share, unless the listener is
        // proxy_protocol::listen's; a client with many addresses has a share
        // of each (DESIGN 1314). An address's row in the table of the shares
        // costs about 92 bytes
        size_t max_sessions_per_address = 0;
        // One peer address's retained messages at most, and as much of
        // max_retained_bytes (max_retained_bytes x the share /
        // max_retained), counted and refused as max_sessions_per_address
        // (PUBACK 0x97); with a share by user too, both apply. Zero, the
        // default: none
        size_t max_retained_per_address = 0;
        // Without authenticate: false (the default) refuses every CONNECT
        // with CONNACK 0x87, Not authorized (3.1.1's 5), and closes the
        // connection, before a session, a will or a subscription is made;
        // true takes every client's, a broker open to whoever reaches it
        // (authorize, set, still decides each topic). With authenticate set
        // it changes nothing; broker::publish is no client and is never refused
        bool allow_anonymous = false;

    private:
        friend struct detail::BrokerAccess;

        SGCL_API tracked_ptr<detail::BrokerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, net::listener l) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_tls(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, string address,
                                                                    net::tls::config c) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_accept(tracked_ptr<detail::BrokerImpl> impl, tracked_ptr<detail::BrokerSettings> cfg, http::request r,
                                                                 http::response_writer w) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::BrokerImpl> impl) noexcept;

        tracked_ptr<detail::BrokerImpl> _impl;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::mqtt::broker) == 240);
    static_assert(alignof(sgcl::net::mqtt::broker) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/datagram_socket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// Datagram TLS: DTLS 1.2 (RFC 6347) and DTLS 1.3 (RFC 9147), client and
// server, over UDP. A connection carries whole messages, their boundaries
// kept, each in one protected record; what is lost or reordered on the way
// stays lost or reordered (it is datagrams). tls::config gives what DTLS
// shares with TLS — the versions (version::tls12 is DTLS 1.2, tls13 DTLS
// 1.3), suites, groups, identities, roots, ALPN, client certificates, the
// session cache, the key log, DANE; dtls::options what is about datagrams.
namespace sgcl::inline v1::net::dtls {
    namespace detail {
        struct DtlsConnectionState;   // src/net/dtls_state.h (the library's alone)
        struct DtlsListenerState;
        struct DtlsAccess;
    }

    struct options {
        size_t mtu = 1200;                          // the largest datagram sent (IP and UDP headers excluded): handshake
                                                    // messages fragmented to it, max_message_size() made from it
        duration retransmit = duration::zero();     // the first retransmission's wait, doubled to 60 s; zero: 1 s (RFC 6347
                                                    // §4.2.4.1, RFC 9147 §5.8.2)
        duration handshake_timeout = 30 * second;   // the whole handshake (retransmissions included)
        vector<uint16_t> srtp_profiles;             // use_srtp (RFC 5764): the SRTP protection profiles offered or accepted,
                                                    // in preference order; empty: none
        bool connection_id = false;                 // RFC 9146 / RFC 9147 §9: reserved; v1 negotiates no connection id
    };

    // A DTLS association: protected messages to and from one peer. A handle
    // of one word: copies are the same association. A socket of datagrams
    // (net::mixin::datagram_socket), as udp::socket is
    class connection
    : public mixin::datagram_socket<connection> {
    public:
        using families = sgcl::families<net::family::datagram_socket>;

        connection() noexcept = default;

        // The next message into the buffer: its size; one longer than the
        // buffer is cut to it (a buffer of 16384 bytes takes any). Records
        // that do not open, replays and records of old epochs are dropped
        // without a word (RFC 6347 §4.1.2.7, RFC 9147 §4.5.2). An empty
        // message is 0; after the peer's close_notify (the messages before it
        // read) io::errc::closed
        // `receive(...)` on this thread, `co_await async_receive(...)` in a task
        SGCL_API expected<size_t, io::error> receive(span<byte> buffer) const;
        SGCL_API async::task<expected<size_t, io::error>> async_receive(const slice<byte>& buffer) const;

        // One message as one record: at most max_message_size() bytes (EMSGSIZE past it)
        // `send(...)` on this thread, `co_await async_send(...)` in a task
        SGCL_API expected<size_t, io::error> send(span<const byte> message) const;
        SGCL_API async::task<expected<size_t, io::error>> async_send(const slice<const byte>& message) const;

        // options::mtu less the record's header and the AEAD's overhead
        SGCL_API size_t max_message_size() const;

        // close_notify sent, then the client's socket closed or the server's
        // association removed from its listener
        SGCL_API expected<void, io::error> close() const;
        SGCL_API bool is_closed() const;
        SGCL_API endpoint local_endpoint() const;
        SGCL_API endpoint remote_endpoint() const;

        // set_deadline: both directions (mixin::datagram_socket)
        SGCL_API void set_read_deadline(time_point t) const;
        SGCL_API void set_write_deadline(time_point t) const;
        SGCL_API time_point read_deadline() const;
        SGCL_API time_point write_deadline() const;

        // What the handshake settled (version tls12/tls13: DTLS 1.2/1.3)
        SGCL_API tls::state state() const;

        // The use_srtp profile chosen; 0: none
        SGCL_API uint16_t srtp_profile() const;

        // Keying material (RFC 5705; RFC 8446 §7.5 for 1.3, "dtls13" labels):
        // DTLS-SRTP's keys under "EXTRACTOR-dtls_srtp" (RFC 5764 §4.2).
        // EINVAL for an argument outside the exporters' one rule (tls.h's
        // export_keying_material: the label at most 249 bytes without a NUL,
        // the length from 1 to 255 times the suite's hash length, the context
        // at most 65535 bytes), the association as it was;
        // io::errc::closed once the association's work has ended (closed,
        // failed, its task ended), when the exporter's secret is zeroed. The
        // keys are a secret_bytes, zeroed when it goes (RULES 3.17)
        SGCL_API expected<crypto::secret_bytes, io::error> export_keying_material(string_view label, span<const byte> context, size_t length) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const connection& a, const connection& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::DtlsAccess;

        SGCL_INLINE_HOT explicit connection(tracked_ptr<detail::DtlsConnectionState> s) noexcept
        : _s(std::move(s)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT connection(sgcl::detail::FromWord, const tracked_ptr<detail::DtlsConnectionState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::DtlsConnectionState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::DtlsConnectionState>& _handle_word() const noexcept {
            return _s;
        }

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        const tracked_ptr<detail::DtlsConnectionState>& _held() const {
            return io::detail::held(_s, "net::dtls::connection");
        }

        tracked_ptr<detail::DtlsConnectionState> _s;
    };

    // The client: a handshake with the server at "host:port" over a UDP socket of its own
    // `connect(...)` on this thread, `co_await async_connect(...)` in a task
    SGCL_API expected<connection, io::error> connect(const string& address, const tls::config& c = {}, const options& o = {});
    SGCL_API async::task<expected<connection, io::error>> async_connect(string address, tls::config c = {}, options o = {}) noexcept;

    // The client over a connected UDP socket of the program's (a port it
    // chose); the socket is the association's from then on
    // `client(...)` on this thread, `co_await async_client(...)` in a task
    SGCL_API expected<connection, io::error> client(const udp::socket& s, const tls::config& c, const options& o = {});
    SGCL_API async::task<expected<connection, io::error>> async_client(udp::socket s, tls::config c, options o = {});

    // The server's side: one UDP socket, each peer's datagrams to its own
    // association. A ClientHello is first answered with a cookie
    // (HelloVerifyRequest in 1.2, a HelloRetryRequest's cookie in 1.3;
    // stateless: an HMAC of the peer's address and what the second hello
    // needs, under a key of the listener's that changes every hour), so no
    // state is kept for a peer that does not prove its address; each
    // handshake then runs within options::handshake_timeout, and accept()
    // gives the associations whose handshake is done (net::family::listener)
    class listener {
    public:
        using families = sgcl::families<net::family::listener>;

        listener() noexcept = default;

        // `accept()` on this thread, `co_await async_accept()` in a task
        SGCL_API expected<connection, io::error> accept() const;
        SGCL_API async::task<expected<connection, io::error>> async_accept() const;

        // The socket closed, the associations with it
        SGCL_API expected<void, io::error> close() const;
        SGCL_API bool is_closed() const;
        SGCL_API endpoint local_endpoint() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        SGCL_INLINE_HOT friend bool operator==(const listener& a, const listener& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::DtlsAccess;

        SGCL_INLINE_HOT explicit listener(tracked_ptr<detail::DtlsListenerState> s) noexcept
        : _s(std::move(s)) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT listener(sgcl::detail::FromWord, const tracked_ptr<detail::DtlsListenerState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::DtlsListenerState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::DtlsListenerState>& _handle_word() const noexcept {
            return _s;
        }

        // The word, or the logic_error of an empty handle: the one test of
        // every operation, before a task is made (DESIGN 1100)
        const tracked_ptr<detail::DtlsListenerState>& _held() const {
            return io::detail::held(_s, "net::dtls::listener");
        }

        tracked_ptr<detail::DtlsListenerState> _s;
    };

    // `listen(...)` on this thread, `co_await async_listen(...)` in a task
    SGCL_API expected<listener, io::error> listen(const string& address, const tls::config& c, const options& o = {});
    SGCL_API async::task<expected<listener, io::error>> async_listen(string address, tls::config c, options o = {}) noexcept;
    SGCL_API expected<listener, io::error> listen(const udp::socket& s, const tls::config& c, const options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dtls::options) == 56);
    static_assert(alignof(sgcl::net::dtls::options) == 8);
    static_assert(sizeof(sgcl::net::dtls::connection) == 8);
    static_assert(alignof(sgcl::net::dtls::connection) == 8);
    static_assert(sizeof(sgcl::net::dtls::listener) == 8);
    static_assert(alignof(sgcl::net::dtls::listener) == 8);
}
#endif
// ABI layout end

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
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/secret.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// SOCKS5 (RFC 1928) with username and password (RFC 1929): a connection
// to a target made through a proxy. The proxy is asked to CONNECT; a
// target's name is sent to the proxy as it is and resolved there (the
// address type DOMAINNAME, what curl calls socks5h), an IPv4 or IPv6
// address as its bytes. What comes back is the connection to the proxy,
// which from then on carries the target's bytes: a net::connection as any
// other (TLS, HTTP on top).
//
//   auto c = net::socks5::connect("127.0.0.1:1080", "example.com:80");
namespace sgcl::inline v1::net {
    namespace detail {
        using namespace sgcl::detail;

        // The protocol's numbers (RFC 1928 §3-6, RFC 1929 §2)
        inline constexpr uint8_t Socks5Version = 5;
        inline constexpr uint8_t Socks5NoAuth = 0x00;
        inline constexpr uint8_t Socks5UserPass = 0x02;
        inline constexpr uint8_t Socks5NoAcceptable = 0xFF;
        inline constexpr uint8_t Socks5Connect = 0x01;
        inline constexpr uint8_t Socks5Ipv4 = 0x01;
        inline constexpr uint8_t Socks5Domain = 0x03;
        inline constexpr uint8_t Socks5Ipv6 = 0x04;

        // The error of a reply's REP field other than succeeded: the three
        // the system has a number for as that number, so that a connection
        // refused through the proxy reads as one refused directly; the
        // rest as net's own. A TTL expired is the proxy's attempt timing
        // out (ETIMEDOUT); a value RFC 1928 does not define is a failure
        SGCL_INLINE_HOT error_code socks5_reply_error(uint8_t rep) noexcept {
            switch (rep) {
                case 0x02: return make_error_code(errc::proxy_refused);
                case 0x03: return error_code(ENETUNREACH, std::system_category());
                case 0x04: return error_code(EHOSTUNREACH, std::system_category());
                case 0x05: return error_code(ECONNREFUSED, std::system_category());
                case 0x06: return error_code(ETIMEDOUT, std::system_category());
                case 0x07:
                case 0x08: return make_error_code(errc::proxy_unsupported);
                default: return make_error_code(errc::proxy_failure);
            }
        }

        // The CONNECT request of a target, "host:port" (RFC 1928 §4): an
        // IPv4 or IPv6 address as its bytes, anything else as a name of
        // 1 to 255 bytes for the proxy to resolve; nullopt for a target
        // that is not "host:port", an empty host, a name past 255 bytes,
        // an address with a zone (the protocol has no room for one)
        SGCL_API optional<std::string> socks5_request(std::string_view target) noexcept;

        // The client's side of the handshake without its I/O: greeting()
        // is what is sent first; then each feed takes exactly want() bytes
        // of what the proxy sent and says whether more are wanted (with
        // bytes to send in to_send(): RFC 1929's request, the CONNECT),
        // the tunnel is up, or the handshake failed (error()). Never reads
        // past the reply, so the target's first bytes stay where they are
        class Socks5Handshake {
        public:
            enum class step : uint8_t { more, done, failed };

            // credentials: offered when the username is not empty (1 to
            // 255 bytes each; checked by the caller); the password copied
            // into a crypto::secret_text of the handshake, zeroed with it
            SGCL_INLINE_HOT Socks5Handshake(std::string request, std::string_view username, std::string_view password) noexcept
            : _request(std::move(request))
            , _username(username)
            , _password(password) {
            }

            // The version and the methods offered: no authentication, and
            // username/password when there are credentials
            SGCL_API std::string greeting() const noexcept;

            SGCL_INLINE_HOT size_t want() const noexcept {
                return _want;
            }

            SGCL_INLINE_HOT error_code error() const noexcept {
                return _error;
            }

            // The address the proxy bound for the connection (BND.ADDR and
            // BND.PORT), once done: an endpoint for an address, none for a
            // name
            SGCL_INLINE_HOT optional<endpoint> bound() const noexcept {
                return _bound;
            }

            SGCL_API step feed(const uint8_t* p, size_t n) noexcept;

            // What the last feed gave to send, empty for nothing: the
            // CONNECT request, or RFC 1929's VER ULEN UNAME PLEN PASSWD,
            // built in the handshake's crypto::secret_bytes (RULES 3.17)
            // and lent from it: the caller writes it and waits for the
            // write to end before sent()
            SGCL_API span<const byte> to_send() const noexcept;

            // The bytes of to_send() written: the RFC 1929 request zeroed
            // now, never kept past its write
            SGCL_API void sent() noexcept;

        private:
            enum class State : uint8_t { method, auth, head, domain_length, address, done, failed };
            enum class Send : uint8_t { none, request, auth };

            SGCL_INLINE_HOT step _expect(State s, size_t n) noexcept {
                _state = s;
                _want = n;
                return step::more;
            }

            SGCL_INLINE_HOT step _fail(errc e) noexcept {
                _error = make_error_code(e);
                _state = State::failed;
                _want = 0;
                return step::failed;
            }

            std::string _request;
            std::string _username;
            crypto::secret_text _password;
            crypto::secret_bytes _auth;   // RFC 1929's request while it is sent: zeroed by sent() and with the handshake
            State _state = State::method;
            Send _send = Send::none;
            size_t _want = 2;
            uint8_t _atyp = 0;
            error_code _error;
            optional<endpoint> _bound;
        };

        // "proxy->target", the path of the handshake's errors
        SGCL_INLINE_HOT string socks5_what(const string& proxy, const string& target) noexcept {
            return string::concat(proxy, "->", target);
        }

        inline io::error socks5_error(error_code code, const string& what) noexcept {
            return io::error(code, "socks5", what);
        }

        // What of a request is refused before a byte is sent: a target
        // that cannot be put in a CONNECT (net::errc::invalid_address),
        // credentials past RFC 1929's 255 bytes or a password without a
        // username (std::errc::invalid_argument)
        SGCL_API optional<io::error> socks5_refused(const string& target, const string& username, const crypto::secret_text& password, const string& what) noexcept;

        // The handshake over the connection to the proxy, within the
        // connection's deadlines; the connection closed when it fails. The
        // password travels by value, moved from frame to frame (RULES 3.17:
        // the coroutine's own copy, zeroed when the frame goes)
        SGCL_API async::task<expected<connection, io::error>> socks5_exchange(connection c, string target, string username, crypto::secret_text password, string what) noexcept;

        // What carries the handshake's result past a stop: the exchange's
        // task sends it here, room for it so that a send never waits
        struct Socks5Result {
            async::detail::ChannelState<expected<connection, io::error>> done{1};
        };

        SGCL_API async::task<void> socks5_run(tracked_ptr<Socks5Result> r, connection c, string target, string username, crypto::secret_text password, string what) noexcept;

        // The handshake within the deadline (the connection's own, removed
        // at the end) and the stop: a stop closes the connection, which
        // ends the exchange, and is the error, ECANCELED
        SGCL_API async::task<expected<connection, io::error>> socks5_handshake(connection c, string target, string username, crypto::secret_text password, async::stop_token stop, time_point deadline, string what) noexcept;

        SGCL_INLINE_HOT time_point socks5_deadline(duration timeout) noexcept {
            return timeout > duration::zero() ? no_deadline_at_max(sgcl::clock::now() + timeout) : time_point();
        }
    }

    // SOCKS5: connections through a proxy. A structure of static
    // functions, as tcp is: connect dials the proxy and asks it for the
    // target; client does the asking over a connection to a proxy there
    // is (one made through TLS, or through another proxy).
    struct socks5 {
        class server;   // socks5_server.h

        // How a connection is asked for: the credentials of RFC 1929
        // (offered when the username is not empty: 1 to 255 bytes, the
        // password 0 to 255; the password a crypto::secret_text, DESIGN 769:
        // a literal sets it, a string by name, crypto::secret_text(s); the
        // options copy it with themselves), the longest the whole of it may
        // take, a stop
        struct options {
            string username;
            crypto::secret_text password;
            duration timeout = 30 * second;   // the dial and the handshake together; zero or less: none
            async::stop_token stop;
        };

        // The target, "host:port", through the proxy at "host:port": a name
        // resolved by the proxy, an address sent as one
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& proxy, const string& target);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(string proxy, string target) noexcept;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& proxy, const string& target, const options& o);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(string proxy, string target, options o) noexcept;

        // The handshake over a connection to a proxy there is (its
        // deadlines replaced by the handshake's and then removed); the
        // transport is closed when it fails. An empty transport throws the
        // connection's std::logic_error at the call (DESIGN 782)
        // `client(...)` on this thread, `co_await async_client(...)` in a task
        SGCL_API static expected<net::connection, io::error> client(const net::connection& transport, const string& target);

        SGCL_API static async::task<expected<net::connection, io::error>> async_client(net::connection transport, string target);

        // `client(...)` on this thread, `co_await async_client(...)` in a task
        SGCL_API static expected<net::connection, io::error> client(const net::connection& transport, const string& target, const options& o);

        SGCL_API static async::task<expected<net::connection, io::error>> async_client(net::connection transport, string target, options o);

    private:
        // an empty transport: remote_endpoint's logic_error, before the task
        SGCL_INLINE_HOT static async::task<expected<net::connection, io::error>> _co_client(net::connection transport, string target, options o) {
            string what = net::detail::socks5_what(transport.remote_endpoint().to_string(), target);
            return net::detail::socks5_handshake(std::move(transport), std::move(target), std::move(o.username), std::move(o.password), std::move(o.stop),
                                                 net::detail::socks5_deadline(o.timeout), std::move(what));
        }

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(string proxy, string target, options o) noexcept;
    };
}

#include <sgcl/net/socks5_server.h>   // IWYU pragma: export (socks5::server, declared above, is defined there: one API)

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::socks5::options) == 112);
    static_assert(alignof(sgcl::net::socks5::options) == 8);
}
#endif
// ABI layout end

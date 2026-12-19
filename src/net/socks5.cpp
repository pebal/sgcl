//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/socks5.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/async/select.h>
#include <sgcl/core/detail/bytes.h>
#include <src/net/detail/lent.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        optional<std::string> socks5_request(std::string_view target) noexcept {
            auto hp = split_host_port(target);
            if (!hp || hp->host.empty()) {
                return nullopt;
            }
            auto port = parse_port(hp->port);
            if (!port) {
                return nullopt;
            }
            std::string r;
            r.reserve(7 + hp->host.size());
            r += char(Socks5Version);
            r += char(Socks5Connect);
            r += char(0);
            if (auto a = IpText::parse(hp->host)) {
                if (a->has_zone() || a->is_v6() != hp->bracketed) {
                    return nullopt;
                }
                auto b = a->bytes();
                if (a->is_v4()) {
                    r += char(Socks5Ipv4);
                    for (int i = 12; i < 16; ++i) {
                        r += char(b[size_t(i)]);
                    }
                } else {
                    r += char(Socks5Ipv6);
                    for (int i = 0; i < 16; ++i) {
                        r += char(b[size_t(i)]);
                    }
                }
            } else {
                if (hp->bracketed || hp->host.size() > 255) {
                    return nullopt;
                }
                r += char(Socks5Domain);
                r += char(hp->host.size());
                r += hp->host;
            }
            r += char(*port >> 8);
            r += char(*port & 0xFF);
            return r;
        }

        auto Socks5Handshake::greeting() const noexcept -> std::string {
            std::string g;
            g += char(Socks5Version);
            if (_username.empty()) {
                g += char(1);
                g += char(Socks5NoAuth);
            } else {
                g += char(2);
                g += char(Socks5NoAuth);
                g += char(Socks5UserPass);
            }
            return g;
        }

        auto Socks5Handshake::feed(const uint8_t* p, size_t n) noexcept -> step {
            _send = Send::none;
            if (n != _want || _state == State::done || _state == State::failed) {
                return _fail(errc::malformed_proxy_response);
            }
            switch (_state) {
                case State::method:
                    // VER METHOD (§3)
                    if (p[0] != Socks5Version) {
                        return _fail(errc::malformed_proxy_response);
                    }
                    if (p[1] == Socks5NoAcceptable) {
                        return _fail(errc::proxy_auth_required);
                    }
                    if (p[1] == Socks5NoAuth) {
                        _send = Send::request;
                        return _expect(State::head, 4);
                    }
                    if (p[1] == Socks5UserPass && !_username.empty()) {
                        // VER ULEN UNAME PLEN PASSWD (RFC 1929 §2), in zeroed memory: the password's wire bytes are
                        // a copy of it (RULES 3.17), the lengths 255 at most (socks5_refused)
                        const std::string_view pw = _password.as_string_view();
                        const size_t un = _username.size();
                        _auth = crypto::secret_bytes(3 + un + pw.size());
                        uint8_t* w = reinterpret_cast<uint8_t*>(_auth.as_span().data());
                        w[0] = 1;
                        w[1] = uint8_t(un);
                        sgcl::detail::copy_bytes(w + 2, _username.data(), un);
                        w[2 + un] = uint8_t(pw.size());
                        sgcl::detail::copy_bytes(w + 3 + un, pw.data(), pw.size());
                        _send = Send::auth;
                        return _expect(State::auth, 2);
                    }
                    return _fail(errc::malformed_proxy_response);   // a method never offered
                case State::auth:
                    // VER STATUS: any status but zero is a refusal; the
                    // version byte is not judged (servers answer 1 or 5)
                    if (p[1] != 0) {
                        return _fail(errc::proxy_auth_required);
                    }
                    _send = Send::request;
                    return _expect(State::head, 4);
                case State::head:
                    // VER REP RSV ATYP (§6); RSV not judged, as curl and Go
                    if (p[0] != Socks5Version) {
                        return _fail(errc::malformed_proxy_response);
                    }
                    if (p[1] != 0) {
                        _error = socks5_reply_error(p[1]);
                        _state = State::failed;
                        _want = 0;
                        return step::failed;
                    }
                    _atyp = p[3];
                    if (_atyp == Socks5Ipv4) {
                        return _expect(State::address, 4 + 2);
                    }
                    if (_atyp == Socks5Ipv6) {
                        return _expect(State::address, 16 + 2);
                    }
                    if (_atyp == Socks5Domain) {
                        return _expect(State::domain_length, 1);
                    }
                    return _fail(errc::malformed_proxy_response);
                case State::domain_length:
                    return _expect(State::address, size_t(p[0]) + 2);
                case State::address: {
                    uint16_t port = uint16_t((p[n - 2] << 8) | p[n - 1]);
                    if (_atyp == Socks5Ipv4) {
                        _bound = endpoint(ip_address::v4(p[0], p[1], p[2], p[3]), port);
                    } else if (_atyp == Socks5Ipv6) {
                        array<uint8_t, 16> b;
                        for (size_t i = 0; i < 16; ++i) {
                            b[i] = p[i];
                        }
                        _bound = endpoint(ip_address::v6(b), port);
                    }
                    _state = State::done;
                    _want = 0;
                    return step::done;
                }
                default:
                    return _fail(errc::malformed_proxy_response);
            }
        }

        span<const byte> Socks5Handshake::to_send() const noexcept {
            if (_send == Send::request) {
                return span<const byte>(reinterpret_cast<const byte*>(_request.data()), _request.size());
            }
            return _send == Send::auth ? _auth.as_span() : span<const byte>();
        }

        void Socks5Handshake::sent() noexcept {
            _auth.resize(0);   // the shrink zeroes the bytes it drops
            _send = Send::none;
        }

        optional<io::error> socks5_refused(const string& target, const string& username, const crypto::secret_text& password, const string& what) noexcept {
            if (!socks5_request(target.as_string_view())) {
                return net_error(errc::invalid_address, "socks5", what);
            }
            if (username.size() > 255 || password.size() > 255 || (username.empty() && !password.empty())) {
                return socks5_error(std::make_error_code(std::errc::invalid_argument), what);
            }
            return nullopt;
        }

        async::task<expected<connection, io::error>> socks5_exchange(connection c, string target, string username, crypto::secret_text password, string what) noexcept {
            if (auto e = socks5_refused(target, username, password, what)) {
                (void)c.close();
                co_return fail(*e);
            }
            // rules-lint: ok the program's target, held for the call it awaits
            auto request = socks5_request(target.as_string_view());
            // rules-lint: ok the program's credentials, the zeroing form, held for the call it awaits
            Socks5Handshake h(std::move(*request), username.as_string_view(), password.as_string_view());
            tracked_ptr block = make_tracked<array<byte, 512>>();   // the longest reply: 4 + 1 + 255 + 2
            {
                // rules-lint: ok short: a greeting
                const std::string greeting = h.greeting();
                auto w = co_await async_lent_write(c, std::string_view(greeting));   // lent from the frame, awaited to its end
                if (!w) {
                    (void)c.close();
                    co_return fail(socks5_error(w.error().code(), what));
                }
            }
            for (;;) {
                slice<byte> buf(block, block->data(), h.want());
                auto r = co_await c.async_read_full(buf);
                if (!r || *r == 0) {
                    (void)c.close();
                    co_return fail(socks5_error(r ? make_error_code(io::errc::unexpected_eof) : r.error().code(), what));
                }
                auto s = h.feed(reinterpret_cast<const uint8_t*>(block->data()), *r);
                if (s == Socks5Handshake::step::failed) {
                    (void)c.close();
                    co_return fail(socks5_error(h.error(), what));
                }
                if (s == Socks5Handshake::step::done) {
                    co_return c;
                }
                if (const span<const byte> out = h.to_send(); !out.empty()) {
                    // lent from the handshake in this frame, which waits for the write to end (RULES pitfall 31): the
                    // RFC 1929 request is never copied into a buffer of the connection's, and zeroed once written
                    auto w = co_await async_lent_write(c, out);
                    h.sent();
                    if (!w) {
                        (void)c.close();
                        co_return fail(socks5_error(w.error().code(), what));
                    }
                }
            }
        }

        async::task<void> socks5_run(tracked_ptr<Socks5Result> r, connection c, string target, string username, crypto::secret_text password, string what) noexcept {
            auto got = co_await socks5_exchange(c, std::move(target), std::move(username), std::move(password), std::move(what));
            r->done.try_send(std::move(got));
        }

        async::task<expected<connection, io::error>> socks5_handshake(connection c, string target, string username, crypto::secret_text password, async::stop_token stop, time_point deadline, string what) noexcept {
            if (stop.stop_requested()) {
                (void)c.close();
                co_return fail(socks5_error(error_code(ECANCELED, std::system_category()), what));
            }
            if (deadline != time_point() && sgcl::clock::now() >= deadline) {
                (void)c.close();
                co_return fail(socks5_error(error_code(ETIMEDOUT, std::system_category()), what));
            }
            c.set_deadline(deadline);
            expected<connection, io::error> got = connection();
            if (!stop.stop_possible()) {
                got = co_await socks5_exchange(c, std::move(target), std::move(username), std::move(password), what);
            } else {
                tracked_ptr r = make_tracked<Socks5Result>();
                async::go(socks5_run(r, c, std::move(target), std::move(username), std::move(password), what));
                bool stopped = false;
                optional<expected<connection, io::error>> result;
                co_await sgcl::async::select(r->done.on_receive([&](optional<expected<connection, io::error>> x) { result = std::move(x); }),
                                            stop.on_stop([&] { stopped = true; }));
                if (stopped || stop.stop_requested()) {   // the stop wins over a result that came with it
                    (void)c.close();
                    co_return fail(socks5_error(error_code(ECANCELED, std::system_category()), what));
                }
                got = std::move(*result);
            }
            if (got) {
                c.set_deadline(time_point());
            }
            co_return got;
        }
    }

    auto socks5::_co_connect(string proxy, string target, options o) noexcept -> async::task<expected<net::connection, io::error>> {
        if (auto e = net::detail::socks5_refused(target, o.username, o.password, net::detail::socks5_what(proxy, target))) {
            co_return net::detail::fail(*e);
        }
        const time_point deadline = net::detail::socks5_deadline(o.timeout);
        auto c = co_await net::detail::dial(proxy, o.stop, deadline);
        if (!c) {
            co_return net::detail::fail(c);
        }
        co_return co_await net::detail::socks5_handshake(*c, std::move(target), std::move(o.username), std::move(o.password), std::move(o.stop),
                                                         deadline, net::detail::socks5_what(proxy, target));
    }
}

namespace sgcl::inline v1::net {
    auto socks5::connect(const string& proxy, const string& target) -> expected<net::connection, io::error> {
        return _co_connect(proxy, target, options()).wait();
    }

    auto socks5::async_connect(string proxy, string target) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(std::move(proxy), std::move(target), options());
    }

    auto socks5::connect(const string& proxy, const string& target, const options& o) -> expected<net::connection, io::error> {
        return _co_connect(proxy, target, o).wait();
    }

    auto socks5::async_connect(string proxy, string target, options o) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(std::move(proxy), std::move(target), std::move(o));
    }

    auto socks5::client(const net::connection& transport, const string& target) -> expected<net::connection, io::error> {
        return _co_client(transport, target, options()).wait();
    }

    auto socks5::async_client(net::connection transport, string target) -> async::task<expected<net::connection, io::error>> {
        return _co_client(std::move(transport), std::move(target), options());
    }

    auto socks5::client(const net::connection& transport, const string& target, const options& o) -> expected<net::connection, io::error> {
        return _co_client(transport, target, o).wait();
    }

    auto socks5::async_client(net::connection transport, string target, options o) -> async::task<expected<net::connection, io::error>> {
        return _co_client(std::move(transport), std::move(target), std::move(o));
    }
}

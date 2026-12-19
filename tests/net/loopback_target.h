//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The target a test's client dials to reach a listener the same test started
// on the loopback (DESIGN 1479, 1482).
//
// A test serves on 127.0.0.1 at a port the system gave it, and that port is
// known free there alone. The name "localhost" leads to ::1 first on macOS: a
// listener of another test or program on [::1] (or [::]) at the same port
// that takes the connection and says nothing wins the dial's race, and the
// client waits its whole bound (DESIGN 1479: a gRPC call over TLS failed after
// 10 001 ms once in hundreds of whole runs). So a client dials the address its
// listener holds, and where the name must still reach the protocol (the
// certificate's name, a Host, a cookie's domain) the test gives it by the
// client's own option for it (tls.server_name, a dial hook, curl's
// --resolve: curl_by_name). The certificates of tests/net/tls_testdata name
// 127.0.0.1 too.
//
// A test whose point is the name's resolution keeps the name and holds both
// loopbacks at its port: listen_both_loopbacks() serves 127.0.0.1:P and
// [::1]:P, so whichever the race takes is the test's own (127.0.0.1:P alone
// on a host without an IPv6 loopback, where a dial of ::1 fails at once and
// the name cannot meet the trap); OtherLoopbackHeld holds [::1]:P bound and
// not listening, so that no other listener can take it: on macOS a
// connection there is never answered (the SYN is dropped) and a race falls
// to 127.0.0.1 by its next attempt's delay, 250 ms; on Linux it is refused
// (RST) and the race falls at once.
//
// tools/lint_rules_grep.py's code L2 reports a string literal ending in
// "localhost:" joined to a port at run time in tests/; a place left so by
// reason carries the mark with it.
#pragma once

#include <sgcl/net/socket.h>

#include <cstdint>
#include <system_error>
#include <string>
#include <string_view>
#include <utility>

#if !defined(_WIN32)
#include <cerrno>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace sgcl_test {
    // "127.0.0.1:P" (or "[::1]:P"): the address the listener holds, as a target
    inline sgcl::string target_of(const sgcl::net::listener& l) {
        return l.local_endpoint().to_string();
    }

    // "127.0.0.1:P" of a listener on 127.0.0.1 known by its port alone (a
    // helper process's, a fixture's port field)
    inline sgcl::string loopback_target(int port) {
        return sgcl::string("127.0.0.1:" + std::to_string(port));
    }

    // "<scheme>://<the listener's address><path>"
    inline sgcl::string url_of(std::string_view scheme, const sgcl::net::listener& l, std::string_view path = {}) {
        return sgcl::string(std::string(scheme) + "://" + std::string(target_of(l).as_string_view()) + std::string(path));
    }

    // "<scheme>://127.0.0.1:P<path>" of a listener on 127.0.0.1 known by its port
    inline sgcl::string loopback_url(std::string_view scheme, int port, std::string_view path = {}) {
        return sgcl::string(std::string(scheme) + "://127.0.0.1:" + std::to_string(port) + std::string(path));
    }

    // curl's target of a listener on 127.0.0.1 at P by a name: the URL keeps
    // the name (the certificate checked against it, the Host and SNI curl
    // sends) and --resolve sends its connections to 127.0.0.1:
    // " --resolve 'name:P:127.0.0.1' '<scheme>://name:P<path>' "
    inline std::string curl_by_name(std::string_view scheme, std::string_view name, int port, std::string_view path = {}) {
        const std::string at = std::string(name) + ":" + std::to_string(port);
        return " --resolve '" + at + ":127.0.0.1' '" + std::string(scheme) + "://" + at + std::string(path) + "' ";
    }

    // The listeners of the test at one port, made by listen(address)
    // (tcp::listen, tls::listen, …): 127.0.0.1:P and [::1]:P, so that a dial
    // of the name meets one of them, whichever the race takes. The port is
    // the one 127.0.0.1 gave; when [::1] has it taken (EADDRINUSE), both are
    // let go of and another is tried. A host without an IPv6 loopback
    // (EADDRNOTAVAIL, EAFNOSUPPORT) gives 127.0.0.1:P alone, `v6` empty: a
    // dial of ::1 fails there at once, so the name cannot meet the trap, and
    // the caller serves what it got. `ok` false when 127.0.0.1 gave no port,
    // [::1] failed otherwise, or every try found the port taken on [::1]
    template<class Listener>
    struct BothLoopbacks {
        Listener v4;
        Listener v6;     // empty on a host without an IPv6 loopback
        int port = 0;
        bool ok = false;
    };

    // Whether a listen of [::1] failed because the host has no IPv6 loopback
    inline bool no_ipv6_loopback(const sgcl::io::error& e) noexcept {
        return e.code() == std::errc::address_not_available || e.code() == std::errc::address_family_not_supported;
    }

    template<class Listen>
    auto listen_both_loopbacks(Listen listen, int tries = 16) -> BothLoopbacks<typename decltype(listen(sgcl::string()))::value_type> {
        BothLoopbacks<typename decltype(listen(sgcl::string()))::value_type> both;
        for (int i = 0; i < tries; ++i) {
            auto v4 = listen(sgcl::string("127.0.0.1:0"));
            if (!v4) {
                return both;
            }
            const int port = v4->local_endpoint().port();
            auto v6 = listen(sgcl::string("[::1]:" + std::to_string(port)));
            if (v6 || no_ipv6_loopback(v6.error())) {
                both.v4 = *v4;
                if (v6) {
                    both.v6 = *v6;
                }
                both.port = port;
                both.ok = true;
                return both;
            }
            (void)v4->close();
            if (v6.error().code() != std::errc::address_in_use) {
                return both;
            }
        }
        return both;
    }

    inline BothLoopbacks<sgcl::net::listener> listen_both_loopbacks() {
        return listen_both_loopbacks([](const sgcl::string& at) { return sgcl::net::tcp::listen(at); });
    }

#if !defined(_WIN32)
    // [::1]:port bound and not listening, held until the object goes, so
    // that no other listener can take that address and port meanwhile (no
    // SO_REUSEPORT; a wildcard [::]:port listener of another program does not
    // receive what the bound socket matches). What a connection there meets
    // depends on the system: on macOS the SYN is dropped and the attempt is
    // never answered (a race falls to its next address after its delay); on
    // Linux it is refused (RST). `held()` false when the bind failed:
    // `absent()` when the host has no IPv6 loopback (nothing to hold, a dial
    // of ::1 fails at once), else the port is taken on ::1 and the caller
    // tries another
    class OtherLoopbackHeld {
    public:
        explicit OtherLoopbackHeld(int port) noexcept {
            _fd = ::socket(AF_INET6, SOCK_STREAM, 0);
            if (_fd < 0) {
                _absent = true;   // no IPv6 at all
                return;
            }
            sockaddr_in6 a{};
            a.sin6_family = AF_INET6;
            a.sin6_port = htons(static_cast<uint16_t>(port));
            a.sin6_addr = in6addr_loopback;
            if (::bind(_fd, reinterpret_cast<const sockaddr*>(&a), sizeof a) != 0) {
                _absent = errno == EADDRNOTAVAIL || errno == EAFNOSUPPORT;
                ::close(_fd);
                _fd = -1;
            }
        }

        OtherLoopbackHeld(const OtherLoopbackHeld&) = delete;
        OtherLoopbackHeld& operator=(const OtherLoopbackHeld&) = delete;

        ~OtherLoopbackHeld() {
            if (_fd >= 0) {
                ::close(_fd);
            }
        }

        bool held() const noexcept {
            return _fd >= 0;
        }

        bool absent() const noexcept {
            return _absent;
        }

    private:
        int _fd = -1;
        bool _absent = false;
    };
#endif

    // A listener on [::1] at the port of a listener of the test that takes
    // connections and says nothing, as another test's or program's may be in
    // a whole run (DESIGN 1479): a client that dials "localhost" at that port
    // meets it first and waits its bound; one that dials the address does not.
    // An error when [::1] has the port taken or no IPv6 loopback: the caller
    // skips
    inline auto silent_listener_on_other_loopback(int port) {
        return sgcl::net::tcp::listen(sgcl::string("[::1]:" + std::to_string(port)));
    }
}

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
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/socks5.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/crypto/secret.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// A SOCKS5 server (RFC 1928): CONNECT, BIND and UDP ASSOCIATE, with no
// authentication or a username and password (RFC 1929), the connections
// out made from here or by a function of the program's (through an SSH
// connection: ssh -D). The rules: allow on each request's target as the
// client wrote it (and on each datagram's), allow_address on each address
// a connection or a datagram goes to, a name's after its lookup
namespace sgcl::inline v1::net {
    namespace detail {
        inline constexpr uint8_t Socks5Bind = 0x02;
        inline constexpr uint8_t Socks5Udp = 0x03;

        // The REP of a failure to reach the target (RFC 1928 §6); every
        // address of the target refused by allow_address (EACCES): not
        // allowed by the ruleset
        SGCL_API uint8_t socks5_rep_of(const io::error& e) noexcept;

        // An address as the protocol writes it: ATYP and the bytes, then the port
        SGCL_API void socks5_put_endpoint(std::string& out, const endpoint& e);

        SGCL_API std::string socks5_reply(uint8_t rep, const endpoint& bound);

        // An address of a request or a datagram's head (ATYP, address,
        // port) at the front of the bytes: "host:port", and the bytes it
        // took; 0 when they are not whole; -1 for a name that is no host
        // (empty, or with a byte no host has), -2 for an ATYP of no meaning
        SGCL_API int socks5_read_address(std::string_view b, std::string& target, size_t& used);

        // The server's handshake read without I/O, one message at a time
        // at the buffer's front: 1 with the bytes it took, 0 when it is not
        // whole, -1 for one that breaks RFC 1928 / RFC 1929

        // The greeting: VER NMETHODS METHODS; the method chosen (0xFF: none of ours offered)
        SGCL_API int socks5_take_greeting(std::string_view b, bool user_pass, size_t& used, uint8_t& method) noexcept;

        // RFC 1929's request: VER=1 ULEN UNAME PLEN PASSWD; ULEN 1 to 255
        // (an empty username is none: refused before authenticate sees it),
        // PLEN 0 taken, as most servers take it. The password into a
        // wiping buffer (RULES 3.17); the caller zeroes its bytes in b
        SGCL_API int socks5_take_userpass(std::string_view b, size_t& used, std::string& user, crypto::secret_text& password);

        // The request: VER CMD RSV ATYP DST.ADDR DST.PORT; the target
        // "host:port". -1: answered with a general failure (REP 1: a VER
        // other than 5, a name that is no host), -2: with an address type
        // not supported (REP 8: an ATYP of no meaning)
        SGCL_API int socks5_take_request(std::string_view b, size_t& used, uint8_t& cmd, std::string& target);

        using Socks5Dial = function<async::task<expected<net::connection, io::error>>(string target, async::stop_token stop)>;

        struct Socks5ServerSettings {
            function<bool(const string&, string_view)> authenticate;
            function<bool(const endpoint&, const string&)> allow;
            function<bool(const endpoint&)> allow_address;
            net::ip_set clients;   // plain: the program's allowed client networks, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
            Socks5Dial dial;
            bool bind = true;
            bool udp = true;
            duration timeout = std::chrono::seconds(30);
            duration idle_timeout = std::chrono::minutes(10);
            size_t max_connections = 1000;
            function<void(const string&)> on_error;
            size_t max_connections_per_address = 100;
            bool allow_anonymous = false;
        };

        struct Socks5ServerImpl;   // src/net/socks5_server_state.h (the library's alone)
        struct Socks5ServerAccess;   // src/net/socks5_server_state.h: the state of a server, for the library and its tests

        // Both ways (relay.h: the idle limit counts the silence of both ways,
        // a write that cannot go on that long ends the relay), then both closed
        SGCL_API async::task<> socks5_relay(net::connection a, net::connection b, duration idle) noexcept;

        // The names an association's datagrams go to, each looked up once
        // and its address used for a while (a client that sends to many
        // names makes no query per datagram), and the lookups of new names
        // bounded a second: a datagram past them is dropped
        struct Socks5UdpNames {
            struct Entry {
                std::string name;
                ip_address address;
                time_point until;
            };

            static constexpr size_t Max = 16;                      // the names kept
            static constexpr int LookupsPerSecond = 16;            // the lookups of new names a second
            static constexpr std::chrono::seconds Keep{30};        // how long a name's address is used

            // The address of a name kept and not yet stale
            SGCL_API optional<ip_address> find(std::string_view name, time_point now) const noexcept;

            // A name's address kept: in place of a stale entry or the one
            // that goes stale first when all Max are taken
            SGCL_API void keep(std::string name, const ip_address& a, time_point now);

            // Whether one more lookup is taken in this second
            SGCL_API bool may_look_up(time_point now) noexcept;

            std::vector<Entry> entries;
            time_point window;
            int lookups = 0;
        };

        // The UDP relay of an association (RFC 1928 §7): a datagram of the
        // client's, its head read, its target checked as a request's is
        // (allow on the text, allow_address on the address it goes to, a
        // name's after its lookup), sent on to its target; one from
        // anywhere else sent to the client with the head of its sender.
        // Ends with the TCP connection, or after idle_timeout without a
        // datagram either way
        SGCL_API async::task<> socks5_udp_relay(net::udp::socket u, net::connection control, tracked_ptr<Socks5ServerSettings> cfg, endpoint peer, endpoint client_hint) noexcept;

        // A BIND's wait for its peer: whether it still waits, and the bytes
        // the client sent with the request and during the wait (at most
        // Max: a client that sends more before its peer came ends the wait)
        struct Socks5BindWait {
            static constexpr size_t Max = 64 * 1024;
            std::atomic<bool> waiting = {true};
            std::string early;   // plain: a client's bytes before its peer came, at most Max (64 KB); taken by the BIND's frame once the wait ends, on every end (the peer, the client's end, the timeout, the server's close), so the record keeps none for the sweep: Socks5DroppedPlain.ABindsEarlyBytesLeaveNoPlainMemory, ABindWhosePeerNeverComesLeavesNoPlainMemory (DESIGN 886, 1388, 1413)
        };

        // The client's connection during a BIND's wait: its end, an error,
        // or bytes past Socks5BindWait::Max end the wait (`stop`); bytes
        // kept for the peer. The read the wait's end interrupts (a deadline
        // of now) ends it
        SGCL_API async::task<> socks5_bind_watch(net::connection c, async::stop_source stop, tracked_ptr<Socks5BindWait> wait) noexcept;

        SGCL_API async::task<bool> socks5_read_more(net::connection& c, std::string& buf) noexcept;

        // One client: the greeting, the authentication, the request, then
        // the relay of its command
        SGCL_API async::task<> socks5_serve(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::connection c) noexcept;

        // One client to its end, then its place given back: in the server's
        // list and count, and of its address (peer; none: it holds none)
        SGCL_API async::task<> socks5_serve_one(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::connection c, ip_address peer) noexcept;

        SGCL_API async::task<expected<void, io::error>> socks5_accept_loop(tracked_ptr<Socks5ServerImpl> s, tracked_ptr<Socks5ServerSettings> cfg, net::listener l) noexcept;
    }

    // A SOCKS5 server (RFC 1928): its clients' connections made from here
    // and relayed both ways — CONNECT to a target, BIND for a connection
    // that comes to it, UDP ASSOCIATE for datagrams — with no authentication
    // or a username and password (RFC 1929). A function of the program's
    // may make the connections out instead (dial: through an SSH
    // connection, as ssh -D does; BIND and UDP ASSOCIATE are then refused).
    // A handle of one word: copies share the connections; the fields are
    // read when serve is called.
    //
    //     net::socks5::server proxy;
    //     proxy.authenticate = [](const string& u, string_view p) { return u == "alice" && p == "secret"; };
    //     proxy.serve("127.0.0.1:1080");
    class socks5::server
    : public net::mixin::server<socks5::server> {
    public:
        using families = sgcl::families<net::family::server>;

        SGCL_API server();

        server(const server&) = default;
        server& operator=(const server&) = default;

        // Listens on the address ("127.0.0.1:1080") and serves until
        // shutdown() or close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        async::task<expected<void, io::error>> async_serve(const string& address) const noexcept {
            return _co_serve_address(_impl, _settings(), address);
        }

        // The connections of a listener the program made
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // Gracefully: the listeners closed, the relays in progress left to
        // end by themselves; returns when they have
        async::task<> async_shutdown() const noexcept {
            return _co_shutdown(_impl);
        }

        // At once: every listener and connection closed; the server stays
        // closed (a serve after it ends with server_closed), as after shutdown()
        SGCL_API void close() const;

        // The clients being served
        SGCL_API size_t connections() const noexcept;

        function<bool(const string& username, string_view password)> authenticate;     // set: username and password required (RFC 1929), the password as sent, a view read for the call (the server zeroes its bytes after it; a program keeping it writes crypto::secret_text(password)); empty: no authentication, and with clients empty too no client served unless allow_anonymous
        function<bool(const endpoint& client, const string& target)> allow;            // each request's target ("host:port") as the client wrote it, and each UDP datagram's; refused: REP 2, the datagram dropped; empty: every one
        function<bool(const endpoint& target)> allow_address;                          // each address reached from here (CONNECT's, a name's after its lookup; each UDP datagram's; the peer a BIND takes); refused: REP 2, the datagram dropped, the peer closed; set, the unspecified address (0.0.0.0 or ::, which reaches this machine) refused first; not asked of the connections of dial; empty: every one
        net::ip_set clients;                                  // the clients served (by address; a unix socket's never); others closed at once; empty: every one that authenticate lets in, none without it unless allow_anonymous
        function<async::task<expected<net::connection, io::error>>(string target, async::stop_token stop)> dial;   // the connections out; empty: TCP from here
        bool bind = true;                                     // BIND taken (without dial)
        bool udp = true;                                      // UDP ASSOCIATE taken (without dial)
        duration timeout = std::chrono::seconds(30);          // the handshake, the connection out, a BIND's wait
        duration idle_timeout = std::chrono::minutes(10);     // a relay silent both ways that long, or a write to a side that does not read stalled that long, ended; so is a UDP association without a datagram that long; zero: none
        size_t max_connections = 1000;                        // the clients served at once; past it a client is closed at once; zero: none
        function<void(const string&)> on_error;               // a hook's exception, an accept's failure; none by default (a hook's exception then a line on stderr)
        size_t max_connections_per_address = 100;             // the clients one address holds at once (an IPv4-mapped address its IPv4 one; a unix socket's in none); past it closed at once, after max_connections; zero: none
        // With neither authenticate nor clients set: false (the default)
        // answers every client's greeting 05 FF, no acceptable method (RFC
        // 1928 §3), and closes it, nothing read or relayed after; true
        // serves every client that reaches the server, an open proxy. With
        // either set it changes nothing
        bool allow_anonymous = false;

    private:
        friend struct detail::Socks5ServerAccess;

        SGCL_API tracked_ptr<detail::Socks5ServerSettings> _settings() const;

        SGCL_API static async::task<expected<void, io::error>> _co_serve_address(tracked_ptr<detail::Socks5ServerImpl> s, tracked_ptr<detail::Socks5ServerSettings> cfg, string address) noexcept;

        SGCL_API static async::task<> _co_shutdown(tracked_ptr<detail::Socks5ServerImpl> s) noexcept;

        tracked_ptr<detail::Socks5ServerImpl> _impl;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::socks5::server) == 264);
    static_assert(alignof(sgcl::net::socks5::server) == 8);
}
#endif
// ABI layout end

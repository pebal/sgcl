//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/clock.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/datagram_socket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <netinet/in.h>

namespace sgcl::inline v1::net {
    namespace detail { using namespace sgcl::detail; }
    // The flag of a listener shared with other processes (SO_REUSEPORT):
    // tcp::listen(":8080", net::reuse_port) in each, and the kernel
    // spreads the connections among them
    struct reuse_port_t {
        explicit reuse_port_t() = default;
    };

    inline constexpr reuse_port_t reuse_port{};

    namespace detail {
        // The addresses of a host on this thread (src/net/detail/system_resolver.cpp; dns.h's too)
        SGCL_API expected<vector<ip_address>, io::error> lookup_now(std::string_view host) noexcept;

        // RFC 8305 §5: the Connection Attempt Delay, 250 ms recommended
        inline constexpr std::chrono::milliseconds AttemptDelay{250};

        // One attempt to connect: what the race runs for each address,
        // replaceable in a test
        using DialOne = function<async::task<expected<connection, io::error>>(endpoint, async::stop_token)>;

        // "host:port" with a numeric port; the host may be empty (":80")
        struct Target {
            string host;
            uint16_t port = 0;
        };

        SGCL_INLINE_HOT expected<Target, io::error> parse_target(std::string_view address, const char* op) noexcept {
            auto hp = split_host_port(address);
            if (!hp) {
                return fail(net_error(errc::invalid_address, op, string(address)));
            }
            auto port = parse_port(hp->port);
            if (!port) {
                return fail(net_error(errc::invalid_address, op, string(address)));
            }
            return Target{string(hp->host), *port};
        }

        // RFC 8305 §4: the addresses of the two families taken in turns,
        // the first family the first address's, each family in the
        // resolver's order
        SGCL_API vector<endpoint> interleave(const vector<ip_address>& addresses, uint16_t port) noexcept;

        SGCL_INLINE_HOT int family_of(const endpoint& e) noexcept {
            return e.address().unmap().is_v4() ? AF_INET : AF_INET6;
        }

        // A socket of the family, ready for the module: non-blocking,
        // close-on-exec, no SIGPIPE; -1 and errno on failure
        SGCL_API int open_socket(int family, int type) noexcept;

        // A simulated network installed (simulated_network.h): what makes
        // a TCP connection or listener goes to it while one is. One
        // acquire load where a socket would be made, nothing per read or
        // write; null when none is installed
        struct SimStreamHooks {
            async::task<expected<connection, io::error>> (*dial)(endpoint to, async::stop_token stop);
            expected<listener, io::error> (*listen)(const endpoint& at, bool reuse_port, const string& address);
        };

        SGCL_API extern constinit std::atomic<const SimStreamHooks*> sim_stream;

        // The first step of a TCP connect: the socket, its connection
        // object (which owns the descriptor from here on) and connect();
        // `pending` when the kernel answered EINPROGRESS
        struct Connecting {
            tracked_ptr<SocketConn> conn;
            bool pending = false;
        };

        SGCL_API expected<Connecting, io::error> start_connect(const endpoint& to, const char* op) noexcept;

        SGCL_API expected<connection, io::error> finish_connect(Connecting& c, int e, const char* op, const endpoint& to) noexcept;

        // One TCP connection to the endpoint, on this thread
        SGCL_API expected<connection, io::error> dial_tcp(const endpoint& to);

        // The same from a task; the stop ends it with ECANCELED and
        // closes the socket
        SGCL_API async::task<expected<connection, io::error>> _co_dial_tcp(endpoint to, async::stop_token stop) noexcept;

        // The race of RFC 8305 §5: an attempt started for the first
        // address, the next one `delay` later or as soon as one fails,
        // the first to connect the winner, the others stopped (their
        // token, a child of the caller's) and a connection that comes
        // after the winner's closed. The error of the earliest attempt
        // when every one fails, as Go reports; ECANCELED for the
        // caller's stop, ETIMEDOUT for the deadline. The race's state is the
        // library's (src/net/socket.cpp)
        struct Race;

        SGCL_API async::task<void> race_attempt(tracked_ptr<Race> race, size_t index, endpoint to, async::stop_token stop, DialOne dial) noexcept;

        // The race over: the attempts still running stopped, the
        // connections that came meanwhile closed
        SGCL_API void end_race(Race& race, async::stop_source& attempts);

        // One attempt's failure as a part of the race's error: where it went
        // and why, without the operation ("[::1]:80: Connection refused")
        SGCL_API std::string attempt_failure(const io::error& e) noexcept;

        // The error of a race every attempt of which failed: the earliest
        // attempt's code (as Go reports it), and every attempt in the
        // text, in the order they were made, so that a name that gave one
        // address is told from one whose every address failed:
        //   dial tcp localhost:80 (every address failed: [::1]:80: Connection refused; 127.0.0.1:80: Connection refused): Connection refused
        //   dial tcp localhost:80 (its only address: [::1]:80: Connection refused): Connection refused
        SGCL_API io::error every_attempt_failed(const vector<optional<io::error>>& failures, const string& what) noexcept;

        SGCL_API async::task<expected<connection, io::error>> dial_race(vector<endpoint> targets, async::stop_token stop, time_point deadline, std::chrono::nanoseconds delay, DialOne dial, string what) noexcept;

        // A rule on the addresses a dial may reach (a proxy's
        // allow_address): asked of each address of the target, a name's
        // after its lookup, a number's as written, before an attempt is
        // made to it; empty: every address. Under a rule the unspecified
        // address (0.0.0.0, ::) is refused before the rule is asked: a
        // connect to it reaches this machine (Linux, macOS), which a rule
        // of no loopback would not see
        using AddressRule = function<bool(const endpoint&)>;

        // Whether a rule lets the endpoint through
        SGCL_INLINE_HOT bool address_allowed(const endpoint& e, const AddressRule& allow_address) {
            return !e.address().unmap().is_unspecified() && allow_address(e);
        }

        // The endpoints a rule lets through, in their order
        SGCL_API vector<endpoint> allowed_endpoints(const vector<endpoint>& all, const AddressRule& allow_address);

        // "host:port" dialed: the name looked up (the stop and the
        // deadline apply to the lookup too), the addresses the rule lets
        // through raced; an empty host is this machine. Every address
        // refused by the rule: EACCES (std::errc::permission_denied),
        // nothing attempted. The check is on the addresses the sockets
        // connect to, so a name that resolves to a refused address (DNS
        // rebinding, localtest.me) is refused too
        SGCL_API async::task<expected<connection, io::error>> dial(string address, async::stop_token stop, time_point deadline, AddressRule allow_address) noexcept;

        SGCL_API async::task<expected<connection, io::error>> dial(string address, async::stop_token stop, time_point deadline) noexcept;

        // The address a listener or a bound socket takes: an empty host
        // is every address of both families (the IPv6 wildcard with
        // IPV6_V6ONLY off: dual stack, as Go); a name, its first IPv4
        // address, else its first
        SGCL_API expected<endpoint, io::error> pick_local(const Target& t, const vector<ip_address>& found) noexcept;

        // A socket bound to the endpoint (and listening, for a stream);
        // the IPv6 wildcard falls back to IPv4 on a system without IPv6
        SGCL_API expected<int, io::error> bind_socket(const endpoint& at, int type, bool reuse_port, const char* op, std::string_view what) noexcept;

        SGCL_API expected<listener, io::error> listen_tcp(std::string_view address, const vector<ip_address>& found, const Target& t, bool reuse_port) noexcept;

        // The addresses of a target's host for a listener or a UDP
        // socket: none needed for an empty host, the host itself when
        // it is numeric, the resolver's otherwise
        SGCL_INLINE_HOT expected<vector<ip_address>, io::error> local_addresses(const Target& t) noexcept {
            if (t.host.empty()) {
                return vector<ip_address>();
            }
            return lookup_now(t.host);
        }

        SGCL_API async::task<expected<vector<ip_address>, io::error>> _co_local_addresses(Target t) noexcept;

        // A unix socket at the path: dialed, or bound and listening
        SGCL_API expected<listener, io::error> listen_unix(const string& path) noexcept;

        SGCL_API expected<Connecting, io::error> start_connect_unix(const string& path) noexcept;

        SGCL_API expected<connection, io::error> finish_connect_unix(Connecting& c, int e, const string& path) noexcept;
    }

    // TCP: connections out (connect) and in (listen). An address is
    // "host:port": a name ("example.com:80"), an IPv4 address
    // ("10.0.0.1:80"), an IPv6 address in brackets ("[::1]:80"), or no host
    // (":80": this machine to connect, every address to listen). The port
    // is a number; service names are not looked up.
    //
    // connect looks the name up (dns) and races the addresses as RFC 8305
    // has it (happy eyeballs): the families in turns, the next attempt 250
    // ms after the last or at once when it fails, the first connection the
    // one returned, the others stopped. A timeout bounds the whole of it
    // (ETIMEDOUT), a stop token ends it (ECANCELED). A connection has
    // Nagle's algorithm off and keep-alive probes after fifteen seconds,
    // as in Go. The blocking forms of a connect by name run the race on the
    // scheduler and wait for it: from a thread, as task::join is (a task
    // co_awaits async_connect); connect(endpoint) is the one blocking call
    // with no race, and serves anywhere.
    //
    // listen binds the address with SO_REUSEADDR, listens with the
    // system's backlog, and for no host takes the IPv6 wildcard with
    // IPV6_V6ONLY off, one socket for both families, as Go; the
    // reuse_port flag lets other processes listen on the same port.
    struct tcp {
        using families = sgcl::families<net::family::transport>;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& address);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(const string& address) noexcept;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& address, async::stop_token stop);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(const string& address, async::stop_token stop) noexcept;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& address, duration timeout);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(const string& address, duration timeout) noexcept;

        // To the endpoint as it is: no lookup, no race
        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const net::endpoint& to);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(const net::endpoint& to) noexcept;

        // `listen(...)` on this thread, `co_await async_listen(...)` in a task
        SGCL_API static expected<net::listener, io::error> listen(string_view address) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> async_listen(const string& address) noexcept;

        // `listen(...)` on this thread, `co_await async_listen(...)` in a task
        SGCL_API static expected<net::listener, io::error> listen(string_view address, net::reuse_port_t flag) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> async_listen(const string& address, net::reuse_port_t flag) noexcept;

    private:
        SGCL_INLINE_HOT static expected<net::listener, io::error> _listen(std::string_view address, bool reuse_port) noexcept {
            auto t = net::detail::parse_target(address, "listen tcp");
            if (!t) {
                return net::detail::fail(t);
            }
            auto found = net::detail::local_addresses(*t);
            if (!found) {
                return net::detail::fail(found);
            }
            return net::detail::listen_tcp(address, *found, *t, reuse_port);
        }

        SGCL_API static async::task<expected<net::listener, io::error>> _async_listen(string address, bool reuse_port) noexcept;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API static expected<net::connection, io::error> _block_connect(const string& address);

        SGCL_API static expected<net::connection, io::error> _block_connect(const string& address, async::stop_token stop);

        SGCL_API static expected<net::connection, io::error> _block_connect(const string& address, duration timeout);

        SGCL_API static expected<net::connection, io::error> _block_connect(const net::endpoint& to);

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(const string& address) noexcept;

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(const string& address, async::stop_token stop) noexcept;

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(const string& address, duration timeout) noexcept;

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(const net::endpoint& to) noexcept;

        SGCL_API static expected<net::listener, io::error> _block_listen(std::string_view address) noexcept;

        SGCL_API static expected<net::listener, io::error> _block_listen(std::string_view address, net::reuse_port_t) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> _co_listen(const string& address) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> _co_listen(const string& address, net::reuse_port_t) noexcept;
    };

    namespace detail {
        class UdpImpl;

        // The module's way to make a udp::socket over its object, never a
        // public constructor
        struct UdpAccess;
    }

    // UDP: bind takes an address to receive on (":5353" every address of
    // both families, as tcp::listen); connect fixes the peer, so that send
    // and receive need no address and datagrams from anyone else are
    // dropped by the system. Neither waits on the network: the async forms
    // differ only in the lookup of a name.
    struct udp {
        // A datagram received: how many bytes the buffer got, from whom,
        // whether the datagram was longer than the buffer and cut
        // (MSG_TRUNC), and, on a socket of listen_multicast, the IP TTL
        // (IPv6: hop limit) it came with and the address it was sent to
        // (the group, or this host's unicast address). ttl is -1 on a
        // socket that never asked for it (bind, connect, a simulated
        // network's, a system that refused) and -2 when the socket asked
        // and the system gave none with the datagram; `to` is empty when
        // not known. A protocol of the link (multicast DNS, RFC 6762 §5.5,
        // §11) tells by a TTL of 255 that a datagram did not come through a
        // router, and by `to` whether a query was sent to it alone
        struct datagram {
            size_t size = 0;
            endpoint from;
            bool truncated = false;
            int ttl = -1;
            ip_address to;
        };

        // A UDP socket (udp::bind, udp::connect): datagrams to and from
        // any address, or, connected, to and from one. A datagram is sent
        // whole or not at all; one longer than the buffer is cut, and says
        // so. A handle of one word, as connection is: copies are the same
        // socket. (Its members that reach the socket's object are defined
        // below, after the object.) A socket of datagrams
        // (net::mixin::datagram_socket), as dtls::connection is
        class socket
        : public mixin::datagram_socket<socket> {
        public:
            using families = sgcl::families<net::family::datagram_socket>;

            socket() noexcept = default;   // no socket: every operation but operator bool and == throws std::logic_error

            // The next datagram into the buffer: its size, its sender, and
            // whether it was cut to fit
            // `receive_from(...)` on this thread, `co_await async_receive_from(...)` in a task
            SGCL_API expected<datagram, io::error> receive_from(span<byte> buffer) const;
            SGCL_API async::task<expected<datagram, io::error>> async_receive_from(const slice<byte>& buffer) const;

            // `send_to(...)` on this thread, `co_await async_send_to(...)` in a task
            SGCL_API expected<size_t, io::error> send_to(span<const byte> data, const endpoint& to) const;
            SGCL_API async::task<expected<size_t, io::error>> async_send_to(const slice<const byte>& data, const endpoint& to) const;

            // A socket from udp::connect: to and from its one peer
            // `receive(...)` on this thread, `co_await async_receive(...)` in a task
            SGCL_API expected<size_t, io::error> receive(span<byte> buffer) const;
            SGCL_API async::task<expected<size_t, io::error>> async_receive(const slice<byte>& buffer) const;

            // `send(...)` on this thread, `co_await async_send(...)` in a task
            SGCL_API expected<size_t, io::error> send(span<const byte> data) const;
            SGCL_API async::task<expected<size_t, io::error>> async_send(const slice<const byte>& data) const;

            SGCL_API expected<void, io::error> close() const;
            SGCL_API bool is_closed() const;
            SGCL_API endpoint local_endpoint() const;

            // The peer of a connected socket, empty otherwise
            SGCL_API endpoint remote_endpoint() const;

            // set_deadline: both directions (mixin::datagram_socket)
            SGCL_API void set_read_deadline(time_point t) const;
            SGCL_API void set_write_deadline(time_point t) const;
            SGCL_API time_point read_deadline() const;
            SGCL_API time_point write_deadline() const;

            // Multicast (RFC 1112, RFC 3376, RFC 3810; RFC 3678's calls):
            // the group joined and left on an interface (the system's
            // choice for none, or the zone of an IPv6 group), the group
            // from one source alone (source-specific, RFC 4607); and for
            // what the socket sends to a group, the interface it leaves
            // by, its TTL (hop limit) and whether this machine's own
            // members get it too. An IPv4 socket's options are IPv4's, an
            // IPv6 socket's (one of both families included) IPv6's
            SGCL_API expected<void, io::error> join_group(const ip_address& group, const network_interface& ifi = {}) const;
            SGCL_API expected<void, io::error> leave_group(const ip_address& group, const network_interface& ifi = {}) const;
            SGCL_API expected<void, io::error> join_source_group(const ip_address& group, const ip_address& source, const network_interface& ifi = {}) const;
            SGCL_API expected<void, io::error> leave_source_group(const ip_address& group, const ip_address& source, const network_interface& ifi = {}) const;
            SGCL_API expected<void, io::error> set_multicast_interface(const network_interface& ifi) const;
            SGCL_API expected<void, io::error> set_multicast_ttl(int ttl) const;
            SGCL_API expected<int, io::error> multicast_ttl() const;
            SGCL_API expected<void, io::error> set_multicast_loopback(bool on) const;
            SGCL_API expected<bool, io::error> multicast_loopback() const;

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return (bool)_impl;
            }

            SGCL_INLINE_HOT friend bool operator==(const socket& a, const socket& b) noexcept {
                return a._impl == b._impl;
            }

        private:
            friend struct detail::UdpAccess;

            SGCL_INLINE_HOT explicit socket(const tracked_ptr<detail::UdpImpl>& impl) noexcept
            : _impl(impl) {
            }

            // The handle's word, for the atomics (core/detail/handle_word.h)
            friend struct sgcl::detail::HandleWord;

            SGCL_INLINE_HOT socket(sgcl::detail::FromWord, const tracked_ptr<detail::UdpImpl>& w) noexcept
            : _impl(w) {
            }

            SGCL_INLINE_HOT tracked_ptr<detail::UdpImpl>& _handle_word() noexcept {
                return _impl;
            }

            SGCL_INLINE_HOT const tracked_ptr<detail::UdpImpl>& _handle_word() const noexcept {
                return _impl;
            }

            // The socket, or the logic_error of an empty handle: the one
            // test of the word every operation loads (DESIGN 1100)
            SGCL_API detail::UdpImpl& _get() const;
            SGCL_API static async::task<expected<size_t, io::error>> _receive_size(tracked_ptr<detail::UdpImpl> impl, slice<byte> buffer) noexcept;

            tracked_ptr<detail::UdpImpl> _impl;
        };

        // `bind(...)` on this thread, `co_await async_bind(...)` in a task
        static expected<udp::socket, io::error> bind(string_view address) noexcept;
        SGCL_API static async::task<expected<udp::socket, io::error>> async_bind(const string& address) noexcept;

        // `udp::connect(...)` on this thread, `co_await udp::async_connect(...)` in a task
        static expected<udp::socket, io::error> connect(string_view address) noexcept;
        SGCL_API static async::task<expected<udp::socket, io::error>> async_connect(const string& address) noexcept;

        // A socket that receives a multicast group's datagrams: "group:port"
        // ("239.1.2.3:5000", "[ff02::1%lo0]:5000"), the group's family's
        // wildcard bound at the port with SO_REUSEADDR and SO_REUSEPORT,
        // so that other sockets and processes may listen on it too, and
        // the group joined on the interface (none: the system's choice, or
        // the IPv6 group's zone), which is also the one it sends by: Go's
        // net.ListenMulticastUDP. It never waits, so it has no task form
        SGCL_API static expected<udp::socket, io::error> listen_multicast(string_view group, const network_interface& ifi = {}) noexcept;

    private:
        SGCL_API static async::task<expected<udp::socket, io::error>> _async_bind(string address) noexcept;
        SGCL_API static async::task<expected<udp::socket, io::error>> _async_connect(string address) noexcept;
    };

    namespace detail {
        // The option and the control message of an IPv6 datagram's hop
        // limit (RFC 3542 §6.3): macOS declares them only for a program
        // that defines __APPLE_USE_RFC_3542 before its includes, so their
        // values (<netinet6/in6.h>) are written here
#if defined(IPV6_RECVHOPLIMIT) && defined(IPV6_HOPLIMIT)
        inline constexpr int UdpRecvHopLimit = IPV6_RECVHOPLIMIT;
        inline constexpr int UdpHopLimitMessage = IPV6_HOPLIMIT;
#elif defined(__APPLE__)
        inline constexpr int UdpRecvHopLimit = 37;
        inline constexpr int UdpHopLimitMessage = 47;
#else
        inline constexpr int UdpRecvHopLimit = -1;      // none: an IPv6 socket is not asked (ask_ttl false)
        inline constexpr int UdpHopLimitMessage = -1;
#endif

        // The destination of a datagram (RFC 6762 §5.5: a query sent to
        // this host's unicast address from off the link is ignored). IPv6:
        // IPV6_RECVPKTINFO, the message IPV6_PKTINFO holding in6_pktinfo,
        // the address its first 16 bytes (RFC 3542 §6.1; macOS's values,
        // declared only under __APPLE_USE_RFC_3542, written here). IPv4:
        // IP_PKTINFO (Linux, macOS), in_pktinfo with the header's
        // destination at byte 8 after the interface's index and the local
        // address; or IP_RECVDSTADDR (the BSDs), an in_addr
#if defined(IPV6_RECVPKTINFO) && defined(IPV6_PKTINFO)
        inline constexpr int UdpRecvPktinfo6 = IPV6_RECVPKTINFO;
        inline constexpr int UdpPktinfo6Message = IPV6_PKTINFO;
#elif defined(__APPLE__)
        inline constexpr int UdpRecvPktinfo6 = 61;
        inline constexpr int UdpPktinfo6Message = 46;
#else
        inline constexpr int UdpRecvPktinfo6 = -1;
        inline constexpr int UdpPktinfo6Message = -1;
#endif
#if defined(IP_PKTINFO)
        inline constexpr int UdpRecvDestination4 = IP_PKTINFO;
        inline constexpr int UdpDestination4Message = IP_PKTINFO;
        inline constexpr size_t UdpDestination4Offset = 8;
#elif defined(IP_RECVDSTADDR)
        inline constexpr int UdpRecvDestination4 = IP_RECVDSTADDR;
        inline constexpr int UdpDestination4Message = IP_RECVDSTADDR;
        inline constexpr size_t UdpDestination4Offset = 0;
#else
        inline constexpr int UdpRecvDestination4 = -1;
        inline constexpr int UdpDestination4Message = -1;
        inline constexpr size_t UdpDestination4Offset = 0;
#endif

        // A UDP socket's object; its operations virtual, so that a socket
        // of a simulated network (simulated_network.h) is one too
        class UdpImpl;   // src/net/socket_state.h (the library's alone)

        struct UdpAccess {
            SGCL_INLINE_HOT static udp::socket make(const tracked_ptr<UdpImpl>& impl) noexcept {
                return udp::socket(impl);
            }

            // The socket's object, for the module's own options of it
            // (multicast DNS's unicast TTL)
            SGCL_INLINE_HOT static UdpImpl& impl(const udp::socket& s) noexcept {
                assert(s._impl && "an empty net::udp::socket");
                return *s._impl;
            }
        };

        // A simulated network installed (simulated_network.h): what makes
        // a UDP socket goes to it while one is; null when none is
        struct SimDatagramHooks {
            expected<udp::socket, io::error> (*bind)(const endpoint& at, const string& address);
            expected<udp::socket, io::error> (*connect)(const endpoint& to, const string& address);
            expected<udp::socket, io::error> (*listen_multicast)(const endpoint& group, const string& text);
        };

        SGCL_API extern constinit std::atomic<const SimDatagramHooks*> sim_datagram;

        SGCL_API expected<udp::socket, io::error> bind_udp(std::string_view address, const vector<ip_address>& found, const Target& t) noexcept;

        // A UDP socket connected to `to` (the system picks the local
        // port); `address` names it in an error
        SGCL_API expected<udp::socket, io::error> connect_udp_to(const endpoint& to, std::string_view address) noexcept;

        SGCL_API expected<udp::socket, io::error> connect_udp(std::string_view address, const vector<ip_address>& found, uint16_t port) noexcept;
    }

    // --- udp::socket, over its object ---------------------------------------

    // 0 to 255 (RFC 1112's TTL, RFC 3493's hop limit), else EINVAL








    // --- udp's functions ------------------------------------------------------

    SGCL_INLINE_HOT expected<udp::socket, io::error> udp::bind(string_view address) noexcept {
        auto t = net::detail::parse_target(address, "bind udp");
        if (!t) {
            return net::detail::fail(t);
        }
        auto found = net::detail::local_addresses(*t);
        if (!found) {
            return net::detail::fail(found);
        }
        return net::detail::bind_udp(address, *found, *t);
    }

    SGCL_INLINE_HOT expected<udp::socket, io::error> udp::connect(string_view address) noexcept {
        auto t = net::detail::parse_target(address, "dial udp");
        if (!t) {
            return net::detail::fail(t);
        }
        auto found = t->host.empty() ? expected<vector<ip_address>, io::error>(vector<ip_address>{ip_address::loopback_v4()}) : net::detail::lookup_now(t->host);
        if (!found) {
            return net::detail::fail(found);
        }
        return net::detail::connect_udp(address, *found, t->port);
    }

    // Stream sockets in the file system (AF_UNIX): connect to the path a
    // listener made; listen creates the socket's file (an error when
    // something is at the path already, as in Go), and the listener's
    // close() removes it. A path is at most 103 bytes on macOS (107 on
    // Linux). Descriptors pass over such a connection with its own
    // send_descriptors and receive_descriptors. `unix_domain` and not
    // `unix`: `unix` is a macro in the GNU modes of GCC and Clang on Linux.
    struct unix_domain {
        using families = sgcl::families<net::family::transport>;

        // `connect(...)` on this thread, `co_await async_connect(...)` in a task
        SGCL_API static expected<net::connection, io::error> connect(const string& path);

        SGCL_API static async::task<expected<net::connection, io::error>> async_connect(const string& path) noexcept;

        // `listen(...)` on this thread, `co_await async_listen(...)` in a task
        SGCL_API static expected<net::listener, io::error> listen(const string& path) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> async_listen(const string& path) noexcept;

    private:
        SGCL_API static async::task<expected<net::connection, io::error>> _async_connect(string path) noexcept;

        SGCL_API static async::task<expected<net::listener, io::error>> _async_listen(string path) noexcept;

        // the two halves of the operations above: a thread's and a task's
        SGCL_API static expected<net::connection, io::error> _block_connect(const string& path);

        SGCL_API static async::task<expected<net::connection, io::error>> _co_connect(const string& path) noexcept;

        SGCL_API static expected<net::listener, io::error> _block_listen(const string& path) noexcept;

        // Nothing to wait for: the task form of listen, for symmetry
        SGCL_API static async::task<expected<net::listener, io::error>> _co_listen(const string& path) noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::udp::datagram) == 80);
    static_assert(alignof(sgcl::net::udp::datagram) == 8);
    static_assert(sizeof(sgcl::net::udp::socket) == 8);
    static_assert(alignof(sgcl::net::udp::socket) == 8);
}
#endif
// ABI layout end

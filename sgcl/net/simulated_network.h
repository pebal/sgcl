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
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/task_local.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/crash_kind.h>

#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net {
    // A network in memory for tests, deterministic: hosts with addresses
    // and names, TCP connections and listeners, UDP sockets with
    // multicast, and between every two hosts a path with its latency,
    // jitter, bandwidth, datagram loss, duplication and reordering, which
    // partitions cut and heals restore. Installed, it is where the
    // module's calls go — tcp::connect and listen, udp::bind and connect,
    // dns::lookup, and everything built on them (HTTP, TLS, WebSocket,
    // MQTT, SMTP...) — so the code under test runs as it is. A task runs
    // on a host through host::run, and the tasks it starts with it; the
    // rest of the program (the test's own thread) is the main host.
    //
    // Every delay is a point of the module's clock, so under an
    // async::manual_clock a minute of latencies and timeouts takes no
    // real time (manual_clock::run moves the time by itself), and every
    // random draw is a hash of the seed and of the sender's count of
    // what it sent: the same test gives the same arrivals, losses and
    // timeouts on every run. Go's synctest has the time alone;
    // FoundationDB's simulation and Rust's turmoil have the network, the
    // latter through types of its own the code under test must use.
    //
    // Like manual_clock, an object of a scope: install() at the top of a
    // test, the destructor uninstalls; one installed at a time. Hosts are
    // handles of one word.
    namespace detail {
        struct SimNet;
        struct SimHost;
        struct SimHostAccess;   // the host under a handle, for sgcl::sim's machines
    }

    class simulated_network {
    public:
        // The conditions of a path, one direction: what every segment of
        // a stream and every datagram from one host to another goes
        // through. A stream is reliable and in order: loss, duplication
        // and reordering are the datagrams'
        struct link {
            duration latency = duration::zero();          // one way
            duration jitter = duration::zero();           // up to this added to each, uniformly
            uint64_t bandwidth = 0;                       // bytes a second, shared by the path; 0: no limit
            double loss = 0.0;                            // the share of datagrams lost
            double duplicate = 0.0;                       // the share of datagrams delivered twice
            double reorder = 0.0;                         // the share of datagrams held back by reorder_delay
            duration reorder_delay = 10 * millisecond;
        };

        struct options {
            uint64_t seed = 1;                            // every random draw comes from it
            link default_link;                            // between two hosts with no link set
            size_t buffer = 256 * 1024;                   // a connection's direction, a UDP socket's queue
            duration connect_timeout = 75 * second;       // a connect across a partition, or to a full backlog, gives up after it
        };

        // What went through the network since it was made
        struct statistics {
            uint64_t connections = 0;   // connections made
            uint64_t refused = 0;       // connects refused: no listener (a full backlog drops the SYN, which is sent again)
            uint64_t bytes = 0;         // stream bytes written
            uint64_t datagrams = 0;     // datagrams sent, one per receiver of a multicast
            uint64_t lost = 0;          // datagrams lost: the loss, a partition, no socket, a full queue
            uint64_t duplicated = 0;    // datagrams delivered twice
            uint64_t reordered = 0;     // datagrams held back
        };

        class host;

        // A network with the main host alone, "main" at 10.0.0.1, and the
        // options' links, not yet installed
        SGCL_API simulated_network();
        SGCL_API explicit simulated_network(const options& o);
        SGCL_API simulated_network(const simulated_network&) = delete;
        simulated_network& operator=(const simulated_network&) = delete;
        ~simulated_network();

        // The module's TCP, UDP and lookups go to this network from now on
        SGCL_API void install() noexcept;

        // ... to the system's again; the connections made stay as they are
        SGCL_API void uninstall() noexcept;
        SGCL_API bool installed() const noexcept;

        // A host: its name (looked up without case) and its address,
        // 10.0.0.2, 10.0.0.3, ... in order when none is given;
        // std::invalid_argument for a name or an address taken, an empty
        // name, an address that cannot be a host's (loopback, unspecified,
        // multicast)
        SGCL_API host add_host(string_view name);
        SGCL_API host add_host(string_view name, const ip_address& address);

        // Where code runs that runs on no host of the network
        SGCL_API host main_host() const noexcept;

        // The conditions between two hosts: both ways the same, or each
        // its own; a host with itself is its loopback, without delay
        // until set. Here and in the partitions and heals below, an empty
        // host is the logic_error of an empty handle and a host of another
        // network std::invalid_argument, at the call, nothing changed
        SGCL_API void set_link(const host& a, const host& b, const link& l);
        SGCL_API void set_link(const host& a, const host& b, const link& a_to_b, const link& b_to_a);

        // Partitions: what is sent across a cut from then on waits (a
        // stream's bytes, a connect) or is lost (a datagram); what was on
        // its way arrives
        SGCL_API void partition(const host& a, const host& b);
        SGCL_API void partition_one_way(const host& from, const host& to);
        SGCL_API void isolate(const host& h);

        // The cuts undone: the bytes held leave now, in order, the connects
        // waiting go on. Every cut; the two hosts'; h's isolation and its cuts
        SGCL_API void heal();
        SGCL_API void heal(const host& a, const host& b);
        SGCL_API void heal(const host& h);

        SGCL_API statistics get_statistics() const noexcept;

    private:
        // A host of this network, else the logic_error of an empty host or
        // std::invalid_argument for another network's (DESIGN 1100)
        SGCL_API void _ours(const host& h) const;
        SGCL_API void _ours(const host& a, const host& b) const;

        tracked_ptr<detail::SimNet> _net;
    };

    // A host of a simulated network: a handle of one word, copies the same host
    class simulated_network::host {
    public:
        host() noexcept = default;   // no host: every operation but operator bool and == throws std::logic_error

        SGCL_API string name() const;
        SGCL_API ip_address address() const;

        // t run on this host: its connects, listens, binds and lookups
        // are the host's, and so are those of every task it starts
        template<class T>
        async::task<T> run(async::task<T> t) const;

        // The host taken down (DESIGN 531, 609). A process crash: the
        // system closes the host's sockets, as at a process's end (a peer
        // reads the end, or ECONNRESET where its bytes were unread there,
        // a latency later), its listeners are gone (a connect is refused).
        // A power loss: the host goes silent (a segment or a connect to it
        // waits, then times out; nothing comes back), and what it had on
        // its way out is lost. Both free its ports
        SGCL_API void crash(io::crash_kind k = io::crash_kind::power) const;

        // Up again with no sockets; after a power loss a connection of
        // before is reset at its next segment (the peer reads ECONNRESET)
        SGCL_API void restart() const;

        // Whether the host is up (not down since a power loss)
        SGCL_API bool is_up() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_host;
        }

        SGCL_INLINE_HOT friend bool operator==(const host& a, const host& b) noexcept {
            return a._host == b._host;
        }

    private:
        friend class simulated_network;
        friend struct detail::SimHostAccess;

        SGCL_INLINE_HOT explicit host(const tracked_ptr<detail::SimHost>& h) noexcept
        : _host(h) {
        }

        // The host, or the logic_error of an empty handle: the one test
        // of every operation (DESIGN 1100)
        const tracked_ptr<detail::SimHost>& _held() const {
            return io::detail::held(_host, "net::simulated_network::host");
        }

        tracked_ptr<detail::SimHost> _host;
    };

    namespace detail {
        inline constexpr size_t SimSegment = 16 * 1024;     // the most bytes of one segment of a stream over a path with a bandwidth or a jitter
        inline constexpr size_t SimPiece = 256 * 1024;      // over one without: what arrives at one time anyway
        inline constexpr size_t SimBacklog = 128;           // the connections a listener holds not yet accepted
        inline constexpr size_t SimMaxDatagram = 65507;     // IPv4's largest UDP payload
        inline constexpr uint16_t SimFirstPort = 49152;     // the ephemeral ports, as IANA has them

        // splitmix64's finalizer: the draws are hashes of what names them,
        // not a sequence, so one sender's draws do not depend on another's
        SGCL_INLINE_HOT constexpr uint64_t sim_mix(uint64_t x) noexcept {
            x += 0x9e3779b97f4a7c15ull;
            x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
            x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
            return x ^ (x >> 31);
        }

        SGCL_INLINE_HOT constexpr uint64_t sim_draw(uint64_t seed, uint64_t sender, uint64_t n, uint64_t salt) noexcept {
            return sim_mix(seed ^ sim_mix(sender ^ sim_mix(n * 16 + salt)));
        }

        // [0, 1)
        SGCL_INLINE_HOT constexpr double sim_unit(uint64_t r) noexcept {
            return double(r >> 11) * 0x1.0p-53;
        }

        // A span of up to `limit`, uniformly: r modulo the number of
        // nanosecond spans from 0 to limit, at most 2^63, counted in
        // uint64_t (n + 1 in int64_t overflows at duration::max())
        SGCL_INLINE_HOT constexpr duration sim_span(uint64_t r, duration limit) noexcept {
            int64_t n = limit.nanoseconds();
            return n > 0 ? duration(std::chrono::nanoseconds(int64_t(r % (uint64_t(n) + 1)))) : duration::zero();
        }

        // `size` bytes at `bandwidth` bytes a second, rounded up
        SGCL_INLINE_HOT constexpr duration sim_transmission(size_t size, uint64_t bandwidth) noexcept {
            if (bandwidth == 0 || size == 0) {
                return duration::zero();
            }
            unsigned __int128 ns = ((unsigned __int128)size * 1000000000u + bandwidth - 1) / bandwidth;
            return duration(std::chrono::nanoseconds(ns > (unsigned __int128)INT64_MAX ? INT64_MAX : int64_t(ns)));
        }

        // The wakes of a call under the network's lock, made once it is let
        // go of (src/net/simulated_network_state.h, the library's alone)
        class SimWakes;

        // One direction between two hosts: its conditions, whether it is
        // cut, and until when it is busy sending (the bandwidth)
        struct SimPath {
            simulated_network::link conditions;
            bool cut = false;
            time_point busy_until;
        };

        // A segment of a stream on its way: its bytes, how many of them
        // the reader took, when it arrives (held: across a cut, until the heal)
        struct SimBytes {
            vector<byte> bytes;
            size_t taken = 0;
            time_point arrival;
            bool held = false;
        };

        // One direction of a connection
        struct SimPipe;   // src/net/simulated_network_state.h (the library's alone)

        // A direction done with: its reader closed and its writer finished
        // (closed or reset)
        SGCL_API bool sim_pipe_gone(const SimPipe& p) noexcept;

        class SimUdp;
        class SimListener;

        struct SimHost;   // src/net/simulated_network_state.h (the library's alone)

        struct SimNet;   // src/net/simulated_network_state.h (the library's alone)

        // A name as the network compares it: lower case, a trailing dot gone
        SGCL_API std::string sim_lower(std::string_view name);

        // The loopback of an address's family
        SGCL_INLINE_HOT ip_address sim_loopback_of(const ip_address& a) noexcept {
            return a.unmap().is_v4() ? ip_address::loopback_v4() : ip_address::loopback_v6();
        }

        // The address a host speaks from to `to`: its loopback for its own
        // loopback (or the unspecified address), else its address
        SGCL_API ip_address sim_source(const SimHost& h, const ip_address& to) noexcept;

        // Whether an address bound takes what is sent to `to`: the
        // unspecified address of IPv6 everything (dual stack), of IPv4 the
        // IPv4 addresses, any other the address itself
        SGCL_INLINE_HOT bool sim_takes(const ip_address& bound, const ip_address& to) noexcept {
            ip_address b = bound.unmap(), t = to.unmap();
            if (b.is_unspecified()) {
                return b.is_v6() || t.is_v4() || t.is_unspecified();
            }
            if (t.is_unspecified()) {
                return b.is_loopback() && b.is_v4() == t.is_v4();
            }
            return b == t;
        }

        // Whether two bound addresses overlap at one port
        SGCL_INLINE_HOT bool sim_overlap(const ip_address& a, const ip_address& b) noexcept {
            return sim_takes(a, b) || sim_takes(b, a) || a.unmap() == b.unmap();
        }

        // Whether an address may be bound on a host: its own, its
        // loopback, the unspecified
        SGCL_API bool sim_local(const SimHost& h, const ip_address& a) noexcept;

        // The installed network: the root that keeps it, and the lock of an install
        SGCL_API std::mutex& sim_install_lock();

        SGCL_API root_ptr<SimNet>& sim_installed();

        // The host a task runs on (host::run sets it, the tasks it starts inherit it)
        SGCL_API extern constinit sgcl::async::task_local<tracked_ptr<SimHost>> sim_current_host;

        // The network installed and the host of the calling code: the
        // task's, when it is of this network, else the main host
        struct SimHere {
            tracked_ptr<SimNet> net;
            tracked_ptr<SimHost> host;
        };

        SGCL_API SimHere sim_here();

        // One end of a connection
        class SimConn;   // src/net/simulated_network_state.h (the library's alone)

        // A listener: the connections a dial puts in its backlog
        class SimListener;   // src/net/simulated_network_state.h (the library's alone)

        // A datagram on its way or queued: its bytes, its sender, when it arrives
        struct SimDatagram {
            vector<byte> bytes;
            endpoint from;
            time_point arrival;
            uint64_t order = 0;
        };

        // A UDP socket
        class SimUdp;   // src/net/simulated_network_state.h (the library's alone)

        // Under the lock: one datagram from a socket to one on a host, through the path
        SGCL_API void sim_send_one(SimNet& n, SimUdp& from, const endpoint& source, SimHost& to_host, SimUdp& to, const slice<const byte>& data, SimWakes& wakes);



        // Under the lock: a free port of a host's TCP (or UDP), from the
        // next ephemeral one in turn; 0 when none is left
        SGCL_API uint16_t sim_free_port(SimHost& h, bool tcp);

        // The wait of a connect's packet across a path: until the path is
        // open (a cut held, the topology's signal awaited), then its
        // latency. 0, or ECANCELED for the stop, ETIMEDOUT past give_up
        SGCL_API async::task<int> sim_cross(tracked_ptr<SimNet> net, tracked_ptr<SimHost> from, tracked_ptr<SimHost> to, async::stop_token stop, time_point give_up) noexcept;

        // Under the lock: the directions done with dropped from a host's list
        SGCL_API void sim_prune_pipes(SimHost& h);

        // Under the lock: a client port of the host's TCP that no live
        // connection it dialed has (nor a listener): `want` when it is free
        // (a SYN sent again keeps its port), else the next ephemeral one in
        // turn; the connections done with dropped from its list; 0 when none
        // is left
        SGCL_API uint16_t sim_free_client_port(SimHost& h, uint16_t want = 0);

        // The SYN's first retransmission after a drop (a full backlog), doubling after each, as Linux's
        inline constexpr std::chrono::seconds SimSynRetry{1};

        // A TCP connect through the network: the SYN across the path, the
        // listener's backlog, the SYN-ACK back. No listener: the RST back,
        // ECONNREFUSED; a full backlog drops the SYN, which is sent again 1,
        // 2, 4... seconds later until connect_timeout (ETIMEDOUT), as a
        // kernel does
        SGCL_API async::task<expected<connection, io::error>> sim_dial(endpoint to, async::stop_token stop) noexcept;

        // A TCP listener on the calling code's host
        SGCL_API expected<listener, io::error> sim_listen(const endpoint& at, bool reuse_port, const string& address) noexcept;

        // Under the lock: a socket made and registered, its port free
        SGCL_API expected<udp::socket, io::error> sim_udp_socket(const SimHere& here, const endpoint& local, const endpoint& remote, bool shared, const char* op, const string& address);

        SGCL_API expected<udp::socket, io::error> sim_bind(const endpoint& at, const string& address);

        SGCL_API expected<udp::socket, io::error> sim_udp_connect(const endpoint& to, const string& address);

        SGCL_API expected<udp::socket, io::error> sim_listen_multicast(const endpoint& group, const string& text);

        // The names of the network: its hosts' and localhost
        SGCL_API expected<vector<ip_address>, io::error> sim_lookup_name(const string& name);

        SGCL_API async::task<expected<connection, io::error>> sim_dial_hook(endpoint to, async::stop_token stop);

        inline constexpr SimStreamHooks sim_stream_table = {&sim_dial_hook, &sim_listen};
        inline constexpr SimDatagramHooks sim_datagram_table = {&sim_bind, &sim_udp_connect, &sim_listen_multicast};
    }

    // --- simulated_network ------------------------------------------------

    inline simulated_network::simulated_network()
    : simulated_network(options()) {
    }



    inline simulated_network::~simulated_network() {
        uninstall();
    }













    inline void simulated_network::set_link(const host& a, const host& b, const link& l) {
        set_link(a, b, l, l);
    }

















    // --- simulated_network::host -------------------------------------------





    template<class T>
    async::task<T> simulated_network::host::run(async::task<T> t) const {
        return detail::sim_current_host.with(_held(), std::move(t));
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::simulated_network) == 8);
    static_assert(alignof(sgcl::net::simulated_network) == 8);
    static_assert(sizeof(sgcl::net::simulated_network::link) == 56);
    static_assert(alignof(sgcl::net::simulated_network::link) == 8);
    static_assert(sizeof(sgcl::net::simulated_network::options) == 80);
    static_assert(alignof(sgcl::net::simulated_network::options) == 8);
    static_assert(sizeof(sgcl::net::simulated_network::statistics) == 56);
    static_assert(alignof(sgcl::net::simulated_network::statistics) == 8);
    static_assert(sizeof(sgcl::net::simulated_network::host) == 8);
    static_assert(alignof(sgcl::net::simulated_network::host) == 8);
}
#endif
// ABI layout end

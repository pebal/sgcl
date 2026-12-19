//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/simulated_network.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/task_local.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/buggify.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/crash_kind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>

#include <sgcl/net/simulated_network.h>
#include <sgcl/async/select.h>
#include <src/net/detail/system_resolver.h>
#include <src/net/connection_state.h>
#include <src/net/socket_state.h>
#include <src/net/simulated_network_state.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <vector>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        // A wait's point passed, on the timer's thread: the waiter woken
        // (held by the timer through its weak pointer for the call)
        static void sim_point_passed(void* p) {
            sim_wake(*static_cast<SimWaiter*>(p));
        }

        void sim_arm(SimWaiter& w, time_point until) {
            w.timer = async::detail::add_weak_timer(until, weak_ptr<void>(tracked_ptr<SimWaiter>(&w)), &sim_point_passed);
        }

        void sim_block(SimWait& w) {
            SimWaiter& s = *w.on;
            if (w.until != time_point()) {
                sim_arm(s, w.until);
            }
            for (uint32_t v; (v = s.state.load(std::memory_order_acquire)) != SimWoken;) {
                sgcl::detail::parked([&] { s.state.wait(v, std::memory_order_acquire); });
            }
            sim_disarm(s);
        }

        bool sim_pipe_gone(const SimPipe& p) noexcept {
            return p.reader_gone && (p.fin || p.reset);
        }

        std::string sim_lower(std::string_view name) {
            if (!name.empty() && name.back() == '.') {
                name.remove_suffix(1);
            }
            std::string s(name);
            for (auto& c : s) {
                c = char(c + (unsigned(c - 'A') < 26u ? 32 : 0));
            }
            return s;
        }

        ip_address sim_source(const SimHost& h, const ip_address& to) noexcept {
            ip_address a = to.unmap();
            if (a.is_loopback() || a.is_unspecified()) {
                return sim_loopback_of(a);
            }
            return h.address;
        }

        bool sim_local(const SimHost& h, const ip_address& a) noexcept {
            ip_address u = a.unmap();
            return u.is_unspecified() || u.is_loopback() || u == h.address.unmap();
        }

        std::mutex& sim_install_lock() {
            static std::mutex m;
            return m;
        }

        root_ptr<SimNet>& sim_installed() {
            static root_ptr<SimNet>* r = new root_ptr<SimNet>();   // never destroyed
            return *r;
        }

        constinit sgcl::async::task_local<tracked_ptr<SimHost>> sim_current_host;

        SimHere sim_here() {
            SimHere h;
            {
                std::lock_guard lock(sim_install_lock());
                h.net = sim_installed().ptr();
            }
            if (!h.net) {
                return h;
            }
            if (auto current = sim_current_host.get(); current && *current && (*current)->net == h.net) {
                h.host = *current;
            } else {
                std::lock_guard lock(h.net->m);
                h.host = h.net->hosts[0];
            }
            return h;
        }

        void sim_send_one(SimNet& n, SimUdp& from, const endpoint& source, SimHost& to_host, SimUdp& to, span<const byte> data, SimWakes& wakes) {
            SimHost& from_host = *from._host;
            ++n.stats.datagrams;
            const uint64_t sender = (uint64_t(from_host.index) << 32) | (uint64_t(from.local_endpoint().port()) << 1) | 1;
            const uint64_t k = from._sent++;
            if (n.cut(from_host, to_host)) {
                ++n.stats.lost;
                return;
            }
            SimPath& p = n.path(from_host, to_host);
            const auto& c = p.conditions;
            if (c.loss > 0 && sim_unit(sim_draw(n.o.seed, sender, k, 1)) < c.loss) {
                ++n.stats.lost;
                return;
            }
            const bool twice = c.duplicate > 0 && sim_unit(sim_draw(n.o.seed, sender, k, 2)) < c.duplicate;
            const bool held = c.reorder > 0 && sim_unit(sim_draw(n.o.seed, sender, k, 3)) < c.reorder;
            if (held) {
                ++n.stats.reordered;
            }
            for (int copy = 0; copy < (twice ? 2 : 1); ++copy) {
                SimDatagram d;
                d.bytes.resize(data.size());
                copy_bytes(d.bytes.data(), data.data(), data.size());
                d.from = source;
                duration extra = sim_span(sim_draw(n.o.seed, sender, k, 4 + uint64_t(copy)), c.jitter) + (held ? c.reorder_delay : duration::zero());
                d.arrival = n.arrival(p, data.size(), time_point(), extra);
                if (!to.queue(std::move(d), wakes)) {
                    ++n.stats.lost;
                } else if (copy == 1) {
                    ++n.stats.duplicated;
                }
            }
        }

        expected<size_t, io::error> SimUdp::send(span<const byte> data, const endpoint& given) {
            SimWakes wakes;
            {
                std::lock_guard lock(_net->m);
                if (_closed) {
                    return fail(closed_error("write", describe()));
                }
                if (_deadline[Descriptor::Write] != time_point() && sgcl::clock::now() >= _deadline[Descriptor::Write]) {
                    return fail(system_error(ETIMEDOUT, "write", describe()));
                }
                endpoint to = given.is_valid() ? given : remote_endpoint();
                if (!to.is_valid()) {
                    return fail(system_error(EDESTADDRREQ, "write", describe()));
                }
                if (data.size() > SimMaxDatagram) {
                    return fail(system_error(EMSGSIZE, "write", describe()));
                }
                SimNet& n = *_net;
                const ip_address dest = to.address().unmap();
                if (dest.is_multicast()) {
                    endpoint source(_host->address, local_endpoint().port());
                    for (auto& h : n.hosts) {
                        if (h == _host && !_loop) {
                            continue;
                        }
                        for (auto& weak : h->sockets) {
                            tracked_ptr<SimUdp> s = weak.lock();
                            if (s && s->open() && s->joined(dest) && s->local_endpoint().port() == to.port() && sim_takes(s->local_endpoint().address(), dest)) {
                                sim_send_one(n, *this, source, *h, *s, data, wakes);
                            }
                        }
                    }
                } else {
                    tracked_ptr<SimHost> target = n.route(_host, dest);
                    tracked_ptr<SimUdp> receiver;
                    if (target) {
                        for (auto& weak : target->sockets) {
                            tracked_ptr<SimUdp> s = weak.lock();
                            if (s && s->open() && s->local_endpoint().port() == to.port() && sim_takes(s->local_endpoint().address(), dest)) {
                                receiver = s;
                                break;
                            }
                        }
                    }
                    if (!receiver) {
                        ++n.stats.datagrams;
                        ++n.stats.lost;   // no host, no socket: the datagram goes nowhere, as UDP's does
                        const endpoint peer = remote_endpoint();
                        if (target && peer.is_valid() && peer.port() == to.port() && peer.address().unmap() == dest && !n.cut(*_host, *target) && !n.cut(*target, *_host)) {
                            // a connected socket hears of it: the port unreachable of the host a round trip later
                            refused_at(sgcl::clock::now() + n.path(*_host, *target).conditions.latency + n.path(*target, *_host).conditions.latency, wakes);
                        }
                    } else {
                        endpoint source(sim_source(*_host, dest), local_endpoint().port());
                        sim_send_one(n, *this, source, *target, *receiver, data, wakes);
                    }
                }
            }
            wakes.fire();
            return data.size();
        }

        // Under the lock: an end of a connection noted on its host, for a crash
        static void sim_note_conn(SimHost& h, const tracked_ptr<SimConn>& c) {
            if (h.conns.size() >= h.conns_prune_at) {
                size_t keep = 0;
                for (size_t i = 0; i < h.conns.size(); ++i) {
                    if (auto live = h.conns[i].lock(); live && !live->is_closed()) {
                        h.conns[keep++] = h.conns[i];
                    }
                }
                h.conns.resize(keep);
                h.conns_prune_at = 2 * keep + 64;
            }
            h.conns.push_back(weak_ptr<SimConn>(c));
        }

        uint16_t sim_free_port(SimHost& h, bool tcp) {
            uint16_t& next = tcp ? h.next_tcp : h.next_udp;
            for (uint32_t tries = 0; tries < 65536u - SimFirstPort; ++tries) {
                uint16_t p = next;
                next = next == 65535 ? SimFirstPort : uint16_t(next + 1);
                bool taken = false;
                if (tcp) {
                    for (auto& w : h.listeners) {
                        auto l = w.lock();
                        if (l && !l->is_closed() && l->local_endpoint().port() == p) {
                            taken = true;
                            break;
                        }
                    }
                } else {
                    for (auto& w : h.sockets) {
                        auto s = w.lock();
                        if (s && s->open() && s->local_endpoint().port() == p) {
                            taken = true;
                            break;
                        }
                    }
                }
                if (!taken) {
                    return p;
                }
            }
            return 0;
        }

        async::task<int> sim_cross(tracked_ptr<SimNet> net, tracked_ptr<SimHost> from, tracked_ptr<SimHost> to, async::stop_token stop, time_point give_up) noexcept {
            async::stop_source never;
            async::stop_token token = stop.stop_possible() ? stop : never.token();
            for (;;) {
                if (token.stop_requested()) {
                    co_return ECANCELED;
                }
                time_point at;
                tracked_ptr<SimChannel> topology;
                {
                    std::lock_guard lock(net->m);
                    if (net->cut(*from, *to)) {
                        topology = net->topology.wait_on();
                    } else {
                        SimPath& p = net->path(*from, *to);
                        at = sgcl::clock::now() + p.conditions.latency;
                    }
                }
                bool stopped = false, timed = false;
                if (topology) {
                    co_await sgcl::async::select(topology->on_receive([] {}), token.on_stop([&] { stopped = true; }), sgcl::async::timeout(give_up, [&] { timed = true; }));
                    if (stopped || token.stop_requested()) {
                        co_return ECANCELED;
                    }
                    if (timed) {
                        co_return ETIMEDOUT;
                    }
                    continue;   // healed: the path again
                }
                if (at > sgcl::clock::now()) {
                    co_await sgcl::async::select(token.on_stop([&] { stopped = true; }), sgcl::async::timeout(at, [] {}));
                    if (stopped || token.stop_requested()) {
                        co_return ECANCELED;
                    }
                }
                co_return 0;
            }
        }

        void sim_prune_pipes(SimHost& h) {
            size_t keep = 0;
            for (size_t i = 0; i < h.pipes.size(); ++i) {
                tracked_ptr<SimPipe> p = h.pipes[i].lock();
                if (p && !sim_pipe_gone(*p)) {
                    h.pipes[keep++] = h.pipes[i];
                }
            }
            h.pipes.resize(keep);
            h.prune_at = 2 * keep + 64;
        }

        uint16_t sim_free_client_port(SimHost& h, uint16_t want) {
            std::vector<uint16_t> used;
            size_t keep = 0;
            for (size_t i = 0; i < h.pipes.size(); ++i) {
                tracked_ptr<SimPipe> p = h.pipes[i].lock();
                if (!p || sim_pipe_gone(*p)) {
                    continue;
                }
                h.pipes[keep++] = h.pipes[i];
                if ((p->sender & 1) == 0) {   // a direction of a connection it dialed (an accepted one's carries the peer's port)
                    used.push_back(uint16_t(p->sender >> 1));
                }
            }
            h.pipes.resize(keep);
            h.prune_at = 2 * keep + 64;
            std::sort(used.begin(), used.end());
            for (uint32_t tries = 0; tries <= 65536u - SimFirstPort; ++tries) {
                uint16_t port;
                if (tries == 0 && want != 0) {
                    port = want;
                } else {
                    port = h.next_tcp;
                    h.next_tcp = port == 65535 ? SimFirstPort : uint16_t(port + 1);
                }
                if (std::binary_search(used.begin(), used.end(), port)) {
                    continue;
                }
                bool listening = false;
                for (auto& w : h.listeners) {
                    auto l = w.lock();
                    if (l && !l->is_closed() && l->local_endpoint().port() == port) {
                        listening = true;
                        break;
                    }
                }
                if (!listening) {
                    return port;
                }
            }
            return 0;
        }

        async::task<expected<connection, io::error>> sim_dial(endpoint to, async::stop_token stop) noexcept {
            auto here = sim_here();
            const string what = to.to_string();
            if (!here.net) {
                co_return fail(system_error(ENETDOWN, "dial tcp", what));
            }
            tracked_ptr<SimNet> net = here.net;
            tracked_ptr<SimHost> target;
            time_point give_up;
            {
                std::lock_guard lock(net->m);
                target = net->route(here.host, to.address());
                give_up = sgcl::clock::now() + net->o.connect_timeout;
            }
            if (!target) {
                co_return fail(system_error(EHOSTUNREACH, "dial tcp", what));
            }
            const ip_address dest = to.address().unmap();
            duration retry = SimSynRetry;
            time_point sent = sgcl::clock::now();   // the SYN's last sending: the next one a pause after it
            uint16_t kept_port = 0;                 // the port of the SYNs sent again
            if (buggify(fault::connect_error)) {
                // refused though the listener is there (a full backlog's RST),
                // or the SYNs lost until the connect gives up: never earlier
                if (sim_draw(net->o.seed, here.host->index, uint64_t(sgcl::clock::now().time_since_epoch().count()), 13) & 1) {
                    co_return fail(system_error(ECONNREFUSED, "dial tcp", what));
                }
                async::stop_source never;
                async::stop_token token = stop.stop_possible() ? stop : never.token();
                bool stopped = false;
                co_await sgcl::async::select(token.on_stop([&] { stopped = true; }), sgcl::async::timeout(give_up, [] {}));
                co_return fail(system_error(stopped ? ECANCELED : ETIMEDOUT, "dial tcp", what));
            }
            for (;;) {
                if (int e = co_await sim_cross(net, here.host, target, stop, give_up)) {   // the SYN
                    co_return fail(system_error(e, "dial tcp", what));
                }
                // at the server: a listener, the two directions, the server's end in the backlog
                tracked_ptr<SimListener> chosen;
                connection client, server;
                bool no_port = false;
                {
                    std::lock_guard lock(net->m);
                    SimHost& from = *here.host;
                    SimHost& at = *target;
                    vector<tracked_ptr<SimListener>> fit;
                    for (auto& w : at.listeners) {
                        tracked_ptr<SimListener> l = w.lock();
                        if (l && !l->is_closed() && l->local_endpoint().port() == to.port() && sim_takes(l->local_endpoint().address(), dest)) {
                            fit.push_back(l);
                        }
                    }
                    const uint16_t port = fit.empty() ? 0 : sim_free_client_port(from, kept_port);
                    no_port = !fit.empty() && port == 0;
                    if (port != 0) {
                        kept_port = port;
                        chosen = fit[at.turn++ % fit.size()];
                        endpoint client_end(sim_source(from, dest), port);
                        endpoint server_end(dest.is_unspecified() ? sim_loopback_of(dest) : dest, to.port());
                        tracked_ptr<SimPipe> up = make_tracked<SimPipe>();
                        tracked_ptr<SimPipe> down = make_tracked<SimPipe>();
                        up->from = here.host;
                        up->to = target;
                        up->path = net->path_ptr(from, at);
                        up->sender = (uint64_t(from.index) << 32) | (uint64_t(port) << 1);
                        down->from = target;
                        down->to = here.host;
                        down->path = net->path_ptr(at, from);
                        down->sender = (uint64_t(at.index) << 32) | (uint64_t(port) << 1) | 1;   // the client's port names both directions
                        from.pipes.push_back(weak_ptr<SimPipe>(up));
                        at.pipes.push_back(weak_ptr<SimPipe>(down));
                        if (&at != &from && at.pipes.size() >= at.prune_at) {
                            sim_prune_pipes(at);   // a server's list: its accepted connections done with
                        }
                        tracked_ptr<SimConn> client_conn = make_tracked<SimConn>(net, down, up, client_end, server_end);
                        tracked_ptr<SimConn> server_conn = make_tracked<SimConn>(net, up, down, server_end, client_end);
                        sim_note_conn(from, client_conn);
                        sim_note_conn(at, server_conn);
                        client = ConnectionAccess::make(tracked_ptr<ConnImpl>(client_conn));
                        server = ConnectionAccess::make(tracked_ptr<ConnImpl>(server_conn));
                    }
                }
                if (no_port) {
                    co_return fail(system_error(EADDRNOTAVAIL, "dial tcp", what));   // every ephemeral port in use
                }
                const int offered = chosen ? chosen->offer(server) : -1;
                if (offered != 1 && client) {
                    (void)client.close();
                    (void)server.close();
                }
                if (offered == 1) {
                    {
                        std::lock_guard lock(net->m);
                        ++net->stats.connections;
                    }
                    if (int e = co_await sim_cross(net, target, here.host, stop, give_up)) {   // the SYN-ACK
                        (void)client.close();
                        co_return fail(system_error(e, "dial tcp", what));
                    }
                    co_return client;
                }
                if (offered < 0) {
                    {
                        std::lock_guard lock(net->m);
                        ++net->stats.refused;
                    }
                    int e = co_await sim_cross(net, target, here.host, stop, give_up);   // the RST back
                    co_return fail(system_error(e ? e : ECONNREFUSED, "dial tcp", what));
                }
                // the backlog full: the SYN dropped, sent again after the pause
                async::stop_source never;
                async::stop_token token = stop.stop_possible() ? stop : never.token();
                sent += retry;   // 1, 3, 7... seconds after the first SYN, as a kernel's timer counts
                const time_point again = std::min<time_point>(sent, give_up);
                bool stopped = false;
                co_await sgcl::async::select(token.on_stop([&] { stopped = true; }), sgcl::async::timeout(again, [] {}));
                if (stopped || token.stop_requested()) {
                    co_return fail(system_error(ECANCELED, "dial tcp", what));
                }
                if (sgcl::clock::now() >= give_up) {
                    co_return fail(system_error(ETIMEDOUT, "dial tcp", what));
                }
                retry = retry * 2;
            }
        }

        expected<listener, io::error> sim_listen(const endpoint& at, bool reuse_port, const string& address) noexcept {
            auto here = sim_here();
            if (!here.net) {
                return fail(system_error(ENETDOWN, "listen tcp", address));
            }
            std::lock_guard lock(here.net->m);
            SimHost& h = *here.host;
            if (!sim_local(h, at.address())) {
                return fail(system_error(EADDRNOTAVAIL, "listen tcp", address));
            }
            uint16_t port = at.port();
            if (port == 0) {
                port = sim_free_port(h, true);
                if (port == 0) {
                    return fail(system_error(EADDRINUSE, "listen tcp", address));
                }
            }
            for (auto& w : h.listeners) {
                tracked_ptr<SimListener> l = w.lock();
                if (l && !l->is_closed() && l->local_endpoint().port() == port && sim_overlap(l->local_endpoint().address(), at.address()) && !(reuse_port && l->shared())) {
                    return fail(system_error(EADDRINUSE, "listen tcp", address));
                }
            }
            tracked_ptr<SimListener> l = make_tracked<SimListener>(endpoint(at.address(), port), reuse_port);
            h.listeners.push_back(weak_ptr<SimListener>(l));
            return ListenerAccess::make(tracked_ptr<ListenerImpl>(l));
        }

        expected<udp::socket, io::error> sim_udp_socket(const SimHere& here, const endpoint& local, const endpoint& remote, bool shared, const char* op, const string& address) {
            SimHost& h = *here.host;
            uint16_t port = local.port();
            if (port == 0) {
                port = sim_free_port(h, false);
                if (port == 0) {
                    return fail(system_error(EADDRINUSE, op, address));
                }
            }
            for (auto& w : h.sockets) {
                tracked_ptr<SimUdp> s = w.lock();
                if (s && s->open() && s->local_endpoint().port() == port && sim_overlap(s->local_endpoint().address(), local.address()) && !(shared && s->shared())) {
                    return fail(system_error(EADDRINUSE, op, address));
                }
            }
            tracked_ptr<SimUdp> s = make_tracked<SimUdp>(here.net, here.host, endpoint(local.address(), port), remote, shared);
            h.sockets.push_back(weak_ptr<SimUdp>(s));
            return UdpAccess::make(tracked_ptr<UdpImpl>(s));
        }

        expected<udp::socket, io::error> sim_bind(const endpoint& at, const string& address) {
            auto here = sim_here();
            if (!here.net) {
                return fail(system_error(ENETDOWN, "bind udp", address));
            }
            std::lock_guard lock(here.net->m);
            if (!sim_local(*here.host, at.address())) {
                return fail(system_error(EADDRNOTAVAIL, "bind udp", address));
            }
            return sim_udp_socket(here, at, endpoint(), false, "bind udp", address);
        }

        expected<udp::socket, io::error> sim_udp_connect(const endpoint& to, const string& address) {
            auto here = sim_here();
            if (!here.net) {
                return fail(system_error(ENETDOWN, "dial udp", address));
            }
            std::lock_guard lock(here.net->m);
            ip_address dest = to.address().unmap();
            endpoint peer(dest.is_unspecified() ? sim_loopback_of(dest) : dest, to.port());
            return sim_udp_socket(here, endpoint(sim_source(*here.host, dest), 0), peer, false, "dial udp", address);
        }

        expected<udp::socket, io::error> sim_listen_multicast(const endpoint& group, const string& text) {
            auto here = sim_here();
            if (!here.net) {
                return fail(system_error(ENETDOWN, "listen udp", text));
            }
            ip_address g = group.address().unmap();
            expected<udp::socket, io::error> made = fail(system_error(EADDRINUSE, "listen udp", text));
            {
                std::lock_guard lock(here.net->m);
                made = sim_udp_socket(here, endpoint(g.is_v4() ? ip_address::any_v4() : ip_address::any_v6(), group.port()), endpoint(), true, "listen udp", text);
            }
            if (!made) {
                return made;
            }
            if (auto r = made->join_group(g); !r) {
                (void)made->close();
                return fail(io::error(r.error().code(), "listen udp", text));
            }
            return made;
        }

        expected<vector<ip_address>, io::error> sim_lookup_name(const string& name) {
            auto here = sim_here();
            if (!here.net) {
                return fail(system_error(ENETDOWN, "lookup", name));
            }
            std::string lower = sim_lower(name.as_string_view());
            vector<ip_address> found;
            if (lower == "localhost") {
                found.push_back(ip_address::loopback_v4());
                found.push_back(ip_address::loopback_v6());
                return found;
            }
            std::lock_guard lock(here.net->m);
            if (auto h = here.net->named(lower)) {
                if (buggify(fault::dns_failure)) {   // SERVFAIL for a name that exists
                    return fail(net_error(errc::server_failure, "lookup", name));
                }
                found.push_back(h->address);
                return found;
            }
            return fail(net_error(errc::host_not_found, "lookup", name));
        }
    }

    simulated_network::simulated_network(const options& o)
    : _net(make_tracked<detail::SimNet>()) {
        _net->o = o;
        std::lock_guard lock(_net->m);
        _net->make_host(_net, "main", ip_address::v4(10, 0, 0, 1));
    }

    void simulated_network::install() noexcept {
        std::lock_guard lock(detail::sim_install_lock());
        assert((!detail::sim_installed() || detail::sim_installed().get() == _net.get()) && "one simulated network at a time");
        detail::sim_installed() = _net;
        detail::sim_lookup.store(&detail::sim_lookup_name, std::memory_order_release);
        detail::sim_datagram.store(&detail::sim_datagram_table, std::memory_order_release);
        detail::sim_stream.store(&detail::sim_stream_table, std::memory_order_release);
    }

    // Also run by ~simulated_network, in a sweep when its holder became
    // garbage: `_net` is only compared by get(), never dereferenced, and
    // when it is the installed network the installed root keeps it alive
    // (DESIGN 675)
    void simulated_network::uninstall() noexcept {
        std::lock_guard lock(detail::sim_install_lock());
        if (detail::sim_installed().get() != _net.get()) {
            return;
        }
        detail::sim_stream.store(nullptr, std::memory_order_release);
        detail::sim_datagram.store(nullptr, std::memory_order_release);
        detail::sim_lookup.store(nullptr, std::memory_order_release);
        detail::sim_installed() = nullptr;
    }

    bool simulated_network::installed() const noexcept {
        std::lock_guard lock(detail::sim_install_lock());
        return detail::sim_installed().get() == _net.get();
    }

    simulated_network::host simulated_network::add_host(string_view name) {
        std::lock_guard lock(_net->m);
        std::string lower = detail::sim_lower(name);
        if (lower.empty() || lower == "localhost" || _net->named(lower)) {
            throw invalid_argument("simulated_network::add_host: the name is empty or taken");
        }
        for (;;) {
            uint32_t n = _net->next_address++;
            if (n >= (1u << 16)) {
                throw invalid_argument("simulated_network::add_host: no address left in 10.0.0.0/16");
            }
            if ((n & 0xff) == 0 || (n & 0xff) == 0xff) {
                continue;
            }
            ip_address a = ip_address::v4(10, 0, uint8_t(n >> 8), uint8_t(n));
            if (!_net->at_address(a)) {
                return host(_net->make_host(_net, lower, a));
            }
        }
    }

    simulated_network::host simulated_network::add_host(string_view name, const ip_address& address) {
        std::lock_guard lock(_net->m);
        std::string lower = detail::sim_lower(name);
        if (lower.empty() || lower == "localhost" || _net->named(lower)) {
            throw invalid_argument("simulated_network::add_host: the name is empty or taken");
        }
        ip_address a = address.unmap();
        if (!a.is_valid() || a.is_loopback() || a.is_unspecified() || a.is_multicast() || a.has_zone() || _net->at_address(a)) {
            throw invalid_argument("simulated_network::add_host: the address cannot be a host's, or is taken");
        }
        return host(_net->make_host(_net, lower, a));
    }

    simulated_network::host simulated_network::main_host() const noexcept {
        std::lock_guard lock(_net->m);
        return host(_net->hosts[0]);
    }

    void simulated_network::_ours(const host& h) const {
        if (h._held()->net != _net) {
            throw invalid_argument("simulated_network: a host of another network");
        }
    }

    void simulated_network::_ours(const host& a, const host& b) const {
        _ours(a);
        _ours(b);
    }

    void simulated_network::set_link(const host& a, const host& b, const link& a_to_b, const link& b_to_a) {
        _ours(a, b);
        std::lock_guard lock(_net->m);
        _net->path(*a._host, *b._host).conditions = a_to_b;
        _net->path(*b._host, *a._host).conditions = b_to_a;
    }

    void simulated_network::partition(const host& a, const host& b) {
        _ours(a, b);
        std::lock_guard lock(_net->m);
        if (a._host != b._host) {
            _net->path(*a._host, *b._host).cut = true;
            _net->path(*b._host, *a._host).cut = true;
        }
    }

    void simulated_network::partition_one_way(const host& from, const host& to) {
        _ours(from, to);
        std::lock_guard lock(_net->m);
        if (from._host != to._host) {
            _net->path(*from._host, *to._host).cut = true;
        }
    }

    void simulated_network::isolate(const host& h) {
        _ours(h);
        std::lock_guard lock(_net->m);
        h._host->isolated = true;
    }

    void simulated_network::heal() {
        detail::SimWakes wakes;
        {
            std::lock_guard lock(_net->m);
            for (auto& h : _net->hosts) {
                h->isolated = false;
                for (auto& p : h->paths) {
                    if (p) {
                        p->cut = false;
                    }
                }
            }
            _net->restamp(wakes);
        }
        wakes.fire();
    }

    void simulated_network::heal(const host& a, const host& b) {
        _ours(a, b);
        detail::SimWakes wakes;
        {
            std::lock_guard lock(_net->m);
            _net->path(*a._host, *b._host).cut = false;
            _net->path(*b._host, *a._host).cut = false;
            _net->restamp(wakes);
        }
        wakes.fire();
    }

    void simulated_network::heal(const host& h) {
        _ours(h);
        detail::SimWakes wakes;
        {
            std::lock_guard lock(_net->m);
            h._host->isolated = false;
            for (auto& other : _net->hosts) {
                _net->path(*h._host, *other).cut = false;
                _net->path(*other, *h._host).cut = false;
            }
            _net->restamp(wakes);
        }
        wakes.fire();
    }

    simulated_network::statistics simulated_network::get_statistics() const noexcept {
        std::lock_guard lock(_net->m);
        return _net->stats;
    }

    void simulated_network::host::crash(io::crash_kind k) const {
        detail::SimNet& n = *_held()->net;
        vector<tracked_ptr<detail::SimConn>> conns;
        vector<tracked_ptr<detail::SimListener>> listeners;
        vector<tracked_ptr<detail::SimUdp>> sockets;
        detail::SimWakes wakes;
        {
            std::lock_guard lock(n.m);
            for (auto& w : _host->conns) {
                if (auto c = w.lock()) {
                    conns.push_back(c);
                }
            }
            for (auto& w : _host->listeners) {
                if (auto l = w.lock()) {
                    listeners.push_back(l);
                }
            }
            for (auto& w : _host->sockets) {
                if (auto s = w.lock()) {
                    sockets.push_back(s);
                }
            }
            _host->conns.clear();
            _host->listeners.clear();
            _host->sockets.clear();
            if (k == io::crash_kind::power) {
                _host->down = true;
                for (auto& c : conns) {
                    c->power_off(wakes);
                }
                _host->pipes.clear();   // its ports free: nothing it sent is its own any more
            }
        }
        wakes.fire();
        for (auto& l : listeners) {
            (void)l->close();
        }
        for (auto& s : sockets) {
            (void)s->close();
        }
        if (k == io::crash_kind::process) {
            for (auto& c : conns) {
                (void)c->close();   // the system closes them, as at a process's end
            }
        }
    }

    void simulated_network::host::restart() const {
        detail::SimNet& n = *_held()->net;
        detail::SimWakes wakes;
        {
            std::lock_guard lock(n.m);
            if (!_host->down) {
                return;
            }
            _host->down = false;
            n.restamp(wakes);   // what waited for the host leaves now; the resets of its old connections come back
        }
        wakes.fire();
    }

    bool simulated_network::host::is_up() const {
        const auto& h = _held();
        std::lock_guard lock(h->net->m);
        return !h->down;
    }

    string simulated_network::host::name() const {
        return _held()->name;
    }

    ip_address simulated_network::host::address() const {
        return _held()->address;
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        async::task<expected<connection, io::error>> sim_dial_hook(endpoint to, async::stop_token stop) {
            return sim_dial(std::move(to), std::move(stop));
        }
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/socket.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/sockaddr.h>

#include <sgcl/net/socket.h>
#include <sgcl/async/select.h>
#include <src/net/detail/system_resolver.h>
#include <src/net/connection_state.h>
#include <src/net/socket_state.h>
#include <src/net/detail/lent.h>
#include <algorithm>
#include <cerrno>
#include <mutex>
#include <unistd.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        int open_socket(int family, int type) noexcept {
            int s = ::socket(family, type, 0);
            if (s < 0) {
                return -1;
            }
            if (!prepare_socket(s)) {
                int e = errno;
                ::close(s);
                errno = e;
                return -1;
            }
            return s;
        }

        constinit std::atomic<const SimStreamHooks*> sim_stream = {nullptr};

        expected<Connecting, io::error> start_connect(const endpoint& to, const char* op) noexcept {
            int family = family_of(to);
            SockAddr sa;
            if (!to_sockaddr(to, family, sa)) {
                return fail(net_error(errc::invalid_address, op, to.to_string()));
            }
            int s = open_socket(family, SOCK_STREAM);
            if (s < 0) {
                return fail(system_error(errno, op, to.to_string()));
            }
            Connecting c;
            c.conn = make_tracked<SocketConn>(s, true, endpoint(), to, string());
            if (::connect(s, sa.get(), sa.size) != 0) {   // EINTR: the connect goes on in the kernel, as after EINPROGRESS
                int e = errno;
                if (e != EINPROGRESS && e != EINTR) {
                    (void)c.conn->close();
                    return fail(system_error(e, op, to.to_string()));
                }
                c.pending = true;
            }
            return c;
        }

        expected<connection, io::error> finish_connect(Connecting& c, int e, const char* op, const endpoint& to) noexcept {
            if (e != 0) {
                (void)c.conn->close();
                return fail(system_error(e, op, to.to_string()));
            }
            c.conn->set_local(local_of(c.conn->fd()));
            if (to.address().has_zone() || to.address().is_v4_mapped()) {   // the peer as the system names it, as an accepted connection has it: the zone by its name ("%1" is "%lo0"), the IPv4 address unmapped
                if (auto peer = remote_of(c.conn->fd()); peer.is_valid()) {
                    c.conn->set_remote(peer);
                }
            }
            tune_tcp(c.conn->fd());
            return ConnectionAccess::make(tracked_ptr<ConnImpl>(c.conn));
        }

        expected<connection, io::error> dial_tcp(const endpoint& to) {
            if (auto sim = sim_stream.load(std::memory_order_acquire)) [[unlikely]] {
                return sim->dial(to, async::stop_token()).wait();
            }
            auto c = start_connect(to, "dial tcp");
            if (!c) {
                return fail(c);
            }
            return finish_connect(*c, c->pending ? c->conn->connected() : 0, "dial tcp", to);
        }

        async::task<expected<connection, io::error>> _co_dial_tcp(endpoint to, async::stop_token stop) noexcept {
            if (auto sim = sim_stream.load(std::memory_order_acquire)) [[unlikely]] {
                co_return co_await sim->dial(to, std::move(stop));
            }
            auto c = start_connect(to, "dial tcp");
            if (!c) {
                co_return fail(c);
            }
            int e = c->pending ? co_await c->conn->_co_connected(stop) : 0;
            co_return finish_connect(*c, e, "dial tcp", to);
        }

        expected<endpoint, io::error> pick_local(const Target& t, const vector<ip_address>& found) noexcept {
            if (t.host.empty()) {
                return endpoint(ip_address::any_v6(), t.port);
            }
            for (auto& a : found) {
                if (a.is_v4()) {
                    return endpoint(a, t.port);
                }
            }
            return endpoint(found.front(), t.port);
        }

        expected<int, io::error> bind_socket(const endpoint& at, int type, bool reuse_port, const char* op, std::string_view what) noexcept {
            int family = family_of(at);
            endpoint e = at;
            int s = open_socket(family, type);
            if (s < 0 && family == AF_INET6 && errno == EAFNOSUPPORT && at.address() == ip_address::any_v6()) {
                family = AF_INET;
                e = endpoint(ip_address::any_v4(), at.port());
                s = open_socket(family, type);
            }
            if (s < 0) {
                return fail(system_error(errno, op, string(what)));
            }
            int one = 1, zero = 0;
            if (type == SOCK_STREAM) {
                ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
            }
            if (reuse_port) {
                ::setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
            }
            if (family == AF_INET6) {
                ::setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof(zero));
            }
            SockAddr sa;
            if (!to_sockaddr(e, family, sa)) {
                ::close(s);
                return fail(net_error(errc::invalid_address, op, string(what)));
            }
            if (::bind(s, sa.get(), sa.size) != 0 || (type == SOCK_STREAM && ::listen(s, SOMAXCONN) != 0)) {
                int err = errno;
                ::close(s);
                return fail(system_error(err, op, string(what)));
            }
            return s;
        }

        expected<listener, io::error> listen_tcp(std::string_view address, const vector<ip_address>& found, const Target& t, bool reuse_port) noexcept {
            auto at = pick_local(t, found);
            if (!at) {
                return fail(at);
            }
            if (auto sim = sim_stream.load(std::memory_order_acquire)) [[unlikely]] {
                return sim->listen(*at, reuse_port, string(address));
            }
            auto s = bind_socket(*at, SOCK_STREAM, reuse_port, "listen tcp", address);
            if (!s) {
                return fail(s);
            }
            return ListenerAccess::make(make_tracked<ListenerImpl>(*s, true, local_of(*s), string(), false));
        }

        expected<listener, io::error> listen_unix(const string& path) noexcept {
            SockAddr sa;
            if (!unix_sockaddr(path, sa)) {
                return fail(net_error(errc::invalid_address, "listen unix", path));
            }
            int s = open_socket(AF_UNIX, SOCK_STREAM);
            if (s < 0) {
                return fail(system_error(errno, "listen unix", path));
            }
            if (::bind(s, sa.get(), sa.size) != 0 || ::listen(s, SOMAXCONN) != 0) {
                int e = errno;
                ::close(s);
                return fail(system_error(e, "listen unix", path));
            }
            return ListenerAccess::make(make_tracked<ListenerImpl>(s, false, endpoint(), path, true));
        }

        expected<Connecting, io::error> start_connect_unix(const string& path) noexcept {
            SockAddr sa;
            if (!unix_sockaddr(path, sa)) {
                return fail(net_error(errc::invalid_address, "dial unix", path));
            }
            int s = open_socket(AF_UNIX, SOCK_STREAM);
            if (s < 0) {
                return fail(system_error(errno, "dial unix", path));
            }
            Connecting c;
            c.conn = make_tracked<SocketConn>(s, false, endpoint(), endpoint(), path);
            if (::connect(s, sa.get(), sa.size) != 0) {
                int e = errno;
                if (e != EINPROGRESS && e != EINTR) {
                    (void)c.conn->close();
                    return fail(system_error(e, "dial unix", path));
                }
                c.pending = true;
            }
            return c;
        }

        expected<connection, io::error> finish_connect_unix(Connecting& c, int e, const string& path) noexcept {
            if (e != 0) {
                (void)c.conn->close();
                return fail(system_error(e, "dial unix", path));
            }
            return ConnectionAccess::make(tracked_ptr<ConnImpl>(c.conn));
        }
    }

    auto tcp::_block_connect(const string& address) -> expected<net::connection, io::error> {
        return _co_connect(address).wait();
    }

    auto tcp::_block_connect(const string& address, async::stop_token stop) -> expected<net::connection, io::error> {
        return _co_connect(address, std::move(stop)).wait();
    }

    auto tcp::_block_connect(const string& address, duration timeout) -> expected<net::connection, io::error> {
        return _co_connect(address, timeout).wait();
    }

    auto tcp::_block_connect(const net::endpoint& to) -> expected<net::connection, io::error> {
        return net::detail::dial_tcp(to);
    }

    namespace detail {
        constinit std::atomic<const SimDatagramHooks*> sim_datagram = {nullptr};

        expected<udp::socket, io::error> bind_udp(std::string_view address, const vector<ip_address>& found, const Target& t) noexcept {
            auto at = pick_local(t, found);
            if (!at) {
                return fail(at);
            }
            if (auto sim = sim_datagram.load(std::memory_order_acquire)) [[unlikely]] {
                return sim->bind(*at, string(address));
            }
            auto s = bind_socket(*at, SOCK_DGRAM, false, "bind udp", address);
            if (!s) {
                return fail(s);
            }
            SockAddr self;
            ::getsockname(*s, self.get(), &self.size);
            return UdpAccess::make(make_tracked<UdpImpl>(*s, self.family(), from_sockaddr(self.get()), endpoint()));
        }

        expected<udp::socket, io::error> connect_udp_to(const endpoint& to, std::string_view address) noexcept {
            if (auto sim = sim_datagram.load(std::memory_order_acquire)) [[unlikely]] {
                return sim->connect(to, string(address));
            }
            int family = family_of(to);
            SockAddr sa;
            if (!to_sockaddr(to, family, sa)) {
                return fail(net_error(errc::invalid_address, "dial udp", string(address)));
            }
            int s = open_socket(family, SOCK_DGRAM);
            if (s < 0) {
                return fail(system_error(errno, "dial udp", string(address)));
            }
            if (::connect(s, sa.get(), sa.size) != 0) {
                int e = errno;
                ::close(s);
                return fail(system_error(e, "dial udp", string(address)));
            }
            return UdpAccess::make(make_tracked<UdpImpl>(s, family, local_of(s), to));
        }
    }

    detail::UdpImpl& udp::socket::_get() const {
        return *io::detail::held(_impl, "net::udp::socket");
    }

    expected<udp::datagram, io::error> udp::socket::receive_from(span<byte> buffer) const {
        return _get()._block_receive(buffer);
    }

    async::task<expected<udp::datagram, io::error>> udp::socket::async_receive_from(const slice<byte>& buffer) const {
        return _get()._co_receive(buffer, buffer.owner());
    }

    expected<size_t, io::error> udp::socket::send_to(span<const byte> data, const endpoint& to) const {
        return _get().send(data, to);
    }

    async::task<expected<size_t, io::error>> udp::socket::async_send_to(const slice<const byte>& data, const endpoint& to) const {
        return _get()._co_send(data, to, data.owner());
    }

    expected<size_t, io::error> udp::socket::receive(span<byte> buffer) const {
        auto d = _get()._block_receive(buffer);
        if (!d) {
            return detail::fail(d);
        }
        return d->size;
    }

    async::task<expected<size_t, io::error>> udp::socket::_receive_size(tracked_ptr<detail::UdpImpl> impl, slice<byte> buffer) noexcept {
        auto d = co_await impl->async_receive(buffer);
        if (!d) {
            co_return detail::fail(d);
        }
        co_return d->size;
    }

    expected<size_t, io::error> udp::socket::send(span<const byte> data) const {
        return _get().send(data, endpoint());
    }

    async::task<expected<size_t, io::error>> udp::socket::async_send(const slice<const byte>& data) const {
        return _get()._co_send(data, endpoint(), data.owner());
    }

    expected<void, io::error> udp::socket::close() const {
        return _get().close();
    }

    bool udp::socket::is_closed() const {
        return _get().is_closed();
    }

    endpoint udp::socket::local_endpoint() const {
        return _get().local_endpoint();
    }

    endpoint udp::socket::remote_endpoint() const {
        return _get().remote_endpoint();
    }

    void udp::socket::set_read_deadline(time_point t) const {
        _get().set_deadline(detail::Descriptor::Read, t);
    }

    void udp::socket::set_write_deadline(time_point t) const {
        _get().set_deadline(detail::Descriptor::Write, t);
    }

    time_point udp::socket::read_deadline() const {
        return _get().deadline(detail::Descriptor::Read);
    }

    time_point udp::socket::write_deadline() const {
        return _get().deadline(detail::Descriptor::Write);
    }

    expected<void, io::error> udp::socket::join_group(const ip_address& group, const network_interface& ifi) const {
        return _get().membership(MCAST_JOIN_GROUP, group, nullptr, ifi.index, "join");
    }

    expected<void, io::error> udp::socket::leave_group(const ip_address& group, const network_interface& ifi) const {
        return _get().membership(MCAST_LEAVE_GROUP, group, nullptr, ifi.index, "leave");
    }

    expected<void, io::error> udp::socket::join_source_group(const ip_address& group, const ip_address& source, const network_interface& ifi) const {
        return _get().membership(MCAST_JOIN_SOURCE_GROUP, group, &source, ifi.index, "join");
    }

    expected<void, io::error> udp::socket::leave_source_group(const ip_address& group, const ip_address& source, const network_interface& ifi) const {
        return _get().membership(MCAST_LEAVE_SOURCE_GROUP, group, &source, ifi.index, "leave");
    }

    expected<void, io::error> udp::socket::set_multicast_interface(const network_interface& ifi) const {
        return _get().set_multicast_interface(ifi);
    }

    expected<void, io::error> udp::socket::set_multicast_ttl(int ttl) const {
        detail::UdpImpl& u = _get();   // an empty socket before the argument
        if (ttl < 0 || ttl > 255) {
            return net::detail::fail(net::detail::system_error(EINVAL, "multicast ttl", u.describe()));
        }
        return u.set_multicast_int(IP_MULTICAST_TTL, IPV6_MULTICAST_HOPS, ttl, "multicast ttl");
    }

    expected<int, io::error> udp::socket::multicast_ttl() const {
        return _get().multicast_int(IP_MULTICAST_TTL, IPV6_MULTICAST_HOPS, "multicast ttl");
    }

    expected<void, io::error> udp::socket::set_multicast_loopback(bool on) const {
        return _get().set_multicast_int(IP_MULTICAST_LOOP, IPV6_MULTICAST_LOOP, on ? 1 : 0, "multicast loopback");
    }

    expected<bool, io::error> udp::socket::multicast_loopback() const {
        auto v = _get().multicast_int(IP_MULTICAST_LOOP, IPV6_MULTICAST_LOOP, "multicast loopback");
        if (!v) {
            return net::detail::fail(v);
        }
        return *v != 0;
    }

    expected<udp::socket, io::error> udp::listen_multicast(string_view group, const network_interface& ifi) noexcept {
        const char* op = "listen udp";
        auto at = net::detail::parse_endpoint(group);
        if (!at || !at->address().unmap().is_multicast()) {
            return net::detail::fail(net::detail::net_error(errc::invalid_address, op, string(group)));
        }
        if (auto sim = net::detail::sim_datagram.load(std::memory_order_acquire)) [[unlikely]] {
            return sim->listen_multicast(*at, string(group));   // the interface is the host's one
        }
        ip_address g = at->address().unmap();
        int family = g.is_v4() ? AF_INET : AF_INET6;
        int s = net::detail::open_socket(family, SOCK_DGRAM);
        if (s < 0) {
            return net::detail::fail(net::detail::system_error(errno, op, string(group)));
        }
        int one = 1;
        ::setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        ::setsockopt(s, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
        if (family == AF_INET6) {
            ::setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &one, sizeof(one));   // the group's family alone
        }
        // Linux: the groups this socket joined alone, as the BSDs deliver;
        // by default a socket bound to the wildcard gets every group any
        // socket of the machine joined at its port
#ifdef IP_MULTICAST_ALL
        if (family == AF_INET) {
            int zero = 0;
            ::setsockopt(s, IPPROTO_IP, IP_MULTICAST_ALL, &zero, sizeof(zero));
        }
#endif
#ifdef IPV6_MULTICAST_ALL
        if (family == AF_INET6) {
            int zero = 0;
            ::setsockopt(s, IPPROTO_IPV6, IPV6_MULTICAST_ALL, &zero, sizeof(zero));
        }
#endif
        // datagram::ttl, what a protocol of the link checks: asked before
        // the bind, so that every datagram the socket gets carries it; a
        // system that refuses leaves it -1, the socket serves all the same
        const bool ttl = net::detail::UdpImpl::ask_ttl(s, family);
        const bool to = net::detail::UdpImpl::ask_destination(s, family);   // the same: a query sent to this host alone (RFC 6762 §5.5)
        net::detail::SockAddr sa;
        net::detail::to_sockaddr(endpoint(g.is_v4() ? ip_address::any_v4() : ip_address::any_v6(), at->port()), family, sa);
        if (::bind(s, sa.get(), sa.size) != 0) {
            int e = errno;
            ::close(s);
            return net::detail::fail(net::detail::system_error(e, op, string(group)));
        }
        net::detail::SockAddr self;
        ::getsockname(s, self.get(), &self.size);
        tracked_ptr<net::detail::UdpImpl> impl = make_tracked<net::detail::UdpImpl>(s, family, net::detail::from_sockaddr(self.get()), endpoint());
        if (ttl) {
            impl->ttl_asked();
        }
        if (to) {
            impl->destination_asked();
        }
        udp::socket sock = net::detail::UdpAccess::make(impl);
        if (ifi.index != 0) {
            if (auto r = impl->set_multicast_interface(ifi); !r) {
                (void)sock.close();
                return net::detail::fail(io::error(r.error().code(), op, string(group)));
            }
        }
        if (auto r = impl->membership(MCAST_JOIN_GROUP, g, nullptr, ifi.index, op); !r) {
            (void)sock.close();
            return net::detail::fail(io::error(r.error().code(), op, string(group)));
        }
        return sock;
    }

    async::task<expected<udp::socket, io::error>> udp::_async_bind(string address) noexcept {
        auto t = net::detail::parse_target(address, "bind udp");
        if (!t) {
            co_return net::detail::fail(t);
        }
        auto found = co_await net::detail::_co_local_addresses(*t);
        if (!found) {
            co_return net::detail::fail(found);
        }
        co_return net::detail::bind_udp(address, *found, *t);
    }

    async::task<expected<udp::socket, io::error>> udp::_async_connect(string address) noexcept {
        auto t = net::detail::parse_target(address, "dial udp");
        if (!t) {
            co_return net::detail::fail(t);
        }
        expected<vector<ip_address>, io::error> found = vector<ip_address>{ip_address::loopback_v4()};
        if (!t->host.empty()) {
            found = co_await net::detail::lookup_until(t->host, async::stop_token(), time_point());
        }
        if (!found) {
            co_return net::detail::fail(found);
        }
        co_return net::detail::connect_udp(address, *found, t->port);
    }

    auto unix_domain::_async_connect(string path) noexcept -> async::task<expected<net::connection, io::error>> {
        auto c = net::detail::start_connect_unix(path);
        if (!c) {
            co_return net::detail::fail(c);
        }
        int e = c->pending ? co_await c->conn->_co_connected(async::stop_token()) : 0;
        co_return net::detail::finish_connect_unix(*c, e, path);
    }

    auto unix_domain::_block_connect(const string& path) -> expected<net::connection, io::error> {
        auto c = net::detail::start_connect_unix(path);
        if (!c) {
            return net::detail::fail(c);
        }
        return net::detail::finish_connect_unix(*c, c->pending ? c->conn->connected() : 0, path);
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        vector<endpoint> interleave(const vector<ip_address>& addresses, uint16_t port) noexcept {
            vector<endpoint> first, second, out;
            for (auto& a : addresses) {
                bool same = a.unmap().is_v4() == addresses.front().unmap().is_v4();
                (same ? first : second).push_back(endpoint(a, port));
            }
            for (size_t i = 0; i < std::max(first.size(), second.size()); ++i) {
                if (i < first.size()) {
                    out.push_back(first[i]);
                }
                if (i < second.size()) {
                    out.push_back(second[i]);
                }
            }
            return out;
        }

        // An attempt's end and the race's state (sgcl/net/socket.h: the race of RFC 8305 §5)
        struct RaceAttempt {
            size_t index = 0;
            expected<connection, io::error> result;
        };

        struct Race {
            explicit Race(size_t n) noexcept
            : results(n) {
            }

            async::detail::ChannelState<RaceAttempt> results;   // room for every attempt: a send never waits
            std::mutex m;                   // `over` and the sends: none after the winner's drain
            bool over = false;
        };

        async::task<void> race_attempt(tracked_ptr<Race> race, size_t index, endpoint to, async::stop_token stop, DialOne dial) noexcept {
            auto r = co_await dial(to, stop);
            connection late = r ? *r : connection();
            {
                std::lock_guard lock(race->m);
                if (!race->over) {
                    race->results.try_send(RaceAttempt{index, std::move(r)});
                    co_return;
                }
            }
            if (late) {
                (void)late.close();   // the race was won by another
            }
        }

        void end_race(Race& race, async::stop_source& attempts) {
            attempts.request_stop();
            {
                std::lock_guard lock(race.m);
                race.over = true;
            }
            while (auto a = race.results.try_receive()) {
                if (a->result) {
                    (void)a->result->close();
                }
            }
        }

        std::string attempt_failure(const io::error& e) noexcept {
            std::string s(e.path().as_string_view());
            if (!s.empty()) {
                s += ": ";
            }
            s += e.code().message();
            return s;
        }

        io::error every_attempt_failed(const vector<optional<io::error>>& failures, const string& what) noexcept {
            std::string path(what.as_string_view());
            path += failures.size() == 1 ? " (its only address: " : " (every address failed: ";
            error_code code;
            bool first = true;
            for (auto& f : failures) {
                if (!f) {
                    continue;
                }
                if (first) {
                    code = f->code();
                } else {
                    path += "; ";
                }
                path += attempt_failure(*f);
                first = false;
            }
            path += ')';
            return io::error(code, string("dial tcp"), string(path));
        }

        async::task<expected<connection, io::error>> dial_race(vector<endpoint> targets, async::stop_token stop, time_point deadline, std::chrono::nanoseconds delay, DialOne dial, string what) noexcept {
            deadline = no_deadline_at_max(deadline);
            size_t n = targets.size();
            if (n == 0) {
                co_return fail(net_error(errc::no_suitable_address, "dial tcp", what));
            }
            if (stop.stop_requested()) {
                co_return fail(system_error(ECANCELED, "dial tcp", what));
            }
            if (deadline != time_point() && sgcl::clock::now() >= deadline) {   // passed before the start: no attempt, as no read starts past its deadline
                co_return fail(system_error(ETIMEDOUT, "dial tcp", what));
            }
            if (n == 1 && !stop.stop_possible() && deadline == time_point()) {
                auto only = co_await dial(targets[0], stop);   // nothing to race
                if (!only) {
                    vector<optional<io::error>> failures;
                    failures.push_back(only.error());
                    co_return fail(every_attempt_failed(failures, what));
                }
                co_return only;
            }
            tracked_ptr<Race> race = make_tracked<Race>(n);
            async::stop_source attempts(stop);   // a child of the caller's token: its stop reaches every attempt
            async::stop_token token = attempts.token();
            size_t started = 0, failed = 0;
            vector<optional<io::error>> failures;   // each attempt's, by its index: the race's error when every one fails
            failures.resize(n);
            time_point last_start;
            auto start_next = [&] {
                async::go(race_attempt(race, started, targets[started], token, dial));
                last_start = sgcl::clock::now();
                ++started;
            };
            start_next();
            for (;;) {
                bool more = started < n;
                time_point next = more ? last_start + delay : time_point::max();
                time_point wake = deadline == time_point() ? next : std::min(next, deadline);
                optional<RaceAttempt> got;
                bool stopped = false;
                if (wake == time_point::max()) {
                    co_await sgcl::async::select(race->results.on_receive([&](optional<RaceAttempt> a) { got = std::move(a); }),
                                                token.on_stop([&] { stopped = true; }));
                } else {
                    co_await sgcl::async::select(race->results.on_receive([&](optional<RaceAttempt> a) { got = std::move(a); }),
                                                token.on_stop([&] { stopped = true; }),
                                                sgcl::async::timeout(wake, [] {}));
                }
                if (stopped || token.stop_requested()) {   // the caller's stop wins over whatever came with it
                    if (got && got->result) {
                        (void)got->result->close();
                    }
                    end_race(*race, attempts);
                    co_return fail(system_error(ECANCELED, "dial tcp", what));
                }
                if (got) {
                    if (got->result) {
                        connection winner = *got->result;
                        end_race(*race, attempts);
                        co_return winner;
                    }
                    ++failed;
                    failures[got->index] = got->result.error();
                    if (failed == n) {
                        end_race(*race, attempts);
                        co_return fail(every_attempt_failed(failures, what));
                    }
                    if (started < n) {
                        start_next();   // a failure starts the next at once
                    }
                    continue;
                }
                auto now = sgcl::clock::now();
                if (deadline != time_point() && now >= deadline) {
                    end_race(*race, attempts);
                    co_return fail(system_error(ETIMEDOUT, "dial tcp", what));
                }
                if (started < n && now >= next) {
                    start_next();
                }
            }
        }

        vector<endpoint> allowed_endpoints(const vector<endpoint>& all, const AddressRule& allow_address) {
            vector<endpoint> out;
            for (auto& e : all) {
                if (address_allowed(e, allow_address)) {
                    out.push_back(e);
                }
            }
            return out;
        }

        async::task<expected<connection, io::error>> dial(string address, async::stop_token stop, time_point deadline, AddressRule allow_address) noexcept {
            auto t = parse_target(address, "dial tcp");
            if (!t) {
                co_return fail(t);
            }
            vector<ip_address> addresses;
            if (t->host.empty()) {
                addresses.push_back(ip_address::loopback_v4());
                addresses.push_back(ip_address::loopback_v6());
            } else {
                auto found = co_await lookup_until(t->host, stop, deadline);
                if (!found) {
                    co_return fail(found);
                }
                addresses = std::move(*found);
            }
            vector<endpoint> targets = interleave(addresses, t->port);
            if (allow_address) {
                targets = allowed_endpoints(targets, allow_address);
                if (targets.empty()) {
                    co_return fail(system_error(EACCES, "dial tcp", address));
                }
            }
            co_return co_await dial_race(std::move(targets), stop, deadline, AttemptDelay, DialOne(_co_dial_tcp), address);
        }

        async::task<expected<vector<ip_address>, io::error>> _co_local_addresses(Target t) noexcept {
            if (t.host.empty()) {
                co_return vector<ip_address>();
            }
            co_return co_await lookup_until(t.host, async::stop_token(), time_point());
        }
    }

    auto tcp::_async_listen(string address, bool reuse_port) noexcept -> async::task<expected<net::listener, io::error>> {
        auto t = net::detail::parse_target(address, "listen tcp");
        if (!t) {
            co_return net::detail::fail(t);
        }
        auto found = co_await net::detail::_co_local_addresses(*t);
        if (!found) {
            co_return net::detail::fail(found);
        }
        co_return net::detail::listen_tcp(address, *found, *t, reuse_port);
    }

    auto unix_domain::_async_listen(string path) noexcept -> async::task<expected<net::listener, io::error>> {
        co_return net::detail::listen_unix(path);
    }
}

namespace sgcl::inline v1::net {
    auto tcp::connect(const string& address) -> expected<net::connection, io::error> {
        return _block_connect(address);
    }

    auto tcp::async_connect(const string& address) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(address);
    }

    auto tcp::connect(const string& address, async::stop_token stop) -> expected<net::connection, io::error> {
        return _block_connect(address, stop);
    }

    auto tcp::async_connect(const string& address, async::stop_token stop) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(address, stop);
    }

    auto tcp::connect(const string& address, duration timeout) -> expected<net::connection, io::error> {
        return _block_connect(address, timeout);
    }

    auto tcp::async_connect(const string& address, duration timeout) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(address, timeout);
    }

    auto tcp::connect(const net::endpoint& to) -> expected<net::connection, io::error> {
        return _block_connect(to);
    }

    auto tcp::async_connect(const net::endpoint& to) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(to);
    }

    auto tcp::listen(string_view address) noexcept -> expected<net::listener, io::error> {
        return _block_listen(address);
    }

    auto tcp::async_listen(const string& address) noexcept -> async::task<expected<net::listener, io::error>> {
        return _co_listen(address);
    }

    auto tcp::listen(string_view address, net::reuse_port_t flag) noexcept -> expected<net::listener, io::error> {
        return _block_listen(address, flag);
    }

    auto tcp::async_listen(const string& address, net::reuse_port_t flag) noexcept -> async::task<expected<net::listener, io::error>> {
        return _co_listen(address, flag);
    }

    auto tcp::_co_connect(const string& address) noexcept -> async::task<expected<net::connection, io::error>> {
        return net::detail::dial(address, async::stop_token(), time_point());
    }

    auto tcp::_co_connect(const string& address, async::stop_token stop) noexcept -> async::task<expected<net::connection, io::error>> {
        return net::detail::dial(address, std::move(stop), time_point());
    }

    auto tcp::_co_connect(const string& address, duration timeout) noexcept -> async::task<expected<net::connection, io::error>> {
        return net::detail::dial(address, async::stop_token(), sgcl::clock::now() + timeout);   // saturates: duration::max() is time_point::max(), no deadline
    }

    auto tcp::_co_connect(const net::endpoint& to) noexcept -> async::task<expected<net::connection, io::error>> {
        return net::detail::_co_dial_tcp(to, async::stop_token());
    }

    auto tcp::_block_listen(std::string_view address) noexcept -> expected<net::listener, io::error> {
        return _listen(address, false);
    }

    auto tcp::_block_listen(std::string_view address, net::reuse_port_t) noexcept -> expected<net::listener, io::error> {
        return _listen(address, true);
    }

    auto tcp::_co_listen(const string& address) noexcept -> async::task<expected<net::listener, io::error>> {
        return _async_listen(address, false);
    }

    auto tcp::_co_listen(const string& address, net::reuse_port_t) noexcept -> async::task<expected<net::listener, io::error>> {
        return _async_listen(address, true);
    }

    async::task<expected<size_t, io::error>> udp::socket::async_receive(const slice<byte>& buffer) const {
        return _receive_size(io::detail::held(_impl, "net::udp::socket"), buffer);   // an empty socket: logic_error at the call, before the task
    }

    async::task<expected<udp::socket, io::error>> udp::async_bind(const string& address) noexcept {
        return _async_bind(address);
    }

    async::task<expected<udp::socket, io::error>> udp::async_connect(const string& address) noexcept {
        return _async_connect(address);
    }

    auto unix_domain::connect(const string& path) -> expected<net::connection, io::error> {
        return _block_connect(path);
    }

    auto unix_domain::async_connect(const string& path) noexcept -> async::task<expected<net::connection, io::error>> {
        return _co_connect(path);
    }

    auto unix_domain::listen(const string& path) noexcept -> expected<net::listener, io::error> {
        return _block_listen(path);
    }

    auto unix_domain::async_listen(const string& path) noexcept -> async::task<expected<net::listener, io::error>> {
        return _co_listen(path);
    }

    auto unix_domain::_co_connect(const string& path) noexcept -> async::task<expected<net::connection, io::error>> {
        return _async_connect(path);
    }

    auto unix_domain::_block_listen(const string& path) noexcept -> expected<net::listener, io::error> {
        return net::detail::listen_unix(path);
    }

    auto unix_domain::_co_listen(const string& path) noexcept -> async::task<expected<net::listener, io::error>> {
        return _async_listen(path);
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
        async::task<expected<connection, io::error>> dial(string address, async::stop_token stop, time_point deadline) noexcept {
            return dial(std::move(address), std::move(stop), deadline, AddressRule());
        }

        expected<udp::socket, io::error> connect_udp(std::string_view address, const vector<ip_address>& found, uint16_t port) noexcept {
            return connect_udp_to(endpoint(found.front(), port), address);
        }
    }
}

namespace sgcl::inline v1::net::detail {
    // The lent operations of a UDP socket (src/net/detail/lent.h, DESIGN 827)
    async::task<expected<udp::datagram, io::error>> async_lent_receive_from(const udp::socket& s, span<byte> buffer) noexcept {
        return UdpAccess::impl(s)._co_receive(buffer, {});
    }

    async::task<expected<size_t, io::error>> async_lent_send_to(const udp::socket& s, span<const byte> data, const endpoint& to) noexcept {
        return UdpAccess::impl(s)._co_send(data, to, {});
    }

    async::task<expected<size_t, io::error>> async_lent_send(const udp::socket& s, span<const byte> data) noexcept {
        return UdpAccess::impl(s)._co_send(data, endpoint(), {});
    }
}

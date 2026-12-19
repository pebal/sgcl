//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/socket.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/socket.h>
#include <src/net/detail/sockaddr.h>
#include <src/core/detail/os.h>   // os::MaxIoCount, os::io_count (DESIGN 840)
#include <cerrno>
#include <cstring>
#include <unistd.h>

#include <cstdint>
#include <string>

namespace sgcl::inline v1::net {
    namespace detail {
        class UdpImpl {
        public:
            SGCL_INLINE_HOT UdpImpl(int fd, int family, endpoint local, endpoint remote) noexcept
            : _d(fd)
            , _local(local)
            , _remote(remote)
            , _family(family) {
            }

            virtual ~UdpImpl() = default;

            // One datagram: its size in the buffer and its sender
            // `receive(...)` on this thread, `co_await async_receive(...)` in a task
            SGCL_INLINE_HOT expected<udp::datagram, io::error> receive(span<byte> b) {
                return _block_receive(b);
            }

            SGCL_INLINE_HOT async::task<expected<udp::datagram, io::error>> async_receive(const slice<byte>& b) noexcept {
                return _co_receive(b, b.owner());
            }

            virtual expected<udp::datagram, io::error> _block_receive(span<byte> b)  {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("read", describe()));
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read")) {
                        return fail(*e);
                    }
                    udp::datagram d;
                    int e = _recv(b, d);
                    if (e == 0) {
                        return d;
                    }
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "read", describe()));
                    }
                    auto r = _d.wait(Descriptor::Read);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "read", describe()));
                    }
                }
            }

            // The buffer where it lies; `keep` its owner (a slice's, held by
            // the frame) or nothing (a lent buffer, DESIGN 827)
            virtual async::task<expected<udp::datagram, io::error>> _co_receive(span<byte> b, tracked_ptr<const void> keep) noexcept {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("read", describe()));
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read")) {
                        co_return fail(*e);
                    }
                    udp::datagram d;
                    int e = _recv(b, d);
                    if (e == 0) {
                        co_return d;
                    }
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        co_return fail(system_error(e, "read", describe()));
                    }
                    auto r = co_await _d.async_wait(Descriptor::Read);
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "read", describe()));
                    }
                }
            }

            // A datagram there now, received into `b`, or nullopt when there
            // is none (EAGAIN: `_co_readable(true)` waits then); never waits.
            // With _co_readable, a receive whose buffer is taken only once a
            // datagram is there (the SOCKS5 server's UDP relay, DESIGN 582)
            virtual expected<optional<udp::datagram>, io::error> _receive_now(span<byte> b) noexcept {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("read", describe()));
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read")) {
                        return fail(*e);
                    }
                    udp::datagram d;
                    int e = _recv(b, d);
                    if (e == 0) {
                        return optional<udp::datagram>(d);
                    }
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "read", describe()));
                    }
                    return optional<udp::datagram>();
                }
            }

            // Until a datagram is there to receive (a readiness that is not
            // one ends it too: _receive_now finds none then), no buffer held;
            // `tried`: _receive_now has just found none, so the wait starts
            // at once; otherwise a datagram already there is seen by a peek
            virtual async::task<expected<void, io::error>> _co_readable(bool tried) noexcept {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("read", describe()));
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read")) {
                        co_return fail(*e);
                    }
                    if (!tried) {
                        char spare[1];
                        _d.prepare(Descriptor::Read);
                        if (::recv(_d.fd(), spare, 1, MSG_PEEK) >= 0) {
                            co_return expected<void, io::error>();
                        }
                        int e = errno;
                        if (e == EINTR) {
                            continue;
                        }
                        if (e != EAGAIN && e != EWOULDBLOCK) {
                            co_return fail(system_error(e, "read", describe()));
                        }
                    }
                    auto r = co_await _d.async_wait(Descriptor::Read);
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "read", describe()));
                    }
                    co_return expected<void, io::error>();
                }
            }

            // One datagram to `to`, or to the connected peer when to is empty
            virtual expected<size_t, io::error> send(span<const byte> data, const endpoint& to) {
                SockAddr sa;
                if (to.is_valid() && !to_sockaddr(to, _family, sa)) {
                    return fail(_unreachable(to));
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("write", describe()));
                }
                if (data.size() > sgcl::detail::os::MaxIoCount) {
                    return fail(_too_long());
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Write, "write")) {
                        return fail(*e);
                    }
                    _d.prepare(Descriptor::Write);
                    ssize_t n = to.is_valid() ? ::sendto(_d.fd(), data.data(), data.size(), SendFlags, sa.get(), sa.size) : ::send(_d.fd(), data.data(), data.size(), SendFlags);
                    if (n >= 0) {
                        return size_t(n);
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {   // ENOBUFS an error, as in Go: the socket has room, so a wait for writability would spin
                        return fail(system_error(e, "write", describe()));
                    }
                    auto r = _d.wait(Descriptor::Write);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "write", describe()));
                    }
                }
            }

            // `keep` as _co_receive's
            virtual async::task<expected<size_t, io::error>> _co_send(span<const byte> data, endpoint to, tracked_ptr<const void> keep) noexcept {
                SockAddr sa;
                if (to.is_valid() && !to_sockaddr(to, _family, sa)) {
                    co_return fail(_unreachable(to));
                }
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("write", describe()));
                }
                if (data.size() > sgcl::detail::os::MaxIoCount) {
                    co_return fail(_too_long());
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Write, "write")) {
                        co_return fail(*e);
                    }
                    _d.prepare(Descriptor::Write);
                    ssize_t n = to.is_valid() ? ::sendto(_d.fd(), data.data(), data.size(), SendFlags, sa.get(), sa.size) : ::send(_d.fd(), data.data(), data.size(), SendFlags);
                    if (n >= 0) {
                        co_return size_t(n);
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {   // ENOBUFS an error, as in Go: the socket has room, so a wait for writability would spin
                        co_return fail(system_error(e, "write", describe()));
                    }
                    auto r = co_await _d.async_wait(Descriptor::Write);
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "write", describe()));
                    }
                }
            }

            virtual expected<void, io::error> close() noexcept {
                int e = _d.close();
                if (e) {
                    return fail(system_error(e, "close", describe()));
                }
                return {};
            }

            virtual bool is_closed() const noexcept {
                return _d.closing();
            }

            virtual void set_deadline(int dir, time_point t) noexcept {
                _d.set_deadline(dir, t);
            }

            virtual time_point deadline(int dir) const noexcept {
                return _d.deadline(dir);
            }

            SGCL_INLINE_HOT endpoint local_endpoint() const noexcept {
                return _local;
            }

            SGCL_INLINE_HOT endpoint remote_endpoint() const noexcept {
                return _remote;
            }

            SGCL_INLINE_HOT string describe() const noexcept {
                return _remote.is_valid() ? string("udp ") + _local.to_string() + "->" + _remote.to_string() : string("udp ") + _local.to_string();
            }

            // A membership of RFC 3678's protocol-independent calls
            // (MCAST_JOIN_GROUP and the rest): the group, the source of a
            // source-specific one, the interface by its index
            virtual expected<void, io::error> membership(int name, const ip_address& group, const ip_address* source, uint32_t index, const char* op) noexcept {
                ip_address g = group.unmap();
                std::string path(g.to_string().as_string_view());
                if (source) {
                    path += " from ";
                    path += source->to_string().as_string_view();
                }
                if (!g.is_valid() || !g.is_multicast()) {
                    return fail(net_error(errc::invalid_address, op, string(path)));
                }
                ip_address src = source ? source->unmap() : ip_address();
                if (source && (!src.is_valid() || src.is_multicast() || src.is_unspecified() || src.is_v4() != g.is_v4())) {
                    return fail(net_error(errc::invalid_address, op, string(path)));
                }
                if (g.is_v6() != (_family == AF_INET6)) {   // a group of the socket's own family: a dual-stack socket takes no IPv4 group on every system
                    return fail(system_error(EAFNOSUPPORT, op, string(path)));
                }
                if (index == 0 && g.has_zone()) {
                    index = scope_of(g);
                    if (index == 0) {
                        return fail(net_error(errc::invalid_address, op, string(path)));   // a zone that names no interface
                    }
                }
                int family = g.is_v4() ? AF_INET : AF_INET6;
                int level = g.is_v4() ? IPPROTO_IP : IPPROTO_IPV6;
                Operation guard(_d);
                if (!guard) {
                    return fail(closed_error(op, describe()));
                }
                int rc;
                if (source) {
                    group_source_req r = {};
                    r.gsr_interface = index;
                    SockAddr gs, ss;
                    to_sockaddr(endpoint(g.with_zone(string()), 0), family, gs);
                    to_sockaddr(endpoint(src, 0), family, ss);
                    copy_bytes(&r.gsr_group, &gs.storage, gs.size);
                    copy_bytes(&r.gsr_source, &ss.storage, ss.size);
                    rc = ::setsockopt(_d.fd(), level, name, &r, sizeof(r));
                } else {
                    group_req r = {};
                    r.gr_interface = index;
                    SockAddr gs;
                    to_sockaddr(endpoint(g.with_zone(string()), 0), family, gs);
                    copy_bytes(&r.gr_group, &gs.storage, gs.size);
                    rc = ::setsockopt(_d.fd(), level, name, &r, sizeof(r));
                }
                if (rc != 0) {
                    return fail(system_error(errno, op, string(path)));
                }
                return {};
            }

            // An option of the socket's family: IPv4's on an IPv4 socket,
            // IPv6's on the others
            virtual expected<void, io::error> set_multicast_int(int v4_name, int v6_name, int value, const char* op) noexcept {
                Operation guard(_d);
                if (!guard) {
                    return fail(closed_error(op, describe()));
                }
                int rc;
                if (_family == AF_INET) {
                    unsigned char b = (unsigned char)value;   // a byte, as the BSDs and Linux all take it
                    rc = ::setsockopt(_d.fd(), IPPROTO_IP, v4_name, &b, sizeof(b));
                } else {
                    rc = ::setsockopt(_d.fd(), IPPROTO_IPV6, v6_name, &value, sizeof(value));
                }
                if (rc != 0) {
                    return fail(system_error(errno, op, describe()));
                }
                return {};
            }

            virtual expected<int, io::error> multicast_int(int v4_name, int v6_name, const char* op) noexcept {
                Operation guard(_d);
                if (!guard) {
                    return fail(closed_error(op, describe()));
                }
                int value = 0;
                socklen_t size = sizeof(value);
                int rc = _family == AF_INET ? ::getsockopt(_d.fd(), IPPROTO_IP, v4_name, &value, &size) : ::getsockopt(_d.fd(), IPPROTO_IPV6, v6_name, &value, &size);
                if (rc != 0) {
                    return fail(system_error(errno, op, describe()));
                }
                if (size == 1) {
                    unsigned char b;
                    std::memcpy(&b, &value, 1);
                    value = b;
                }
                return value;
            }

            // The interface multicast leaves by: IPv4 names it by an
            // address of its (in_addr, which every system takes), IPv6 by
            // its index; an interface of index 0 is the system's choice
            virtual expected<void, io::error> set_multicast_interface(const network_interface& ifi) noexcept {
                const char* op = "multicast interface";
                Operation guard(_d);
                if (!guard) {
                    return fail(closed_error(op, describe()));
                }
                int rc;
                if (_family == AF_INET) {
                    in_addr a = {};
                    if (ifi.index != 0) {
                        bool found = false;
                        for (auto& n : ifi.addresses) {
                            if (n.address().is_v4()) {
                                auto b = n.address().bytes();
                                std::memcpy(&a, b.data() + 12, 4);
                                found = true;
                                break;
                            }
                        }
                        if (!found) {
                            return fail(system_error(EADDRNOTAVAIL, op, ifi.name));
                        }
                    }
                    rc = ::setsockopt(_d.fd(), IPPROTO_IP, IP_MULTICAST_IF, &a, sizeof(a));
                } else {
                    unsigned int index = ifi.index;
                    rc = ::setsockopt(_d.fd(), IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, sizeof(index));
                }
                if (rc != 0) {
                    return fail(system_error(errno, op, ifi.name));
                }
                return {};
            }

            SGCL_INLINE_HOT int family() const noexcept {
                return _family;
            }

            // The TTL (IPv6: hop limit) of every datagram received asked of
            // the system (IP_RECVTTL, IPV6_RECVHOPLIMIT) on a descriptor not
            // yet bound, so that no datagram queued before comes without it
            // (the BSDs and macOS make the control messages as a datagram
            // is queued): what listen_multicast asks. False when the system
            // refuses or has no such option: udp::datagram::ttl stays -1
            static bool ask_ttl(int fd, int family) noexcept {
                int one = 1;
                if (family != AF_INET && UdpRecvHopLimit < 0) {
                    return false;
                }
                int rc = family == AF_INET ? ::setsockopt(fd, IPPROTO_IP, IP_RECVTTL, &one, sizeof(one))
                                           : ::setsockopt(fd, IPPROTO_IPV6, UdpRecvHopLimit, &one, sizeof(one));
                return rc == 0;
            }

            // The destination address of every datagram received asked of
            // the system the same way (UdpRecvDestination4, UdpRecvPktinfo6),
            // before the bind. False when it refuses or has no such option:
            // udp::datagram::to stays empty
            static bool ask_destination(int fd, int family) noexcept {
                int one = 1;
                const int option = family == AF_INET ? UdpRecvDestination4 : UdpRecvPktinfo6;
                if (option < 0) {
                    return false;
                }
                return ::setsockopt(fd, family == AF_INET ? IPPROTO_IP : IPPROTO_IPV6, option, &one, sizeof(one)) == 0;
            }

            // The descriptor was asked for the TTL (ask_ttl), the
            // destination (ask_destination): each datagram's read from its
            // control messages into udp::datagram. Before the socket is
            // shared. A socket of a simulated network has none to give:
            // never asked, ttl stays -1 and `to` empty
            void ttl_asked() noexcept {
                _ttl_wanted = true;
            }

            void destination_asked() noexcept {
                _to_wanted = true;
            }

            // The TTL (IPv6: hop limit) of the unicast datagrams sent
            // (IP_TTL, IPV6_UNICAST_HOPS): multicast DNS sends its unicast
            // answers with 255, as its multicast ones (RFC 6762 §11). 0 to
            // 255; nothing on a socket of a simulated network
            expected<void, io::error> set_unicast_ttl(int ttl) noexcept {
                const char* op = "unicast ttl";
                if (ttl < 0 || ttl > 255) {
                    return fail(system_error(EINVAL, op, describe()));
                }
                if (_d.fd() < 0) {
                    return {};
                }
                Operation guard(_d);
                if (!guard) {
                    return fail(closed_error(op, describe()));
                }
                int rc = _family == AF_INET ? ::setsockopt(_d.fd(), IPPROTO_IP, IP_TTL, &ttl, sizeof(ttl))
                                            : ::setsockopt(_d.fd(), IPPROTO_IPV6, IPV6_UNICAST_HOPS, &ttl, sizeof(ttl));
                if (rc != 0) {
                    return fail(system_error(errno, op, describe()));
                }
                return {};
            }

        protected:
            // A socket with no descriptor of its own (a simulated
            // network's): the operations above overridden
            SGCL_INLINE_HOT UdpImpl(int family, endpoint local, endpoint remote) noexcept
            : _d(-1, false)
            , _local(local)
            , _remote(remote)
            , _family(family) {
            }

        private:
            // recvmsg, for the flag that says the datagram was cut: 0 or
            // errno. An empty buffer reads into a byte of its own: macOS
            // answers an empty one with 0 and leaves the datagram queued, a
            // datagram of nothing that is not there; so the datagram is
            // taken, its size in the buffer 0, truncated when it had bytes
            int _recv(span<byte> b, udp::datagram& d) noexcept {
                SockAddr from;
                byte spare[1];
                iovec iov;
                iov.iov_base = b.empty() ? spare : b.data();
                iov.iov_len = b.empty() ? 1 : sgcl::detail::os::io_count(b.size());   // no datagram is larger than a call's most (DESIGN 840)
                msghdr m = {};
                m.msg_name = &from.storage;
                m.msg_namelen = sizeof(from.storage);
                m.msg_iov = &iov;
                m.msg_iovlen = 1;
                alignas(struct ::cmsghdr) char control[CMSG_SPACE(sizeof(int)) + CMSG_SPACE(32)];   // the TTL, a pktinfo
                if (_ttl_wanted || _to_wanted) {
                    m.msg_control = control;
                    m.msg_controllen = sizeof(control);
                }
                _d.prepare(Descriptor::Read);
                ssize_t n = ::recvmsg(_d.fd(), &m, 0);
                if (n < 0) {
                    return errno;
                }
                d.size = b.empty() ? 0 : size_t(n);
                d.truncated = (m.msg_flags & MSG_TRUNC) != 0 || (b.empty() && n > 0);
                d.from = m.msg_namelen ? from_sockaddr(from.get()) : _remote;
                if (_ttl_wanted || _to_wanted) {
                    _control_of(m, d);
                }
                return 0;
            }

            // The TTL and the destination of a datagram's control messages.
            // The TTL: IPv4's an unsigned char of type IP_RECVTTL on the
            // BSDs and macOS, an int of type IP_TTL on Linux; IPv6's an int.
            // Asked and not there (the control block cut, MSG_CTRUNC, or no
            // such message): -2, which a protocol of the link takes as a
            // datagram that may have passed a router, never as one that did
            // not. The destination: empty when not there
            void _control_of(msghdr& m, udp::datagram& d) const noexcept {
                if (_ttl_wanted) {
                    d.ttl = -2;
                }
                if (m.msg_controllen == 0 || (m.msg_flags & MSG_CTRUNC)) {
                    return;
                }
                for (struct ::cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
                    const size_t size = c->cmsg_len - CMSG_LEN(0);
                    const auto* data = reinterpret_cast<const unsigned char*>(CMSG_DATA(c));
                    const bool v4 = c->cmsg_level == IPPROTO_IP;
                    const bool v6 = c->cmsg_level == IPPROTO_IPV6;
                    if (_ttl_wanted && ((v4 && (c->cmsg_type == IP_RECVTTL || c->cmsg_type == IP_TTL)) || (v6 && c->cmsg_type == UdpHopLimitMessage))) {
                        if (size >= sizeof(int)) {
                            int v;
                            std::memcpy(&v, data, sizeof(int));
                            d.ttl = v >= 0 && v <= 255 ? v : -2;
                        } else if (size >= 1) {
                            d.ttl = data[0];
                        }
                        continue;
                    }
                    if (!_to_wanted) {
                        continue;
                    }
                    if (v4 && c->cmsg_type == UdpDestination4Message && size >= UdpDestination4Offset + 4) {
                        const unsigned char* a = data + UdpDestination4Offset;
                        d.to = ip_address::v4(a[0], a[1], a[2], a[3]);
                    } else if (v6 && c->cmsg_type == UdpPktinfo6Message && size >= 16) {
                        array<uint8_t, 16> a;
                        std::memcpy(a.data(), data, 16);
                        d.to = ip_address::v6(a).unmap();
                    }
                }
            }

            // An address the socket cannot take: EAFNOSUPPORT for an IPv6
            // one on an IPv4 socket, invalid_address for a zone that names
            // no interface (as a connect's)
            io::error _unreachable(const endpoint& to) const noexcept {
                if (_family == AF_INET && !to.address().unmap().is_v4()) {
                    return system_error(EAFNOSUPPORT, "write", to.to_string());
                }
                return net_error(errc::invalid_address, "write", to.to_string());
            }

            // A datagram larger than one call takes (os::MaxIoCount; macOS
            // would refuse it with EINVAL): EMSGSIZE, as a datagram too
            // large for the protocol, never split into two (DESIGN 840)
            io::error _too_long() const noexcept {
                return system_error(EMSGSIZE, "write", describe());
            }

            SGCL_INLINE_HOT optional<io::error> _check(int dir, const char* op) const noexcept {
                if (_d.closing()) {
                    return closed_error(op, describe());
                }
                if (_d.expired(dir)) {
                    return system_error(ETIMEDOUT, op, describe());
                }
                return nullopt;
            }

            Descriptor _d;
            endpoint _local;
            endpoint _remote;
            int _family;
            bool _ttl_wanted = false;   // ask_ttl, ttl_asked: each datagram's TTL read from its control messages
            bool _to_wanted = false;    // ask_destination, destination_asked: its destination too
        };
    }
}

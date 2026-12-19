//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/ping.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>

#include <sgcl/net/ping.h>
#include <sgcl/async/select.h>
#include <sgcl/net/dns.h>
#include <sgcl/crypto/random.h>
#include <sgcl/net/detail/fd.h>
#include <src/net/detail/sockaddr.h>
#include <src/net/socket_state.h>
#include <src/net/detail/lent.h>
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <netinet/in.h>
#include <unistd.h>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net {
    namespace detail {
        uint16_t icmp_checksum(const uint8_t* p, size_t n) noexcept {
            uint32_t sum = 0;
            for (size_t i = 0; i + 1 < n; i += 2) {
                sum += uint32_t(p[i]) << 8 | p[i + 1];
            }
            if (n & 1) {
                sum += uint32_t(p[n - 1]) << 8;
            }
            while (sum >> 16) {
                sum = (sum & 0xFFFF) + (sum >> 16);
            }
            return uint16_t(~sum);
        }

        const uint8_t* ping_quoted_echo(const uint8_t* orig, size_t on, bool v4, bool raw, uint16_t id, uint16_t seq, const uint8_t* cookie, const ip_address& target) noexcept {
            const ip_address t = target.unmap();
            const auto want = t.bytes();
            size_t at = 0;
            if (v4) {
                if (on < 20 || (orig[0] >> 4) != 4 || !t.is_v4()) {
                    return nullptr;
                }
                const size_t ihl = size_t(orig[0] & 15) * 4;
                if (ihl < 20 || on < ihl || orig[9] != 1) {   // 1: ICMP
                    return nullptr;
                }
                if ((uint16_t(orig[6] << 8 | orig[7]) & 0x1FFF) != 0) {
                    return nullptr;   // a fragment past the first: no ICMP head in it
                }
                for (size_t i = 0; i < 4; ++i) {
                    if (orig[16 + i] != want[12 + i]) {
                        return nullptr;   // sent to another
                    }
                }
                at = ihl;
            } else {
                if (on < 40 || (orig[0] >> 4) != 6 || t.is_v4()) {
                    return nullptr;
                }
                for (size_t i = 0; i < 16; ++i) {
                    if (orig[24 + i] != want[i]) {
                        return nullptr;
                    }
                }
                uint8_t next = orig[6];
                at = 40;
                for (int hops = 0; next != 58; ++hops) {   // 58: ICMPv6
                    if (hops == 8 || on < at + 8) {
                        return nullptr;
                    }
                    if (next == 0 || next == 43 || next == 60) {   // hop-by-hop, routing, destination options: (length + 1) * 8 bytes
                        const size_t len = (size_t(orig[at + 1]) + 1) * 8;
                        next = orig[at];
                        at += len;
                    } else if (next == 44) {   // fragment: 8 bytes, and only the first fragment carries the ICMP head
                        if ((uint16_t(orig[at + 2] << 8 | orig[at + 3]) & 0xFFF8) != 0) {
                            return nullptr;
                        }
                        next = orig[at];
                        at += 8;
                    } else {
                        return nullptr;
                    }
                }
            }
            if (on < at + 8) {
                return nullptr;
            }
            const uint8_t* icmp = orig + at;
            const size_t left = on - at;
            if (icmp[0] != (v4 ? 8 : 128) || uint16_t(icmp[6] << 8 | icmp[7]) != seq) {
                return nullptr;   // not an echo request, or another's
            }
            if (raw && uint16_t(icmp[4] << 8 | icmp[5]) != id) {
                return nullptr;   // a datagram socket's identifier is the system's: compared on a raw socket only
            }
            if (left >= 16) {
                for (size_t i = 0; i < 8; ++i) {
                    if (icmp[8 + i] != cookie[i]) {
                        return nullptr;
                    }
                }
            }
            return icmp;
        }

        PingSeen ping_parse(const uint8_t* p, size_t n, bool v4, bool raw, uint16_t id, uint16_t seq, const uint8_t* cookie, const ip_address& target) noexcept {
            PingSeen r;
            if (v4 && n >= 20 && (p[0] >> 4) == 4) {   // the IP head before the ICMP message (a raw socket, macOS's datagram one)
                size_t ihl = size_t(p[0] & 15) * 4;
                if (ihl < 20 || n < ihl) {
                    return r;
                }
                r.ttl = p[8];
                p += ihl;
                n -= ihl;
            }
            if (n < 8) {
                return r;
            }
            uint8_t type = p[0];
            bool echo_reply = v4 ? type == 0 : type == 129;
            if (!echo_reply) {
                bool unreachable = v4 ? type == 3 : type == 1;
                bool exceeded = v4 ? type == 11 : type == 3;
                if (!unreachable && !exceeded) {
                    return r;
                }
                if (ping_quoted_echo(p + 8, n - 8, v4, raw, id, seq, cookie, target)) {
                    r.kind = unreachable ? PingSeen::kind::unreachable : PingSeen::kind::exceeded;
                    r.bytes = n;
                }
                return r;
            }
            if (n < 16) {
                return r;
            }
            uint16_t rseq = uint16_t(p[6] << 8 | p[7]);
            uint16_t rid = uint16_t(p[4] << 8 | p[5]);
            bool same = true;
            for (size_t i = 0; i < 8; ++i) {
                same &= p[8 + i] == cookie[i];
            }
            if (rseq != seq || !same || (raw && rid != id)) {
                return r;   // another echo's reply (a datagram socket of Linux has its own identifier)
            }
            r.kind = PingSeen::kind::reply;
            r.bytes = n;
            return r;
        }

        expected<udp::socket, io::error> icmp_socket(int family, int ttl, bool& raw) noexcept {
            int proto = family == AF_INET ? IPPROTO_ICMP : IPPROTO_ICMPV6;
            raw = false;
            int s = ::socket(family, SOCK_DGRAM, proto);
            if (s < 0) {
                int first = errno;
                s = ::socket(family, SOCK_RAW, proto);
                if (s < 0) {
                    // neither: on Linux, the user's group outside net.ipv4.ping_group_range and no CAP_NET_RAW
                    return unexpected(system_error(first == EACCES || first == EPERM ? first : errno, "ping",
                                                   string("no ICMP socket: on Linux, net.ipv4.ping_group_range must hold the user's group, or the program "
                                                          "needs CAP_NET_RAW")));
                }
                raw = true;
            }
            if (!prepare_socket(s)) {
                int e = errno;
                ::close(s);
                return unexpected(system_error(e, "ping", string("socket")));
            }
            if (ttl > 0) {
                if (family == AF_INET) {
                    (void)::setsockopt(s, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);
                } else {
                    (void)::setsockopt(s, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &ttl, sizeof ttl);
                }
            }
            return UdpAccess::make(make_tracked<UdpImpl>(s, family, local_of(s), endpoint()));
        }

        async::task<expected<ping_reply, io::error>> ping_one(string host, ping_options o) noexcept {
            auto ip = ip_address::parse(host);
            if (!ip) {
                auto found = co_await dns::async_lookup(host, o.stop);
                if (!found) {
                    co_return unexpected(found.error());
                }
                if (found->empty()) {
                    co_return unexpected(net_error(net::errc::host_not_found, "ping", host));
                }
                ip = (*found)[0];
            }
            bool v4 = ip->is_v4() || ip->is_v4_mapped();
            int family = v4 ? AF_INET : AF_INET6;
            bool raw = false;
            auto u = icmp_socket(family, o.ttl, raw);
            if (!u) {
                co_return unexpected(u.error());
            }
            // the request: type, code, checksum, identifier, sequence, then a cookie and the payload's pattern
            size_t payload = o.size < 8 ? 8 : o.size;
            // rules-lint: ok the program's payload size, held for the call it awaits
            std::vector<uint8_t> req(8 + payload);
            uint8_t rnd[12];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(rnd), sizeof rnd));
            uint16_t id = uint16_t(rnd[0] << 8 | rnd[1]);
            uint16_t seq = uint16_t(rnd[2] << 8 | rnd[3]);
            req[0] = v4 ? 8 : 128;
            req[4] = uint8_t(id >> 8);
            req[5] = uint8_t(id);
            req[6] = uint8_t(seq >> 8);
            req[7] = uint8_t(seq);
            for (size_t i = 0; i < 8; ++i) {
                req[8 + i] = rnd[4 + i];   // the cookie: a reply of another process's echo is not ours
            }
            for (size_t i = 16; i < req.size(); ++i) {
                req[i] = uint8_t(i);
            }
            if (v4) {
                uint16_t c = icmp_checksum(req.data(), req.size());
                req[2] = uint8_t(c >> 8);
                req[3] = uint8_t(c);
            }
            endpoint to(*ip, 0);
            if (o.timeout > duration::zero()) {
                u->set_read_deadline(sgcl::clock::now() + o.timeout);
            }
            // a stop closes the socket, which ends the wait
            tracked_ptr<async::promise<bool>> done = make_tracked<async::promise<bool>>();
            std::atomic<bool> stopped = {false};
            bool watching = o.stop.stop_possible();
            async::task<> closer;
            if (watching) {
                closer = async::spawn([](udp::socket u, async::stop_token stop, tracked_ptr<async::promise<bool>> done, std::atomic<bool>* stopped) -> async::task<> {
                    bool now = false;
                    co_await async::select(stop.on_stop([&] { now = true; }), done->on_done([] {}));
                    if (now) {
                        stopped->store(true);
                        (void)u.close();
                    }
                }(*u, o.stop, done, &stopped));
            }
            auto start = sgcl::clock::now();
            auto sent = co_await net::detail::async_lent_send_to(*u, span<const byte>(reinterpret_cast<const byte*>(req.data()), req.size()), to);
            expected<ping_reply, io::error> out = unexpected(io::error(io::errc::closed, "ping", host));
            if (!sent) {
                out = unexpected(sent.error());
            } else {
                // a reply whole: an IPv4 header of at most 60 bytes, then the
                // echo of the request; an ICMP error quotes at most a datagram
                // of 576 bytes (RFC 1812 §4.3.2.3). A longer datagram is cut,
                // and so is no reply to this request. Reactor I/O, the frame
                // keeps the buffer
                // rules-lint: ok the program's payload size, held for the call it awaits
                std::vector<uint8_t> in(std::max<size_t>(576, 60 + req.size()));
                for (;;) {
                    auto d = co_await net::detail::async_lent_receive_from(*u, span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
                    auto now = sgcl::clock::now();
                    if (!d) {
                        out = stopped.load() ? unexpected(io::error(error_code(ECANCELED, std::system_category()), "ping", host)) : unexpected(d.error());
                        break;
                    }
                    PingSeen seen = ping_parse(in.data(), d->size, v4, raw, id, seq, rnd + 4, *ip);
                    if (seen.kind == PingSeen::kind::other) {
                        continue;
                    }
                    if (seen.kind != PingSeen::kind::reply) {
                        bool unreachable = seen.kind == PingSeen::kind::unreachable;
                        out = unexpected(io::error(error_code(unreachable ? EHOSTUNREACH : ETIMEDOUT, std::system_category()), "ping",
                                                   string::concat(unreachable ? string("unreachable from ") : string("time exceeded at "), d->from.address().to_string())));
                        break;
                    }
                    size_t n = seen.bytes;
                    int ttl = seen.ttl;
                    uint16_t rseq = seq;
                    ping_reply r;
                    r.from = d->from.address();
                    r.rtt = now - start;
                    r.bytes = n;
                    r.ttl = ttl;
                    r.sequence = rseq;
                    out = r;
                    break;
                }
            }
            (void)u->close();
            if (watching) {
                done->set_value(true);
                co_await closer;
            }
            co_return out;
        }
    }
}

namespace sgcl::inline v1::net {
    expected<ping_reply, io::error> ping(const string& host, const ping_options& o) {
        return detail::ping_one(host, o).wait();
    }

    async::task<expected<ping_reply, io::error>> async_ping(string host, ping_options o) noexcept {
        return detail::ping_one(std::move(host), std::move(o));
    }
}

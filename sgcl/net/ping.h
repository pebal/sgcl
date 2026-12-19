//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <sys/socket.h>

// ICMP echo (ping, RFC 792 and RFC 4443): an echo request and its reply,
// over an unprivileged datagram socket of ICMP where the system has one
// (macOS; Linux within net.ipv4.ping_group_range), else a raw socket
// (root, or CAP_NET_RAW on Linux)
namespace sgcl::inline v1::net {
    // How an echo is asked for
    struct ping_options {
        duration timeout = std::chrono::seconds(2);   // the reply waited for at most; zero: none
        size_t size = 56;                             // the payload's bytes (56: ping's own, 64 with the ICMP head); 8 at least
        int ttl = 0;                                  // the request's TTL (hop limit); 0: the system's
        async::stop_token stop;                       // the wait ended with ECANCELED
    };

    // An echo's reply: who answered, after how long, with how much, and
    // the TTL its packet arrived with (-1 where the socket does not tell)
    struct ping_reply {
        ip_address from;
        duration rtt;
        size_t bytes = 0;          // the ICMP message's size, head included
        int ttl = -1;
        uint16_t sequence = 0;
    };

    namespace detail {
        SGCL_API uint16_t icmp_checksum(const uint8_t* p, size_t n) noexcept;

        // What a datagram of an ICMP socket is to an echo of ours: its
        // reply, an error about it (the original's head inside, RFC 792 /
        // RFC 4443), or another's message
        struct PingSeen {
            enum class kind : uint8_t { other, reply, unreachable, exceeded } kind = kind::other;
            size_t bytes = 0;   // the ICMP message's size
            int ttl = -1;       // from the IPv4 head when the datagram has one
        };

        // The quoted datagram of an ICMP error (RFC 792: the IP head and at
        // least 8 bytes of the original; RFC 4443: as much as fits): its
        // ICMP head when the datagram was an echo request of ours to
        // `target` (the quoted destination, the type, the sequence, the
        // identifier on a raw socket, the cookie when quoted); null else.
        // An IPv6 head's extension headers before ICMPv6 are walked
        // (hop-by-hop, routing, destination options, fragment)
        SGCL_API const uint8_t* ping_quoted_echo(const uint8_t* orig, size_t on, bool v4, bool raw, uint16_t id, uint16_t seq, const uint8_t* cookie, const ip_address& target) noexcept;

        SGCL_API PingSeen ping_parse(const uint8_t* p, size_t n, bool v4, bool raw, uint16_t id, uint16_t seq, const uint8_t* cookie, const ip_address& target) noexcept;

        // An ICMP socket of the family: a datagram one, else a raw one;
        // raw tells which (a raw IPv4 socket's datagrams carry the IP head,
        // and only a raw socket keeps the identifier as written)
        SGCL_API expected<udp::socket, io::error> icmp_socket(int family, int ttl, bool& raw) noexcept;

        SGCL_API async::task<expected<ping_reply, io::error>> ping_one(string host, ping_options o) noexcept;
    }

    // An ICMP echo to the host (a name or an address, IPv4 or IPv6) and its
    // reply: who answered and after how long. ETIMEDOUT past the timeout,
    // EHOSTUNREACH for a host or a network an ICMP error says cannot be
    // reached, ETIMEDOUT with "time exceeded" for a TTL that ran out.
    //
    //     auto r = net::ping("example.com");
    //     println("{} ms", r->rtt.milliseconds());
    // `ping(...)` on this thread, `co_await async_ping(...)` in a task
    SGCL_API expected<ping_reply, io::error> ping(const string& host, const ping_options& o = {});

    SGCL_API async::task<expected<ping_reply, io::error>> async_ping(string host, ping_options o = {}) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::ping_options) == 32);
    static_assert(alignof(sgcl::net::ping_options) == 8);
    static_assert(sizeof(sgcl::net::ping_reply) == 56);
    static_assert(alignof(sgcl::net::ping_reply) == 8);
}
#endif
// ABI layout end

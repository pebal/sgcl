//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>   // SGCL_SIMULATION
#include <sgcl/net/ip.h>
#include <sgcl/core/string.h>

#include <arpa/inet.h>
#include <cstdint>
#include <cstring>
#include <net/if.h>
#include <netinet/in.h>
#include <string_view>
#include <sys/socket.h>
#include <sys/un.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::net::detail {
    using namespace sgcl::detail;
    // A socket address of any family, as the calls take and give it
    struct SockAddr {
        sockaddr_storage storage = {};
        socklen_t size = sizeof(sockaddr_storage);

        SGCL_INLINE_HOT sockaddr* get() noexcept {
            return reinterpret_cast<sockaddr*>(&storage);
        }

        SGCL_INLINE_HOT const sockaddr* get() const noexcept {
            return reinterpret_cast<const sockaddr*>(&storage);
        }

        SGCL_INLINE_HOT int family() const noexcept {
            return storage.ss_family;
        }
    };

#if SGCL_SIMULATION
    // The index of the interface of a name among the run's machine's
    // (interface_by_name's), 0 for none: scope_of in a run, on its thread
    // (src/net/interface.cpp)
    SGCL_API uint32_t run_zone_index(std::string_view name) noexcept;
#endif

    // The interface index of a zone: a number as it stands ("%4"), a name
    // through if_nametoindex ("%en0"), in a run of sgcl::sim the run's
    // machine's; 0 when there is none, or no such interface
    inline uint32_t scope_of(const ip_address& a) noexcept {
        if (!a.has_zone()) {
            return 0;
        }
        auto zone = a.zone();
        uint64_t n = 0;
        bool digits = true;
        for (char c : std::string_view(zone.data(), zone.size())) {
            if (c < '0' || c > '9') {
                digits = false;
                break;
            }
            n = n * 10 + uint64_t(c - '0');
            if (n > 0xffffffffu) {
                return 0;   // no index is that large: no interface, not another one's by wrap-around
            }
        }
        if (digits) {
            return uint32_t(n);
        }
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            return run_zone_index(std::string_view(zone.data(), zone.size()));   // the run's machine's interfaces, never the host's (DESIGN 1585)
        }
#endif
        return ::if_nametoindex(zone.c_str());
    }

    // The endpoint as the address of a socket of the family: an IPv4
    // address on an IPv6 socket as the mapped one (a dual-stack socket
    // reaches IPv4 so); false for an IPv6 address on an IPv4 socket, and
    // for a zone that names no interface
    inline bool to_sockaddr(const endpoint& e, int family, SockAddr& out) noexcept {
        out = SockAddr();
        auto a = e.address();
        if (family == AF_INET) {
            a = a.unmap();
            if (!a.is_v4()) {
                return false;
            }
            auto* s = reinterpret_cast<sockaddr_in*>(&out.storage);
            s->sin_family = AF_INET;
#ifdef __APPLE__
            s->sin_len = sizeof(sockaddr_in);
#endif
            s->sin_port = htons(e.port());
            auto b = a.bytes();
            std::memcpy(&s->sin_addr, &b[12], 4);
            out.size = sizeof(sockaddr_in);
            return true;
        }
        auto* s = reinterpret_cast<sockaddr_in6*>(&out.storage);
        s->sin6_family = AF_INET6;
#ifdef __APPLE__
        s->sin6_len = sizeof(sockaddr_in6);
#endif
        s->sin6_port = htons(e.port());
        auto b = a.bytes();   // an IPv4 address comes out mapped
        std::memcpy(&s->sin6_addr, &b[0], 16);
        if (a.has_zone()) {
            s->sin6_scope_id = scope_of(a);
            if (s->sin6_scope_id == 0) {
                return false;
            }
        }
        out.size = sizeof(sockaddr_in6);
        return true;
    }

    // The address of an IP socket as an endpoint: an IPv4-mapped address
    // (what a dual-stack socket reports for an IPv4 peer) as the IPv4 one,
    // a scope as the zone (the interface's name, or its number when it has
    // none); the empty endpoint for any other family
    inline endpoint from_sockaddr(const sockaddr* sa) noexcept {
        if (sa->sa_family == AF_INET) {
            auto* s = reinterpret_cast<const sockaddr_in*>(sa);
            auto* b = reinterpret_cast<const uint8_t*>(&s->sin_addr);
            return endpoint(ip_address::v4(b[0], b[1], b[2], b[3]), ntohs(s->sin_port));
        }
        if (sa->sa_family == AF_INET6) {
            auto* s = reinterpret_cast<const sockaddr_in6*>(sa);
            array<uint8_t, 16> b;
            std::memcpy(b.data(), &s->sin6_addr, 16);
            auto a = ip_address::v6(b).unmap();
            if (s->sin6_scope_id != 0 && a.is_v6()) {
                char name[IF_NAMESIZE] = {};
                if (::if_indextoname(s->sin6_scope_id, name)) {
                    a = a.with_zone(string(name));
                } else {
                    a = a.with_zone(sgcl::to_string(s->sin6_scope_id));
                }
            }
            return endpoint(a, ntohs(s->sin6_port));
        }
        return endpoint();
    }

    // The address of a unix socket at the path; false for a path longer
    // than sun_path holds (104 bytes on macOS, 108 on Linux, the
    // terminator included) or with a NUL in it
    SGCL_API bool unix_sockaddr(const string& path, SockAddr& out) noexcept;

    // The endpoint the socket is bound to (getsockname); empty for a unix socket
    SGCL_INLINE_HOT endpoint local_of(int fd) noexcept {
        SockAddr a;
        if (::getsockname(fd, a.get(), &a.size) != 0) {
            return endpoint();
        }
        return from_sockaddr(a.get());
    }

    SGCL_INLINE_HOT endpoint remote_of(int fd) noexcept {
        SockAddr a;
        if (::getpeername(fd, a.get(), &a.size) != 0) {
            return endpoint();
        }
        return from_sockaddr(a.get());
    }
}

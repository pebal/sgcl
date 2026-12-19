//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/interface.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/interface.h>
#include <src/net/detail/sockaddr.h>
#include <cerrno>
#include <cstring>
#include <ifaddrs.h>
#include <net/if.h>
#include <string_view>
#include <sys/socket.h>

#include <cstdint>
#include <utility>
#if SGCL_SIMULATION
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE
#include <sgcl/net/simulated_network.h>
#include <src/net/simulated_network_state.h>
#include <src/sim/hooks.h>
#endif

namespace sgcl::inline v1::net {
    expected<network_interface, io::error> interface_by_name(string_view name) noexcept {
        auto all = detail::list_interfaces();
        if (!all) {
            return io::detail::fail(all);
        }
        for (auto& i : *all) {
            if (i.name == name) {
                return i;
            }
        }
        return io::detail::fail(detail::system_error(ENXIO, "interface", string(name)));
    }
}

namespace sgcl::inline v1::net {
    namespace detail {
#if SGCL_SIMULATION
        namespace {
            // A run's machine's interfaces (DESIGN 1579): one, holding the
            // address the simulated network gave the machine's host. Its
            // prefix is 0: every host of the simulated network is on the
            // machine's one link, whatever address it was given, so what
            // decides by the interfaces whether a sender is on the link (the
            // mDNS responder) answers as the network delivers. Up, multicast,
            // index 1, "sim0"; no loopback interface (a machine's loopback is
            // its own address to the simulated network)
            SGCL_NOINLINE vector<network_interface> machine_interfaces() {
                vector<network_interface> out;
                const SimHere here = sim_here();
                if (!here.host) {
                    return out;
                }
                network_interface ifi;
                ifi.name = string("sim0");
                ifi.index = 1;
                ifi.up = true;
                ifi.multicast = true;
                ifi.addresses.push_back(ip_network(here.host->address, 0));
                out.push_back(std::move(ifi));
                return out;
            }
        }
#endif

#if SGCL_SIMULATION
        uint32_t run_zone_index(std::string_view name) noexcept {
            for (const auto& i : machine_interfaces()) {
                if (i.name.as_string_view() == name) {
                    return i.index;
                }
            }
            return 0;
        }
#endif

        expected<vector<network_interface>, io::error> list_interfaces() noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {   // the real machine's never read in a run
                return machine_interfaces();
            }
#endif
            ifaddrs* list = nullptr;
            if (::getifaddrs(&list) != 0) {
                return io::detail::fail(system_error(errno, "interfaces"));
            }
            vector<network_interface> out;
            for (ifaddrs* p = list; p; p = p->ifa_next) {
                if (!p->ifa_name) {
                    continue;
                }
                std::string_view name(p->ifa_name);
                size_t at = out.size();
                for (size_t i = 0; i < out.size(); ++i) {
                    if (out[i].name.as_string_view() == name) {
                        at = i;
                        break;
                    }
                }
                if (at == out.size()) {
                    network_interface ifi;
                    ifi.name = string(name);
                    ifi.index = ::if_nametoindex(p->ifa_name);
                    ifi.up = (p->ifa_flags & IFF_UP) != 0;
                    ifi.loopback = (p->ifa_flags & IFF_LOOPBACK) != 0;
                    ifi.multicast = (p->ifa_flags & IFF_MULTICAST) != 0;
                    out.push_back(std::move(ifi));
                }
                const sockaddr* a = p->ifa_addr;
                if (!a || (a->sa_family != AF_INET && a->sa_family != AF_INET6)) {
                    continue;
                }
                ip_address address = from_sockaddr(a).address();
                int bits = a->sa_family == AF_INET ? 32 : 128;
                if (const sockaddr* m = p->ifa_netmask) {
                    if (a->sa_family == AF_INET) {
                        auto* m4 = reinterpret_cast<const sockaddr_in*>(m);
                        bits = mask_bits(reinterpret_cast<const uint8_t*>(&m4->sin_addr), 4);
                    } else {
                        auto* m6 = reinterpret_cast<const sockaddr_in6*>(m);
                        bits = mask_bits(reinterpret_cast<const uint8_t*>(&m6->sin6_addr), 16);
                    }
                }
                out[at].addresses.push_back(ip_network(address, bits));
            }
            ::freeifaddrs(list);
            return out;
        }

        expected<network_interface, io::error> interface_at(uint32_t index) noexcept {
            auto all = list_interfaces();
            if (!all) {
                return io::detail::fail(all);
            }
            for (auto& i : *all) {
                if (i.index == index && index != 0) {
                    return i;
                }
            }
            return io::detail::fail(system_error(ENXIO, "interface", to_string(index)));
        }
    }
}

namespace sgcl::inline v1::net {
    expected<vector<network_interface>, io::error> interfaces() noexcept {
        return detail::list_interfaces();
    }

    expected<network_interface, io::error> interface_by_index(uint32_t index) noexcept {
        return detail::interface_at(index);
    }
}

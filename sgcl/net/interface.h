//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net {
    namespace detail { using namespace sgcl::detail; }

    // A network interface of this machine, as getifaddrs gives it (in a
    // simulated run, on its thread, the machine's one simulated interface,
    // DESIGN 1579): its name ("en0", "lo0"), its index (if_nametoindex: the
    // zone of an IPv6 address on it, the interface a multicast group is
    // joined on), its addresses with their prefix lengths, and whether it
    // is up, a loopback, able to multicast. Go's net.Interface with its
    // Addrs. A plain struct; a snapshot, not a handle to the interface.
    struct network_interface {
        string name;
        uint32_t index = 0;
        vector<ip_network> addresses;
        bool up = false;
        bool loopback = false;
        bool multicast = false;
    };

    namespace detail {
        // The prefix length of a netmask of `n` bytes: its leading ones
        SGCL_INLINE_HOT int mask_bits(const uint8_t* m, size_t n) noexcept {
            int bits = 0;
            for (size_t i = 0; i < n; ++i) {
                uint8_t b = m[i];
                while (b & 0x80) {
                    ++bits;
                    b = uint8_t(b << 1);
                }
                if (m[i] != 0xFF) {
                    break;
                }
            }
            return bits;
        }

        // The interfaces of getifaddrs, one entry per name in the list's
        // order (getifaddrs gives one per address, and one per link); in a
        // simulated run, on its thread, the machine's one interface, "sim0"
        // (index 1, up, multicast, the machine's simulated address with
        // prefix 0), and no getifaddrs
        SGCL_API expected<vector<network_interface>, io::error> list_interfaces() noexcept;

        // The interface of `index`, or not found
        SGCL_API expected<network_interface, io::error> interface_at(uint32_t index) noexcept;
    }

    // The interfaces of this machine, each once, in the system's order:
    // Go's net.Interfaces with each one's Addrs
    SGCL_API expected<vector<network_interface>, io::error> interfaces() noexcept;

    // The interface of that name ("lo0", "eth0"): Go's
    // net.InterfaceByName; ENXIO when there is none
    SGCL_API expected<network_interface, io::error> interface_by_name(string_view name) noexcept;

    // The interface of that index: Go's net.InterfaceByIndex; ENXIO when
    // there is none (0 is none)
    SGCL_API expected<network_interface, io::error> interface_by_index(uint32_t index) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::network_interface) == 48);
    static_assert(alignof(sgcl::net::network_interface) == 8);
}
#endif
// ABI layout end

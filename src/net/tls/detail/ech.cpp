//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/ech.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <src/net/tls/detail/ech.h>
#include <src/net/tls/detail/messages.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::tls::detail {
    std::vector<byte> write_ech_config(uint8_t id, uint16_t kem, const Bytes& public_key, const std::vector<uint32_t>& suites, uint8_t max_name_length,
                                              std::string_view public_name) noexcept {
        std::vector<byte> out;
        Builder w(out);
        w.u16(EchExtension);
        auto contents = w.block16();
        w.u8(id);
        w.u16(kem);
        {
            auto p = w.block16();
            w.bytes(public_key);
        }
        {
            auto s = w.block16();
            for (uint32_t x : suites) {
                w.u16(uint16_t(x >> 16));
                w.u16(uint16_t(x));
            }
        }
        w.u8(max_name_length);
        {
            auto n = w.block8();
            w.bytes(public_name.data(), public_name.size());
        }
        {
            auto x = w.block16();
        }
        return out;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/net/detail/client_key.h>

#include <sgcl/core/aliases.h>
#include <sgcl/crypto/sha256.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    std::string client_key(std::string_view kind, std::string_view name) {
        std::string key;
        if (name.size() <= ClientKeyText) {
            key.reserve(kind.size() + name.size());
            key.append(kind).append(name);
            return key;
        }
        static constexpr char Hex[] = "0123456789abcdef";
        const auto d = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(name.data()), name.size()));
        key.reserve(kind.size() + 1 + 2 * d.size());
        key.append(kind).push_back('#');
        for (byte b : d) {
            key.push_back(Hex[uint8_t(b) >> 4]);
            key.push_back(Hex[uint8_t(b) & 15]);
        }
        return key;
    }
}

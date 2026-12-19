//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/sha3.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha3.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    auto cshake128::of(span<const byte> data, size_t n, span<const byte> customization) noexcept -> secret_bytes {
        return _once<cshake128>(data, n, customization);
    }

    auto cshake256::of(span<const byte> data, size_t n, span<const byte> customization) noexcept -> secret_bytes {
        return _once<cshake256>(data, n, customization);
    }

    auto kmac128::of(span<const byte> data, span<const byte> key, size_t tag_size,
                           span<const byte> customization) -> vector<byte> {
        kmac128 mac(key, tag_size, customization);
        mac.update(data);
        return mac.value();
    }

    auto kmac256::of(span<const byte> data, span<const byte> key, size_t tag_size,
                           span<const byte> customization) -> vector<byte> {
        kmac256 mac(key, tag_size, customization);
        mac.update(data);
        return mac.value();
    }

    auto turboshake128::of(span<const byte> data, size_t n, uint8_t domain) -> secret_bytes {
        return _once<turboshake128>(data, n, domain);
    }

    auto turboshake256::of(span<const byte> data, size_t n, uint8_t domain) -> secret_bytes {
        return _once<turboshake256>(data, n, domain);
    }

    auto kt128::of(span<const byte> data, size_t n, span<const byte> customization) -> secret_bytes {
        return _once<kt128>(data, n, customization);
    }

    auto kt256::of(span<const byte> data, size_t n, span<const byte> customization) -> secret_bytes {
        return _once<kt256>(data, n, customization);
    }
}

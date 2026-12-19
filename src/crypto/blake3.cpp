//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/blake3.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/crypto/blake3.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/blake3.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/sha256.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    blake3::blake3(span<const byte> key) {
        if (key.size() != key_size) {
            throw invalid_argument("sgcl::crypto::blake3: a key of another length than 32 bytes");
        }
        _init_keyed(key);
    }

    bool blake3::verify(span<const byte> tag) const noexcept {
        // the 32-byte output alone (DESIGN 1484): the length is public
        if (tag.size() != 32) {
            return false;
        }
        unsigned char mine[32];
        _state.output(mine, 32, 0);
        bool ok = detail::equal_bytes(mine, detail::bytes(tag.data()), 32);
        detail::secure_zero(mine, sizeof mine);
        return ok;
    }

    bool blake3::verify(span<const byte> tag, size_t length) const {
        if (length == 0 || length > 64) {
            throw invalid_argument("sgcl::crypto::blake3: a tag length outside 1 to 64 bytes");
        }
        if (tag.size() != length) {
            return false;
        }
        unsigned char mine[64];
        _state.output(mine, length, 0);
        bool ok = detail::equal_bytes(mine, detail::bytes(tag.data()), length);
        detail::secure_zero(mine, sizeof mine);
        return ok;
    }

    blake3 blake3::for_derive_key(span<const byte> context) noexcept {
        detail::Blake3State c;
        c.init(detail::sha256_iv, detail::blake3_derive_key_context, true);
        c.update(detail::bytes(context.data()), context.size());
        unsigned char context_key[32];
        c.output(context_key, 32, 0);
        uint32_t words[8];
        for (int i = 0; i < 8; ++i) {
            words[i] = detail::load_le32(context_key + 4 * i);
        }
        blake3 h(Mode{});
        h._state.init(words, detail::blake3_derive_key_material, true);
        detail::secure_zero(context_key, sizeof context_key);
        detail::secure_zero(words, sizeof words);
        detail::secure_zero_object(c);
        return h;
    }
}

namespace sgcl::inline v1::crypto {
    array<byte, 32> blake3::of(span<const byte> data, span<const byte> key) {
        blake3 h(key);
        h.update(data);
        return h.value();
    }
}

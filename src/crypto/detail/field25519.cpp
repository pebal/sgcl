//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/field25519.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/field25519.h>

#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    Fe fe_from_bytes(const unsigned char* s) noexcept {
        uint64_t w0 = load_le64(s), w1 = load_le64(s + 8), w2 = load_le64(s + 16), w3 = load_le64(s + 24);
        Fe h;
        h.v[0] = w0 & fe_mask51;
        h.v[1] = (w0 >> 51 | w1 << 13) & fe_mask51;
        h.v[2] = (w1 >> 38 | w2 << 26) & fe_mask51;
        h.v[3] = (w2 >> 25 | w3 << 39) & fe_mask51;
        h.v[4] = (w3 >> 12) & fe_mask51;
        return h;
    }
}

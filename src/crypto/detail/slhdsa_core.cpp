//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/slhdsa_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/slhdsa_core.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail::slhdsa {
    void base_2b(uint32_t* out, const uint8_t* x, unsigned b, size_t out_len) noexcept {
        size_t in = 0;
        unsigned bits = 0;
        uint64_t total = 0;
        for (size_t i = 0; i < out_len; ++i) {
            while (bits < b) {
                total = (total << 8) | x[in++];
                bits += 8;
            }
            bits -= b;
            out[i] = uint32_t(total >> bits) & ((1u << b) - 1);
        }
    }
}

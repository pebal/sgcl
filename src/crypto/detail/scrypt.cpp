//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/scrypt.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/scrypt.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    void scrypt_block_mix(const uint32_t* in, const uint32_t* v, uint32_t* out, uint32_t r) noexcept {
        uint32_t x[16], t[16];
        const size_t last = size_t(2 * r - 1) * 16;
        if (v) {
            for (int i = 0; i < 16; ++i) {
                x[i] = in[last + i] ^ v[last + i];
            }
        } else {
            std::memcpy(x, in + last, sizeof x);
        }
        for (uint32_t i = 0; i < 2 * r; ++i) {
            const uint32_t* piece = in + size_t(i) * 16;
            if (v) {
                const uint32_t* vp = v + size_t(i) * 16;
                for (int k = 0; k < 16; ++k) {
                    t[k] = piece[k] ^ vp[k];
                }
                salsa20_8_xor(x, t);
            } else {
                salsa20_8_xor(x, piece);
            }
            std::memcpy(out + (size_t(i / 2) + size_t(i % 2) * r) * 16, x, sizeof x);
        }
        secure_zero(x, sizeof x);   // Salsa20/8 states of the password's blocks
        if (v) {
            secure_zero(t, sizeof t);
        }
    }

    void scrypt_ro_mix(unsigned char* b, uint32_t r, uint32_t n, uint32_t* v, uint32_t* xy) noexcept {
        const size_t words = size_t(32) * r;
        uint32_t* x = xy;
        uint32_t* y = xy + words;
        for (size_t i = 0; i < words; ++i) {
            x[i] = load_le32(b + 4 * i);
        }
        for (uint32_t i = 0; i < n; i += 2) {
            sgcl::detail::copy_bytes(v + size_t(i) * words, x, words * 4);
            scrypt_block_mix(x, nullptr, y, r);
            sgcl::detail::copy_bytes(v + size_t(i + 1) * words, y, words * 4);
            scrypt_block_mix(y, nullptr, x, r);
        }
        const size_t integerify = size_t(2 * r - 1) * 16;
        for (uint32_t i = 0; i < n; i += 2) {
            uint32_t j = x[integerify] & (n - 1);
            scrypt_block_mix(x, v + size_t(j) * words, y, r);
            j = y[integerify] & (n - 1);
            scrypt_block_mix(y, v + size_t(j) * words, x, r);
        }
        for (size_t i = 0; i < words; ++i) {
            store_le32(b + 4 * i, x[i]);
        }
    }
}

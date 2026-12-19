//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/aes_modes.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    void aes_cbc_mac_portable(const AesPortableKey& k, unsigned char* chain, const unsigned char* in, size_t n) noexcept {
        unsigned char block[16];
        for (; n > 0; --n) {
            for (int i = 0; i < 16; ++i) {
                block[i] = (unsigned char)(in[i] ^ chain[i]);
            }
            aes_encrypt_block_portable(k, block, chain);
            in += 16;
        }
        secure_zero(block, sizeof block);
    }

    void aes_ctr32le_portable(const AesPortableKey& k, unsigned char* counter, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        unsigned char b[64];
        uint32_t c = load_le32(counter);
        while (n > 0) {
            const size_t m = n < 4 ? n : 4;
            for (size_t i = 0; i < 4; ++i) {
                std::memcpy(b + 16 * i, counter, 16);
                store_le32(b + 16 * i, uint32_t(c + uint32_t(i)));
            }
            aes_portable_encrypt4(k, b, b);
            for (size_t i = 0; i < 16 * m; ++i) {
                out[i] = (unsigned char)(in[i] ^ b[i]);
            }
            c += uint32_t(m);
            in += 16 * m;
            out += 16 * m;
            n -= m;
        }
        store_le32(counter, c);
        secure_zero(b, sizeof b);
    }
}

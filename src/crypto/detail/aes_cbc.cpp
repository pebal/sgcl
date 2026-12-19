//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/aes_cbc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/aes_portable.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/aes_cbc.h>

#include <cstddef>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    void aes_cbc_encrypt_portable(const AesPortableKey& k, unsigned char* iv, const unsigned char* in, unsigned char* out, size_t n) noexcept {
        unsigned char block[16];
        for (; n > 0; --n) {
            for (int i = 0; i < 16; ++i) {
                block[i] = (unsigned char)(in[i] ^ iv[i]);
            }
            aes_encrypt_block_portable(k, block, iv);
            std::memcpy(out, iv, 16);
            in += 16;
            out += 16;
        }
        secure_zero(block, sizeof block);
    }
}

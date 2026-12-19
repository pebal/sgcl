//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the ciphers of the password-based
// encryptions that old files use, for reading them only (DESIGN 538 lists DES,
// 3DES and RC2 among the ciphers not offered for encryption): DES and
// two- or three-key 3DES (FIPS 46-3, SP 800-67) and RC2 (RFC 2268), in CBC
// mode, decryption alone. No public type.
//
// Constant time: every lookup whose index is secret reads the whole table and
// keeps the wanted entry by a mask — DES's eight S-boxes (each joined with the
// permutation P into a table of 64 words), RC2's PITABLE in the key expansion
// and its key words K[R & 63] in the mashing rounds. The permutations of DES
// (IP, E, P, PC-1, PC-2, IP^-1) move bits by positions fixed in the standard.
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto::detail {
    // The sixteen round keys of one DES key, each eight 6-bit groups
    struct DesKey {
        uint8_t k[16][8];
    };

    SGCL_API void des_schedule(const uint8_t* key8, DesKey& out) noexcept;

    // One block (big-endian, as the standard numbers its bits) through the
    // sixteen rounds, the round keys in order (encrypt) or reversed (decrypt)
    SGCL_API uint64_t des_block(const DesKey& k, uint64_t block, bool decrypt) noexcept;

    // CBC decryption of n bytes (a multiple of 8) of DES (keys == 1) or of
    // 3DES EDE (keys == 3: P = D1(E2(D3(C)))); in and out may be the same
    SGCL_API void des_cbc_decrypt(const DesKey* keys, int count, const uint8_t* iv8, const uint8_t* in, uint8_t* out, size_t n) noexcept;

    // RC2's 64 key words of a key of len bytes (1 to 128) with the effective
    // key bits t1 (1 to 1024), RFC 2268 §2
    struct Rc2Key {
        uint16_t k[64];
    };

    SGCL_API void rc2_schedule(const uint8_t* key, size_t len, unsigned t1, Rc2Key& out) noexcept;

    SGCL_API void rc2_decrypt_block(const Rc2Key& k, const uint8_t* in8, uint8_t* out8) noexcept;

    SGCL_API void rc2_encrypt_block(const Rc2Key& k, const uint8_t* in8, uint8_t* out8) noexcept;

    SGCL_API void rc2_cbc_decrypt(const Rc2Key& k, const uint8_t* iv8, const uint8_t* in, uint8_t* out, size_t n) noexcept;
}

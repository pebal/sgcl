//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>

// Blowfish (Schneier, "Description of a New Variable-Length Key, 64-Bit
// Block Cipher", FSE 1993) with the key schedule of bcrypt's eksblowfish
// (Provos and Mazières, USENIX 1999), and bcrypt_pbkdf, the key derivation
// of OpenSSH's encrypted private keys (PROTOCOL.key; OpenBSD's
// bcrypt_pbkdf(3)): PBKDF2's shape over a bcrypt hash of the SHA-512 of the
// passphrase and of the salt, its output bytes spread across the blocks
// rather than one block after another.
//
// The initial state is the fraction of pi in hexadecimal, 18 words of the
// P-array and four S-boxes of 256 words, computed by tools/gen_pi_tables.py
// from Machin's formula. Blowfish reads its S-boxes at indices made of the key:
// it is not constant time, as no table-driven Blowfish is; here it serves
// only to turn a passphrase into a key, once, on the machine that holds the
// passphrase.
namespace sgcl::inline v1::crypto::detail {
    // the table itself in the library (src/crypto/detail/bcrypt_pbkdf.cpp): 4 KB
    // no program needs at compile time
    SGCL_API extern const uint32_t blowfish_pi[1042];

    struct Blowfish {
        uint32_t p[18];
        uint32_t s[4][256];

        SGCL_INLINE_HOT void init() noexcept {
            for (int i = 0; i < 18; ++i) {
                p[i] = blowfish_pi[i];
            }
            for (int b = 0; b < 4; ++b) {
                for (int i = 0; i < 256; ++i) {
                    s[b][i] = blowfish_pi[18 + 256 * b + i];
                }
            }
        }

        SGCL_INLINE_HOT uint32_t f(uint32_t x) const noexcept {
            return ((s[0][x >> 24] + s[1][(x >> 16) & 0xFF]) ^ s[2][(x >> 8) & 0xFF]) + s[3][x & 0xFF];
        }

        SGCL_INLINE_HOT void encipher(uint32_t& xl, uint32_t& xr) const noexcept {
            uint32_t l = xl ^ p[0], r = xr;
            for (int i = 1; i <= 16; i += 2) {
                r ^= f(l) ^ p[i];
                l ^= f(r) ^ p[i + 1];
            }
            xl = r ^ p[17];
            xr = l;
        }

        // The next 4 bytes of data as a big-endian word, the place wrapping
        // to the start at its end
        SGCL_INLINE_HOT static uint32_t stream_word(const uint8_t* data, size_t n, size_t& at) noexcept {
            uint32_t w = 0;
            for (int i = 0; i < 4; ++i) {
                if (at >= n) {
                    at = 0;
                }
                w = w << 8 | data[at++];
            }
            return w;
        }

        // The key XORed into the P-array, then the state replaced by the
        // encryptions of a chain that takes in data (eksblowfish's
        // ExpandKey with a salt)
        SGCL_API void expand(const uint8_t* data, size_t data_size, const uint8_t* key, size_t key_size) noexcept;

        // The same without data: ExpandKey(state, 0, key)
        SGCL_API void expand0(const uint8_t* key, size_t key_size) noexcept;
    };

    // bcrypt_pbkdf's hash of a block: an eksblowfish state of 64 rounds
    // keyed by the SHA-512 of the passphrase and of the salt, which then
    // encrypts "OxychromaticBlowfishSwatDynamite" 64 times; the eight words
    // written little-endian
    SGCL_API void bcrypt_hash(const uint8_t* sha_pass, const uint8_t* sha_salt, uint8_t* out) noexcept;

    // key_size bytes of key (1 to 1024) from the passphrase and the salt
    // (1 to 2^20 bytes) in `rounds` rounds (at least 1); false for sizes
    // out of those ranges
    SGCL_API bool bcrypt_pbkdf(const uint8_t* pass, size_t pass_size, const uint8_t* salt, size_t salt_size, uint32_t rounds, uint8_t* key, size_t key_size) noexcept;
}

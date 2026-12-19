//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/core/aliases.h>

#include <cstddef>
#include <cstdint>

// scrypt (RFC 7914), Go's golang.org/x/crypto/scrypt: a key from a
// password, memory-hard — 128 r N bytes written and read back at indices
// the data chooses — so that each guess of an attacker costs memory as
// well as time. PBKDF2-HMAC-SHA256 of one iteration spreads the password
// over p blocks, each block goes through ROMix, and a second PBKDF2 over
// them gives the key. The format of Litecoin, of Tarsnap, of many wallets
// and of OpenSSH's sk keys; for storing passwords, argon2 is the better
// choice and the one with a stored form.
namespace sgcl::inline v1::crypto {
    class scrypt {
    public:
        // The costs of RFC 7914 §2. The defaults are Go's documented choice
        // for an interactive login (N = 32768, r = 8, p = 1: 32 MiB)
        struct options {
            uint32_t cost = 32768;        // N: a power of two above 1, the blocks of memory
            uint32_t block_size = 8;      // r: a block is 128 r bytes
            uint32_t parallelism = 1;     // p: the blocks ROMix is run over, one after the other
        };

        // n bytes derived from password and salt with the costs of o; costs
        // out of their ranges are std::invalid_argument
        static secret_bytes derive(span<const byte> password, span<const byte> salt, size_t n = 32) {
            return derive(password, salt, n, options{});
        }

        SGCL_API static secret_bytes derive(span<const byte> password, span<const byte> salt, size_t n, const options& o);

        // derive() into the caller's buffer: out.size() bytes. The salt is
        // read again at the end, so an out over it is std::invalid_argument
        // (the password, read whole first, may lie under out)
        static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt) {
            derive_to(out, password, salt, options{});
        }

        SGCL_API static void derive_to(span<byte> out, span<const byte> password, span<const byte> salt,
                              const options& o);

    private:
        SGCL_API static void _check(size_t n, const options& o);

        SGCL_API static void _derive(span<byte> out, span<const byte> password, span<const byte> salt,
                            const options& o) noexcept;

        // PBKDF2-HMAC-SHA256 of one iteration: T_i = HMAC(P, S || INT(i))
        SGCL_API static void _pbkdf2(const hmac<sha256>& mac, span<byte> out, span<const byte> salt) noexcept;
    };
}

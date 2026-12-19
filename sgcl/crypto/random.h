//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/vector.h>

#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/drbg.h>
#include <sgcl/crypto/secret.h>

#include <cstddef>

// Random bytes for keys, nonces, salts and tokens, Go's crypto/rand: a
// ChaCha20 generator in user space, one per thread, seeded from the
// operating system's (getentropy() on macOS and on Linux, which reads
// getrandom() and waits once at boot until the kernel's pool is seeded;
// BCryptGenRandom on Windows) and reseeded from it after 1 MiB or 60 s,
// seeded afresh in the child of a fork. Fast key erasure: the key that
// made a byte given out is gone before the byte leaves (detail/drbg.h).
// About 21 ns for 32 bytes on an Apple M-series core, where a system call a
// request cost 1.5 us (and OpenSSL's RAND_bytes 200 ns).
//
// There is no error to handle. A system that cannot give random bytes
// cannot make a key safely, and a program that went on with zeros or with
// a weaker source would be worse off than one that stops; so a failure
// writes a line to stderr and calls std::terminate, as Go's crypto/rand has
// panicked since 1.24.
namespace sgcl::inline v1::crypto {
    namespace random {
        // out filled with random bytes
        SGCL_INLINE_HOT void fill(span<byte> out) noexcept {
            detail::drbg_fill(reinterpret_cast<unsigned char*>(out.data()), out.size());
        }

        // n random bytes, for what is not a secret: a salt, a nonce, an id
        SGCL_INLINE_HOT vector<byte> bytes(size_t n) {
            vector<byte> out(n);
            fill(out.as_slice());
            return out;
        }

        // n random bytes that are a secret: a key, a seed. Up to 64 bytes in
        // the secret_bytes itself, past that in plain memory zeroed when it
        // goes, never in managed memory
        SGCL_INLINE_HOT secret_bytes secret(size_t n) noexcept {
            secret_bytes out(n);
            fill(out.as_span());
            return out;
        }
    }
}

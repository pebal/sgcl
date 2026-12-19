//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstddef>
#include <cstdint>

// The cipher of crypto::random's requests over 1 KiB (drbg.cpp, the bodies
// of sgcl/crypto/detail/drbg.h; DESIGN 957): AES-256-CTR on the processor's
// AES instructions where cpu.h's gate says they are there (cpu::crypto() on
// arm64, cpu::aes() on x86-64) and the build has the module's fast paths
// (paths.h: not under SGCL_CRYPTO_PORTABLE), ChaCha20 everywhere else, the
// portable path. A request runs in pieces, each under a one-time key of its
// own taken from the thread's buffer: of at most 64 KiB under AES (SP
// 800-90A's CTR_DRBG limit of 2^19 bits a request), of at most 2^32 blocks
// (256 GiB) under ChaCha20, where its 32-bit block counter would wrap.
namespace sgcl::inline v1::crypto::detail {
    inline constexpr uint64_t drbg_aes_piece = uint64_t(64) * 1024;
    inline constexpr uint64_t drbg_chacha_piece = uint64_t(1) << 38;

    // For the tests: true runs the large path on ChaCha20 whatever the
    // processor has, so that one program holds both paths against their
    // oracles (read once a request over 1 KiB)
    SGCL_API extern constinit std::atomic<bool> drbg_large_portable;

    // The cipher a request over 1 KiB takes now: true AES-256-CTR, false
    // ChaCha20
    SGCL_API bool drbg_large_on_aes() noexcept;

    // n bytes of AES-256-CTR keystream under the 32-byte key into out, the
    // first counter block the 128-bit big-endian number hi:lo, counting the
    // whole block (as OpenSSL's EVP_aes_256_ctr and Go's cipher.NewCTR
    // count), a last part block through a 16-byte block on the stack, never
    // a store past out + n; the round keys wiped after. The entry of the
    // large path's pieces (counter 0); false, and nothing written, where the
    // build or the processor has no AES path
    SGCL_API bool drbg_aes_keystream(const unsigned char* key, uint64_t hi, uint64_t lo, unsigned char* out, size_t n) noexcept;
}

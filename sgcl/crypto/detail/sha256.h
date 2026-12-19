//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/cpu.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/paths.h>

#include <cstddef>
#include <cstdint>

// The compression function of SHA-224 and SHA-256 (FIPS 180-4 §6.2.2): 64
// steps over eight words. Two paths: plain C++, and on arm64 the SHA-256
// instructions of ARMv8 (SHA256H and SHA256H2 for four steps on the two
// halves of the state, SHA256SU0/SU1 for four words of the schedule),
// chosen by cpu.h. The constants are the first 32 bits of the fractional
// parts of the cube roots of the first 64 primes (§4.2.2), the initial
// values those of the square roots of the first 8 primes (§5.3.3) and, for
// SHA-224, the second 32 bits of those of the 9th to 16th (§5.3.2).
namespace sgcl::inline v1::crypto::detail {
    alignas(16) inline constexpr uint32_t sha256_k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };

    inline constexpr uint32_t sha256_iv[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    inline constexpr uint32_t sha224_iv[8] = {
        0xc1059ed8u, 0x367cd507u, 0x3070dd17u, 0xf70e5939u, 0xffc00b31u, 0x68581511u, 0x64f98fa7u, 0xbefa4fa4u,
    };

    SGCL_API void sha256_compress_portable(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;

#if defined(SGCL_CRYPTO_ARM64)
    // Sixteen rounds of four steps, the state in two registers, abcd and
    // efgh. Round q adds the constants to the schedule's words 4q..4q+3
    // (m[q % 4]); SHA256H gives the new abcd from both halves, SHA256H2 the
    // new efgh from the old abcd. The first twelve rounds make the words of
    // round q + 4 in the register they used: SHA256SU0 with the next
    // register, SHA256SU1 with the two after it.
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    void sha256_compress_arm64(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;
#endif

#if defined(SGCL_CRYPTO_X86)
    // SHA-NI (Intel SDM: SHA256RNDS2, SHA256MSG1, SHA256MSG2): the state as
    // two vectors, ABEF and CDGH, two rounds an instruction on the round's
    // W+K in the low half of its operand; the schedule four words a step,
    // W[t-16] + σ0(W[t-15]) by MSG1, W[t-7] by an ALIGNR of the two groups
    // before, σ1(W[t-2]) by MSG2. Compiled, and unverified until the x86
    // machine: the processors Rosetta emulates have no SHA-NI.
    SGCL_API SGCL_TARGET_X86_SHA
    void sha256_compress_x86(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;

    // Without SHA-NI, behind cpu::wide(): the schedule four words a vector
    // (σ0 of four words at once, σ1 of two and then of the two just made),
    // its words plus the constants stored for the block; the 64 steps in
    // scalar code, the rotations RORX (BMI2) and ~e & g ANDN
    SGCL_API SGCL_TARGET_X86_WIDE
    void sha256_compress_wide(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;
#endif

    struct Sha256Traits {
        using word = uint32_t;
        static constexpr size_t words = 8;
        static constexpr size_t block = 64;
        static constexpr size_t length_bytes = 8;

        // Whether hmac.h clears the stack under this digest's compressions
        // (DESIGN 588): only on a fallback road, whose message schedule is
        // memory (the portable w[16], the wide road's wk[64]); the main
        // roads, ARMv8's instructions and SHA-NI, keep it in registers
        // (Crypto_HmacKeyBlocks searches the stack on each road). Known
        // when compiled where the target fixes the road (0 never, 1
        // always), else -1 and asked of the processor (stack_cleared)
        static constexpr int stack_cleared_fixed() noexcept {
#if defined(SGCL_CRYPTO_ARM64)
#if defined(__ARM_FEATURE_AES) && defined(__ARM_FEATURE_SHA2) && defined(__ARM_FEATURE_CRC32)
            return 0;
#else
            return -1;
#endif
#elif defined(SGCL_CRYPTO_X86)
#if defined(__SHA__) && defined(__SSE4_1__)
            return 0;
#else
            return -1;
#endif
#else
            return 1;
#endif
        }

        SGCL_INLINE_HOT static bool stack_cleared() noexcept {
#if defined(SGCL_CRYPTO_ARM64)
            return !sgcl::detail::cpu::crypto();
#elif defined(SGCL_CRYPTO_X86)
            return !sgcl::detail::cpu::sha();
#else
            return true;
#endif
        }

        SGCL_INLINE_HOT static void compress(uint32_t* h, const unsigned char* p, size_t blocks) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
            if (sgcl::detail::cpu::crypto()) {
                sha256_compress_arm64(h, p, blocks);
                return;
            }
#endif
#if defined(SGCL_CRYPTO_X86)
            if (sgcl::detail::cpu::sha()) {
                sha256_compress_x86(h, p, blocks);
                return;
            }
            if (sgcl::detail::cpu::wide()) {
                sha256_compress_wide(h, p, blocks);
                return;
            }
#endif
            sha256_compress_portable(h, p, blocks);
        }
    };
}

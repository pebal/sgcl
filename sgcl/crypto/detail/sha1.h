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

// The compression function of SHA-1 (FIPS 180-4 §6.1.2): 80 steps over five
// words, the schedule of sixteen words kept as a ring. Two paths: plain C++,
// and on arm64 the SHA-1 instructions of ARMv8 (SHA1C, SHA1P, SHA1M for
// four steps each with their function, SHA1H for the rotation of a,
// SHA1SU0/SU1 for four words of the schedule), chosen by cpu.h.
namespace sgcl::inline v1::crypto::detail {
    inline constexpr uint32_t sha1_iv[5] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u, 0xc3d2e1f0u};

    SGCL_API void sha1_compress_portable(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;

#if defined(SGCL_CRYPTO_ARM64)
    // Twenty rounds of four steps. Round q takes the schedule's words
    // 4q..4q+3 (m[q % 4]) plus the constant of its twenty steps and runs
    // them with the function of its fifth of the steps; the e of the next
    // round is a of this one rotated by 30 (SHA1H), taken before the round
    // changes a. Round q, once its words are used, makes the words of round
    // q + 4 in the same register: SHA1SU0 over the three oldest, SHA1SU1
    // with the newest.
    SGCL_API SGCL_TARGET_ARM64_CRYPTO
    void sha1_compress_arm64(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;
#endif

#if defined(SGCL_CRYPTO_X86)
    // SHA-NI (Intel SDM: SHA1RNDS4, SHA1NEXTE, SHA1MSG1, SHA1MSG2): ABCD in
    // one vector, E carried in the top word of another and added by
    // SHA1NEXTE; four rounds an instruction, the function by its immediate
    // (a group of 20 rounds each); the schedule four words a step, W[t-16] ^
    // W[t-14] by MSG1, ^ W[t-8] by an XOR, ^ W[t-3] and the rotation by
    // MSG2, three steps apart as they meet. Compiled, and unverified until
    // the x86 machine: the processors Rosetta emulates have no SHA-NI.
    SGCL_API SGCL_TARGET_X86_SHA
    void sha1_compress_x86(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;

    // Without SHA-NI, behind cpu::wide(): the schedule four words a vector
    // (the fourth word's W[t-3] is the first's W[t], so it is made without
    // it and corrected by the first one rotated), its words plus the
    // constants stored for the block; the 80 steps in scalar code
    SGCL_API SGCL_TARGET_X86_WIDE
    void sha1_compress_wide(uint32_t* h, const unsigned char* p, size_t blocks) noexcept;
#endif

    struct Sha1Traits {
        using word = uint32_t;
        static constexpr size_t words = 5;
        static constexpr size_t block = 64;
        static constexpr size_t length_bytes = 8;

        // Whether hmac.h clears the stack under this digest's compressions
        // (Sha256Traits::stack_cleared_fixed): the fallback roads, the
        // portable w[16] and the wide road's wk[80]; not the main roads,
        // ARMv8's instructions and SHA-NI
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
                sha1_compress_arm64(h, p, blocks);
                return;
            }
#endif
#if defined(SGCL_CRYPTO_X86)
            if (sgcl::detail::cpu::sha()) {
                sha1_compress_x86(h, p, blocks);
                return;
            }
            if (sgcl::detail::cpu::wide()) {
                sha1_compress_wide(h, p, blocks);
                return;
            }
#endif
            sha1_compress_portable(h, p, blocks);
        }
    };
}

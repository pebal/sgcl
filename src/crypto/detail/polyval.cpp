//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/crypto/detail/polyval.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/ghash.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/polyval.h>

#include <cstddef>

namespace sgcl::inline v1::crypto::detail {
#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void polyval_init_arm64(PolyvalArm64Key& k, const unsigned char* h, unsigned powers) noexcept {
        const uint64x2_t h1 = vreinterpretq_u64_u8(vld1q_u8(h));
        uint64x2_t p = h1;
        for (unsigned i = 0; i < powers; ++i) {
            k.h[i] = p;
            k.hs[i] = swap_halves(p);
            if (i + 1 < powers) {
                p = polyval_dot_arm64(p, h1);
            }
        }
        k.powers = powers;
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_AES void polyval_init_x86(PolyvalX86Key& k, const unsigned char* h, unsigned powers) noexcept {
        const __m128i h1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(h));
        __m128i p = h1;
        for (unsigned i = 0; i < powers; ++i) {
            k.h[i] = p;
            if (i + 1 < powers) {
                UnreducedX86 acc;
                mul_first_x86(acc, p, h1);
                p = polyval_reduce_x86(acc);
            }
        }
        k.powers = powers;
    }
#endif

    void polyval_init(PolyvalKey& k, const unsigned char* h, AesPath path, unsigned powers) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (path == AesPath::arm64) {
            k.path = path;
            polyval_init_arm64(k.arm64, h, powers);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (path == AesPath::x86) {
            k.path = path;
            polyval_init_x86(k.x86, h, powers);
            return;
        }
#endif
        (void)path;
        (void)powers;
        k.path = AesPath::portable;
        k.portable.h = polyval_load(h);
    }

    void polyval_padded(const PolyvalKey& k, Field& s, const unsigned char* p, size_t n) noexcept {
        const size_t whole = n & ~size_t(15);
        if (whole != 0) {
            polyval_blocks(k, s, p, whole / 16);
        }
        if (n > whole) {
            unsigned char last[16] = {};
            sgcl::detail::copy_bytes(last, p + whole, n - whole);
            polyval_blocks(k, s, last, 1);
            secure_zero(last, sizeof last);
        }
    }
}

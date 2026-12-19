//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/ghash.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/ghash.h>
#include <sgcl/crypto/detail/paths.h>

namespace sgcl::inline v1::crypto::detail {
#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void ghash_init_arm64(GhashArm64Key& k, const unsigned char* h) noexcept {
        uint64x2_t h1 = to_field(vld1q_u8(h));
        uint64x2_t p = h1;
        for (int i = 0; i < 8; ++i) {
            k.h[i] = p;
            k.hs[i] = swap_halves(p);
            p = field_mul_arm64(p, h1);
        }
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_AES void ghash_init_x86(GhashX86Key& k, const unsigned char* h) noexcept {
        const __m128i h1 = to_field_x86(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)));
        __m128i p = h1;
        for (int i = 0; i < 8; ++i) {
            k.h[i] = p;
            UnreducedX86 acc;
            mul_first_x86(acc, p, h1);
            p = reduce_x86(acc);
        }
    }
#endif

    void ghash_init(GhashKey& k, const unsigned char* h, AesPath path) noexcept {
#if defined(SGCL_CRYPTO_ARM64)
        if (path == AesPath::arm64) {
            k.path = path;
            k.arm64 = GhashArm64Key{};
            ghash_init_arm64(k.arm64, h);
            return;
        }
#endif
#if defined(SGCL_CRYPTO_X86)
        if (path == AesPath::x86) {
            k.path = path;
            k.x86 = GhashX86Key{};
            ghash_init_x86(k.x86, h);
            return;
        }
#endif
        (void)path;
        k.path = AesPath::portable;
        k.portable = GhashPortableKey{};
        ghash_init_portable(k.portable, h);
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/detail/gcm_core.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/cpu.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/gcm_core.h>
#include <sgcl/crypto/detail/ghash.h>
#include <sgcl/crypto/detail/paths.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>

namespace sgcl::inline v1::crypto::detail {
#if (defined(SGCL_CRYPTO_ARM64))
    SGCL_TARGET_ARM64_CRYPTO void gcm_seal_groups(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept {
        switch (k.aes.rounds) {
            case 10: gcm_seal_groups_r<10>(k, c, s, in, out, groups); break;
            case 12: gcm_seal_groups_r<12>(k, c, s, in, out, groups); break;
            default: gcm_seal_groups_r<14>(k, c, s, in, out, groups); break;
        }
    }
#endif

#if (defined(SGCL_CRYPTO_X86))
    SGCL_TARGET_X86_AES void gcm_seal_groups_x86(const GcmKey& k, Counter& c, GhashState& s, const unsigned char* in, unsigned char* out, size_t groups) noexcept {
        switch (k.aes.rounds) {
            case 10: gcm_seal_groups_x86_r<10>(k, c, s, in, out, groups); break;
            case 12: gcm_seal_groups_x86_r<12>(k, c, s, in, out, groups); break;
            default: gcm_seal_groups_x86_r<14>(k, c, s, in, out, groups); break;
        }
    }
#endif

    void gcm_seal_detached(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size,
                           unsigned char* out, unsigned char* tag_out) noexcept {
        gcm_seal_body<true>(k, nonce, in, n, aad, aad_size, out, tag_out);
    }

    bool gcm_open(const GcmKey& k, const unsigned char* nonce, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) noexcept {
        const Counter j0 = gcm_j0(nonce);
        unsigned char want[16];
        store_counter(want, j0);
        aes_encrypt_block(k.aes, want, want);
        GhashState s;
        ghash_start(s);
        ghash_padded(k.ghash, s, aad, aad_size);
        ghash_padded(k.ghash, s, in, n);
        ghash_lengths(k.ghash, s, aad_size, n);
        ghash_finish_masked(s, want, want);
        const bool ok = equal_bytes(want, tag, 16);
        secure_zero(want, sizeof want);
        secure_zero_object(s);
        if (!ok) {
            secure_zero(out, n);
            return false;
        }
        Counter c = counter_add<true>(j0, 1);
        const size_t blocks = n / 16;
        aes_ctr_blocks<true>(k.aes, c, in, out, blocks);
        if (blocks * 16 < n) {
            gcm_ctr_tail(k, c, in + blocks * 16, out + blocks * 16, n - blocks * 16);
        }
        return true;
    }
}

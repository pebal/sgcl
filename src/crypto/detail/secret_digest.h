//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The digest of a hasher that absorbed a secret (a password, a shared
// secret, a seed, a private exponent), with nothing of it left behind
// (DESIGN 1484). A hasher of the module is a plain value with no
// destructor of its own (hash::mixin::hasher's shape), and value()
// finishes a copy of it on the caller's frame and returns the digest
// there: both stay on the stack until something overwrites them, the
// copy's buffer with the last bytes absorbed and its chaining words with
// the digest. Here the digest is written where the caller says (a
// secret_bytes, a buffer it zeroes), the hasher that made it is zeroed,
// and the stack below the caller is cleared once after it where the
// rounds leave their state there: for SHA-1 and SHA-2 on the roads whose
// compression keeps its message schedule in memory (DESIGN 588, the same
// test as hmac.h's), for a SHA-3 digest on both roads, whose permutation's
// frames keep lanes of the final state, the digest itself (keccak.h,
// keccak_frames). One clearing per digest, never per block; a digest of
// public data never comes here.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>

namespace sgcl::inline v1::crypto::detail {
    // The stack under the caller zeroed where H's rounds leave their state
    // there: a Keccak digest's permutation_stack always; a compression's
    // schedule never where the target fixes a main road, else as the
    // processor's road says (hmac.h, _clears_on_this_road). A caller
    // finishing a secret's digests in a loop calls it once after the loop
    template<class H>
    SGCL_INLINE_HOT void clear_compression_stack() noexcept {
        constexpr size_t lanes = HashAccess::permutation_stack<H>();
        constexpr int fixed = HashAccess::stack_cleared_fixed<H>();
        if constexpr (lanes != 0) {
            secure_zero_stack<lanes>();
        } else if constexpr (fixed == 1) {
            secure_zero_stack<compression_stack>();
        } else if constexpr (fixed < 0) {
            if (HashAccess::stack_cleared<H>()) {
                secure_zero_stack<compression_stack>();
            }
        }
    }

    // A Keccak digest's finish in a frame of its own: finished in the
    // caller's frame, arm64's SHA3 road left lanes of the digest in that
    // frame, above the clearing (56 to 608 bytes below the test's call,
    // Crypto_SecretResidue.FinishSecretLeavesNoDigest); here they lie in
    // this frame, below the caller, where the clearing reaches
    template<class H>
    SGCL_NOINLINE void finish_in_frame(H& h, unsigned char* out) noexcept {
        HashAccess::finish(h, out);
        secure_zero_object(h);
    }

    // h finished into out (H::digest_size bytes) and zeroed: the hasher is
    // used up, as a one-shot's is
    template<class H>
    SGCL_INLINE_HOT void finish_secret(H& h, unsigned char* out) noexcept {
        if constexpr (HashAccess::permutation_stack<H>() != 0) {
            finish_in_frame(h, out);
        } else {
            HashAccess::finish(h, out);
            secure_zero_object(h);
        }
        clear_compression_stack<H>();
    }

    // The digest of what h absorbed so far into out, h going on: a copy
    // finished and zeroed (value()'s form without its residue)
    template<class H>
    SGCL_INLINE_HOT void digest_secret(const H& h, unsigned char* out) noexcept {
        H copy = h;
        finish_secret(copy, out);
    }

    // H::of(data) into out, nothing of data or the digest left but out
    template<class H>
    SGCL_INLINE_HOT void of_secret(span<const byte> data, unsigned char* out) noexcept {
        H h;
        h.update(data);
        finish_secret(h, out);
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto::detail {
    using namespace sgcl::detail;

    // Words of the digests: SHA-1 and SHA-2 are big-endian, Keccak,
    // ChaCha20 and Poly1305 little-endian. A memcpy of a known length is one load, and the swap
    // is one instruction (rev) on a little-endian machine
    SGCL_INLINE_HOT uint32_t load_be32(const unsigned char* p) noexcept {
        return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | uint32_t(p[3]);
    }

    SGCL_INLINE_HOT uint64_t load_be64(const unsigned char* p) noexcept {
        return uint64_t(load_be32(p)) << 32 | load_be32(p + 4);
    }

    SGCL_INLINE_HOT void store_be32(unsigned char* p, uint32_t v) noexcept {
        p[0] = static_cast<unsigned char>(v >> 24);
        p[1] = static_cast<unsigned char>(v >> 16);
        p[2] = static_cast<unsigned char>(v >> 8);
        p[3] = static_cast<unsigned char>(v);
    }

    SGCL_INLINE_HOT void store_be64(unsigned char* p, uint64_t v) noexcept {
        store_be32(p, uint32_t(v >> 32));
        store_be32(p + 4, uint32_t(v));
    }

    SGCL_INLINE_HOT uint32_t load_le32(const unsigned char* p) noexcept {
        uint32_t v;
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(&v, p, 4);
        } else {
            v = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
        }
        return v;
    }

    inline void store_le32(unsigned char* p, uint32_t v) noexcept {
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(p, &v, 4);
        } else {
            for (int i = 0; i < 4; ++i) {
                p[i] = static_cast<unsigned char>(v >> (8 * i));
            }
        }
    }

    inline uint64_t load_le64(const unsigned char* p) noexcept {
        uint64_t v;
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(&v, p, 8);
        } else {
            v = 0;
            for (int i = 7; i >= 0; --i) {
                v = v << 8 | p[i];
            }
        }
        return v;
    }

    inline void store_le64(unsigned char* p, uint64_t v) noexcept {
        if constexpr (std::endian::native == std::endian::little) {
            std::memcpy(p, &v, 8);
        } else {
            for (int i = 0; i < 8; ++i) {
                p[i] = static_cast<unsigned char>(v >> (8 * i));
            }
        }
    }

    SGCL_INLINE_HOT const unsigned char* bytes(const byte* p) noexcept {
        return reinterpret_cast<const unsigned char*>(p);
    }

    SGCL_INLINE_HOT unsigned char* bytes(byte* p) noexcept {
        return reinterpret_cast<unsigned char*>(p);
    }

    // The way into a digest's insides for hmac, hkdf and pbkdf2: the
    // result written into a buffer by padding the digest's own state in
    // place, so that the state of a copy made from a keyed one is used up
    // and zeroed by the caller rather than copied again by value()
    struct HashAccess {
        template<class H>
        SGCL_INLINE_HOT static void finish(H& h, unsigned char* out) noexcept {
            h._finish(out);
        }

        // Whether hmac.h clears the stack under H's compressions (DESIGN
        // 588; md.h, MdStream::stack_cleared_fixed): 0 never, 1 always, -1
        // as stack_cleared<H>() says on this processor. Never for a digest
        // that does not say: SHA-3 and BLAKE2, whose roads here are their
        // main roads (what they leave is on the hmac page)
        template<class H>
        static constexpr int stack_cleared_fixed() noexcept {
            if constexpr (requires { decltype(H::_state)::stack_cleared_fixed(); }) {
                return decltype(H::_state)::stack_cleared_fixed();
            } else {
                return 0;
            }
        }

        template<class H>
        SGCL_INLINE_HOT static bool stack_cleared() noexcept {
            if constexpr (requires { decltype(H::_state)::stack_cleared(); }) {
                return decltype(H::_state)::stack_cleared();
            } else {
                return false;
            }
        }

        // The stack H's permutation leaves lanes of its state in on every
        // road (a Keccak digest: keccak.h, keccak_frames), 0 for the
        // others: what a digest of a secret clears (secret_digest.h)
        template<class H>
        static constexpr size_t permutation_stack() noexcept {
            if constexpr (requires { decltype(H::_state)::permutation_stack; }) {
                return decltype(H::_state)::permutation_stack;
            } else {
                return 0;
            }
        }
    };

    // The stack under an HMAC's caller that holds what its compressions
    // left (hmac.h: after the key's blocks, after a one-shot's message and
    // its tag): more than the deepest compression's frame below it, a
    // digest's stream (MdStream::update or finish) and its compression.
    // arm64 (Apple clang 21): the portable compressions' frames 112 (MD5) to
    // 240 bytes (SHA-512), Keccak's under 100; x86-64's wide SHA-512 holds
    // wk[80], 640 bytes, beside its saved registers (Windows saves xmm6-15
    // too). The test Crypto_HmacKeyBlocks finds what a short one leaves
#if defined(__aarch64__) || defined(_M_ARM64)
    inline constexpr size_t compression_stack = 512;
#else
    inline constexpr size_t compression_stack = 1024;
#endif

    // A digest the module's hmac, hkdf and pbkdf2 are made over: one of
    // the module's own (it says so with crypto_digest), copyable and of
    // standard layout with a trivially destructible state, so that its
    // state can be zeroed as bytes (BLAKE2's hashers have a destructor of
    // their own, which zeroes a keyed state, and are not trivially
    // copyable for it)
    template<class H>
    inline constexpr bool crypto_digest = false;

    template<class H>
    concept digest_type = crypto_digest<H> && std::is_copy_constructible_v<H> && std::is_copy_assignable_v<H>
                       && std::is_standard_layout_v<H> && std::default_initializable<H>
                       && requires { H::digest_size; H::block_size; };
}

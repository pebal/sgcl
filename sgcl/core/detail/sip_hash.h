//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

// SipHash-2-4 (Aumasson and Bernstein, "SipHash: a fast short-input PRF",
// 2012), the primitive: in core, below every module that keys by it — time's
// registry of zones made from bytes (a digest of a file under the process's
// secret keys, src/time/zone.cpp) and hash's siphash, the public hasher
// (sgcl/hash/siphash.h), whose detail names these. A lower module never
// names a higher one (RULES §4 "Placement"), so the PRF lies here.
//
// The state is four words. A message goes in as little-endian words, each
// through two rounds (the "2"); the last word carries the length modulo 256
// in its top byte; four rounds (the "4") finish.
namespace sgcl::inline v1::detail {
    struct Sip {
        uint64_t v0, v1, v2, v3;

        SGCL_INLINE_HOT Sip(uint64_t k0, uint64_t k1) noexcept
        : v0(k0 ^ 0x736f6d6570736575ull)   // "somepseudorandomlygeneratedbytes"
        , v1(k1 ^ 0x646f72616e646f6dull)
        , v2(k0 ^ 0x6c7967656e657261ull)
        , v3(k1 ^ 0x7465646279746573ull) {
        }

        void round() noexcept {
            v0 += v1;
            v1 = std::rotl(v1, 13);
            v1 ^= v0;
            v0 = std::rotl(v0, 32);
            v2 += v3;
            v3 = std::rotl(v3, 16);
            v3 ^= v2;
            v0 += v3;
            v3 = std::rotl(v3, 21);
            v3 ^= v0;
            v2 += v1;
            v1 = std::rotl(v1, 17);
            v1 ^= v2;
            v2 = std::rotl(v2, 32);
        }

        SGCL_INLINE_HOT void word(uint64_t m) noexcept {
            v3 ^= m;
            round();
            round();
            v0 ^= m;
        }

        // The last word (the bytes after the whole words, the length in
        // its top byte), then the finish
        uint64_t finish(uint64_t last) noexcept {
            word(last);
            v2 ^= 0xff;
            round();
            round();
            round();
            round();
            return v0 ^ v1 ^ v2 ^ v3;
        }
    };

    // Eight bytes as a little-endian word
    SGCL_INLINE_HOT uint64_t sip_word(const unsigned char* p) noexcept {
        uint64_t w;
        std::memcpy(&w, p, 8);
        if constexpr (std::endian::native == std::endian::big) {
            w = __builtin_bswap64(w);
        }
        return w;
    }

    // Up to seven bytes as the low bytes of a little-endian word
    inline uint64_t sip_tail(const unsigned char* p, size_t n) noexcept {
        uint64_t w = 0;
        for (size_t i = 0; i < n; ++i) {
            w |= uint64_t(p[i]) << (8 * i);
        }
        return w;
    }

    inline uint64_t siphash(const unsigned char* p, size_t n, uint64_t k0, uint64_t k1) noexcept {
        Sip s(k0, k1);
        const size_t whole = n & ~size_t(7);
        for (size_t i = 0; i < whole; i += 8) {
            s.word(sip_word(p + i));
        }
        return s.finish(uint64_t(n) << 56 | sip_tail(p + whole, n - whole));
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <cstdint>
#include <cstring>

// The generator under math::random: ChaCha8Rand as the C2SP specifies it
// (c2sp.org/chacha8rand), which is what Go's math/rand/v2 ChaCha8 and its
// runtime's generator are, so that one key gives the same stream here and
// there. In short: a key of 32 bytes is the key of ChaCha with eight
// rounds and a zero nonce; sixteen blocks are made with the counters 0 to
// 15, each block's input added back to its output for the key words only
// (the constants, the counter and the nonce are public, so adding them
// buys nothing); the blocks go out four at a time, interleaved a word of
// each in turn; and of the 1024 bytes the last 32 are the next key, the
// other 992 the output. A key is thus used once and forgotten: what was
// drawn before cannot be worked back from the state.
namespace sgcl::inline v1::math::detail {
    // Four lanes of 32 bits, one word of each of the four blocks: the
    // compiler's generic vector (clang and gcc; the module needs their
    // __int128 anyway), which it lowers to one NEON or SSE register and
    // each operation to one instruction. Written as plain loops over the
    // lanes instead, the same code stayed scalar — with the quarter round
    // inlined by force, 128 scalar rotations and 400 loads and stores a
    // call — so here the vector is spelled out, and no intrinsic of any
    // one instruction set is named.
    using Lanes = uint32_t __attribute__((vector_size(16)));

    template<int N>
    [[gnu::always_inline]] inline Lanes rotate(Lanes v) noexcept {
        return (v << N) | (v >> (32 - N));
    }

    [[gnu::always_inline]] inline void chacha8_quarter(Lanes& a, Lanes& b, Lanes& c, Lanes& d) noexcept {
        a += b; d = rotate<16>(d ^ a);
        c += d; b = rotate<12>(b ^ c);
        a += b; d = rotate<8>(d ^ a);
        c += d; b = rotate<7>(b ^ c);
    }

    // Four blocks at once, counters counter .. counter + 3, into 32 words
    // of output: the state of the four side by side, one vector of four
    // lanes for each of the sixteen words, which is the interleaving the
    // specification asks for as it lies in memory.
    SGCL_API void chacha8_blocks(const uint64_t (&key)[4], uint32_t counter, uint64_t (&out)[32]) noexcept;

    // The state: the key of the current sixteen blocks, the four of them
    // made last and where the reading is in them. 304 bytes, nothing a
    // collector has to look at.
    struct ChaCha8 {
        uint64_t buffer[32];
        uint64_t key[4];
        uint32_t counter;   // of the first of the four blocks in the buffer: 0, 4, 8, 12
        uint32_t next;      // the next word of the buffer to hand out
        uint32_t end;       // 32, or 28 in the last four blocks, whose last four words are the next key

        SGCL_INLINE_HOT void init(const uint64_t (&k)[4]) noexcept {
            std::memcpy(key, k, sizeof key);
            counter = 0;
            chacha8_blocks(key, 0, buffer);
            next = 0;
            end = 32;
        }

        SGCL_API void init(const unsigned char (&bytes)[32]) noexcept;

        SGCL_INLINE_HOT uint64_t take() noexcept {
            if (next == end) [[unlikely]] {
                refill();
            }
            return buffer[next++];
        }

        // The next four blocks; after the last four of sixteen, the key
        // their last four words made
        SGCL_API void refill() noexcept;
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::detail {
    // Eight slot states at once, SIMD within a 64-bit word: one aligned
    // load of eight state bytes (the states array follows the header, on
    // 8 bytes), the test done on every byte in parallel, the answer as 8
    // bits, bit i for state i, ready to combine with the flag words. The
    // states are 0, 1, 2, 4, 8, 16 and 32 (types.h), which the tests rely
    // on. The load is atomic like the byte stores it overlaps: a byte
    // stored meanwhile reads either old or new, never torn.
    struct States8 {
        static constexpr uint64_t Ones = 0x0101010101010101ull;
        static constexpr uint64_t Gather = 0x0102040810204080ull;

        SGCL_INLINE_HOT static uint64_t load(const std::atomic<State>* states) noexcept {
            return std::atomic_ref<uint64_t>(*reinterpret_cast<uint64_t*>(const_cast<std::atomic<State>*>(states))).load(std::memory_order_relaxed);
        }

        // the eight bytes with value v stored at once
        SGCL_INLINE_HOT static void store(std::atomic<State>* states, State v) noexcept {
            std::atomic_ref<uint64_t>(*reinterpret_cast<uint64_t*>(states)).store(uint64_t(v) * Ones, std::memory_order_relaxed);
        }

        // bit 0 of every byte of `b` collected into the low 8 bits
        SGCL_INLINE_HOT static unsigned bits(uint64_t b) noexcept {
            return (unsigned)((b * Gather) >> 56);
        }

        // Reserved or Unused: the states from 16 up (a free slot)
        SGCL_INLINE_HOT static unsigned free(uint64_t w) noexcept {
            return bits(((w >> 4) | (w >> 5)) & Ones);
        }

        // a state with a bit of CreatedMask: created and not yet freed
        SGCL_INLINE_HOT static unsigned created(uint64_t w) noexcept {
            auto m = w & (0x0F * Ones);
            m |= m >> 2;
            m |= m >> 1;
            return bits(m & Ones);
        }

        // Reachable in the current cycle: Reachable with the current
        // parity (Fresh or not: a registered Fresh object of the current
        // parity was UniqueLock when registered and handed to a tracked_ptr
        // since), UniqueLock of either parity, or a released block of cells
        // (types.h: UniqueReleased), a root until the collector frees it.
        // Three matches on the word with the bit that does not matter
        // cleared, the three combined, one gathering of the bits.
        SGCL_INLINE_HOT static unsigned reachable(uint64_t w, State current) noexcept {
            return bits((match(w & ~spread(State::Fresh), current)
                       | match(w & ~spread(State::Parity), State::UniqueLock)
                       | match(w & ~spread(State::Parity), State::Releasing)
                       | match(w, State::UniqueReleased)) >> 7);
        }

        // UniqueLock of either parity
        SGCL_INLINE_HOT static unsigned unique_lock(uint64_t w) noexcept {
            return bits(match(w & ~spread(State::Parity), State::UniqueLock) >> 7);
        }

        // Releasing of either parity: leaving its unique_ptr, a root as
        // UniqueLock is (types.h)
        SGCL_INLINE_HOT static unsigned releasing(uint64_t w) noexcept {
            return bits(match(w & ~spread(State::Parity), State::Releasing) >> 7);
        }

        // the bytes equal to v
        SGCL_INLINE_HOT static unsigned equal(uint64_t w, State v) noexcept {
            return bits(match(w, v) >> 7);
        }

        // the bytes equal to v with the bit `ignored` cleared first: v or
        // v | ignored
        SGCL_INLINE_HOT static unsigned equal(uint64_t w, State v, State ignored) noexcept {
            return bits(match(w & ~spread(ignored), v) >> 7);
        }

        // v in every byte
        SGCL_INLINE_HOT static constexpr uint64_t spread(State v) noexcept {
            return uint64_t(v) * Ones;
        }

        // 0x80 in every byte equal to v, 0 in the others: the zero bytes of
        // w ^ v, exactly (the 0x7F carry trick, no false positive), in a
        // form that combines with other matches before one gathering
        SGCL_INLINE_HOT static uint64_t match(uint64_t w, State v) noexcept {
            auto x = w ^ spread(v);
            return ~(((x & (0x7F * Ones)) + (0x7F * Ones)) | x | (0x7F * Ones));
        }
    };
}

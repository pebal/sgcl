//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The counting side of own_new_probe.h: included by the one file of a
// program that replaces operator new (and nowhere else), whose operator new
// calls on_new(p, n) after its malloc and whose operator delete calls
// on_delete(p) before its free.
#pragma once

#include <tests/common/own_new_probe.h>

#include <cstdlib>
#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__)
#include <malloc.h>
#endif

namespace own_new_probe {
    namespace hooks_detail {
        inline thread_local Counters counts;

        inline size_t block_size(void* p, size_t asked) noexcept {
#if defined(__APPLE__)
            (void)asked;
            return malloc_size(p);
#elif defined(__linux__)
            (void)asked;
            return malloc_usable_size(p);
#else
            return asked;
#endif
        }

        // Large blocks counted below the allocator's size (own_new_probe.h):
        // their address and the bytes counted, so that the delete takes off
        // what the new added. With the table full the next ones count as
        // given; an entry left by a block another thread freed is taken over
        // when its address comes back.
        struct Oversized {
            void* p = nullptr;
            size_t counted = 0;
        };
        inline thread_local Oversized oversized[32];
        inline constexpr size_t OversizedFrom = size_t(1) << 20;
        inline constexpr size_t PageOfAsk = size_t(16) << 10;   // macOS arm64's page (a 4 KiB page divides it)

        // The bytes a new block counts: the allocator's block, or, for an ask
        // of 1 MiB or more given more than an eighth over it, the ask's pages
        inline size_t counted_on_new(void* p, size_t asked) noexcept {
            const size_t b = block_size(p, asked);
            if (b < OversizedFrom) {
                return b;
            }
            const size_t pages = (asked + PageOfAsk - 1) / PageOfAsk * PageOfAsk;
            Oversized* free_entry = nullptr;
            for (auto& e : oversized) {
                if (e.p == p) {
                    e = {};
                }
                if (e.p == nullptr && free_entry == nullptr) {
                    free_entry = &e;
                }
            }
            if (asked < OversizedFrom || b - asked <= asked / 8 || pages >= b || free_entry == nullptr) {
                return b;
            }
            *free_entry = {p, pages};
            return pages;
        }

        inline size_t counted_on_delete(void* p) noexcept {
            const size_t b = block_size(p, 0);
            if (b >= OversizedFrom) {
                for (auto& e : oversized) {
                    if (e.p == p) {
                        const size_t counted = e.counted;
                        e = {};
                        return counted;
                    }
                }
            }
            return b;
        }
    }

    Counters& counters() noexcept {
        return hooks_detail::counts;
    }

    inline void on_new(void* p, size_t n) noexcept {
        if (p == nullptr) {
            return;
        }
        auto& c = hooks_detail::counts;
        const size_t b = hooks_detail::counted_on_new(p, n);
        c.live += int64_t(b);
        c.peak = std::max(c.peak, c.live);
        c.bytes += b;
        ++c.count;
        c.largest = std::max(c.largest, b);
    }

    inline void on_delete(void* p) noexcept {
        if (p == nullptr) {
            return;
        }
#if defined(__APPLE__) || defined(__linux__)
        hooks_detail::counts.live -= int64_t(hooks_detail::counted_on_delete(p));
#endif
    }
}

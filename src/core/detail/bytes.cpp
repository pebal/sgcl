//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/bytes.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::detail {
    SGCL_NOINLINE void copy_long(unsigned char* d, const unsigned char* s, size_t n) noexcept {
        if (n <= CopyOwnUpTo) {
            if (n <= 64) {
                std::memcpy(d, s, 32);
                std::memcpy(d + n - 32, s + n - 32, 32);
            } else {
                std::memcpy(d, s, 32);
                std::memcpy(d + 32, s + 32, 32);
                std::memcpy(d + n - 64, s + n - 64, 32);
                std::memcpy(d + n - 32, s + n - 32, 32);
            }
            return;
        }
        if (n >= CopyLibcFrom) {
            std::memcpy(d, s, n);
            return;
        }
        size_t at = 0;
#if defined(__ARM_NEON)
        for (; at + 128 <= n; at += 128) {
            uint8x16x4_t a = vld1q_u8_x4(s + at);
            uint8x16x4_t b = vld1q_u8_x4(s + at + 64);
            vst1q_u8_x4(d + at, a);
            vst1q_u8_x4(d + at + 64, b);
        }
#endif
        for (; at + 32 <= n; at += 32) {
            std::memcpy(d + at, s + at, 32);
        }
        if (at < n) {
            std::memcpy(d + n - 32, s + n - 32, 32);
        }
    }

    // A fill of 32 to FillOwnUpTo bytes as two blocks that overlap in the
    // middle: of 32 to 64 bytes, of 64 to 128, of 128 to 256. No loop and no
    // test of the address: a head and a tail around aligned blocks of 64,
    // whose loop turned once or twice, made a vector's resize by 1 to 32
    // longs 1.14x libc's where these blocks make it 0.94x (DESIGN 643)
    SGCL_INLINE_HOT static void fill_own(unsigned char* d, unsigned char value, size_t n) noexcept {
        if (n <= 64) {
            std::memset(d, value, 32);
            std::memset(d + n - 32, value, 32);
        } else if (n <= 128) {
            std::memset(d, value, 64);
            std::memset(d + n - 64, value, 64);
        } else {
            std::memset(d, value, 128);
            std::memset(d + n - 128, value, 128);
        }
    }

    SGCL_NOINLINE void fill_long(unsigned char* d, unsigned char value, size_t n) noexcept {
        if (n <= FillOwnUpTo) {
            fill_own(d, value, n);
            return;
        }
        std::memset(d, value, n);
    }

#if (defined(SGCL_BYTES_ZVA))
    SGCL_NOINLINE void zero_lines(unsigned char* d, size_t n) noexcept {
        uint64_t id;
        __asm__ volatile("mrs %0, dczid_el0" : "=r"(id));
        if ((id & 31) != 4) {
            std::memset(d, 0, n);
            return;
        }
        unsigned char* end = d + n;
        auto p = (unsigned char*)(((uintptr_t)d + 63) & ~uintptr_t(63));
        auto last = (unsigned char*)((uintptr_t)end & ~uintptr_t(63));
        std::memset(d, 0, 64);
        for (; p < last; p += 64) {
            __asm__ volatile("dc zva, %0" : : "r"(p) : "memory");
        }
        std::memset(end - 64, 0, 64);
    }

    SGCL_NOINLINE void zero_long(unsigned char* d, size_t n) noexcept {
        if (n <= FillOwnUpTo) {
            fill_own(d, 0, n);
            return;
        }
        if (n - ZeroLinesFrom < ZeroLinesBelow - ZeroLinesFrom) {
            zero_lines(d, n);
            return;
        }
        std::memset(d, 0, n);
    }
#endif

    SGCL_NOINLINE void move_long(unsigned char* d, const unsigned char* s, size_t n) noexcept {
#if defined(SGCL_BYTES_NEON) || defined(SGCL_BYTES_SSE2)
        if (n > MoveOwnUpTo) {
            std::memmove(d, s, n);
            return;
        }
#if defined(SGCL_BYTES_NEON)
        using Block = uint8x16_t;
        auto load = [](const unsigned char* p) noexcept { return vld1q_u8(p); };
        auto store = [](unsigned char* p, Block b) noexcept { vst1q_u8(p, b); };
#else
        using Block = __m128i;
        auto load = [](const unsigned char* p) noexcept { return _mm_loadu_si128((const __m128i*)p); };
        auto store = [](unsigned char* p, Block b) noexcept { _mm_storeu_si128((__m128i*)p, b); };
#endif
        if (n <= 64) {
            Block a = load(s), b = load(s + 16), c = load(s + n - 32), e = load(s + n - 16);
            store(d, a);
            store(d + 16, b);
            store(d + n - 32, c);
            store(d + n - 16, e);
            return;
        }
        Block a = load(s), b = load(s + 16), c = load(s + 32), e = load(s + 48);
        Block f = load(s + n - 64), g = load(s + n - 48), h = load(s + n - 32), i = load(s + n - 16);
        store(d, a);
        store(d + 16, b);
        store(d + 32, c);
        store(d + 48, e);
        store(d + n - 64, f);
        store(d + n - 48, g);
        store(d + n - 32, h);
        store(d + n - 16, i);
#else
        std::memmove(d, s, n);
#endif
    }
}

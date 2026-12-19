//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The live heap window of a build under a sanitizer that replaces malloc
// (address or thread; live_heap.h, DESIGN 1112): the blocks the sanitizer's
// malloc gives while a window is
// open, recorded by its malloc hook and dropped by its free hook, which runs
// before the block is taken back; a search reads the blocks still recorded,
// each within the size it was given with, uninstrumented (holds).
// One table under a spin lock, open addressing by the block's address
// (linear probing, a removal shifting the run back), 1 << 17 slots of which
// at most 3/4 are used: past that a block is not recorded and the search
// answers SIZE_MAX, a failure of the test, never a block missed in silence.
// Nothing here allocates: the hooks run inside the allocator. Empty in every
// other build
#include <tests/crypto/live_heap.h>

#if defined(__APPLE__) && (defined(SGCL_ASAN) || defined(SGCL_TSAN))

#include <sanitizer/allocator_interface.h>

#include <atomic>
#include <cstdint>
#include <cstring>

namespace {
    struct Slot {
        uintptr_t p;   // 0: free
        size_t n;
    };

    constexpr size_t Slots = size_t(1) << 17;
    constexpr size_t MaxUsed = Slots / 4 * 3;

    std::atomic<bool> window_on{false};
    std::atomic_flag window_lock = ATOMIC_FLAG_INIT;
    Slot slots[Slots];
    size_t used = 0;
    bool overflowed = false;

    struct WindowLock {
        WindowLock() noexcept {
            while (window_lock.test_and_set(std::memory_order_acquire)) {
            }
        }

        ~WindowLock() {
            window_lock.clear(std::memory_order_release);
        }

        WindowLock(const WindowLock&) = delete;
        WindowLock& operator=(const WindowLock&) = delete;
    };

    size_t home_of(uintptr_t p) noexcept {
        return size_t(((p >> 4) * 0x9E3779B97F4A7C15ull) >> (64 - 17));
    }

    void record(const volatile void* ptr, size_t n) noexcept {
        if (!window_on.load(std::memory_order_relaxed) || ptr == nullptr) {
            return;
        }
        const auto p = reinterpret_cast<uintptr_t>(ptr);
        WindowLock g;
        if (!window_on.load(std::memory_order_relaxed)) {
            return;
        }
        size_t i = home_of(p);
        while (slots[i].p != 0 && slots[i].p != p) {
            i = (i + 1) & (Slots - 1);
        }
        if (slots[i].p == p) {   // an address given again whose free the window missed: its new size
            slots[i].n = n;
            return;
        }
        if (used == MaxUsed) {
            overflowed = true;
            return;
        }
        slots[i] = {p, n};
        ++used;
    }

    void drop(const volatile void* ptr) noexcept {
        if (!window_on.load(std::memory_order_relaxed) || ptr == nullptr) {
            return;
        }
        const auto p = reinterpret_cast<uintptr_t>(ptr);
        WindowLock g;
        size_t i = home_of(p);
        while (slots[i].p != 0 && slots[i].p != p) {
            i = (i + 1) & (Slots - 1);
        }
        if (slots[i].p == 0) {   // given before the window opened
            return;
        }
        // the run after the hole shifted back: an entry moves into the hole
        // unless its home lies cyclically in (hole, its slot]
        size_t hole = i;
        for (size_t j = (i + 1) & (Slots - 1); slots[j].p != 0; j = (j + 1) & (Slots - 1)) {
            const size_t home = home_of(slots[j].p);
            const bool stays = hole <= j ? (hole < home && home <= j) : (hole < home || home <= j);
            if (!stays) {
                slots[hole] = slots[j];
                hole = j;
            }
        }
        slots[hole] = {0, 0};
        --used;
    }

    // Whether the n bytes of a block in use hold the text. A block's bytes
    // past what a container uses (a vector's or a string's capacity past its
    // size) are poisoned by the address sanitizer's container annotations,
    // and a key left there is still held; a block may be written by its own
    // thread while it is read here, which the thread sanitizer would report
    // as a race. So the bytes are read by this function alone, which no
    // sanitizer instruments (SGCL_NO_SANITIZE), never past the n bytes the
    // block was given with (and without memcmp, which they intercept).
    // Nothing is unpoisoned
    SGCL_NO_SANITIZE bool holds(const unsigned char* b, size_t n, const unsigned char* text, size_t k) noexcept {
        for (size_t at = 0; at + k <= n; ++at) {
            size_t i = 0;
            while (i < k && b[at + i] == text[i]) {
                ++i;
            }
            if (i == k) {
                return true;
            }
        }
        return false;
    }

    // installed once, before main: the hooks do nothing while no window is open
    const int installed = __sanitizer_install_malloc_and_free_hooks(record, drop);
}

namespace crypto_test {
    void open_live_heap_window() noexcept {
        WindowLock g;
        if (window_on.load(std::memory_order_relaxed) || installed == 0) {
            overflowed = true;   // a window inside a window, or no hooks: every search fails
        }
        window_on.store(true, std::memory_order_relaxed);
    }

    void close_live_heap_window() noexcept {
        WindowLock g;
        window_on.store(false, std::memory_order_relaxed);
        std::memset(slots, 0, sizeof slots);
        used = 0;
        overflowed = false;
    }

    size_t live_window_blocks_holding(const unsigned char* text, size_t n) noexcept {
        WindowLock g;
        if (overflowed || !window_on.load(std::memory_order_relaxed)) {
            return SIZE_MAX;
        }
        size_t found = 0;
        for (size_t i = 0; n != 0 && i < Slots; ++i) {
            if (slots[i].p != 0 && holds(reinterpret_cast<const unsigned char*>(slots[i].p), slots[i].n, text, n)) {
                ++found;
            }
        }
        return found;
    }
}

#endif

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Whether a secret is still held in plain memory after a call (DESIGN 1082
// B): the blocks of every malloc zone in use that hold the bytes, found by
// malloc's introspection (malloc/malloc.h) in this process; the walk reads
// the blocks in place and allocates nothing. The freed-block watch
// (freed_watch.h) tells what a call let go of unzeroed; this, what it did not
// let go of at all. macOS alone (the zones' enumerator); a test holds the
// collector paused around it, so that nothing is let go by a sweep. The
// runtime's other threads may still allocate: every zone is locked for the
// walk (the introspection's force_lock, as fork does), so that no block is
// taken or given back while its zone's records are read; nothing in the
// walk allocates, which under the locks would wait for itself.
//
// Under a sanitizer that replaces malloc (address, SGCL_ASAN; thread,
// SGCL_TSAN) malloc is the sanitizer's, whose zone lists no block to the
// enumerator: the walk found none, the key's block included, and every control
// of the tests that use it failed ("made 0 vs before 0"; the stage close's
// address sanitizer run, and the same walk under the thread sanitizer; DESIGN
// 1112). There the blocks in use are those of a window (LiveHeapWindow): the
// sanitizer's malloc and free hooks (sanitizer/allocator_interface.h, exported
// by both runtimes) record every block given on any thread while a window is
// open and drop it when it is freed, before the sanitizer takes it back; a
// search reads the blocks recorded and still in use, each within the size
// asked for, under the window's lock, so that none is freed while it is read
// (a container's unused capacity included, which the address sanitizer's
// annotations poison: read by code neither sanitizer instruments, nothing
// unpoisoned). A block given before the window opened is not seen: a test
// opens its window before it makes what it looks for, so that what it counts
// "before" is what it held itself in both forms. In every other build a window
// does nothing and the walk sees every block in use. LiveHeap.SeesAKnownBlock
// (live_heap_search.cpp) holds the search to a known block in every build
#pragma once

#if defined(__APPLE__)

#include <sgcl/core/detail/os.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mach/mach.h>
#include <malloc/malloc.h>

namespace crypto_test {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
    // live_heap.cpp: the window's table of the blocks in use (one window at
    // a time), and the search of its blocks for the n bytes of text; the
    // number of blocks holding them, or SIZE_MAX where no window is open or
    // its table overflowed
    void open_live_heap_window() noexcept;
    void close_live_heap_window() noexcept;
    size_t live_window_blocks_holding(const unsigned char* text, size_t n) noexcept;
#endif

    // The blocks the search sees under a sanitizer that replaces malloc:
    // those given while it lives (above); nothing in any other build
    struct LiveHeapWindow {
        LiveHeapWindow() noexcept {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
            open_live_heap_window();
#endif
        }

        ~LiveHeapWindow() {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
            close_live_heap_window();
#endif
        }

        LiveHeapWindow(const LiveHeapWindow&) = delete;
        LiveHeapWindow& operator=(const LiveHeapWindow&) = delete;
    };

    namespace live_heap_detail {
        struct Search {
            const unsigned char* text;
            size_t n;
            size_t found;
        };

        inline kern_return_t read_in_place(task_t, vm_address_t address, vm_size_t, void** local) {
            *local = reinterpret_cast<void*>(address);
            return KERN_SUCCESS;
        }

        inline void search_ranges(task_t, void* context, unsigned, vm_range_t* ranges, unsigned count) {
            auto& s = *static_cast<Search*>(context);
            for (unsigned i = 0; i < count; ++i) {
                const auto* b = reinterpret_cast<const unsigned char*>(ranges[i].address);
                for (size_t at = 0; at + s.n <= ranges[i].size; ++at) {
                    if (b[at] == s.text[0] && std::memcmp(b + at, s.text, s.n) == 0) {
                        ++s.found;
                        break;
                    }
                }
            }
        }
    }

    // The blocks in use holding the n bytes of text
    inline size_t live_blocks_holding(const unsigned char* text, size_t n) {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
        const size_t found = live_window_blocks_holding(text, n);
        if (found == SIZE_MAX) {
            ADD_FAILURE() << "under a sanitizer that replaces malloc the search reads a LiveHeapWindow's blocks: no window open, or its table overflowed";
            return 0;
        }
        return found;
#else
        vm_address_t* zones = nullptr;
        unsigned count = 0;
        if (n == 0 || malloc_get_all_zones(mach_task_self(), live_heap_detail::read_in_place, &zones, &count) != KERN_SUCCESS) {
            ADD_FAILURE() << "malloc_get_all_zones";
            return 0;
        }
        live_heap_detail::Search s{text, n, 0};
        auto zone = [&](unsigned i) { return reinterpret_cast<malloc_zone_t*>(zones[i]); };
        for (unsigned i = 0; i < count; ++i) {
            if (zone(i)->introspect != nullptr && zone(i)->introspect->force_lock != nullptr) {
                zone(i)->introspect->force_lock(zone(i));
            }
        }
        for (unsigned i = 0; i < count; ++i) {
            if (zone(i)->introspect != nullptr && zone(i)->introspect->enumerator != nullptr) {
                zone(i)->introspect->enumerator(mach_task_self(), &s, MALLOC_PTR_IN_USE_RANGE_TYPE, zones[i], live_heap_detail::read_in_place,
                                                live_heap_detail::search_ranges);
            }
        }
        for (unsigned i = count; i-- > 0;) {
            if (zone(i)->introspect != nullptr && zone(i)->introspect->force_unlock != nullptr) {
                zone(i)->introspect->force_unlock(zone(i));
            }
        }
        return s.found;
#endif
    }

    // A P-256 scalar both ways it lies in memory: big-endian (its DER) and as
    // a key holds it (little-endian 64-bit limbs: the bytes reversed); kept
    // on the stack, never in a block of the heap
    struct P256Scalar {
        unsigned char be[32] = {};
        unsigned char le[32] = {};

        // From the DER of an ECPrivateKey (RFC 5915): version 1, then the
        // scalar's OCTET STRING of 32; false where the DER has none
        bool read(const unsigned char* der, size_t n) noexcept {
            static constexpr unsigned char head[] = {0x02, 0x01, 0x01, 0x04, 0x20};
            for (size_t at = 0; at + sizeof head + 32 <= n; ++at) {
                if (std::memcmp(der + at, head, sizeof head) == 0) {
                    std::memcpy(be, der + at + sizeof head, 32);
                    for (size_t i = 0; i < 32; ++i) {
                        le[i] = be[31 - i];
                    }
                    return true;
                }
            }
            return false;
        }

        // The blocks in use holding it, either way
        size_t live() const {
            return live_blocks_holding(be, sizeof be) + live_blocks_holding(le, sizeof le);
        }
    };
}

#endif

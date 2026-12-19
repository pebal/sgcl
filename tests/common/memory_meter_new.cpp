//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The program's operator new and delete, every form, counted for the memory
// meter (memory_meter.h) on the threads that made a meter: malloc and free
// beneath, a byte being a byte of malloc's block (malloc_size,
// malloc_usable_size), so that memory the library's own copy of operator
// new allocated (a framework, a dylib whose new is not this one) frees here
// without harm, and the other way round. On macOS a block is first given
// back down to its request's size class (malloc_good_size), so that what a
// request counts never depends on what the program freed before it (below,
// to_size_class).
//
// An archive member of its own (tests/CMakeLists.txt: sgcl_test_memory),
// every definition weak: a test program with an operator new of its own
// (tests/core/string_alloc.cpp, tests/codec/alloc_probe.cpp,
// tests/crypto/secret_bytes.cpp) keeps its forms and takes from here only
// the ones it lacks (an aligned new), and the meter's probe finds its plain
// new uncounted there (memory_meter.cpp: unmanaged_counted). Default
// visibility: Release builds of the tests hide their symbols
// (SGCL_HIDDEN_VISIBILITY), and a hidden operator new would not stand in
// for libc++'s in libc++'s own code (std::string's growth, compiled into
// the dylib). Not built under ASan and TSan, where the sanitizer's malloc
// hooks count and its own operator new keeps its checks (memory_meter.cpp;
// TSan's took operator new from these all along), nor on Windows.
#include <tests/common/memory_meter_internal.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SGCL_METER_ASAN 1
#endif
#endif
#if !defined(SGCL_METER_ASAN) && defined(__SANITIZE_ADDRESS__)
#define SGCL_METER_ASAN 1
#endif

#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SGCL_METER_TSAN 1
#endif
#endif
#if !defined(SGCL_METER_TSAN) && defined(__SANITIZE_THREAD__)
#define SGCL_METER_TSAN 1
#endif

#if !defined(SGCL_METER_ASAN) && !defined(SGCL_METER_TSAN) && !defined(_WIN32)

#include <cstdlib>
#include <new>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#endif

#define SGCL_METER_EXPORT __attribute__((weak, visibility("default")))

namespace {
    using namespace memory_meter_detail;

    void* counted(void* p) noexcept {
        if (p) {
            if (auto c = thread_counters()) {
                count_alloc(*c, block_size(p));
            }
        }
        return p;
    }

    // The block cut down to the request's size class. macOS's malloc hands
    // a request above 1 MiB a free region of whatever larger size it holds,
    // and malloc_size reports that whole region: a 3 600 000 B request
    // counted 3 604 480 B (its size class) or 4 194 304 B (a 4 MiB region a
    // freed block had left), by the heap's history alone, so a memory test
    // passed or failed by the order of the tests before it
    // (CompressOpenPgp.StreamOfCompressedDataHoldsAWindow, 589 824 B more at
    // 4n than at n in one random order of tests_compress). A shrinking
    // realloc gives the rest back in place (a probe of 2026-11-08, macOS
    // 26.5.2 arm64, malloc and free in turn over 64 blocks: of 50 017
    // requests of 1 to 64 MiB, 46 405 came larger than their size class,
    // each cut to it in place, none moved; of 50 017 below 1 MiB none came
    // larger), so a request counts its size class whatever was freed before
    // it. Asked from 32 KiB up, well below where the probe saw any larger:
    // asked of every block, the look made a malloc and free of 16 to 271 B
    // 10 to 17 ns slower (the same day, a load of 25). An
    // aligned block keeps what it got: a realloc may move it off its
    // alignment.
    void* to_size_class(void* p, size_t n) noexcept {
#if defined(__APPLE__)
        if (n >= (size_t(32) << 10) && p && malloc_size(p) > malloc_good_size(n)) {
            if (void* q = std::realloc(p, n)) {
                return q;
            }
        }
#endif
        return p;
    }

    bool refused(size_t n) noexcept {
        auto r = refuse_probe().load(std::memory_order_acquire);
        return r && r(n);
    }

    void* try_allocate(size_t n) noexcept {
        if (refused(n)) [[unlikely]] {
            return nullptr;
        }
        n = n ? n : 1;
        return counted(to_size_class(std::malloc(n), n));
    }

    // A block of the engine's page headers' slab is not counted
    // (memory_meter_internal.h, EngineHeaderBlock): known by its size and
    // alignment together. The slab never gives a block back; an aligned
    // delete of such a block (one the program made of that size and
    // alignment) counts no free either, by the block the allocator gave
    std::atomic<size_t> engine_header_bytes{0};   // malloc_size of such a block, 0 until one came

    bool engine_header(size_t n, std::align_val_t a) noexcept {
        return n == EngineHeaderBlock && size_t(a) == EngineHeaderAlignment;
    }

    bool engine_header_block(void* p, std::align_val_t a) noexcept {
        const size_t bytes = engine_header_bytes.load(std::memory_order_relaxed);
        return bytes != 0 && size_t(a) == EngineHeaderAlignment && block_size(p) == bytes;
    }

    void* try_allocate(size_t n, std::align_val_t a) noexcept {
        if (refused(n)) [[unlikely]] {
            return nullptr;
        }
        size_t align = size_t(a) < sizeof(void*) ? sizeof(void*) : size_t(a);
        void* p = nullptr;
        if (posix_memalign(&p, align, n ? n : 1)) {
            return nullptr;
        }
        if (engine_header(n, a)) {
            engine_header_bytes.store(block_size(p), std::memory_order_relaxed);
            return p;
        }
        return counted(p);
    }

    // [new.delete.single]: the new_handler until it gives memory or there is none
    template<class... A>
    void* allocate(size_t n, A... a) {
        for (;;) {
            if (void* p = try_allocate(n, a...)) {
                return p;
            }
            auto handler = std::get_new_handler();
            if (!handler) {
                throw std::bad_alloc();
            }
            handler();
        }
    }

    template<class... A>
    void* allocate_nothrow(size_t n, A... a) noexcept {
        try {
            return allocate(n, a...);
        } catch (...) {
            return nullptr;
        }
    }

    void release(void* p) noexcept {
        if (p) {
            if (auto f = free_probe().load(std::memory_order_acquire)) {
                f(p, block_size(p));
            }
            if (auto c = thread_counters()) {
                count_free(*c, block_size(p));
            }
            std::free(p);
        }
    }

    void release(void* p, std::align_val_t a) noexcept {
        if (p && engine_header_block(p, a)) {
            std::free(p);
            return;
        }
        release(p);
    }
}

SGCL_METER_EXPORT void* operator new(size_t n) { return allocate(n); }
SGCL_METER_EXPORT void* operator new[](size_t n) { return allocate(n); }
SGCL_METER_EXPORT void* operator new(size_t n, const std::nothrow_t&) noexcept { return allocate_nothrow(n); }
SGCL_METER_EXPORT void* operator new[](size_t n, const std::nothrow_t&) noexcept { return allocate_nothrow(n); }
SGCL_METER_EXPORT void* operator new(size_t n, std::align_val_t a) { return allocate(n, a); }
SGCL_METER_EXPORT void* operator new[](size_t n, std::align_val_t a) { return allocate(n, a); }
SGCL_METER_EXPORT void* operator new(size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocate_nothrow(n, a); }
SGCL_METER_EXPORT void* operator new[](size_t n, std::align_val_t a, const std::nothrow_t&) noexcept { return allocate_nothrow(n, a); }

SGCL_METER_EXPORT void operator delete(void* p) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete[](void* p) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete(void* p, size_t) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete[](void* p, size_t) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete[](void* p, const std::nothrow_t&) noexcept { release(p); }
SGCL_METER_EXPORT void operator delete(void* p, std::align_val_t a) noexcept { release(p, a); }
SGCL_METER_EXPORT void operator delete[](void* p, std::align_val_t a) noexcept { release(p, a); }
SGCL_METER_EXPORT void operator delete(void* p, size_t, std::align_val_t a) noexcept { release(p, a); }
SGCL_METER_EXPORT void operator delete[](void* p, size_t, std::align_val_t a) noexcept { release(p, a); }
SGCL_METER_EXPORT void operator delete(void* p, std::align_val_t a, const std::nothrow_t&) noexcept { release(p, a); }
SGCL_METER_EXPORT void operator delete[](void* p, std::align_val_t a, const std::nothrow_t&) noexcept { release(p, a); }

#endif

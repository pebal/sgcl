//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory meter's counters (memory_meter.h): one block per thread that
// made a meter, found through a pthread key, never through a thread_local:
// the counting runs inside operator new and, under ASan and TSan, inside
// the sanitizer's malloc hook, and the first touch of a thread_local on a new
// thread (macOS: tlv_get_addr) calls malloc, which would come back into the
// hook. pthread_getspecific allocates nothing; a thread without a block (no
// meter ever made on it) is not counted at all.
#include <tests/common/memory_meter_internal.h>

#include <atomic>
#include <cstdlib>
#include <mutex>
#include <new>
#if !defined(_WIN32)
#include <pthread.h>
#endif

#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__)
#include <malloc.h>
#endif

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SGCL_METER_ASAN 1
#endif
#endif
#if !defined(SGCL_METER_ASAN) && defined(__SANITIZE_ADDRESS__)
#define SGCL_METER_ASAN 1
#endif

// TSan's allocator runs the same hooks (sanitizer_common's malloc hooks:
// tsan_mman.cpp, invoke_malloc_hook and invoke_free_hook) and takes
// operator new from the program's: there the hooks count, as under ASan
#if defined(__has_feature)
#if __has_feature(thread_sanitizer)
#define SGCL_METER_TSAN 1
#endif
#endif
#if !defined(SGCL_METER_TSAN) && defined(__SANITIZE_THREAD__)
#define SGCL_METER_TSAN 1
#endif
#if defined(SGCL_METER_ASAN) || defined(SGCL_METER_TSAN)
#define SGCL_METER_HOOKS 1
#include <sanitizer/allocator_interface.h>
#endif

namespace memory_meter_detail {
    namespace {
        std::atomic<bool> counted{false};
#if !defined(_WIN32)
        std::atomic<bool> key_ready{false};
        pthread_key_t key;
#endif
#if defined(SGCL_METER_HOOKS)
        // The sanitizer runs the hooks inside its allocator, on every
        // thread; the free hook comes before the chunk is released, so its
        // size is still known. Not instrumented: under TSan the hook runs
        // inside the runtime's malloc, the counters are the thread's own.
        __attribute__((no_sanitize("thread")))
        void malloc_hook(const volatile void* p, size_t size) {
            if (auto c = thread_counters()) {
                (void)p;
                count_alloc(*c, size);
            }
        }

        __attribute__((no_sanitize("thread")))
        void free_hook(const volatile void* p) {
            if (auto c = thread_counters()) {
                count_free(*c, __sanitizer_get_allocated_size(const_cast<const void*>(p)));
            }
        }
#endif

        // a thread's block, freed at its end: the slot reads null by then
        // (pthread clears it before the destructor runs), so the free is
        // not counted
        [[maybe_unused]] void release(void* block) {
            std::free(block);
        }

        // Whether this program's operator new is counted: one allocation
        // through it, on a thread with counters, seen or not. A program
        // with an operator new of its own (memory_meter_new.cpp's are weak)
        // is not. Through volatile pointers: a call the compiler cannot
        // drop as an unused allocation.
        [[maybe_unused]] bool probe(Counters& c) noexcept {
            void* (*volatile allocate)(size_t) = &::operator new;
            void (*volatile deallocate)(void*) noexcept = &::operator delete;
            const uint64_t before = c.count.load(std::memory_order_relaxed);
            void* p = allocate(64);
            const bool seen = c.count.load(std::memory_order_relaxed) != before;
            deallocate(p);
            c.live.store(0, std::memory_order_relaxed);
            c.peak.store(0, std::memory_order_relaxed);
            c.bytes.store(0, std::memory_order_relaxed);
            c.count.store(0, std::memory_order_relaxed);
            return seen;
        }
    }

#if defined(_WIN32)
    // no replaced operator new and no hooks here (memory_meter_new.cpp is
    // POSIX's): a thread_local is safe, and nothing is counted but managed memory
    namespace {
        thread_local Counters win_counters{};
    }

    Counters* thread_counters() noexcept {
        return &win_counters;
    }

    Counters& start_thread() {
        return win_counters;
    }
#else
    Counters* thread_counters() noexcept {
        if (!key_ready.load(std::memory_order_acquire)) {
            return nullptr;
        }
        return static_cast<Counters*>(pthread_getspecific(key));
    }

    namespace {
        // this thread's block, made before the key holds it: its own
        // allocation is not counted
        Counters& make_counters() {
            if (auto c = thread_counters()) {
                return *c;
            }
            void* block = std::calloc(1, sizeof(Counters));
            if (!block) {
                std::abort();
            }
            auto c = new (block) Counters{};   // the atomics begin their lives here
            pthread_setspecific(key, c);
            return *c;
        }
    }

    Counters& start_thread() {
        static std::once_flag once;
        std::call_once(once, [] {
            pthread_key_create(&key, release);
            key_ready.store(true, std::memory_order_release);
#if defined(SGCL_METER_HOOKS)
            __sanitizer_install_malloc_and_free_hooks(malloc_hook, free_hook);
#endif
            counted.store(probe(make_counters()), std::memory_order_release);
        });
        if (auto c = thread_counters()) {
            return *c;
        }
        return make_counters();
    }
#endif

    std::atomic<FreeProbe>& free_probe() noexcept {
        static constinit std::atomic<FreeProbe> installed{nullptr};
        return installed;
    }

    std::atomic<RefuseProbe>& refuse_probe() noexcept {
        static constinit std::atomic<RefuseProbe> installed{nullptr};
        return installed;
    }

    bool unmanaged_counted() noexcept {
        start_thread();
        return counted.load(std::memory_order_acquire);
    }

    size_t block_size(void* p) noexcept {
#if defined(__APPLE__)
        return malloc_size(p);
#elif defined(__linux__)
        return malloc_usable_size(p);
#else
        (void)p;
        return 0;
#endif
    }

    // Under a sanitizer its allocator's own count of the bytes allocated
    // and not freed (sanitizer/allocator_interface.h): the malloc zone's
    // statistics there are not the heap in use. Under ASan the zone's
    // size_in_use does not fall when a block is freed, with the quarantine
    // off too (ASAN_OPTIONS=quarantine_size_mb=0), and a 4 MiB block
    // malloc'd and freed adds 4 MiB each time on a new thread; under TSan
    // it reads 0 (a scratch probe, 2026-10-16: the sanitizer's count fell
    // back to within 4 KiB after each free in both). HttpMemorySurvey.
    // A9_TheScratchKeepsTheLargestMessageSent read 4 209 726 B "retained"
    // under ASan for the 4 MiB payload the client had freed
    size_t process_heap_in_use() noexcept {
#if defined(SGCL_METER_HOOKS)
        return __sanitizer_get_current_allocated_bytes();
#elif defined(__APPLE__)
        malloc_statistics_t st{};
        malloc_zone_statistics(nullptr, &st);
        return st.size_in_use;
#elif defined(__linux__) && defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 33))
        struct mallinfo2 mi = mallinfo2();
        return mi.uordblks + mi.hblkhd;
#else
        return 0;
#endif
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The arena of txt::format's fields with a width (format.h: FieldArena) given
// back when its thread ends, in a shared build (ctest shared_format_arena,
// DESIGN 904). The arena is one per thread in the process, defined in the
// library: as an inline variable of the header it was one per image, the
// program's grown by the program's fields while the reaper the library makes
// at the first growth gave back the library's, so every thread of the
// program that wrote a field past 256 bytes left its arena behind (a few KB,
// up to 64 KB a thread). The program ends threads that wrote a wide field and
// threads that wrote a narrow one, the same number, and compares the bytes
// the process's heap holds after each group: the wide ones must leave no more
// than the narrow ones do. Linked with the shared library in both
// configurations, as shared_exceptions; prints `ok` or `FAILED`, the program
// fails when the case fails.
//
// Under a sanitizer the bytes held are the sanitizer's own count,
// __sanitizer_get_current_allocated_bytes: its allocator replaces malloc's
// zone, and the zone's statistics answer otherwise there (DESIGN 940, macOS
// arm64, Homebrew clang 23). Under the address sanitizer size_in_use grows by
// every block malloc gives and does not fall when it is freed, the
// quarantine on or off (100 blocks of 10000 bytes taken and freed: +1000000),
// so the group whose threads allocate more read higher whatever they keep
// (narrow +14.83 MB, wide +15.01 MB for 64 threads); under the thread
// sanitizer it is 0, which read as a platform without statistics, so the
// case passed having measured nothing. The sanitizer's count falls when a
// block is freed and leaves a block in the address sanitizer's quarantine
// out (the same 100 blocks: +0; one block of 1 MB held: +1000000 under the
// address sanitizer, +1032192 under the thread one): the groups differ by a
// few hundred bytes, as in the plain build.
#include <sgcl/core.h>
#include <sgcl/txt.h>

#include <cstdio>
#include <thread>

// The sanitizer's count of the bytes its allocator holds, declared here as
// os.h declares __tsan_java_free (as sgcl_tsan_java_free): clang ships it in
// <sanitizer/allocator_interface.h>, GCC exports it from the runtime with
// no header (the Linux and GCC path UNTESTED)
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
extern "C" size_t __sanitizer_get_current_allocated_bytes();
#endif

#if defined(__APPLE__)
#include <malloc/malloc.h>
#elif defined(__linux__) && defined(__GLIBC__)
#include <malloc.h>
#endif

namespace {
    using namespace sgcl;

    constexpr int Threads = 64;

    // The bytes the process's heap holds (malloc's statistics: what
    // operator new of every image takes; under a sanitizer its allocator's
    // count of the blocks not freed); 0 where there are none
    size_t heap_in_use() noexcept {
#if defined(SGCL_ASAN) || defined(SGCL_TSAN)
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

    // A thread that writes one field: 400 numbers, wide (a width past the
    // arena's first 256 bytes, so the arena grows) or not (no width: no arena)
    void field(bool wide) {
        std::thread t([wide] {
            vector<int> numbers;
            for (int k = 0; k < 400; ++k) {
                numbers.push_back(k * 37 + 1000);
            }
            string s = wide ? txt::format("{:>4000}", numbers) : txt::format("{}", numbers);
            if (s.size() < 1000) {
                std::printf("FAILED a field of %zu bytes\n", s.size());
            }
        });
        t.join();
    }

    // What the heap holds more after `Threads` such threads
    long long left_by(bool wide) {
        size_t before = heap_in_use();
        for (int i = 0; i < Threads; ++i) {
            field(wide);
        }
        return (long long)heap_in_use() - (long long)before;
    }
}

int main() {
    if (heap_in_use() == 0) {
        std::printf("ok (no heap statistics on this platform)\n");
        return 0;
    }
    // the first threads' own memory (the engine's records, the library's
    // thread_local blocks) out of the way, in both groups
    left_by(false);
    left_by(true);
    long long narrow = left_by(false);
    long long wide = left_by(true);
    // a wide thread's arena holds its field's body, some 2.5 KB: 64 of
    // them left behind are 160 KB, the bound 64 KB (the narrow and the wide
    // groups differ by a few hundred bytes, either way)
    bool ok = wide - narrow < 64 * 1024;
    std::printf("%s narrow %lld wide %lld\n", ok ? "ok" : "FAILED", narrow, wide);
    return ok ? 0 : 1;
}

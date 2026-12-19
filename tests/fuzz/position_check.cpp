//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fuzzing infrastructure's own check (tests/fuzz/position_check.sh, not
// a harness of the library: no _fuzz.cpp, run_all.sh does not take it): an
// input's figure in the memory mode (memory.cpp) must not depend on what
// the inputs before it left, nor on the thread the memory is taken or given
// back on. Before fix-fuzz-memory-meter the meter took every free during an
// input off its live bytes, those of blocks allocated before it too, so
// that an input freeing what earlier ones left could allocate as much
// again unseen: a json_path seed measured 9.09 MB alone and 0.49 MB as the
// 24th input of a replay. And it counted the managed memory of the
// harness's thread alone (F2 of the package's review).
//
// The inputs (any other returns at once):
//   "leave"    leaves 2 blocks of 1 MiB behind (static: an earlier input's
//              cache, for whoever frees it), and nothing else.
//   "garbage"  makes a managed object holding an unmanaged block of 2 MiB
//              and keeps it reachable through a root_ptr past the input's
//              end: it becomes garbage only when "work" drops the roots,
//              and the collection inside "work" frees the block there, on
//              the collector's threads (the destructor counts where it ran
//              and says it on stderr).
//   "work"     drops the roots of every "garbage" before it and runs a full
//              collection (their blocks freed now), frees the blocks left
//              behind on a std::thread of its own, then allocates, writes
//              and frees a block of 4 MiB (4 194 304 bytes), makes and
//              drops 1 000 managed objects of 64 bytes, and leaves a block
//              of 1 MiB behind (a cache that its next run frees: the memory
//              mode runs an input twice at least, memory.cpp). It ends with a line
//              "position_check: garbage freed in work N, off the harness
//              thread M".
//   "mthread"  makes 4 096 managed objects of 1 KiB on a std::thread of
//              its own and drops them: 4 MiB of managed memory the input
//              allocated, none of it on the harness's thread.
// What "work" holds at its peak is its block of 4 MiB, whatever came before
// it: the same alone and after "leave" and "garbage" inputs, and each of
// those paths alone must not hide it (position_check.sh states the
// tolerance and the figures).
#include <sgcl/core.h>
#include <tests/fuzz/memory.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include <pthread.h>

namespace {
    constexpr size_t MiB = size_t(1) << 20;

    // the blocks left behind (static: the list itself is no block of the count)
    constexpr size_t LeftMost = 4096;
    void* left[LeftMost];
    size_t left_count = 0;

    void leave(size_t bytes) {
        if (left_count < LeftMost) {
            void* p = std::malloc(bytes);
            std::memset(p, 1, bytes);
            left[left_count++] = p;
        }
    }

    // where the garbage's blocks were freed: during "work", and on which thread
    pthread_t harness;
    std::atomic<bool> in_work{false};
    std::atomic<int> freed_in_work{0};
    std::atomic<int> freed_off_harness{0};

    struct Garbage {
        std::vector<char> block = std::vector<char>(2 * MiB, 1);

        ~Garbage() {
            if (in_work.load()) {
                freed_in_work.fetch_add(1);
            }
            if (!pthread_equal(pthread_self(), harness)) {
                freed_off_harness.fetch_add(1);
            }
        }
    };

    // the roots of the garbage until "work" drops them (a std container of
    // root_ptr: roots that live anywhere, sgcl/core/root_ptr.h), made once
    // and never destroyed, so that nothing of it runs at the process's exit
    std::vector<sgcl::root_ptr<Garbage>>* kept = nullptr;

    struct Small {
        int64_t words[8] = {};
    };

    struct Kilo {
        std::byte bytes[1024] = {};
    };

    bool is(const uint8_t* data, size_t size, const char* name) {
        return size == std::strlen(name) && std::memcmp(data, name, size) == 0;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    harness = pthread_self();
    if (is(data, size, "leave")) {
        for (int i = 0; i < 2; ++i) {
            leave(MiB);
        }
    } else if (is(data, size, "garbage")) {
        if (kept == nullptr) {
            kept = new std::vector<sgcl::root_ptr<Garbage>>();
            kept->reserve(64);
        }
        if (kept->size() < 64) {
            kept->emplace_back(sgcl::make_tracked<Garbage>());
        }
    } else if (is(data, size, "work")) {
        freed_in_work.store(0);
        freed_off_harness.store(0);
        in_work.store(true);
        if (kept != nullptr) {
            kept->clear();
        }
        sgcl::collector::force_collect(true);
        std::thread([] {
            for (size_t i = 0; i < left_count; ++i) {
                std::free(left[i]);
            }
            left_count = 0;
        }).join();
        char* volatile big = static_cast<char*>(std::malloc(4 * MiB));   // volatile: not optimized away
        std::memset(big, 2, 4 * MiB);
        std::free(big);
        for (int i = 0; i < 1000; ++i) {
            (void)sgcl::make_tracked<Small>();
        }
        leave(MiB);
        in_work.store(false);
        std::fprintf(stderr, "position_check: garbage freed in work %d, off the harness thread %d\n", freed_in_work.load(), freed_off_harness.load());
    } else if (is(data, size, "mthread")) {
        std::thread([] {
            for (int i = 0; i < 4096; ++i) {
                (void)sgcl::make_tracked<Kilo>();
            }
        }).join();
    }
    return 0;
}

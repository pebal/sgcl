//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fuzzing infrastructure's own check (tests/fuzz/timeout_check.sh, not a
// harness of the library: no _fuzz.cpp, run_all.sh does not take it): an
// input that never ends, under the memory mode (memory.cpp), must end in
// libFuzzer's timeout report after -timeout seconds. libFuzzer's alarm
// handler frees and allocates (the unit it saves, its report) on the
// thread it interrupts; that thread may be inside the meter's hooks, which
// held a spin lock: the handler's free spun on it for good, and a slow
// input hung the run until -max_total_time instead of failing (close-txt2).
//
// The input "slow" spends nearly all its time with the lock taken: blocks
// allocated unmetered (sgcl_fuzz::unmetered) are remembered, so every free
// afterwards takes the lock to look for itself, and between the frees the
// harness holds the lock in a long loop (sgcl_fuzz_memory_hold_lock,
// memory.cpp: the set is a hash set since fuzz-mem, its lookups short, where
// a scan of a list of 4000 once held it most of the time). A managed
// allocation starts the collector's threads, which the alarm signal may
// reach too. Every other input returns at once.
#include <sgcl/core.h>
#include <tests/fuzz/memory.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 4 || std::memcmp(data, "slow", 4) != 0) {
        return 0;
    }
    std::vector<void*> kept;
    {
        sgcl_fuzz::unmetered u;
        kept.reserve(4000);
        for (int i = 0; i < 4000; ++i) {
            kept.push_back(std::malloc(16));
        }
    }
    auto managed = sgcl::make_tracked<std::array<int, 16>>();
    volatile int first = (*managed)[0];
    (void)first;
    for (;;) {
        void* volatile p = std::malloc(32);   // volatile: the pair is not optimized away
        std::free(p);
        sgcl_fuzz_memory_hold_lock(100000);
    }
}

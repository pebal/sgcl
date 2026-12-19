//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The fuzzing infrastructure's own check (tests/fuzz/late_thread_check.sh, not
// a harness of the library: no _fuzz.cpp, run_all.sh does not take it): the
// memory mode (memory.cpp) refuses an input only for a cost that repeats in
// its runs. It counts the whole process while an input runs, so the one-time
// work of a thread falls on whatever run is open when it happens: a worker
// the scheduler made in an earlier run that starts late (its thread-local
// variables and its record, 74.7 KB), or one that makes a type for the first
// time (its allocator and a share of a 64 KB block of page headers); probe
// 1374 saw the same input hold 696 B on threads that knew its types and
// 133 608 B on a fresh worker, and an empty input up to 1.99 MB with 64
// workers. Before package 1376 an input over its bound ran once more and was
// judged by that run, so a one-time cost that fell on two runs in a row
// refused it.
//
// The input "late": its first two runs each start a thread that allocates
// and keeps 1.5 MiB of plain memory and is joined inside the run, as a late
// thread's one-time work lands in a run; from the third on a run does
// nothing. 1.5 MiB is over the default bound of a 4-byte input (64 × 4 +
// 1 MiB = 1 048 832), so the check must pass on the third run. The input
// "always" is the control: every run holds 1.5 MiB, a cost that repeats,
// and the check must still refuse it. Every other input returns at once.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
    constexpr size_t Held = size_t(3) << 19;   // 1.5 MiB
    void* kept[16];                            // static: the list itself is no block of the count
    unsigned kept_count = 0;
    unsigned late_runs = 0;

    // a thread of its own allocates and keeps the block, joined before the run ends
    void hold_on_a_thread() {
        std::thread t([] {
            if (kept_count < sizeof kept / sizeof kept[0]) {
                kept[kept_count++] = std::malloc(Held);
            }
        });
        t.join();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 4 && std::memcmp(data, "late", 4) == 0) {
        if (++late_runs <= 2) {
            hold_on_a_thread();
        }
    } else if (size == 6 && std::memcmp(data, "always", 6) == 0) {
        hold_on_a_thread();
    }
    return 0;
}

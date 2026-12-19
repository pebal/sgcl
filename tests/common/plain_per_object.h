//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The plain memory an object of a handle keeps while it lives, per object:
// operator new's bytes where memory_meter counts them, else the malloc
// heap's bytes in use (memory_meter::process_heap_in_use, the process's: the
// test runs alone on its thread's work). n objects made by make(i), held
// together in managed memory, in three rounds, each let go of before the
// next; a round's first object is made before the meter starts. The first
// round is not measured: the tables a kind makes once (a locale's, the
// engine's for large objects) and those the engine grows with the pages it
// holds (operator new's in Debug: 781 B a graph of 200 nodes without it, 4 B
// with it, 2026-10-31) are not the object's. Of the other two the least is
// the object's: the engine takes a block of 64 KiB of page headers for a
// kind (HeaderSlab) when none is free, and the collector gives a released
// page's header back to it only at a later release, so a round after one let
// go of may find none of its headers free and take a block where the tests
// before it had used up the last one, which leaves the next round the rest
// of the block (tests_math under --gtest_random_seed=202: 65 536 B of the
// string pool's headers in the first measured round, 0 in the second; 1311
// B a graph of 200 nodes when that round alone was measured, 0 run alone;
// 2026-11-01). What an object keeps comes back in every round; a block the
// engine takes once does not. Pitfall 34 and DESIGN 886: a record the
// collector destroys keeps what grows with its input in managed memory, so
// that a handle let go of is counted by the collector's trigger; a test of a
// converted handle asserts this figure under its plain bound.
#pragma once

#include <sgcl/core/collector.h>
#include <sgcl/core/vector.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>

template<class Make>
double plain_bytes_per_object(const char* what, size_t n, Make&& make) {
    using T = decltype(make(size_t(0)));
    const bool counted = memory_meter::unmanaged_counted();
    double rounds[3] = {};
    for (double& bytes : rounds) {
        sgcl::collector::force_collect(true);
        sgcl::vector<T> keep;
        keep.reserve(n + 1);
        keep.push_back(make(0));
        const size_t heap0 = memory_meter::process_heap_in_use();
        memory_meter m;
        for (size_t i = 1; i <= n; ++i) {
            keep.push_back(make(i));
        }
        const int64_t live = m.live_bytes();
        const size_t heap1 = memory_meter::process_heap_in_use();
        m.stop();
        bytes = counted ? double(live) : double(heap1 > heap0 ? heap1 - heap0 : 0);
    }
    const double per = std::min(rounds[1], rounds[2]) / double(n);
    std::printf("%s: %.0f B of plain memory an object (the measured rounds %.0f and %.0f B)\n", what, per, rounds[1], rounds[2]);
    return per;
}

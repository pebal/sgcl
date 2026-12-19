//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The malloc heap a holder of counted plain memory takes while it is held,
// against what the shared count rose by in the same window (DESIGN 1417,
// round 1): a member a holder's figure leaves out shows as heap the count
// did not see, a figure that counts more than is held as count the heap
// did not take. For the holders that keep their blocks on the ordinary
// allocator and note a figure (compress's engines, codec's frames):
//
//     const HeldWindow w = held_window([&](HeldWindowMeter& m) {
//         m.open();                        // two waited collections, then the start
//         auto holder = make_and_work();
//         m.read();                        // while it is held
//     });
//     expect_counted_while_held(w, slack, "format", "reader");
//
// The heap is the process's (memory_meter::process_heap_in_use): another
// thread's blocks in the window move it, so a test's work runs on its own
// thread with its sinks and sources made before open().
#pragma once

#include <tests/common/memory_meter.h>
#include <tests/common/plain_bytes.h>
#include <sgcl/core/collector.h>

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>

// What a counted figure may exceed the heap's growth by: the count is
// the bytes asked for, the heap the blocks given, so it is never more
// but by the noise of another thread's frees in the window
inline constexpr long long OverCount = 4096;

// The malloc heap's growth against the count's in a window on the
// test's thread, after two waited collections: open() before the
// holder is made, read() while it is held. The heap is the process's:
// another thread's blocks in the window move it, which is why a holder
// is measured in two rounds after a third that warms the thread's
// caches and kept coders, and the round nearer to nothing is taken (a
// member left out is left out in every round)
struct HeldWindow {
    long long heap = 0;
    long long counted = 0;

    long long uncounted() const noexcept {
        return heap - counted;
    }
};

class HeldWindowMeter {
public:
    void open() {
        sgcl::collector::force_collect(true);
        sgcl::collector::force_collect(true);
        _c0 = counted_plain_bytes();
        _h0 = memory_meter::process_heap_in_use();
    }

    void read() {
        const size_t h1 = memory_meter::process_heap_in_use();
        const size_t c1 = counted_plain_bytes();
        _w.heap = (long long)h1 - (long long)_h0;
        _w.counted = (long long)c1 - (long long)_c0;
    }

    const HeldWindow& window() const noexcept {
        return _w;
    }

    // a window read elsewhere in the round kept as the round's
    void set(const HeldWindow& w) noexcept {
        _w = w;
    }

private:
    size_t _c0 = 0, _h0 = 0;
    HeldWindow _w;
};

// `one(meter)` opens the meter, makes a holder, works it and reads the
// meter while it holds it: the warm-up round, then two, the one nearer
// to nothing kept
template<class F>
HeldWindow held_window(F&& one) {
    HeldWindowMeter m;
    one(m);
    HeldWindow best;
    for (int round = 0; round < 2; ++round) {
        one(m);
        const HeldWindow& w = m.window();
        if (round == 0 || std::llabs(w.uncounted()) < std::llabs(best.uncounted())) {
            best = w;
        }
    }
    return best;
}

// A holder's window within its bound both ways: heap the count did not
// see at most `slack`, count the heap did not take at most OverCount
inline void expect_counted_while_held(const HeldWindow& w, long long slack, const char* what, const char* holder) {
    std::printf("[ %s %s ] held: heap %+lld B, counted %+lld B, uncounted %+lld B (bound %lld)\n", what, holder, w.heap, w.counted, w.uncounted(),
                slack);
    EXPECT_LE(w.uncounted(), slack) << what << " " << holder;
    EXPECT_GE(w.uncounted(), -OverCount) << what << " " << holder;
}


//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The one contended object of a benchmark (the head of a Treiber stack) at
// several cache-line offsets in one process, so that its figure does not
// depend on where the environment puts main's stack. On the Apple M2 Ultra
// the head of concurrent::stack runs about three times slower on 8 of the 32
// lines of 128 bytes of a 4 KB page (offsets 0x100, 0x380, 0x400, 0x680,
// 0x980, 0xb00, 0xc80, 0xe00: those whose address bits 7..11 give
// (a7^a9^a11, a8^a10) == (0, 1)), with no line of the program changed; the
// size of the environment moves main's stack, and with it the stack
// benchmarks' head, from one kind of line to the other (DESIGN 810). The
// spread runs the object at spread_lines offsets 128 bytes apart from the
// start of a 4 KB-aligned block (bits 7..9: on that machine two lines of
// every class, one quarter of the slow kind, as among all 32 lines), one
// offset after the other, after an untimed warm-up at the first. Every
// thread does n / spread_lines iterations at each offset; the threads live
// through all the offsets and meet at a barrier before and after each, and
// a phase lasts from the first thread's start of its work to the last
// one's end, as each thread reads the clock: no thread start is in it,
// nor the first thread's wake from the barrier; the later threads' wakes are. It reports the median of the
// offsets' figures (the one figure to compare) and the mean of the slowest
// quarter (the slow lines' figure, on its own), and every offset's figure
// in order (per_line).
#pragma once

#include <benchmarks/common.h>

#include <algorithm>
#include <barrier>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace bench {
    inline constexpr int spread_lines = 8;
    inline constexpr std::size_t spread_stride = 128;

    struct SpreadResult {
        double median;   // ns per operation, the median over the offsets
        double slow;     // ns per operation, the mean of the slowest quarter of the offsets
        double wall;     // seconds, the timed phases together
        std::string per_line;   // ns per operation at each offset in order, comma-separated
    };

    // work(c, iterations, thread) runs one thread's share at one offset; ops_per_iteration
    // is what one iteration of every thread counts as (2 for a push and a pop, 1 for one of them)
    template<class C, class Work>
    SpreadResult line_spread(int threads, long n, double ops_per_iteration, Work work) {
        // on main's stack, as the object was before: it may hold tracked words (RULES 3.1); one at a time in this block
        alignas(4096) unsigned char block[(spread_lines - 1) * spread_stride + sizeof(C)];
        long per = n / spread_lines > 0 ? n / spread_lines : 1;
        C* current = nullptr;
        std::barrier<> meet(threads + 1);
        std::vector<Clock::time_point> starts(threads), ends(threads);
        std::vector<std::thread> ws;
        for (int t = 0; t < threads; ++t) {
            ws.emplace_back([&, t] {
                for (int k = 0; k <= spread_lines; ++k) {
                    meet.arrive_and_wait();
                    starts[t] = Clock::now();
                    work(*current, per, t);
                    ends[t] = Clock::now();
                    meet.arrive_and_wait();
                }
            });
        }
        std::vector<double> ns;
        double wall = 0;
        for (int k = 0; k <= spread_lines; ++k) {   // k == 0: the warm-up, at the first offset
            int line = k == 0 ? 0 : k - 1;
            current = new (block + line * spread_stride) C();
            meet.arrive_and_wait();
            meet.arrive_and_wait();
            double s = std::chrono::duration<double>(*std::max_element(ends.begin(), ends.end()) - *std::min_element(starts.begin(), starts.end())).count();
            current->~C();
            current = nullptr;
            if (k > 0) {
                wall += s;
                ns.push_back(s * 1e9 / (ops_per_iteration * (double)per * threads));
            }
        }
        for (auto& w : ws) {
            w.join();
        }
        std::string per_line;
        for (int i = 0; i < spread_lines; ++i) {
            char b[32];
            std::snprintf(b, sizeof b, i ? ",%.1f" : "%.1f", ns[i]);
            per_line += b;
        }
        std::sort(ns.begin(), ns.end());
        double median = (ns[(spread_lines - 1) / 2] + ns[spread_lines / 2]) / 2;
        double slow = 0;
        for (int i = spread_lines - spread_lines / 4; i < spread_lines; ++i) {
            slow += ns[i];
        }
        return {median, slow / (spread_lines / 4), wall, per_line};
    }
}

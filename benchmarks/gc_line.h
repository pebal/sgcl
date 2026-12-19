//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An optional line of the collector's counters over a benchmark's timed
// part, printed after the case's own line when SGCL_BENCH_GC=1 is set
// (a memory probe: how many cycles the run took for its operations).
// Fields: cycles and full cycles completed during the part, the collector's
// CPU seconds over it, operations per cycle, the last cycle's wall time,
// and the managed memory in use (garbage not yet swept included) and
// committed at its end. The library has no counter of bytes allocated:
// cycles per MB allocated is cycles / (ops x the case's bytes per op).
#pragma once

#include <sgcl/core/collector.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace bench {
    class GcLine {
    public:
        GcLine() noexcept
        : _on(_enabled())
        , _s0(_on ? sgcl::collector::get_statistics() : sgcl::collector::statistics{}) {
        }

        void print(const char* what, double ops) const noexcept {
            if (!_on) {
                return;
            }
            auto s = sgcl::collector::get_statistics();
            size_t cycles = s.cycles - _s0.cycles;
            std::printf("gc %s cycles=%zu full_cycles=%zu collector_cpu_s=%.3f ops_per_cycle=%.0f last_cycle_ms=%.2f live_mb=%.1f committed_mb=%.1f\n",
                        what, cycles, s.full_cycles - _s0.full_cycles, s.cpu_seconds - _s0.cpu_seconds,
                        cycles ? ops / double(cycles) : 0.0, s.last_cycle_ms, double(s.live_bytes) / 1048576.0,
                        double(s.committed_bytes) / 1048576.0);
            std::fflush(stdout);
        }

    private:
        static bool _enabled() noexcept {
            const char* v = std::getenv("SGCL_BENCH_GC");
            return v && std::strcmp(v, "0") != 0 && *v;
        }

        bool _on;
        sgcl::collector::statistics _s0;
    };
}

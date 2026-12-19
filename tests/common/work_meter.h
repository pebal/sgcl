//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstdint>
#include <vector>

namespace linearity {
    // The processor's count of instructions retired, the work of
    // linearity.h's EXPECT_LINEAR and EXPECT_TIME_RATIO (work_meter.cpp,
    // linked into every test program through sgcl_test_memory, so that the
    // system headers it needs stay out of the tests' sources). Always the
    // whole process's, every thread's: the work a test hands to other
    // threads (a server's workers, a client's reader task) is counted with
    // the rest, so a quadratic server is not measured as the client's wait.
    //   - macOS: proc_pid_rusage (RUSAGE_INFO_V4: ri_instructions,
    //     libproc.h), the task's count, its ended threads' included, the
    //     kernel's on its behalf included (a stat of a path counts
    //     thousands: its lookup).
    //   - Linux (written, not built on the Mac this was made on):
    //     perf_event_open(PERF_COUNT_HW_INSTRUCTIONS) on every thread of
    //     /proc/self/task when the counter is made, each with inherit (the
    //     threads they start afterwards counted into theirs), read() their
    //     sum; the kernel's instructions where perf_event_paranoid allows it
    //     (<= 1), else user mode only (<= 2). A thread it cannot open, or
    //     none at all: read() false (the meter then measures the process's
    //     CPU time, below).
    //   - elsewhere: none (read() false).
    // kernel(): the count includes the kernel's instructions
    class InstructionCounter {
    public:
        InstructionCounter();
        ~InstructionCounter();
        InstructionCounter(const InstructionCounter&) = delete;
        InstructionCounter& operator=(const InstructionCounter&) = delete;
        bool read(uint64_t& n) const;
        bool kernel() const;

    private:
        std::vector<int> fds_;   // Linux: one counter a thread
        bool ok_ = false;
        bool kernel_ = false;
    };

    // The CPU time of the whole process, every thread's, in seconds
    // (CLOCK_PROCESS_CPUTIME_ID; waits not counted): the meter's measure
    // where no instruction counter is; negative where there is none either
    // (Windows: the meter falls back to the wall clock)
    double process_cpu_seconds();
}

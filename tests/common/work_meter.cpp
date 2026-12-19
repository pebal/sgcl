//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// linearity::InstructionCounter (tests/common/linearity.h): the processor's
// count of instructions retired, the whole process's, the work EXPECT_LINEAR
// and EXPECT_TIME_RATIO compare instead of the wall clock (and
// process_cpu_seconds, where there is no counter). Its system headers
// stay here: libproc.h brings `struct vnode` and the like into the global
// namespace, where the tests have names of their own.
#include <tests/common/work_meter.h>

#include <ctime>

#if defined(__APPLE__)
#include <libproc.h>
#include <sys/resource.h>
#include <unistd.h>
#elif defined(__linux__)
#include <dirent.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <cstdlib>
#include <string>
#endif

namespace linearity {
#if defined(__linux__)
    namespace {
        // A counter of the thread tid's instructions, inherited by the
        // threads it starts; -1 when refused
        int open_thread_counter(long tid, bool kernel) {
            perf_event_attr a{};
            a.type = PERF_TYPE_HARDWARE;
            a.size = sizeof a;
            a.config = PERF_COUNT_HW_INSTRUCTIONS;
            a.exclude_kernel = kernel ? 0 : 1;
            a.exclude_hv = 1;
            a.inherit = 1;
            return int(syscall(SYS_perf_event_open, &a, pid_t(tid), -1, -1, 0));
        }
    }
#endif

    InstructionCounter::InstructionCounter() {
#if defined(__linux__)
        std::vector<long> tids;
        if (DIR* d = ::opendir("/proc/self/task")) {
            while (dirent* e = ::readdir(d)) {
                if (e->d_name[0] >= '0' && e->d_name[0] <= '9') {
                    tids.push_back(std::strtol(e->d_name, nullptr, 10));
                }
            }
            ::closedir(d);
        }
        // the kernel's instructions too where allowed: the first thread tells
        kernel_ = !tids.empty();
        if (kernel_) {
            const int probe = open_thread_counter(tids.front(), true);
            kernel_ = probe >= 0;
            if (probe >= 0) {
                ::close(probe);
            }
        }
        ok_ = !tids.empty();
        for (long tid : tids) {
            const int fd = open_thread_counter(tid, kernel_);
            if (fd < 0) {
                // a thread that ended since the listing is not missed work;
                // any other refusal leaves the process's count incomplete
                if (::access(("/proc/self/task/" + std::to_string(tid)).c_str(), F_OK) == 0) {
                    ok_ = false;
                }
                continue;
            }
            fds_.push_back(fd);
        }
        ok_ = ok_ && !fds_.empty();
#elif defined(__APPLE__)
        ok_ = true;
        kernel_ = true;
#endif
    }

    InstructionCounter::~InstructionCounter() {
#if defined(__linux__)
        for (int fd : fds_) {
            ::close(fd);
        }
#endif
    }

    bool InstructionCounter::read(uint64_t& n) const {
#if defined(__APPLE__)
        rusage_info_v4 r{};
        if (proc_pid_rusage(getpid(), RUSAGE_INFO_V4, reinterpret_cast<rusage_info_t*>(&r)) != 0) {
            return false;
        }
        n = r.ri_instructions;
        return true;
#elif defined(__linux__)
        if (!ok_) {
            return false;
        }
        uint64_t sum = 0;
        for (int fd : fds_) {
            uint64_t v = 0;
            if (::read(fd, &v, sizeof v) != ssize_t(sizeof v)) {
                return false;
            }
            sum += v;
        }
        n = sum;
        return true;
#else
        (void)n;
        return false;
#endif
    }

    bool InstructionCounter::kernel() const {
        return kernel_;
    }

    double process_cpu_seconds() {
#if defined(CLOCK_PROCESS_CPUTIME_ID)
        timespec t{};
        if (::clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t) == 0) {
            return double(t.tv_sec) + double(t.tv_nsec) * 1e-9;
        }
#endif
        return -1;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

// The resource limits of the process (getrlimit, setrlimit), and the raise
// of the soft limit of open descriptors that the runtime makes when it
// starts (async: the scheduler's workers, the blocking pool, the reactor).
//
// The calls are declared here under names of their own, bound to the C
// library's symbols by asm labels, rather than through <sys/resource.h>,
// whose RLIMIT_* and RLIM_* macros would reach every program that includes
// the async module (the rule for platform headers, the pattern of
// io/detail/posix_tty.h). struct rlimit is two 64-bit words on macOS (rlim_t
// is __uint64_t) and on Linux's 64-bit ABIs (rlim_t is unsigned long); the
// numbers of the resources are the system's (tests/io/limits_platform.cpp
// holds them, the layout and the symbols against the real headers; checked
// against the macOS 26.5 SDK).
namespace sgcl::inline v1::detail::os {
#if !defined(_WIN32)
    struct ResourceLimit {                              // struct rlimit
        uint64_t soft;                                  // rlim_cur
        uint64_t hard;                                  // rlim_max
    };

#if defined(__APPLE__)
    inline constexpr uint64_t LimitInfinity = (uint64_t(1) << 63) - 1;   // RLIM_INFINITY
    inline constexpr int LimitCpu = 0;                  // RLIMIT_CPU
    inline constexpr int LimitFileSize = 1;             // RLIMIT_FSIZE
    inline constexpr int LimitData = 2;                 // RLIMIT_DATA
    inline constexpr int LimitStack = 3;                // RLIMIT_STACK
    inline constexpr int LimitCore = 4;                 // RLIMIT_CORE
    inline constexpr int LimitResident = 5;             // RLIMIT_RSS (RLIMIT_AS's alias on macOS)
    inline constexpr int LimitProcesses = 7;            // RLIMIT_NPROC
    inline constexpr int LimitOpenFiles = 8;            // RLIMIT_NOFILE
    inline constexpr int LimitLocked = 6;               // RLIMIT_MEMLOCK
    inline constexpr int LimitAddressSpace = 5;         // RLIMIT_AS
    inline constexpr uint64_t OpenMax = 10240;          // OPEN_MAX (<sys/syslimits.h>)

    extern "C" {
        int sgcl_getrlimit(int resource, ResourceLimit* limit) noexcept __asm__("_getrlimit");
        int sgcl_setrlimit(int resource, const ResourceLimit* limit) noexcept __asm__("_setrlimit");
        int sgcl_sysctlbyname(const char* name, void* old, size_t* old_size, void* value, size_t size) noexcept __asm__("_sysctlbyname");
    }
#elif defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
    inline constexpr uint64_t LimitInfinity = ~uint64_t(0);   // RLIM_INFINITY
    inline constexpr int LimitCpu = 0;
    inline constexpr int LimitFileSize = 1;
    inline constexpr int LimitData = 2;
    inline constexpr int LimitStack = 3;
    inline constexpr int LimitCore = 4;
    inline constexpr int LimitResident = 5;
    inline constexpr int LimitProcesses = 6;
    inline constexpr int LimitOpenFiles = 7;
    inline constexpr int LimitLocked = 8;
    inline constexpr int LimitAddressSpace = 9;

    extern "C" {
        int sgcl_getrlimit(int resource, ResourceLimit* limit) noexcept __asm__("getrlimit");
        int sgcl_setrlimit(int resource, const ResourceLimit* limit) noexcept __asm__("setrlimit");
    }
#else
#error "sgcl/core/detail/resource_limit.h: the resource limits of this system are not written yet"
#endif

    // The soft and hard limit of open descriptors as they were before the
    // raise, for a child to get back before its exec (io::command); none
    // when no raise was made, or when the program has set the limit itself
    // since (io::set_limit), whose choice the children then inherit, as
    // Go's Setrlimit has it
    struct OpenFilesOriginal {
        std::atomic<bool> saved = {false};
        std::atomic<uint64_t> soft = {0};
        std::atomic<uint64_t> hard = {0};
        std::atomic<bool> raised = {false};             // the raise tried, once per process
    };

    SGCL_API extern constinit OpenFilesOriginal open_files_original;

    // What the soft limit is raised to: the hard limit, on macOS no more
    // than kern.maxfilesperproc, the system's limit of a process
    // (sysctl(3)); a hard limit of infinity is that alone
    SGCL_API uint64_t open_files_target(uint64_t hard) noexcept;

    // The raise, Go's (syscall/rlimit.go): the soft limit of open
    // descriptors to the hard limit, once per process, at the first start
    // of the runtime. macOS starts a process at 256, the limit of select()'s
    // fd_set kept for old programs, which a server passes at its 250th
    // connection; the library uses no select(). A limit already at its
    // target or above stays as it is (never lowered), and a hard limit of
    // the program's choosing is respected: that is how a program keeps the
    // raise from happening. On macOS a setrlimit refused at
    // kern.maxfilesperproc (an older system) is made again at
    // min(OPEN_MAX, hard), what setrlimit(2) gives as the value that works
    SGCL_API void raise_open_files() noexcept;

    // The limit a child is to get back before its exec: true and the
    // limit when the raise changed it and the program has not set it since
    SGCL_INLINE_HOT bool open_files_to_restore(ResourceLimit& out) noexcept {
        if (!open_files_original.saved.load(std::memory_order_acquire)) {
            return false;
        }
        out.soft = open_files_original.soft.load(std::memory_order_relaxed);
        out.hard = open_files_original.hard.load(std::memory_order_relaxed);
        return true;
    }

    // The program set the limit itself: its children inherit that
    SGCL_INLINE_HOT void forget_open_files_original() noexcept {
        open_files_original.raised.store(true, std::memory_order_release);   // and no raise after it either
        open_files_original.saved.store(false, std::memory_order_release);
    }
#else
    SGCL_INLINE_HOT void raise_open_files() noexcept {
    }
#endif
}

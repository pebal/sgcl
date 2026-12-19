//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__linux__)
#include <sched.h>
#endif

namespace sgcl::inline v1::io {
    // What the machine and the system are: the processor's cores, the
    // memory, the load, the time since the start, the name and version of
    // the system and the architecture (Python's os and platform, Go's
    // runtime.NumCPU): for diagnostics, the choice of a number of threads,
    // a program's "about" page.

    // The memory of the machine in bytes: all of it, and what is available
    // to programs without swapping (free, and what the system gives back at
    // once: inactive and purgeable pages on macOS, MemAvailable on Linux)
    struct memory_info {
        uint64_t total = 0;
        uint64_t available = 0;

        friend bool operator==(const memory_info&, const memory_info&) noexcept = default;
    };

    // The load average over the last 1, 5 and 15 minutes: the processes
    // running or ready to run (on Linux also those waiting for the disk)
    struct load_info {
        double one = 0;
        double five = 0;
        double fifteen = 0;

        friend bool operator==(const load_info&, const load_info&) noexcept = default;
    };

    // The operating system: its name ("macOS", a Linux distribution's NAME,
    // "Linux" without one), its version ("26.5", the distribution's
    // VERSION_ID), the kernel's release (uname -r) and the machine's
    // architecture (uname -m: "arm64", "x86_64", "aarch64")
    struct os_info {
        string name;
        string version;
        string kernel;
        string architecture;
    };

    namespace detail {
#if defined(__APPLE__)
        // Mach's and sysctl's calls under names of their own, asm-labelled
        // (the rule for platform headers); tests/io/system_platform.cpp holds
        // them and the two structures against the SDK's headers (macOS 26.5)
        namespace mach {
            struct VmStatistics64 {                     // struct vm_statistics64, its first revision
                uint32_t free_count;
                uint32_t active_count;
                uint32_t inactive_count;
                uint32_t wire_count;
                uint64_t zero_fill_count;
                uint64_t reactivations;
                uint64_t pageins;
                uint64_t pageouts;
                uint64_t faults;
                uint64_t cow_faults;
                uint64_t lookups;
                uint64_t hits;
                uint64_t purges;
                uint32_t purgeable_count;
                uint32_t speculative_count;
            } __attribute__((aligned(8)));

            inline constexpr int HostVmInfo64 = 4;     // HOST_VM_INFO64

            struct TimeValue {                         // struct timeval
                long tv_sec;
                int tv_usec;
            };

            extern "C" {
                // `sgcl_` and the system's C name, the label binding the symbol: a C-linkage name is one function
                // in every namespace, and <mach/mach_host.h> declares a host_statistics of its own, Kernel.framework
                // a host_self (DESIGN 1228, 1231; tests/io/sdk_headers_first.cpp and sdk_headers_after.cpp include
                // both, tests/io/c_names_first.cpp and c_names_after.cpp a program's own C names). sysctlbyname is
                // declared so by core/detail/cpu.h and core/detail/resource_limit.h too, with one signature
                unsigned sgcl_mach_host_self() noexcept __asm__("_mach_host_self");
                int sgcl_host_statistics64(unsigned host, int flavor, int* info, unsigned* count) noexcept __asm__("_host_statistics64");
                int sgcl_sysctlbyname(const char* name, void* old, size_t* old_size, void* value, size_t size) noexcept __asm__("_sysctlbyname");
            }

            template<class T>
            SGCL_INLINE_HOT bool sysctl_value(const char* name, T& out) noexcept {
                size_t size = sizeof out;
                return sgcl_sysctlbyname(name, &out, &size, nullptr, 0) == 0 && size == sizeof out;
            }
        }
#endif

        // A KEY=value line of os-release(5): the value unquoted ("…" with
        // \" \\ \$ \` escapes, '…' as it is), nullopt without the key
        SGCL_API optional<string> os_release_value(std::string_view text, std::string_view key) noexcept;
    }

    namespace detail {
        SGCL_API unsigned count_logical_cores() noexcept;

        SGCL_API unsigned count_physical_cores() noexcept;

        // logical_cores() as counted, 0 until its first call: one word of
        // the library's (src/io/system.cpp), read inline with no guard on
        // the way, as Go's runtime.NumCPU reads the count it made at the
        // start (a call into the library cost 0.9-1.0 ns against Go's 0.3)
        SGCL_API extern constinit std::atomic<unsigned> logical_cores_counted;

        // The first call's count, stored in the word above
        SGCL_API SGCL_NOINLINE unsigned count_logical_cores_once() noexcept;
    }

    // The cores the process may run on: on Linux the processors of its
    // affinity (sched_getaffinity: a container's cpuset, taskset), as Go's
    // runtime.NumCPU counts them; on macOS hw.logicalcpu; at least 1.
    // Counted once, at the first call, as Go counts at the start: a change
    // of the affinity later is not seen. After the first call a load of a
    // word of the library's
    SGCL_INLINE_HOT unsigned logical_cores() noexcept {
        const unsigned n = detail::logical_cores_counted.load(std::memory_order_relaxed);
        return n ? n : detail::count_logical_cores_once();
    }

    // The physical cores of the machine (hw.physicalcpu on macOS; on Linux
    // the distinct pairs of package and core in /sys's topology); the
    // logical count where the system does not say; at least 1. Counted
    // once, at the first call
    SGCL_API unsigned physical_cores() noexcept;

    // The memory of the machine now
    SGCL_API expected<memory_info, error> memory() noexcept;

    // The load average (getloadavg)
    SGCL_API expected<load_info, error> load_average() noexcept;

    // The time since the system started, its sleep included (macOS:
    // kern.boottime, sysctl(3); Linux: CLOCK_BOOTTIME)
    SGCL_API expected<duration, error> uptime() noexcept;

    // The operating system and the machine
    SGCL_API expected<os_info, error> operating_system() noexcept;
}

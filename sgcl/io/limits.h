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
#include <sgcl/core/detail/resource_limit.h>

#include <cerrno>
#include <cstdint>

namespace sgcl::inline v1::io {
    // The resource limits of the process (getrlimit and setrlimit, Go's
    // syscall.Getrlimit, Python's resource): what the system lets the
    // process use, a soft limit it enforces and a hard limit the soft one
    // may be raised to (only a privileged process raises the hard one).
    //
    // The runtime raises the soft limit of open files to the hard one at
    // its first start (async: the scheduler, the blocking pool or the
    // reactor; on macOS no higher than kern.maxfilesperproc), as Go does
    // at its start: macOS begins a process at 256, which a server passes
    // at its 250th connection. A child started by io::command gets the
    // original back before its exec. A program that sets the limit of open
    // files itself (set_limit) keeps its choice, for itself and its children.
    enum class resource {
        cpu_time,         // RLIMIT_CPU: seconds of the processor
        file_size,        // RLIMIT_FSIZE: the bytes of a file the process writes
        data,             // RLIMIT_DATA: the bytes of the data segment
        stack,            // RLIMIT_STACK: the bytes of the main thread's stack
        core_file,        // RLIMIT_CORE: the bytes of a core file (0: none written)
        resident_set,     // RLIMIT_RSS: resident bytes (address_space's own number on macOS)
        processes,        // RLIMIT_NPROC: processes of the user
        open_files,       // RLIMIT_NOFILE: descriptors, one more than the highest number
        locked_memory,    // RLIMIT_MEMLOCK: bytes locked into memory
        address_space     // RLIMIT_AS: bytes of virtual memory
    };

    // A soft and a hard limit; `unlimited` is the system's RLIM_INFINITY
    struct resource_limit {
        static constexpr uint64_t unlimited = UINT64_MAX;

        uint64_t soft = unlimited;
        uint64_t hard = unlimited;

        friend bool operator==(const resource_limit&, const resource_limit&) = default;
    };

    namespace detail {
#if !defined(_WIN32)
        SGCL_API int resource_number(resource r) noexcept;

        SGCL_INLINE_HOT uint64_t from_system_limit(uint64_t v) noexcept {
            return v == sgcl::detail::os::LimitInfinity ? resource_limit::unlimited : v;
        }

        SGCL_INLINE_HOT uint64_t to_system_limit(uint64_t v) noexcept {
            return v >= sgcl::detail::os::LimitInfinity ? sgcl::detail::os::LimitInfinity : v;
        }
#endif
    }

    // The limits of a resource now
    SGCL_API expected<resource_limit, error> get_limit(resource r) noexcept;

    // Sets both limits: a soft one above the hard one is EINVAL, a hard
    // one raised without the privilege EPERM. The limit of open files set
    // here is what the children inherit from then on
    SGCL_API expected<void, error> set_limit(resource r, const resource_limit& limit) noexcept;

    // Sets the soft limit, the hard one kept as it is
    SGCL_API expected<void, error> set_limit(resource r, uint64_t soft) noexcept;
}

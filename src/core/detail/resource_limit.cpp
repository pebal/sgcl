//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/resource_limit.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/resource_limit.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::detail::os {
#if (!defined(_WIN32))
    constinit OpenFilesOriginal open_files_original;

    uint64_t open_files_target(uint64_t hard) noexcept {
#if defined(__APPLE__)
        int per_process = 0;
        size_t size = sizeof per_process;
        if (sgcl_sysctlbyname("kern.maxfilesperproc", &per_process, &size, nullptr, 0) == 0 && per_process > 0 && uint64_t(per_process) < hard) {
            return uint64_t(per_process);
        }
#endif
        return hard;
    }

    void raise_open_files() noexcept {
        if (open_files_original.raised.load(std::memory_order_acquire) || open_files_original.raised.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        ResourceLimit now;
        if (sgcl_getrlimit(LimitOpenFiles, &now) != 0) {
            return;
        }
        ResourceLimit raised = now;
        raised.soft = open_files_target(now.hard);
        if (raised.soft <= now.soft) {
            return;
        }
        // saved before the raise: a child started while it is made gets
        // the original either way
        open_files_original.soft.store(now.soft, std::memory_order_relaxed);
        open_files_original.hard.store(now.hard, std::memory_order_relaxed);
        open_files_original.saved.store(true, std::memory_order_release);
        if (sgcl_setrlimit(LimitOpenFiles, &raised) == 0) {
            return;
        }
#if defined(__APPLE__)
        raised.soft = now.hard < OpenMax ? now.hard : OpenMax;
        if (raised.soft > now.soft && sgcl_setrlimit(LimitOpenFiles, &raised) == 0) {
            return;
        }
#endif
        open_files_original.saved.store(false, std::memory_order_release);   // nothing changed: nothing to give back
    }
#endif
}

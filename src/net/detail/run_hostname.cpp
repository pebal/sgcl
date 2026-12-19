//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <src/net/detail/run_hostname.h>

#include <cstddef>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>   // SGCL_NOINLINE

#include <algorithm>
#include <cerrno>
#include <string>
#endif

#include <unistd.h>

namespace sgcl::inline v1::net::detail {
#if SGCL_SIMULATION
    namespace {
        // The run's machine's name into the caller's buffer. A name longer
        // than the buffer holds with its NUL is cut to size - 1 bytes and
        // ended with one, never refused: macOS's gethostname refuses it
        // (ENAMETOOLONG) and POSIX leaves the cut unspecified, while a cut
        // name gives each caller the start of the name it would send
        SGCL_NOINLINE int machine_hostname_into(char* buf, size_t size) noexcept {
            if (size == 0) {
                errno = ENAMETOOLONG;
                return -1;
            }
            const std::string m = sim::detail::machine_hostname();
            const size_t n = std::min(m.size(), size - 1);
            sgcl::detail::copy_bytes(buf, m.data(), n);
            buf[n] = 0;
            return 0;
        }
    }
#endif

    int run_hostname(char* buf, size_t size) noexcept {
#if SGCL_SIMULATION
        if (sim::detail::running() && sim::detail::on_world_thread()) [[unlikely]] {
            return machine_hostname_into(buf, size);
        }
#endif
        return ::gethostname(buf, size);
    }
}

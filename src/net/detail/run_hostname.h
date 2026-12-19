//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>

namespace sgcl::inline v1::net::detail {
    // The host name, as ::gethostname writes it: into buf, at most size
    // bytes, 0 returned, or -1 with errno. Outside a simulated run (every
    // run of the library without the simulation) it is the system's call
    // itself with the same arguments, so each caller's buffer, its cut at a
    // dot and its fallback give what they gave before. In the simulation's
    // variant, on the run's thread during a run, it is the name of the
    // machine the calling task runs on (sim::machine_options::hostname, the
    // machine's name by default), cut to size - 1 bytes and ended with a
    // NUL, 0 returned: the bytes a simulated network carries do not depend
    // on the machine the run runs on. Net's one form of reading the host
    // name (RULES 5, "Platform headers"; DESIGN 1461); io's is io::hostname.
    // Exported: resolv_conf.h's inline host_name calls it in the tests' units
    SGCL_API int run_hostname(char* buf, size_t size) noexcept;
}

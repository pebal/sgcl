//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/slog/os_log.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/string.h>
#include <sgcl/slog/os_log.h>

namespace sgcl::inline v1::slog {
    namespace detail {
        struct OsLogState {
            string subsystem;
            string category;
#if defined(__APPLE__)
            apple_log::Log log = nullptr;   // made once, kept for the process as the system keeps it
#endif
        };
    }
}

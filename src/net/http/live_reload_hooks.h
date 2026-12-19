//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::net::http::detail {
    // A test's hook: how long, in milliseconds, a change of live_reload woken
    // by a kqueue note alone waits past its window for FSEvents' records
    // (DESIGN 1051): 1000 in a program (LiveReloadNoteWait); a test that
    // asserts the stylesheet's kind of a change gives it its net, so that a
    // daemon behind under load is waited for as before, not taken for one
    // that never delivers
    SGCL_API extern constinit std::atomic<int64_t> live_reload_note_wait_ms;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/async/supervisor.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/supervisor.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        struct SupervisorState {
            explicit SupervisorState(supervisor_options o)
            : options(std::move(o)) {
            }

            supervisor_options options;
            vector<SupervisedChild> children;
            std::atomic<bool> running = {false};
        };
    }
}

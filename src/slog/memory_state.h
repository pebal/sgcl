//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/vector.h>
#include <sgcl/slog/record.h>

#include <mutex>

// The library's own (src/, never installed): the state of the types of
// sgcl/slog/memory.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)

namespace sgcl::inline v1::slog {
    namespace detail {
        struct MemoryState {
            std::mutex lock;
            vector<record> records;
        };
    }
}

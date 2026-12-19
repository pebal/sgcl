//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/fork_lock.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/io/detail/fork_lock.h>

#include <shared_mutex>

namespace sgcl::inline v1::io::detail {
    std::shared_mutex& fork_lock() noexcept {
        static std::shared_mutex* const lock = new std::shared_mutex();
        return *lock;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/types.h>

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::detail {
    constinit thread_local ThreadHead* current_thread_ptr = nullptr;

    constinit thread_local std::atomic<uint32_t> sweeping_barrier_word = {0};
}

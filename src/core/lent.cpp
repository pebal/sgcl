//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/core/detail/lent.h (DESIGN 570: the compiled library; tools/move_bodies.py;
// here, not in src/core/detail, which is the engine's unit)
#include <sgcl/core/detail/lent.h>

#include <cstddef>

namespace sgcl::inline v1::detail {
    size_t& lent_kept_bytes() noexcept {
        static thread_local size_t bytes = 0;
        return bytes;
    }
}

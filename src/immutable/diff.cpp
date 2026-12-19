//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/immutable/diff.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/immutable/diff.h>

#include <cstddef>
#include <vector>

namespace sgcl::inline v1::immutable {
    namespace detail {
        size_t DiffAccess::mapped(const std::vector<Hunk>& hunks, size_t count, size_t x) noexcept {
            if (!count) {
                return x;
            }
            auto& h = hunks[count - 1];
            return size_t(ptrdiff_t(x) + ptrdiff_t(h.side_to) - ptrdiff_t(h.to));
        }
    }
}

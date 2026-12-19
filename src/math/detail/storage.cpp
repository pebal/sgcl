//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/detail/storage.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/maker.h>
#include <sgcl/math/detail/storage.h>

#include <cstddef>

namespace sgcl::inline v1::math::detail {
    auto LimbMaker::make_large(size_t n) noexcept -> Slot {
        for (size_t i = 0; i < LimbLargeClasses; ++i) {
            if (n <= LimbLargeSizes[i]) {
                return LimbLargeTable[i]();
            }
        }
        return Slot(sgcl::detail::Maker<LimbWord[]>::make_tracked_data(n));
    }
}

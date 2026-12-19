//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/hash/fnv.h (DESIGN 570: the compiled library)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/hash/fnv.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::hash::detail {
    Fnv128 Fnv128::from(const array<byte, 16>& value) noexcept {
        Fnv128 f;
        f.high = 0;
        f.low = 0;
        for (size_t i = 0; i < 8; ++i) {
            f.high = f.high << 8 | uint64_t(value[i]);
            f.low = f.low << 8 | uint64_t(value[8 + i]);
        }
        return f;
    }
}

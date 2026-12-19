//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tags of a source already sorted, which flat_map.h and flat_set.h take
// (std's of the same names are C++23): a public header of their own, so that
// each container's header brings them without the other's (DESIGN 1036)
#pragma once

namespace sgcl::inline v1 {
    // The tags of a source already sorted: by the keys and unique
    // (flat_map, flat_set), or by the keys alone (flat_multimap,
    // flat_multiset)
    struct sorted_unique_t {
        explicit sorted_unique_t() = default;
    };
    inline constexpr sorted_unique_t sorted_unique{};

    struct sorted_equivalent_t {
        explicit sorted_equivalent_t() = default;
    };
    inline constexpr sorted_equivalent_t sorted_equivalent{};
}

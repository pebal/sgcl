//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/txt/names/detail/zone_names.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/txt/names/detail/zone_names.h>
#include <src/txt/names/detail/zones.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace sgcl::inline v1::txt::detail::names {
    uint32_t zone_index(std::string_view id) noexcept {
        using namespace cldr;
        size_t lo = 0, n = std::size(ZoneAliasNames);
        while (n > 0) {
            size_t half = n / 2;
            if (ZoneAliasTexts[ZoneAliasNames[lo + half]] < id) {
                lo += half + 1;
                n -= half + 1;
            } else {
                n = half;
            }
        }
        if (lo < std::size(ZoneAliasNames) && ZoneAliasTexts[ZoneAliasNames[lo]] == id) {
            return ZoneAliasZones[lo];
        }
        return UINT32_MAX;
    }

    uint32_t metazone_of(uint32_t zone) noexcept {
        if (zone >= std::size(cldr::ZoneMetazones) || !cldr::ZoneMetazones[zone]) {
            return UINT32_MAX;
        }
        return cldr::ZoneMetazones[zone] - 1u;
    }
}

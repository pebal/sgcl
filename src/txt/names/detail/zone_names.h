//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstdint>
#include <string_view>

// The library's own (src/, never installed; DESIGN 571): the time zones of
// the display names: a zone's canonical index by any of its
// names, the metazone it uses today. Read by the dates of sgcl/time.
namespace sgcl::inline v1::txt::detail::names {
    // The canonical index of a zone by any of its names (the IANA one or
    // CLDR's), or UINT32_MAX
    SGCL_API uint32_t zone_index(std::string_view id) noexcept;

    // The metazone a zone uses today, or UINT32_MAX
    SGCL_API uint32_t metazone_of(uint32_t zone) noexcept;

}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: the tz database 2026f (IANA's tzdata), public domain, see NOTICE
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API


#include <cstdint>

// The tz database 2026f, read from the TZif files of the system's copy of it
// by tools/tz_tables.py: do not edit. Every zone a record of 6-bit digits
// (sgcl/time/tzdata.h reads them): the local time types, the transitions up
// to where the footer's POSIX TZ string takes over, the footer's index.
namespace sgcl::inline v1::time::detail::tzdata {
    inline constexpr const char Version[] = "2026f";

    SGCL_API extern const char* const Abbreviations[178];   // src/time/detail/tzdata_tables.cpp

    SGCL_API extern const char* const Footers[95];   // src/time/detail/tzdata_tables.cpp

    SGCL_API extern const char* const Records[345];   // src/time/detail/tzdata_tables.cpp

    struct Name {
        const char* name;
        uint16_t record;
    };

    // sorted by name, as strcmp orders them
    SGCL_API extern Name const Names[598];   // src/time/detail/tzdata_tables.cpp
}

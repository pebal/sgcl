//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: Unicode CLDR 46.0, Copyright Unicode, Inc.; Unicode-3.0, see NOTICE
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <cstring>
#include <string_view>

// Windows' time zone ids (the key names of the registry's Time Zones, what
// GetDynamicTimeZoneInformation gives as TimeZoneKeyName) to the tz database's
// names, the zone of each id's territory 001: CLDR 46.0's windowsZones.xml, by
// tools/tz_tables.py: do not edit.
namespace sgcl::inline v1::time::detail {
    struct WindowsZone {
        const char* windows;
        const char* iana;
    };

    // sorted by the Windows id, as strcmp orders them
    SGCL_API extern WindowsZone const WindowsZones[139];   // src/time/detail/windows_zones.cpp

    // The database's name of a Windows zone id, or an empty view
    SGCL_API std::string_view iana_of_windows(std::string_view id) noexcept;
}

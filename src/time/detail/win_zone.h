//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <src/time/detail/windows_zones.h>   // IWYU pragma: keep (iana_of_windows, which the Windows branch of src/time/zone.cpp reads through this header)

#include <cstdint>
#include <string>

// The zone Windows is set to, for zone::local(): GetDynamicTimeZoneInformation
// (timezoneapi.h) gives the registry's key name of the zone ("Central European
// Standard Time"), which windows_zones.h maps to the tz database's name, and the
// rule of this year, which becomes a POSIX TZ string where no database is
// there to load the name from. Written to the pattern of io's win_mapping.h
// (DESIGN 306): the SDK's declaration type for type, the structure the SDK's
// incomplete type and the program's own layout cast to it, no windows.h.
// Written 2026-10-06 against the Windows 10 SDK's timezoneapi.h and
// minwinbase.h (SYSTEMTIME); compile-checked only, not run (DESIGN 520: the
// Windows machine comes later).
// The text of the rule is built on every system, so that the tests here
// hold it; the call is Windows' alone.
#if defined(_WIN32)
struct _TIME_DYNAMIC_ZONE_INFORMATION;

namespace sgcl::inline v1::time::detail::win {
    extern "C" {
        __declspec(dllimport) unsigned long __stdcall GetDynamicTimeZoneInformation(::_TIME_DYNAMIC_ZONE_INFORMATION* info);
    }

    inline constexpr unsigned long TimeZoneIdInvalid = 0xFFFFFFFFul;
}
#endif

namespace sgcl::inline v1::time::detail::win {

    // SYSTEMTIME, eight WORDs
    struct SystemTime {
        uint16_t year, month, day_of_week, day, hour, minute, second, milliseconds;
    };

    // DYNAMIC_TIME_ZONE_INFORMATION: the biases in minutes, UTC = local + bias
    struct DynamicZoneInformation {
        long bias;
        wchar_t standard_name[32];
        SystemTime standard_date;
        long standard_bias;
        wchar_t daylight_name[32];
        SystemTime daylight_date;
        long daylight_bias;
        wchar_t key_name[128];
        unsigned char dynamic_daylight_time_disabled;
    };

    // The name of a POSIX TZ string for an offset east of UTC in minutes:
    // "<+01>", "<-0330>", as the tz database names a zone with no letters
    SGCL_API std::string offset_name(long east);

    // A POSIX offset (west of UTC) of minutes
    SGCL_API std::string posix_offset(long west);

    inline std::string posix_date(const SystemTime& d) {
        return "M" + std::to_string(d.month) + "." + std::to_string(d.day) + "." + std::to_string(d.day_of_week)
             + "/" + std::to_string(d.hour) + ":" + std::to_string(d.minute / 10) + std::to_string(d.minute % 10);
    }

    // The POSIX TZ string of a zone's rule: daylight saving time only when
    // the zone has a date of the day-of-month form for it (a year of 0) and
    // has not turned it off
    SGCL_API std::string rule_of(const DynamicZoneInformation& info);

    // The zone's key name in ASCII (the ids are), and its rule
    struct LocalZone {
        std::string key;
        std::string rule;
    };

    SGCL_API std::string key_of(const DynamicZoneInformation& info);

#if defined(_WIN32)
    SGCL_API bool local_zone(LocalZone& out);
#endif
}

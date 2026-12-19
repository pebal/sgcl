//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: ICU 78's Persian calendar (an oracle run), Copyright Unicode, Inc. and others; Unicode-3.0, see NOTICE
//------------------------------------------------------------------------------
#pragma once

#include <cstdint>

// The years of the Persian calendar's 33-year rule whose leap day falls in the year
// after instead, as ICU has them (tools/calendar_oracle.cpp persian: do not edit):
// such a year has 365 days and the next 366.
namespace sgcl::inline v1::time::detail::calendars {
    inline constexpr int16_t PersianLeapMoved[] = {
        1502, 1601, 1634, 1667, 1700, 1733, 1766, 1799, 1832, 1865, 1898, 1931,
        1964, 1997, 2030, 2059, 2063, 2096, 2129, 2158, 2162, 2191, 2195, 2224,
        2228, 2257, 2261, 2290, 2294, 2323, 2327, 2356, 2360, 2389, 2393, 2422,
        2426, 2455, 2459, 2488, 2492, 2521, 2525, 2554, 2558, 2587, 2591, 2620,
        2624, 2653, 2657, 2686, 2690, 2719, 2723, 2748, 2752, 2756, 2781, 2785,
        2789, 2818, 2822, 2847, 2851, 2855, 2880, 2884, 2888, 2913, 2917, 2921,
        2946, 2950, 2954, 2979, 2983, 2987,
    };
}

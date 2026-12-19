//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/txt/locale.h>

#include <cstdint>

// A time relative to now as a locale says it (LDML Part 4, relative time
// fields): "za 3 dni", "3 hours ago", "yesterday", "now". The number is
// written by the locale's decimal format and the phrase chosen by its
// plural form.
namespace sgcl::inline v1::txt {
    enum class time_unit : uint8_t {
        second,
        minute,
        hour,
        day,
        week,
        month,
        quarter,
        year,
    };

    struct relative_options {
        txt::width width = txt::width::wide;
        bool numeric = false;   // false: "yesterday", "tomorrow", "now" where the language has a word for it
    };

    namespace detail::cldr {
        // The phrase of a value: a word for -2..2 where the language has
        // one and words are wanted (ICU's rule, with its 1% margin: -0.995
        // is "yesterday"), else the plural pattern of the future or the
        // past around the number
        SGCL_API string relative(double value, time_unit unit, const locale& l, const relative_options& o);
    }

    // A value of a unit relative to now: format_relative(-1, time_unit::day,
    // txt::locale("pl")) is "wczoraj", numeric "1 dzień temu"; 3 days is
    // "za 3 dni"; a negative value is the past
    inline string format_relative(double value, time_unit unit, const locale& l = {}, const relative_options& o = {}) {
        return detail::cldr::relative(value, unit, l, o);
    }

    // A span of time relative to now in the unit that fits it, rounded to
    // a whole number of it: under a minute seconds, under an hour minutes,
    // under a day hours, under a week days, under 30 days weeks, under 365
    // days months (of 30.44 days), else years (of 365.25). A negative span
    // is the past: -90 minutes is "2 hours ago".
    SGCL_API string format_relative(const duration& d, const locale& l = {}, const relative_options& o = {});
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::txt::relative_options) == 2);
    static_assert(alignof(sgcl::txt::relative_options) == 1);
}
#endif
// ABI layout end

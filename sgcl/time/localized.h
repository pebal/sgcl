//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/txt/locale.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>

// Dates and times as a locale writes them (LDML Part 4): the names of the
// months and the days in the locale's language, its patterns of four
// lengths ("czwartek, 24 września 2026", "24.09.2026, 14:05"), a skeleton
// — the fields wanted, in any order ("yMMMd") — matched to the locale's
// own pattern for them, intervals ("24–26 września 2026"), and CLDR's
// pattern letters ("d MMMM y", "h:mm a"). The calendar is the locale's
// (calendar.h): its -u-ca- keyword or its region's preference, the
// Gregorian unless one of the five beside it is asked for (the Buddhist of
// Thailand and the Persian of Iran by preference), the data CLDR's (the
// library's tables: src/time/detail/cldr_dates.h, detail/cldr_calendars.h).
//
// The time module's own patterns, those of strftime and std::format
// ("%d.%m.%Y"), stay what they are: they are written in English and read
// back; this header writes for a reader and reads nothing.
namespace sgcl::inline v1::time {
    namespace detail {
        struct DateFormatState;   // src/time/localized.h (the library's alone)
    }

    // A locale's way of writing dates and times, resolved once: a pattern
    // of CLDR's letters ("d MMMM y, HH:mm") and the locale's names and
    // digits. A handle of one word: its copies share what it resolved, and
    // a moved-from one stays as it was (a move copies the handle).
    class date_format {
    public:
        SGCL_API explicit date_format(const txt::locale& l, style date = style::medium, style time = style::none);

        date_format(const date_format&) noexcept = default;

        date_format& operator=(const date_format&) noexcept = default;

        // The locale's pattern for the fields of a skeleton, in any order:
        // "yMMMd" is "d MMM y" in Polish and "MMM d, y" in English; "j" is
        // the locale's hour, 12 or 24
        SGCL_API static date_format from_skeleton(const txt::locale& l, string_view skeleton);

        // A pattern of CLDR's letters, as it is: "EEEE, d MMMM y"
        SGCL_API static date_format from_pattern(const txt::locale& l, const string& pattern);

        SGCL_API string format(const datetime& t) const;

        // A date, at its midnight in UTC where the pattern asks for a time
        SGCL_API string format(const date& d) const;

        // The pattern resolved: "d MMM y, HH:mm"
        SGCL_API const string& pattern() const noexcept;

        // The same format: the same state (a copy shares it; two made
        // alike are two)
        SGCL_INLINE_HOT friend bool operator==(const date_format& a, const date_format& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT date_format(sgcl::detail::FromWord, const tracked_ptr<detail::DateFormatState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::DateFormatState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::DateFormatState>& _handle_word() const noexcept {
            return _s;
        }

        // the calendar and the pattern, resolved in the constructor and
        // shared by the copies (a handle of one word)
        tracked_ptr<detail::DateFormatState> _s;
    };

    // Two times as an interval in the locale's patterns for a skeleton:
    // "24–26 wrz 2026" for yMMMd, "14:05–16:30" for Hm; the second time is
    // seen in the first's zone. Times the skeleton cannot tell apart are
    // written once; a difference in a field the skeleton lacks (a change of
    // the year under MMMd) writes both in full with that field.

    // The name of a month in a locale: "września" (the form inside a
    // date) or "wrzesień" (stand-alone) in Polish; beside to_string(m),
    // the English name
    SGCL_API string to_string(month m, const txt::locale& l, txt::width w = txt::width::wide,
                            txt::name_context context = txt::name_context::format);

    // The name of a day of the week in a locale: "czwartek", "czw.", "C"
    SGCL_API string to_string(weekday d, const txt::locale& l, txt::width w = txt::width::wide,
                            txt::name_context context = txt::name_context::format);
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::time::date_format) == 8);
    static_assert(alignof(sgcl::time::date_format) == 8);
}
#endif
// ABI layout end

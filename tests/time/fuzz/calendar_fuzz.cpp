//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The calendars of sgcl/time/calendar.h over any day and any date of theirs:
// the first byte picks the calendar, the next four a day of a date's range,
// the rest a calendar's date. What must hold:
//   - a day there and back is the day, and the day after is the next date of
//     the calendar (the day one more, or the first of the next month, or in
//     the Japanese the day one more in year 1 of the next era);
//   - from_calendar of any date is a date whose calendar date is that date,
//     or an error;
//   - a locale's format in the calendar writes without a crash.
// Built with libFuzzer (tests/fuzz/run.sh tests/time/fuzz/calendar_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/time/time.h>
#include <sgcl/txt/txt.h>

#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const char* const Tags[] = {"th-TH", "en-u-ca-japanese", "fa-IR", "en-u-ca-islamic", "ar-u-ca-islamic-civil",
                                "ar-SA-u-ca-islamic-umalqura", "he-u-ca-hebrew", "pl"};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 17) {
        return 0;
    }
    auto cal = time::calendar(data[0] % 8);
    int32_t raw;
    std::memcpy(&raw, data + 1, 4);
    int64_t days = int64_t(raw) % 23936166;   // inside a date's range
    days = days < -12687428 ? -12687428 : days > 11248736 ? 11248736 : days;
    time::date d = time::date(1970, 1, 1).add_days(int(days));
    time::calendar_date x = time::to_calendar(d, cal);
    auto back = time::from_calendar(x);
    check(back.has_value());
    check(*back == d);
    time::calendar_date next = time::to_calendar(d.add_days(1), cal);
    bool same_month = next.year == x.year && next.month == x.month && next.day == x.day + 1;
    bool next_month = next.day == 1;
    bool next_era = cal == time::calendar::japanese && next.era == x.era + 1 && next.year == 1 && next.month == x.month
                    && next.day == x.day + 1;   // an era starts on any day, its first year 1
    check(same_month || next_month || next_era);
    int32_t fields[3];
    std::memcpy(fields, data + 5, 12);
    time::calendar_date any{cal, int(uint8_t(data[5]) % 240), fields[0] % 40000, fields[1] % 20, fields[2] % 40};
    auto there = time::from_calendar(any);
    if (there) {
        time::calendar_date again = time::to_calendar(*there, cal);
        check(again.year == any.year && again.month == any.month && again.day == any.day);
    }
    string text = d.format(txt::locale(string(Tags[data[0] % 8])), time::style::full);
    check(!text.empty());
    return 0;
}

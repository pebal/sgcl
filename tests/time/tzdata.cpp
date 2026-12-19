//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tz database built in (sgcl/time/tzdata.h) against Go's reading of the
// system's (tools/time_oracle.go zones: every change from 1800 to 2100 and
// instants to 2400) and against the system's files read by zone::load; the
// map of Windows' zone ids and the TZ string made of a Windows zone's rule.
// tzdata_only/ holds the same database on a system with none of its own.
#include <src/time/detail/win_zone.h>
#include <sgcl/time/time.h>
#include <sgcl/time/tzdata.h>
#include <tests/time/zone_cases.h>
#include <tests/types.h>

#include <cstring>
#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {
    using time::zone;
    using access = time::detail::ZoneAccess;
    namespace tzdata = time::detail::tzdata;

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    std::string system_version() {
        std::ifstream f("/usr/share/zoneinfo/+VERSION");
        std::string v;
        std::getline(f, v);
        return v;
    }

    struct State {
        int32_t offset;
        bool dst;
        std::string abbreviation;

        bool operator==(const State&) const = default;
    };

    std::ostream& operator<<(std::ostream& os, const State& s) {
        return os << "{" << s.offset << ", " << s.dst << ", " << s.abbreviation << "}";
    }

    State state(const zone& z, int64_t t) {
        auto s = access::state_at(access::data(z), t);
        return {s.offset, s.dst, text(access::abbreviation(access::data(z), s))};
    }

    State expected_state(const oracle::ZoneState& s) {
        return {s.offset, s.dst, oracle::ZoneAbbreviations[s.abbreviation]};
    }

    // The built-in zone of a name, made as the registry would make it
    zone built_in(const std::string& name) {
        auto d = tzdata::load(string(name));
        EXPECT_TRUE(d) << name;
        return access::make(**d);
    }
}

TEST(Tzdata_Tests, TheReleaseIsTheSystems) {
    EXPECT_EQ(std::string(time::tzdata_version), system_version());
    EXPECT_EQ(std::string(time::tzdata_version), oracle::ZoneVersion);
}

// Every zone of the database, built in, answers what Go answers of the
// system's file: the state at each change and either side of it, the
// changes found by next and previous, and the samples to 2400
TEST(Tzdata_Tests, EveryZoneAsGoReadsTheSystemsFile) {
    if (std::string(time::tzdata_version) != oracle::ZoneVersion) {
        GTEST_SKIP() << "the cases were made from " << oracle::ZoneVersion;
    }
    size_t changes = 0, zones = 0;
    for (const auto& c : oracle::Zones) {
        zone z = built_in(c.name);
        EXPECT_EQ(text(z.name()), c.name);
        State prev = expected_state(c.from);
        int64_t from = -5364662400;   // 1800-01-01
        ASSERT_EQ(state(z, from), prev) << c.name;
        int64_t last = from;
        for (uint32_t i = 0; i < c.changes; ++i) {
            const auto& change = oracle::ZoneChanges[c.first_change + i];
            State to = expected_state(change.to);
            ASSERT_EQ(state(z, change.at - 1), prev) << c.name << " before " << change.at;
            ASSERT_EQ(state(z, change.at), to) << c.name << " at " << change.at;
            ASSERT_EQ(access::next_change(access::data(z), last), optional<int64_t>(change.at)) << c.name;
            ASSERT_EQ(access::previous_change(access::data(z), change.at + 1), optional<int64_t>(change.at)) << c.name;
            prev = to;
            last = change.at;
        }
        for (uint32_t i = 0; i < c.samples; ++i) {
            const auto& s = oracle::ZoneSamples[c.first_sample + i];
            ASSERT_EQ(state(z, s.at), expected_state(s.to)) << c.name << " at " << s.at;
        }
        EXPECT_EQ(state(z, -11676096000), expected_state(c.before_all)) << c.name;   // 1600-01-01
        changes += c.changes;
        ++zones;
    }
    EXPECT_GT(zones, 590u);
    EXPECT_GT(changes, 50000u);
}

// The same zones against the system's files read by zone::load: their
// tables entry by entry (the built-in record is the slim form of the file,
// and build_zone expands both alike) and the state every eleven days from
// 1700 to 2400
TEST(Tzdata_Tests, EveryZoneAsTheSystemsFile) {
    std::vector<std::string> names = tzdata::names();
    ASSERT_EQ(names.size(), sizeof(tzdata::Names) / sizeof(tzdata::Names[0]));
    size_t compared = 0;
    for (const auto& n : names) {
        auto sys = zone::load(string(n));
        ASSERT_TRUE(sys) << n;
        zone z = built_in(n);
        const auto& a = access::data(*sys);
        const auto& b = access::data(z);
        // The tables may differ only where the system's file ends: both go
        // on with the same rule
        for (int64_t t = -8520336000; t < 13569465600; t += 11 * 86400 + 3607) {
            ASSERT_EQ(state(*sys, t), state(z, t)) << n << " at " << t;
            ++compared;
        }
        for (size_t i = 0; i < a.at.size(); ++i) {
            ASSERT_EQ(state(*sys, a.at[i]), state(z, a.at[i])) << n << " at " << a.at[i];
            ASSERT_EQ(state(*sys, a.at[i] - 1), state(z, a.at[i] - 1)) << n << " before " << a.at[i];
        }
        if (n == "UTC") {
            continue;   // load's UTC is zone::utc(), with no data of its own
        }
        EXPECT_EQ(a.has_rule, b.has_rule) << n;
        EXPECT_EQ(a.at, b.at) << n;
    }
    EXPECT_GT(compared, 10000000u);
}

// Every name the system has, the built-in database has, and no other
TEST(Tzdata_Tests, TheNamesAreTheSystems) {
    std::vector<std::string> built;
    for (const auto& n : tzdata::names()) {
        built.push_back(n);
    }
    std::vector<std::string> sys;
    for (const auto& n : zone::available()) {
        sys.push_back(text(n));
    }
    EXPECT_EQ(built, sys);
    EXPECT_TRUE(std::is_sorted(built.begin(), built.end()));
    for (size_t i = 1; i < sizeof(tzdata::Names) / sizeof(tzdata::Names[0]); ++i) {
        ASSERT_LT(std::strcmp(tzdata::Names[i - 1].name, tzdata::Names[i].name), 0) << i;   // the binary search's order
    }
}

// A link is its target's zone under its own name
TEST(Tzdata_Tests, LinksShareTheirTargetsRecord) {
    auto record = [](const char* n) {
        const auto* found = tzdata::find(n);
        EXPECT_NE(found, nullptr) << n;
        return found ? found->record : uint16_t(65535);
    };
    EXPECT_EQ(record("Poland"), record("Europe/Warsaw"));
    EXPECT_EQ(record("US/Eastern"), record("America/New_York"));
    EXPECT_EQ(record("Etc/UTC"), record("Etc/UCT"));
    EXPECT_NE(record("Europe/Warsaw"), record("Europe/Berlin"));   // the same since 1980, not before
    zone poland = built_in("Poland");
    EXPECT_EQ(text(poland.name()), "Poland");
}

// What is not a name of the database is the error zone::load gives
TEST(Tzdata_Tests, UnknownNames) {
    for (const char* n : {"", "Europe", "Europe/Atlantis", "europe/warsaw", "Europe/Warsaw/", "Europe/Warsaw ", "posixrules",
                          "+VERSION", "zone.tab", "tzdata.zi", "../Europe/Warsaw"}) {
        auto z = tzdata::load(string(n));
        ASSERT_FALSE(z) << n;
        EXPECT_EQ(text(z.error().message()), "unknown time zone \"" + std::string(n) + "\"");
    }
    EXPECT_EQ(tzdata::find(std::string_view("Europe/Warsaw\0x", 15)), nullptr);   // a NUL is a character of the name
    EXPECT_EQ(tzdata::find(std::string_view("Europe/Warsaw", 12)), nullptr);
    EXPECT_EQ(tzdata::find("A"), nullptr);           // before the first
    EXPECT_EQ(tzdata::find("zzzz"), nullptr);        // after the last
    EXPECT_NE(tzdata::find(tzdata::Names[0].name), nullptr);
    EXPECT_NE(tzdata::find(tzdata::Names[sizeof(tzdata::Names) / sizeof(tzdata::Names[0]) - 1].name), nullptr);
}

// The built-in database is registered by the header's inclusion, once
TEST(Tzdata_Tests, Registered) {
    const auto* zones = time::detail::embedded_zones().load();
    ASSERT_NE(zones, nullptr);
    EXPECT_EQ(zones, &tzdata::table);
    // the system's database still comes first: a zone read from its file
    // and the registry's are one
    EXPECT_EQ(value_of(zone::load("Europe/Warsaw")), zone("Europe/Warsaw"));
}

// The records decode to zones with what a zone needs: a type 0, types
// within one byte, ascending times; and every footer is a POSIX TZ string
TEST(Tzdata_Tests, RecordsAreWellFormed) {
    for (const char* f : tzdata::Footers) {
        if (*f) {
            EXPECT_TRUE(time::detail::read_posix(std::string_view(f))) << f;
        }
    }
    for (const auto& n : tzdata::Names) {
        auto d = tzdata::load(string(n.name));
        ASSERT_TRUE(d) << n.name;
        ASSERT_FALSE((*d)->types.empty());
        EXPECT_TRUE(std::is_sorted((*d)->at.begin(), (*d)->at.end())) << n.name;
    }
}

// Windows' zone ids, CLDR's windowsZones: the zone of territory 001
TEST(Tzdata_Tests, WindowsZoneIds) {
    using time::detail::iana_of_windows;
    EXPECT_EQ(iana_of_windows("Central European Standard Time"), "Europe/Warsaw");
    EXPECT_EQ(iana_of_windows("W. Europe Standard Time"), "Europe/Berlin");
    EXPECT_EQ(iana_of_windows("Pacific Standard Time"), "America/Los_Angeles");
    EXPECT_EQ(iana_of_windows("Eastern Standard Time"), "America/New_York");
    EXPECT_EQ(iana_of_windows("UTC"), "Etc/UTC");
    EXPECT_EQ(iana_of_windows("Tokyo Standard Time"), "Asia/Tokyo");
    EXPECT_EQ(iana_of_windows("India Standard Time"), "Asia/Calcutta");
    EXPECT_EQ(iana_of_windows("Dateline Standard Time"), "Etc/GMT+12");
    EXPECT_EQ(iana_of_windows(""), "");
    EXPECT_EQ(iana_of_windows("central european standard time"), "");   // the ids are matched as they are
    EXPECT_EQ(iana_of_windows("Central European Standard Time "), "");
    EXPECT_EQ(iana_of_windows("Zzz"), "");
    EXPECT_EQ(iana_of_windows("AUS Central Standard Time"), "Australia/Darwin");   // the first
    size_t n = sizeof(time::detail::WindowsZones) / sizeof(time::detail::WindowsZones[0]);
    EXPECT_GT(n, 130u);
    for (size_t i = 0; i < n; ++i) {
        const auto& w = time::detail::WindowsZones[i];
        if (i) {
            ASSERT_LT(std::strcmp(time::detail::WindowsZones[i - 1].windows, w.windows), 0);
        }
        EXPECT_EQ(iana_of_windows(w.windows), w.iana);
        EXPECT_TRUE(zone::load(string(w.iana))) << w.windows << " -> " << w.iana;   // every one a zone of the database
    }
}

// The TZ string of a Windows zone's rule, for the zone of a Windows with no
// database built in, read back by from_posix
TEST(Tzdata_Tests, WindowsRuleAsPosix) {
    using time::detail::win::DynamicZoneInformation;
    using time::detail::win::rule_of;
    using time::detail::win::key_of;
    // Central European Standard Time: bias -60, DST -60 more from the last
    // Sunday of March at 2:00 to the last of October at 3:00
    DynamicZoneInformation cet{};
    cet.bias = -60;
    cet.standard_date = {0, 10, 0, 5, 3, 0, 0, 0};
    cet.daylight_date = {0, 3, 0, 5, 2, 0, 0, 0};
    cet.daylight_bias = -60;
    const wchar_t* key = L"Central European Standard Time";
    std::copy(key, key + std::wcslen(key), cet.key_name);
    EXPECT_EQ(key_of(cet), "Central European Standard Time");
    EXPECT_EQ(rule_of(cet), "<+01>-1<+02>-2,M3.5.0/2:00,M10.5.0/3:00");
    zone z = value_of(zone::from_posix(string(rule_of(cet))));
    zone warsaw("Europe/Warsaw");
    for (int64_t t = 1767225600; t < 1767225600 + 3 * 31536000; t += 3600) {   // 2026 to 2028, by the hour
        ASSERT_EQ(state(z, t).offset, state(warsaw, t).offset) << t;
        ASSERT_EQ(state(z, t).dst, state(warsaw, t).dst) << t;
    }
    // India: no daylight saving time, half an hour
    DynamicZoneInformation india{};
    india.bias = -330;
    EXPECT_EQ(rule_of(india), "<+0530>-5:30");
    EXPECT_EQ(state(value_of(zone::from_posix(string(rule_of(india)))), 0).offset, 19800);
    // Pacific: west of UTC, the second Sunday of March and the first of November
    DynamicZoneInformation pacific{};
    pacific.bias = 480;
    pacific.standard_date = {0, 11, 0, 1, 2, 0, 0, 0};
    pacific.daylight_date = {0, 3, 0, 2, 2, 0, 0, 0};
    pacific.daylight_bias = -60;
    EXPECT_EQ(rule_of(pacific), "<-08>8<-07>7,M3.2.0/2:00,M11.1.0/2:00");
    zone la("America/Los_Angeles");
    zone p = value_of(zone::from_posix(string(rule_of(pacific))));
    for (int64_t t = 1767225600; t < 1767225600 + 31536000; t += 1800) {
        ASSERT_EQ(state(p, t).offset, state(la, t).offset) << t;
    }
    // daylight saving time turned off, or a date of the absolute form: the
    // standard time alone
    DynamicZoneInformation off = cet;
    off.dynamic_daylight_time_disabled = 1;
    EXPECT_EQ(rule_of(off), "<+01>-1");
    DynamicZoneInformation absolute = cet;
    absolute.daylight_date.year = 2026;
    EXPECT_EQ(rule_of(absolute), "<+01>-1");
    DynamicZoneInformation same = cet;
    same.daylight_bias = 0;
    EXPECT_EQ(rule_of(same), "<+01>-1");
    // a key past ASCII, and one that fills the field with no NUL
    DynamicZoneInformation odd{};
    odd.key_name[0] = L'A';
    odd.key_name[1] = wchar_t(0x00E9);
    EXPECT_EQ(key_of(odd), "A?");
    std::fill(std::begin(odd.key_name), std::end(odd.key_name), L'x');
    EXPECT_EQ(key_of(odd), std::string(128, 'x'));
}

// The days of the first of every month of years -32767 to 32767 as
// <chrono> counts them (the arithmetic of days_from_civil, which the rules'
// changes and the dates are made of)
TEST(Tzdata_Tests, DaysFromCivilAsChrono) {
    for (int y = -32767; y <= 32767; ++y) {
        for (unsigned m = 1; m <= 12; ++m) {
            auto want = std::chrono::sys_days(std::chrono::year(y) / std::chrono::month(m) / 1).time_since_epoch().count();
            ASSERT_EQ(time::detail::days_from_civil(y, m), want) << y << "-" << m;
        }
    }
    EXPECT_EQ(time::detail::days_from_civil(1970, 1), 0);
    EXPECT_EQ(time::detail::days_from_civil(-400000, 3), time::detail::days_from_civil(0, 3) - 1000 * 146097);
    // the year of an instant, either side of where the date's arithmetic stops
    for (int64_t days : {int64_t(-9999999), int64_t(-10000000), int64_t(9999999), int64_t(10000000), int64_t(0), int64_t(-1)}) {
        int64_t cycles = time::detail::floor_div(days, 146097);
        std::chrono::year_month_day ymd(std::chrono::sys_days(std::chrono::days(days - cycles * 146097)));
        EXPECT_EQ(time::detail::year_of(days * 86400, 0), int64_t(int(ymd.year())) + cycles * 400) << days;
    }
}

// A rule's changes appended to a zone are the times rule_dst gives, for
// every footer of the database and rules whose changes cross New Year or
// last all year (the general path)
TEST(Tzdata_Tests, AppendedChangesAreTheRules) {
    std::vector<std::string> rules;
    for (const char* f : tzdata::Footers) {
        if (*f) {
            rules.push_back(f);
        }
    }
    for (const char* r : {"EST5EDT,0/0,J365/25", "<-03>3<-02>,M3.5.0/-2,M10.5.0/-1", "XXX-10YYY,M1.1.0/-167,M12.5.6/167",
                          "AAA3BBB,J1/0,J365/23", "AAA-14BBB-15,M3.2.0,M3.2.0/3", "<+13>-13<+14>,M9.5.0/3,M4.1.0/4"}) {
        rules.push_back(r);
    }
    for (const auto& r : rules) {
        auto z = zone::from_posix(string(r));
        ASSERT_TRUE(z) << r;
        const auto& d = access::data(*z);
        for (size_t i = 0; i < d.at.size(); ++i) {
            ASSERT_EQ(d.type_of[i], d.rule_type(d.at[i])) << r << " at " << d.at[i];
            if (i) {
                ASSERT_LT(d.at[i - 1], d.at[i]) << r;
            }
        }
    }
}

// A file whose transitions go on past 2100 (one from anywhere) has nothing
// appended, and is a zone
TEST(Tzdata_Tests, TransitionsPast2100) {
    auto u32 = [](std::string& b, uint32_t v) {
        for (int k = 3; k >= 0; --k) {
            b += char(v >> (8 * k));
        }
    };
    std::string b;
    auto header = [&](uint32_t times) {
        b += "TZif2";
        b += std::string(15, '\0');
        u32(b, 0);
        u32(b, 0);
        u32(b, 0);
        u32(b, times);
        u32(b, 2);
        u32(b, 8);
    };
    header(0);
    b += std::string("\0\0\0\0\0\0", 6) + std::string("\0\0\0\0\0\0", 6) + std::string("AAA\0BBB\0", 8);
    header(1);
    int64_t t = 7258118400;   // 2200-01-01
    u32(b, uint32_t(uint64_t(t) >> 32));
    u32(b, uint32_t(t));
    b += char(1);
    b += std::string("\0\0\x0e\x10\0\0", 6) + std::string("\0\0\x1c\x20\x01\x04", 6) + std::string("AAA\0BBB\0", 8);
    b += "\nAAA-1BBB,M3.5.0,M10.5.0/3\n";
    auto z = zone::from_tzif(span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size()), "Far");
    ASSERT_TRUE(z) << text(z.error().message());
    EXPECT_EQ(state(*z, t + 86400 * 180).offset, 7200);   // summer of 2200, the rule's
    EXPECT_EQ(state(*z, t + 86400 * 10).offset, 3600);
}

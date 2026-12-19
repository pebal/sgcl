//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of time (DESIGN 962, 965): a function that only reads a text
// takes a string_view, so every text a caller holds passes as it is — a
// literal, a char array, a pointer, a std::string, a std::string_view, a
// string, a piece of a string, a class of the program's with a view — and a
// text built per call (a class with as_string() alone, a document node)
// passes through its as_string(), spelled at the call. A literal constructor
// refuses a null pointer and a literal 0, which a string_view takes in C++20.
// The functions that keep the text (zone::load and the zone's constructor,
// from_tzif, from_posix, cron, date_format::from_pattern, error) keep
// const string&, which takes the same texts and refuses nullptr.
#include <sgcl/core/mixin/text.h>
#include <sgcl/time/time.h>
#include <sgcl/txt/locale.h>
#include <tests/common/text_kinds.h>
#include <tests/types.h>

#include <string>
#include <string_view>

namespace {
    using time::date;
    using time::datetime;
    using time::interval;
    using time::period;
    using time::zone;

    // A text of the program's with a view of its characters: a member of
    // family::text whose provider gives the conversion to a view
    struct Viewed : mixin::text<Viewed> {
        using families = sgcl::families<family::text>;
        char chars[16] = "2026-09-24";
        string_view as_string_view() const noexcept { return chars; }
    };

    // A text built per call, as a document node's: no view to give
    struct Built : mixin::text<Built> {
        using families = sgcl::families<family::text>;
        string as_string() const { return string("2026-09-24"); }
    };

    template<class A>
    concept DateParses = requires(const A& a) { date::parse(a); };

    template<class A>
    concept DateConstructs = requires(const A& a) { date(a); };

    template<class A>
    concept DateWithPattern = requires(const A& a) { date::parse(a, a); date(a, a); };

    template<class A>
    concept DatetimeParses = requires(const A& a) { datetime::parse(a, time::rfc3339); datetime(a, time::rfc3339); };

    template<class A>
    concept DatetimeWithPattern = requires(const A& a) { datetime::parse(a, a); datetime(a, a, zone::utc()); };

    template<class A>
    concept Formats = requires(const date& d, const datetime& t, const A& a, const txt::locale& l) {
        d.format(a); t.format(a); d.format(l, a); t.format(l, a); t.format_interval(t, l, a); time::date_format::from_skeleton(l, a);
    };

    template<class A>
    concept PeriodParses = requires(const A& a) { period::parse(a); period(a); interval::parse(a); interval(a); };

    template<class A>
    concept Keeps = requires(const A& a, span<const byte> b) { zone::load(a); zone(a); zone::from_tzif(b, a); zone::from_posix(a); time::cron::parse(a); };

    // Every text a caller holds, in one requirement
    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // The texts a kept form (const string&) takes: every text above but a
    // view, whose copy the call spells, string(v) (DESIGN 985)
    template<template<class> class C>
    constexpr bool every_kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                                  && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct DP { static constexpr bool value = DateParses<A>; };
    template<class A> struct DC { static constexpr bool value = DateConstructs<A>; };
    template<class A> struct DW { static constexpr bool value = DateWithPattern<A>; };
    template<class A> struct TP { static constexpr bool value = DatetimeParses<A>; };
    template<class A> struct TW { static constexpr bool value = DatetimeWithPattern<A>; };
    template<class A> struct FM { static constexpr bool value = Formats<A>; };
    template<class A> struct PP { static constexpr bool value = PeriodParses<A>; };
    template<class A> struct KP { static constexpr bool value = Keeps<A>; };

    template<class T>
    concept FromZero = requires { T(0); };

    template<class T>
    concept FromNull = requires { T(nullptr); };

    // the forms of two or three arguments, the text first
    template<class T>
    concept FromNullWithPattern = requires { T(nullptr, "%Y"); };

    template<class T>
    concept FromZeroWithPattern = requires { T(0, "%Y"); };

    template<class T>
    concept FromNullWithLayout = requires { T(nullptr, time::rfc3339); };

    template<class T>
    concept FromZeroWithLayout = requires { T(0, time::rfc3339); };

    template<class T>
    concept FromZeroWithPatternAndZone = requires { T(0, "%Y", zone::utc()); };

    template<class T>
    concept LoadsNull = requires { T::load(nullptr); };

    // the pattern, the second text of a literal constructor (review D2 of
    // DESIGN 965: a string_view pattern took a null pointer and a literal 0)
    template<class T>
    concept NullAsPattern = requires { T("01.02.2026", nullptr); };

    template<class T>
    concept ZeroAsPattern = requires { T("01.02.2026", 0); };

    template<class T>
    concept NullAsPatternWithZone = requires { T("01.02.2026", nullptr, zone::utc()); };

    template<class T>
    concept ZeroAsPatternWithZone = requires { T("01.02.2026", 0, zone::utc()); };

    template<class T>
    concept NullAsBoth = requires { T(nullptr, nullptr); };
}

// Each form takes every text a caller holds; a text built per call does not
// pass by itself (it has no view) and passes through its as_string()
TEST(TimeTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<DP> && every_text<DC> && every_text<DW> && every_text<TP> && every_text<TW>);
    static_assert(every_text<FM> && every_text<PP>);
    static_assert(!DateParses<Built> && !DateConstructs<Built> && !DatetimeParses<Built> && !Formats<Built> && !PeriodParses<Built>);
    static_assert(DateParses<string> && requires(const Built& b) { date::parse(b.as_string()); });
    // not a text: a number, a pointer to something else
    static_assert(!DateParses<int> && !DateParses<int*> && !PeriodParses<double>);
    EXPECT_EQ(value_of(date::parse(Built().as_string())), date(2026, 9, 24));
    EXPECT_EQ(value_of(date::parse(Viewed())), date(2026, 9, 24));
}

// The functions that keep the text take const string&: every text as before
// (a string made once at the call where the argument is none) but a view,
// spelled string(v) (DESIGN 985), no null pointer
TEST(TimeTextForms_Tests, KeptFormsStayStrings) {
    static_assert(every_kept_text<KP>);
    static_assert(!Keeps<std::string_view>);
    static_assert(requires(std::string_view v, span<const byte> b) {
        zone::load(string(v)); zone(string(v)); zone::from_tzif(b, string(v)); zone::from_posix(string(v)); time::cron::parse(string(v));
    });
    static_assert(Keeps<Built>);   // a string of its as_string(), implicitly, as before
    static_assert(!FromNull<zone> && !LoadsNull<zone>);
    static_assert(!FromZero<zone>);
}

// Every kind of text gives the answer the string gives
TEST(TimeTextForms_Tests, EveryKindReadsAlike) {
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24", [](const auto& t) { return value_of(date::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24", [](const auto& t) { return date(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("24.09.2026", [](const auto& t) { return value_of(date::parse(t, "%d.%m.%Y")); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("%d.%m.%Y", [](const auto& p) { return value_of(date::parse("24.09.2026", p)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24T12:41:15+02:00", [](const auto& t) {
        return value_of(datetime::parse(t, time::rfc3339)).unix_nano();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24T12:41:15+02:00", [](const auto& t) {
        return datetime(t, time::rfc3339).unix_nano();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("%d.%m.%Y %H:%M", [](const auto& p) {
        return value_of(datetime::parse("24.09.2026 12:41", p)).unix_nano();
    }));
    const date d(2026, 9, 24);
    const datetime t = d.at(12, 41, 15, zone::utc());
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("%d.%m.%Y", [&](const auto& p) { return d.format(p); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("%H:%M:%S", [&](const auto& p) { return string(t.format(p)); }));
    const txt::locale en("en");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("yMMMd", [&](const auto& s) { return d.format(en, s); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("yMMMd", [&](const auto& s) { return t.format(en, s); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("yMMMd", [&](const auto& s) { return t.format_interval(t + 48 * hour, en, s); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("yMMMd", [&](const auto& s) { return time::date_format::from_skeleton(en, s).pattern(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("P1Y2M10DT2H30M", [](const auto& t) { return value_of(period::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("P1Y2M10DT2H30M", [](const auto& t) { return period(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24T00:00:00Z/P1D", [](const auto& t) { return value_of(interval::parse(t)).end().unix_seconds(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("2026-09-24T00:00:00Z/P1D", [](const auto& t) { return interval(t).end().unix_seconds(); }));
}

// A literal constructor refuses a null pointer and a literal 0 (both would
// reach a string_view in C++20 and be read as a C string), in every one of
// its forms; a literal and a string construct
TEST(TimeTextForms_Tests, LiteralConstructorsRefuseNullAndZero) {
    static_assert(!FromZero<date> && !FromNull<date> && !FromZero<period> && !FromNull<period>);
    static_assert(!FromZero<interval> && !FromNull<interval>);
    static_assert(!FromNullWithPattern<date> && !FromZeroWithPattern<date>);
    static_assert(!FromNullWithLayout<datetime> && !FromZeroWithLayout<datetime>);
    static_assert(!FromNullWithPattern<datetime> && !FromZeroWithPatternAndZone<datetime>);
    // nor in the pattern's place, the date's text given: each a call of the
    // deleted form (date(nullptr, nullptr) is refused as two deleted forms
    // fit it equally)
    static_assert(!NullAsPattern<date> && !ZeroAsPattern<date> && !NullAsBoth<date>);
    static_assert(!NullAsPatternWithZone<datetime> && !ZeroAsPatternWithZone<datetime> && !NullAsBoth<datetime>);
    static_assert(requires(const string& s, std::string_view v) { date("01.02.2026", "%d.%m.%Y"); date(s, s); date(v, v); });
    static_assert(requires(const string& s) { datetime("01.02.2026", "%d.%m.%Y", zone::utc()); datetime(s, s, zone::utc()); datetime(s, s); });
    EXPECT_EQ(date("01.02.2026", "%d.%m.%Y"), date(2026, 2, 1));
    EXPECT_EQ(datetime("01.02.2026", "%d.%m.%Y", zone::utc()).unix_seconds(), date(2026, 2, 1).at(0, 0, 0, zone::utc()).unix_seconds());
    static_assert(requires { date("2026-09-24"); date(string("2026-09-24")); date("24.09.2026", "%d.%m.%Y"); });
    static_assert(requires { datetime("2026-09-24T00:00:00Z", time::rfc3339); datetime(string("2026"), string("%Y")); });
    static_assert(requires { period("P1D"); period(string("P1D")); interval("2026-09-24T00:00:00Z/P1D"); interval(string("x")); });
    // the forms that are no literal stay: a period of numbers, a date of numbers
    EXPECT_EQ(date(2026, 9, 24), date("2026-09-24"));
    EXPECT_EQ(period(0, 0, 1), period("P1D"));
    // explicit, as before: no text becomes a value silently
    static_assert(!std::is_convertible_v<string_view, date> && !std::is_convertible_v<const char*, period>);
    static_assert(!std::is_convertible_v<string_view, interval>);
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The locale formatting of CLDR's data, one value at a time, a formatter made
// once (the way ICU's unum/udat/uplrules objects are opened once):
//   cldr <number|compact|currency|plural|list|relative|date|skeleton> [locale=pl]
//   number:   number_format::format of a double, the locale's decimal format
//   compact:  the short compact form of an integer ("1,2 mln")
//   currency: an amount of PLN in the locale's currency pattern
//   plural:   plural_of of an integer
//   list:     format_list of three items
//   relative: format_relative of a number of days
//   date:     datetime::format in the locale's full date and short time
//   skeleton: date_format::from_skeleton("yMMMd") and its format
//   names:    the display name of a locale with a region, in the locale (pl.h included)
//   zone:     datetime::format in the full time style, the zone's long name
//   unit:     format_unit of a number of kilometers, the short width
//   bytes:    format_bytes of a size
//   duration: format_duration of a span of hours, minutes and seconds
//   parse:    parse_number of a number the locale's format wrote
//   amount:   parse_currency of an amount the locale's format wrote
//   spell:    spell_out of an integer (spell/<locale>.h included)
//   buddhist: date::format in the full style of th-TH, the Buddhist calendar
// Prints nanoseconds per value. The references are ICU 78 (a C program over
// the same values) and Go's golang.org/x/text for number and plural, which
// the comparison runs in a scratch module: neither is in the tree.
#include <benchmarks/common.h>
#include <sgcl/time.h>
#include <sgcl/txt.h>
#include <sgcl/txt/names/pl.h>
#include <sgcl/txt/spell/all.h>

#include <cstdio>
#include <cstring>

namespace {
    using namespace sgcl;

    template<class F>
    double per_op(size_t n, F&& f) {
        size_t sink = 0;
        for (size_t i = 0; i < n / 10; ++i) {   // warm the caches and the allocator
            sink += f(i);
        }
        auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            sink += f(i);
        }
        double s = bench::seconds_since(t0);
        if (sink == 42) {
            std::printf(" ");
        }
        return s * 1e9 / double(n);
    }

    double run(const char* variant, const txt::locale& l) {
        constexpr size_t N = 400000;
        if (!std::strcmp(variant, "number")) {
            txt::number_format f(l);
            return per_op(N, [&](size_t i) { return f.format(1234567.891 + double(i)).size(); });
        }
        if (!std::strcmp(variant, "compact")) {
            txt::number_format f(l, {.style = txt::number_style::compact});
            return per_op(N, [&](size_t i) { return f.format(int64_t(1234567 + i * 7919)).size(); });
        }
        if (!std::strcmp(variant, "currency")) {
            txt::number_format f(l, {.style = txt::number_style::currency, .currency = txt::currency(string("PLN"))});
            return per_op(N, [&](size_t i) { return f.format(12.5 + double(i)).size(); });
        }
        if (!std::strcmp(variant, "plural")) {
            return per_op(N * 10, [&](size_t i) { return size_t(txt::plural_of(int64_t(i), l)); });
        }
        if (!std::strcmp(variant, "list")) {
            string a("Ala"), b("Ola"), c("Ela");
            string items[] = {a, b, c};
            return per_op(N, [&](size_t) { return txt::format_list(items, l).size(); });
        }
        if (!std::strcmp(variant, "relative")) {
            return per_op(N, [&](size_t i) { return txt::format_relative(double(i % 50) - 25, txt::time_unit::day, l).size(); });
        }
        if (!std::strcmp(variant, "date")) {
            time::date_format f(l, time::style::full, time::style::brief);
            auto t = time::date(2026, 9, 24).at(14, 5, time::zone::utc());
            return per_op(N, [&](size_t i) { return f.format(t + duration(std::chrono::minutes(int64_t(i)))).size(); });
        }
        if (!std::strcmp(variant, "names")) {
            txt::locale tags[] = {txt::locale(string("de-CH")), txt::locale(string("pt-BR")), txt::locale(string("sr-Latn-ME"))};
            return per_op(N, [&](size_t i) { return tags[i % 3].display_name(l).size(); });
        }
        if (!std::strcmp(variant, "zone")) {
            time::date_format f(l, time::style::none, time::style::full);
            auto t = time::date(2026, 9, 24).at(14, 5, *time::zone::load(string("Europe/Warsaw")));
            return per_op(N, [&](size_t i) { return f.format(t + duration(std::chrono::minutes(int64_t(i)))).size(); });
        }
        if (!std::strcmp(variant, "unit")) {
            return per_op(N, [&](size_t i) { return txt::format_unit(1.5 + double(i % 1000), txt::unit::kilometer, l).size(); });
        }
        if (!std::strcmp(variant, "bytes")) {
            return per_op(N, [&](size_t i) { return txt::format_bytes(uint64_t(1234567 + i * 7919), l).size(); });
        }
        if (!std::strcmp(variant, "duration")) {
            return per_op(N, [&](size_t i) {
                return txt::format_duration(duration(std::chrono::seconds(int64_t(3600 + i % 100000))), l).size();
            });
        }
        if (!std::strcmp(variant, "parse")) {
            txt::number_format f(l);
            string texts[16];
            for (int k = 0; k < 16; ++k) {
                texts[k] = f.format(1234567.891 + k * 1001.25);
            }
            return per_op(N, [&](size_t i) { return size_t(*txt::parse_number(texts[i & 15], l)); });
        }
        if (!std::strcmp(variant, "amount")) {
            txt::number_format f(l, {.style = txt::number_style::currency});
            string texts[16];
            for (int k = 0; k < 16; ++k) {
                texts[k] = f.format(12.5 + k * 101.25);
            }
            return per_op(N, [&](size_t i) { return txt::parse_currency(texts[i & 15], l)->number.size(); });
        }
        if (!std::strcmp(variant, "spell")) {
            return per_op(N, [&](size_t i) { return txt::spell_out(int64_t(123456 + i * 7919), l).size(); });
        }
        if (!std::strcmp(variant, "buddhist")) {
            time::date_format f(txt::locale(string("th-TH")), time::style::full);
            return per_op(N, [&](size_t i) { return f.format(time::date(2026, 1, 1).add_days(int(i % 3000))).size(); });
        }
        time::date_format f = time::date_format::from_skeleton(l, string("yMMMd"));
        auto t = time::date(2026, 9, 24).at(14, 5, time::zone::utc());
        return per_op(N, [&](size_t i) { return f.format(t + duration(std::chrono::hours(int64_t(i)))).size(); });
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "number";
    if (!bench::has_variant(variant, {"number", "compact", "currency", "plural", "list", "relative", "date", "skeleton", "names", "zone", "unit", "bytes", "duration", "parse", "amount", "spell", "buddhist"})) {
        std::fprintf(stderr, "usage: cldr <number|compact|currency|plural|list|relative|date|skeleton|names|zone|unit|bytes|duration|parse|amount|spell|buddhist> [locale]\n");
        return 2;
    }
    const char* tag = argc > 2 ? argv[2] : "pl";
    double ns = run(variant, txt::locale(string(tag)));
    std::printf("%s locale=%s ns/op=%.1f\n", variant, tag, ns);
    return 0;
}

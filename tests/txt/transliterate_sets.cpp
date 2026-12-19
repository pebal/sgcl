//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The sets of txt::transliterator::from_rules (DESIGN 1310): the work of a
// compile grows with its rules no faster than n log n whatever their sets
// hold, and a set means what UTS #35 says. The rules reader normalized the
// set it was making and the member at each member of a set, sorting what it
// had made again at each union; it searched the other set's strings once for
// each string at each & and -; it copied a variable's set and a property's
// at each use, made its first code points again for each rule that used it,
// and kept a copy of a filter for each step. The work of one call is counted
// by the processor's instructions at n and at 4n (EXPECT_LINEAR,
// tests/common/linearity.h); the old code's at 4n, measured by the package
// (Release, ms of one compile, n and 4n):
//   one set of n strings ($v = [{qa}{qb}…]; 4 000 / 16 000)    110 / 2 183
//   one set of n nested sets ([[\x{..}][\x{..}]…]; 4 000 / 16 000)   44 / 683
//   n strings of growing length (2 000 / 8 000)            228 / 3 385
//   a large left side and n operands of - (1 000 / 4 000)     17 / 264
//   a large left side and n operands of & (1 000 / 4 000)     20 / 295
//   n operands of & each leaving a hole (500 / 2 000)   instructions × 10.7
//   a set of 4 096 code points in n rules ([$big] > x; 1 000 / 4 000)   85 / 298, 75 µs a use
//   a set of 2 047 ranges in n rules, its first code points (100 / 400)   225 / 1 316
//   a set of 4 096 code points as the filter of n steps (500 / 2 000)    38 / 138 MB held
// (the tests below grow the large set with n, so that its cost at each use
// shows as n · 4n)
// One set of n code points or of n ranges was linear on the old code too.
// The tests of the bound of the sets' work (RulesSetWorkPerCodePoint) are in
// transliterate.cpp, which reads the library's counter of it.
#if !defined(_WIN32)
#include <tests/common/capped_run.h>   // POSIX only
#endif
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/common/temp_dir.h>
#include <tests/txt/set_model.h>
#include <tests/types.h>

#include <sgcl/txt/transliterate.h>

#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

namespace {
    std::string hex(size_t c) {
        char b[24];
        std::snprintf(b, sizeof b, "\\x{%zx}", c);
        return b;
    }

    // letters a to z of k: distinct for every k
    std::string name_of(size_t k) {
        std::string s;
        do {
            s += char('a' + k % 26);
            k /= 26;
        } while (k);
        return s;
    }

    bool compiles(const string& r) {
        return txt::transliterator::from_rules(r).has_value();
    }

    std::string made_of(const std::string& r, const std::string& text) {
        auto t = txt::transliterator::from_rules(string(r));
        EXPECT_TRUE(t.has_value()) << r << ": " << (t ? "" : t.error().message().c_str());
        if (!t) {
            return std::string();
        }
        auto out = t->transform(string(text));
        EXPECT_TRUE(out.has_value()) << r;
        return out ? std::string(out->as_string_view()) : std::string();
    }

    std::string refusal(const std::string& r) {
        auto t = txt::transliterator::from_rules(string(r));
        EXPECT_FALSE(t.has_value()) << r;
        return t ? std::string() : std::string(t.error().message().as_string_view());
    }

    // a variable of n code points apart, from U+0100 on
    std::string big_set(const char* name, size_t n) {
        std::string r = std::string("$") + name + " = [";
        for (size_t i = 0; i < n; ++i) {
            r += hex(0x100 + 2 * i);
        }
        return r + "];";
    }

    constexpr linearity::Options Once{.n = 1000, .repeats = 1};
}

//------------------------------------------------------------------------
// One set of n members: each kind of member
//------------------------------------------------------------------------
TEST(TransliterateSets, OneSetOfManyMembersIsLinear) {
    auto strings = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "{q" + name_of(i) + "}";
        }
        return string(r + "]; $v > x;");
    };
    auto nested = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "[" + hex(0x100 + 2 * i) + "]";
        }
        return string(r + "]; $v > x;");
    };
    auto points = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += hex(0x100 + 2 * i);
        }
        return string(r + "]; $v > x;");
    };
    auto ranges = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += hex(0x100 + 4 * i) + "-" + hex(0x101 + 4 * i);
        }
        return string(r + "]; $v > x;");
    };
    // strings of 2 to 65 code points, each of its own
    auto long_strings = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "{" + std::string(i % 64 + 2, 'a') + name_of(i) + "}";
        }
        return string(r + "]; $v > x;");
    };
    EXPECT_LINEAR(strings, compiles, Once);
    EXPECT_LINEAR(nested, compiles, Once);
    EXPECT_LINEAR(points, compiles, Once);
    EXPECT_LINEAR(ranges, compiles, Once);
    EXPECT_LINEAR(long_strings, compiles, linearity::Options{.n = 500, .repeats = 1});
    // and what they hold
    EXPECT_EQ(made_of("$v = [{qa}{qb}{qab}]; $v > x;", "qa qb qab qc"), "x x x qc");
    EXPECT_EQ(made_of("$v = [[a][c][e-f]]; $v > x;", "abcdefg"), "xbxdxxg");
}

//------------------------------------------------------------------------
// The operators: a large side and many operands
//------------------------------------------------------------------------
TEST(TransliterateSets, OperatorsOfManyOperandsAreLinear) {
    // a left side of 4n code points, n operands of - (each takes one away)
    auto minus = [](size_t n) {
        std::string r = big_set("big", 4 * n) + "$v = [$big";
        for (size_t i = 0; i < n; ++i) {
            r += "-[" + hex(0x100 + 8 * i) + "]";
        }
        return string(r + "]; $v > x;");
    };
    // n operands of & that keep everything
    auto meet = [](size_t n) {
        std::string r = big_set("big", 4 * n) + "$v = [$big";
        for (size_t i = 0; i < n; ++i) {
            r += "&[\\x{0}-\\x{10FFFF}]";
        }
        return string(r + "]; $v > x;");
    };
    // n operands of & that each leave a hole: the meet grows by a range an
    // operand (met one operand at a time: n² / 2, DESIGN 1310's first round
    // and the base alike), alone and after a left side of 4n code points
    auto holes = [](size_t n) {
        std::string r = "$v = [\\x{0}-\\x{10FFFF}";
        for (size_t i = 0; i < n; ++i) {
            r += "&[^" + hex(0x100 + 8 * i) + "]";
        }
        return string(r + "]; $v > x;");
    };
    auto left_holes = [](size_t n) {
        std::string r = big_set("big", 4 * n) + "$v = [$big";
        for (size_t i = 0; i < n; ++i) {
            r += "&[^" + hex(0x100 + 8 * i) + "]";
        }
        return string(r + "]; $v > x;");
    };
    // the two in turn, and unions between them: each run applied once
    auto mixed = [](size_t n) {
        std::string r = big_set("big", 4 * n) + "$v = [$big";
        for (size_t i = 0; i < n; ++i) {
            r += "-[" + hex(0x100 + 8 * i) + "]-[" + hex(0x102 + 8 * i) + "]&[\\x{0}-\\x{10FFFF}]&[\\x{0}-\\x{10FFFF}]";
        }
        return string(r + "]; $v > x;");
    };
    // a large right side: 4n code points, n sets taking it away from one
    // code point, n meeting it (each use walked all of it: n · 4n)
    auto right_minus = [](size_t n) {
        std::string r = big_set("big", 4 * n);
        for (size_t i = 0; i < n; ++i) {
            r += "[[" + hex(0x101 + 2 * i) + "]-$big] > x;";
        }
        return string(r);
    };
    auto right_meet = [](size_t n) {
        std::string r = big_set("big", 4 * n);
        for (size_t i = 0; i < n; ++i) {
            r += "[[" + hex(0x100 + 2 * i) + "]&$big] > x;";
        }
        return string(r);
    };
    EXPECT_LINEAR(minus, compiles, Once);
    EXPECT_LINEAR(meet, compiles, Once);
    EXPECT_LINEAR(holes, compiles, Once);
    EXPECT_LINEAR(left_holes, compiles, Once);
    EXPECT_LINEAR(mixed, compiles, linearity::Options{.n = 500, .repeats = 1});
    EXPECT_LINEAR(right_minus, compiles, Once);
    EXPECT_LINEAR(right_meet, compiles, Once);
    // the operators left to right, a run of one applied once
    EXPECT_EQ(made_of("[[a-f] - [b] - [d] & [a-e] - [a]] > x;", "abcdefg"), "abxdxfg");
    EXPECT_EQ(made_of("[[a-f] - [b] [b] & [b-c]] > x;", "abcdefg"), "axxdefg");   // ((a-f − b) ∪ b) ∩ b-c
    EXPECT_EQ(made_of("[[a-f] & [a-c] & [b-d] - [c]] > x;", "abcdefg"), "axcdefg");
    // a run of & with holes, strings on both sides, and - among them
    EXPECT_EQ(made_of("[[a-g{ab}{cd}] & [^b] & [^d] & [a-f{ab}] - [f] & [^c]] > x;", "abcdefg ab cd"),
              "xbcdxfg xb cd");
}

//------------------------------------------------------------------------
// A large set held by a variable, used n times
//------------------------------------------------------------------------
TEST(TransliterateSets, AVariablesSetUsedManyTimesIsLinear) {
    // a set of 4n code points in n rules: as the set of a rule ([$big] > x;),
    // referred to, not copied or hashed again at each use (n · 4n before)
    auto rule_uses = [](size_t n) {
        std::string r = big_set("big", 4 * n);
        for (size_t i = 0; i < n; ++i) {
            r += "[$big] > x;";
        }
        return string(r);
    };
    // inside other sets, unchanged
    auto nested_uses = [](size_t n) {
        std::string r = big_set("big", 4 * n);
        for (size_t i = 0; i < n; ++i) {
            r += "[[[$big]]] > x;";
        }
        return string(r);
    };
    // its first code points made once for every rule that uses it: a set of
    // n ranges of 255 code points, no low byte of 0xFF (never "every low
    // byte", so the walk went through each code point of it for each rule)
    auto first_points = [](size_t n) {
        std::string r = "$big = [";
        for (size_t i = 1; i <= n; ++i) {
            r += hex(i * 256) + "-" + hex(i * 256 + 254);
        }
        r += "];";
        for (size_t i = 0; i < n; ++i) {
            r += "[$big] > x;";
        }
        return string(r);
    };
    EXPECT_LINEAR(rule_uses, compiles, Once);
    EXPECT_LINEAR(nested_uses, compiles, Once);
    EXPECT_LINEAR(first_points, compiles, linearity::Options{.n = 256, .repeats = 1});
    EXPECT_EQ(made_of("$v = [a-c]; [[[$v]]] } d > y; [[$v] - [b]] > z; [$v] > x;", "abcd bd"), "zxyd yd");
}

// A variable's set as the filter of n steps: one record for every step of a
// filter (each step held a copy: a set of 4 096 code points on 2 000 steps,
// 138 MB). Unmanaged and managed together, so measured in Debug; the unit is
// a step of 16 bytes ":: [$big] Null;": a step of 32 bytes managed, both ways
TEST(TransliterateSets, AFilterOfManyStepsIsKeptOnce) {
    auto gen = [](size_t n) {
        std::string r = big_set("big", 4096);
        for (size_t i = 0; i < n; ++i) {
            r += ":: [$big] Null;";
        }
        return string(r);
    };
    // the time: a set of 4n code points on n steps (each copied: n · 4n before)
    EXPECT_LINEAR([](size_t n) {
        std::string r = big_set("big", 4 * n);
        for (size_t i = 0; i < n; ++i) {
            r += ":: [$big] Null;";
        }
        return string(r);
    }, compiles, Once);
    EXPECT_MEMORY_LINEAR(gen, compiles, memory_linearity::Options{.n = 2000, .peak_per_unit = 512, .allocated_per_unit = 2048,
                                                                  .which = memory_linearity::memory::total});
    // a property's filter the same
    EXPECT_LINEAR([](size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            r += ":: [:L:] Null;";
        }
        return string(r);
    }, compiles, Once);
    EXPECT_EQ(made_of(":: [a-c] Upper; :: [A-C] Lower; :: [a-c] Upper;", "abcd"), "ABCd");   // one record, two steps
}

// What a compile holds for a variable and for a set of one rule is no more
// than before the sets were referred to and memoized: a variable's own set
// kept apart from its record (one more word in each record took the
// managed list of the variables to a larger size class), a set's first
// code points kept from its third use only (the index takes each rule
// twice; a record for every set cost about 100 B a set). Debug, plain and
// managed, a unit: a definition 546.0 B held and 836.3 allocated, a set of
// one rule 945.0 and 1 272.7 (with one more word and a record for every
// set: 873.7 and 1 163.9, 1 046.3 and 1 435.5); the bounds 1.15 times the
// definition's and 1.10 times the set's, rounded up to 8
TEST(TransliterateSets, AVariableAndASetOfOneRuleKeepNoMore) {
    auto definitions = [](size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            const std::string w = "q" + name_of(i);
            r += "$v" + w + " = " + w + " ;\n";
        }
        return string(r + "x > y ;\n");
    };
    EXPECT_MEMORY_LINEAR(definitions, compiles, memory_linearity::Options{.n = 200, .peak_per_unit = 632, .allocated_per_unit = 968,
                                                                          .which = memory_linearity::memory::total});
    auto sets = [](size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) {
            r += "[" + hex(0x100 + 4 * i) + "-" + hex(0x102 + 4 * i) + "] > x ;\n";
        }
        return string(r);
    };
    EXPECT_MEMORY_LINEAR(sets, compiles, memory_linearity::Options{.n = 200, .peak_per_unit = 1040, .allocated_per_unit = 1424,
                                                                   .which = memory_linearity::memory::total});
}

//------------------------------------------------------------------------
// Properties and complements combined n times
//------------------------------------------------------------------------
TEST(TransliterateSets, PropertiesAndComplementsCombinedAreLinear) {
    auto props = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += i % 2 ? "[:L:]" : "\\P{N}";
        }
        return string(r + "]; $v > x;");
    };
    auto complements = [](size_t n) {
        std::string r = "$v = [";
        for (size_t i = 0; i < n; ++i) {
            r += "[^" + hex(0x100 + 2 * i) + "]";
        }
        return string(r + "]; $v > x;");
    };
    auto minus_props = [](size_t n) {
        std::string r = "$v = [[:L:]";
        for (size_t i = 0; i < n; ++i) {
            r += i % 2 ? "-[:Lu:]" : "-\\P{Ll}";
        }
        return string(r + "]; $v > x;");
    };
    EXPECT_LINEAR(props, compiles, Once);
    EXPECT_LINEAR(complements, compiles, Once);
    EXPECT_LINEAR(minus_props, compiles, Once);
    // [:^L:] and \P{L} are one set, made once for the process
    EXPECT_EQ(made_of("[:^L:] > x; \\P{N} > y;", "a1-"), "yxx");
    EXPECT_EQ(made_of("[[:L:] - [:Lu:]] > x; [\\P{L} & [:N:]] > y;", "aB1-"), "xBy-");
}

//------------------------------------------------------------------------
// The boundaries of a set
//------------------------------------------------------------------------
TEST(TransliterateSets, Boundaries) {
    // empty: matches nothing
    EXPECT_EQ(made_of("[] > x; a > b;", "ab"), "bb");
    EXPECT_EQ(made_of("[[a] - [a]] > x; a > b;", "ab"), "bb");
    EXPECT_EQ(made_of("[[a] & [b]] > x;", "ab"), "ab");
    // one member; the same member twice; a range of one
    EXPECT_EQ(made_of("[a] > x;", "ab"), "xb");
    EXPECT_EQ(made_of("[aa] > x; [{ab}{ab}] > y;", "ab a"), "xb x");
    EXPECT_EQ(made_of("[{ab}{ab}] > y;", "ab a"), "y a");
    EXPECT_EQ(made_of("[a-a] > x;", "ab"), "xb");
    // a string of one code point is that code point
    EXPECT_EQ(made_of("[{a}] > x;", "ab"), "xb");
    EXPECT_EQ(made_of("[[{a}] - [a]] > x;", "ab"), "ab");
    // the longest string first, then by code point
    EXPECT_EQ(made_of("[a{ab}{abc}] > x;", "abcd abd ad"), "xd xd xd");
    // a subtraction of everything; a complement of everything
    EXPECT_EQ(made_of("[[a-z{ab}] - [\\x{0}-\\x{10FFFF}{ab}]] > x; a > b;", "ab"), "bb");
    EXPECT_EQ(made_of("[^\\x{0}-\\x{10FFFF}] > x; a > b;", "ab"), "bb");
    EXPECT_EQ(made_of("[^] > x;", "ab"), "xx");
    // a complement holds no strings
    EXPECT_EQ(made_of("[[^{ab}a] & [abc{ab}]] > x;", "ab abc"), "ax axx");   // ICU 78 alike
    // the ends of the code points
    EXPECT_EQ(made_of("[\\x{0}\\x{10FFFF}] > x;", std::string("a\0b", 3) + "\xF4\x8F\xBF\xBF"), "axbx");
    // nested at the limit: 64 sets deep, with operators at each level; 65 refused
    std::string deep = "[a-f]";
    for (int k = 1; k < 64; ++k) {
        deep = "[" + deep + (k % 2 ? " - [" + std::string(1, char('a' + k % 4)) + "]" : " & [a-f]") + "]";
    }
    std::string got;
    small_stack::on_stack([&] { got = made_of(deep + " > x;", "abcdefg"); }, 128 * 1024);
    EXPECT_EQ(got, "xbxdxxg");   // b and d taken away (the odd levels take 'a' + k % 4: b at 1, 5, …, d at 3, 7, …)
    EXPECT_EQ(refusal("[" + deep + "] > x;"), "sets nested more than 64 deep");
    // a variable's set used inside sets 31 deep: one set, never copied
    std::string vars = "$s0 = [a];";
    for (int k = 1; k < 32; ++k) {
        vars += "$s" + std::to_string(k) + " = [$s" + std::to_string(k - 1) + "];";
    }
    EXPECT_EQ(made_of(vars + "$s31 > Y;", "ab"), "Yb");
    // errors where they were: the byte of the set
    EXPECT_EQ(refusal("[a > x;"), "a set that does not close");
    EXPECT_EQ(refusal("[c-a] > x;"), "a range of a set backwards");
    EXPECT_EQ(refusal("[[:Nonesuch:]] > x;").rfind("a property no script", 0), 0u);
}

//------------------------------------------------------------------------
// The meaning of a set: a plain model, and ICU 78
//------------------------------------------------------------------------
namespace {
    struct Rng {
        std::mt19937* rng;
        int operator()(int n) {
            return n <= 1 ? 0 : int((*rng)() % uint32_t(n));
        }
    };

    std::string transform_of(const std::string& rules, const std::string& text, std::string& error) {
        auto t = txt::transliterator::from_rules(string(rules));
        if (!t) {
            error = std::string(t.error().message().as_string_view());
            return std::string();
        }
        auto out = t->transform(string(text));
        if (!out) {
            error = std::string(out.error().message().as_string_view());
            return std::string();
        }
        return std::string(out->as_string_view());
    }
}

// Random sets of code points, ranges, strings, properties, variables, nested
// sets, complements, & and -, against the model built member by member
// (tests/txt/set_model.h); every operator and kind reached
TEST(TransliterateSets, GeneratedSetsAgainstTheModel) {
    std::mt19937 rng(1310);
    set_model::Generator<Rng> g{Rng{&rng}};
    const std::u32string probe = set_model::probe();
    const std::string text = set_model::utf8(probe);
    size_t matched = 0;
    for (int k = 0; k < 4000; ++k) {
        set_model::Set made;
        const std::string rules = g.rules(made);
        std::string error;
        const std::string ours = transform_of(rules, text, error);
        ASSERT_TRUE(error.empty()) << rules << ": " << error;
        const std::string want = set_model::utf8(set_model::transform(made, probe));
        ASSERT_EQ(ours, want) << rules;
        matched += !made.cps.empty() || !made.strings.empty();
    }
    EXPECT_GT(g.ands, 1000u);
    EXPECT_GT(g.minuses, 1000u);
    EXPECT_GT(g.complements, 500u);
    EXPECT_GT(g.strings, 1000u);
    EXPECT_GT(g.properties, 1000u);
    EXPECT_GT(g.variables, 500u);
    EXPECT_GT(matched, 1000u);
}

namespace {
#if !defined(_WIN32)
    // uconv -x of the rules over a file, under a time cap of 10 s a call
    // (tests/common/capped_run.h): what it printed, whether it succeeded and
    // whether the cap ended it, a dropped query the test counts
    sgcl_test::capped_run icu(const std::string& uconv, const std::string& rule, const std::string& file) {
        return sgcl_test::run_capped("'" + uconv + "' -f utf-8 -t utf-8 -x '" + rule + "' '" + file + "'", 10);
    }
#endif
}

// The same sets against ICU 78's uconv (the oracle, run; skipped where it is
// absent), an operator's operand always a set (ICU refuses a code point or a
// string there, U_MALFORMED_SET; the library reads it as the set of it).
// SGCL_TRANSLIT_SETS sets how many (300 by default; the package ran 3 000);
// a rule ICU does not answer within its cap is counted as dropped, one it
// refuses apart; neither is compared
TEST(TransliterateSets, GeneratedSetsAgainstIcu) {
#if defined(_WIN32)
    GTEST_SKIP() << "the capped run of a reference program is POSIX-only (tests/common/capped_run.h)";
#else
    const std::string uconv = "/opt/homebrew/opt/icu4c/bin/uconv";
    if (std::FILE* f = std::fopen(uconv.c_str(), "r")) {
        std::fclose(f);
    } else {
        GTEST_SKIP() << "no uconv at " << uconv;
    }
    size_t count = 300;
    if (const char* e = std::getenv("SGCL_TRANSLIT_SETS"); e && *e) {
        count = std::strtoul(e, nullptr, 10);
    }
    sgcl_test::TempDir dir("sgcl-translit-sets");
    const std::u32string probe = set_model::probe();
    const std::string text = set_model::utf8(probe);
    const std::string file = dir.str() + "/probe.txt";
    {
        std::FILE* f = std::fopen(file.c_str(), "wb");
        ASSERT_NE(f, nullptr);
        std::fwrite(text.data(), 1, text.size(), f);
        std::fputc('\n', f);
        std::fclose(f);
    }
    std::mt19937 rng(78);
    set_model::Generator<Rng> g{Rng{&rng}, false};
    size_t compared = 0, dropped = 0, refused = 0;
    for (size_t k = 0; k < count; ++k) {
        set_model::Set made;
        const std::string rules = g.rules(made);
        std::string error;
        const std::string ours = transform_of(rules, text, error);
        ASSERT_TRUE(error.empty()) << rules << ": " << error;
        const sgcl_test::capped_run theirs = icu(uconv, rules, file);
        if (theirs.capped) {
            ++dropped;
            continue;
        }
        if (theirs.status != 0) {
            ++refused;
            continue;
        }
        ++compared;
        EXPECT_EQ(ours + "\n", theirs.out) << rules;
    }
    std::printf("[ GeneratedSetsAgainstIcu ] %zu compared, %zu dropped (ICU past its cap), %zu refused by ICU; & %zu, - %zu, complements %zu\n",
                compared, dropped, refused, g.ands, g.minuses, g.complements);
    EXPECT_GT(compared, count * 9 / 10);
#endif
}

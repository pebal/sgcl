//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::regex_set (many patterns in one walk, RE2's Set) against each of its
// patterns asked alone — the patterns and texts of regex_tests.h, which
// Python's re holds the single regex to — and regex::replace with a
// function against the replacement of templates.
#include <sgcl/txt.h>
#include <tests/common/memory_meter.h>
#include <tests/txt/regex_tests.h>
#include <tests/types.h>

#include <random>
#include <set>
#include <string>
#include <vector>

namespace {
    string with_flags(const char* flags, const char* pattern) {
        std::string p;
        if (*flags) {
            p = std::string("(?") + flags + ")";
        }
        p += pattern;
        return string(p);
    }

    std::vector<size_t> indices(const vector<size_t>& v) {
        return std::vector<size_t>(v.begin(), v.end());
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }
}

TEST(RegexSet_Tests, Literals) {
    txt::regex_set s{"^GET ", "error", "\\d{3} \\d+$", "(?i)TIMEOUT"};
    EXPECT_EQ(s.size(), 4u);
    EXPECT_EQ(s.pattern(2), "\\d{3} \\d+$");
    EXPECT_EQ(indices(s.matches("GET /index.html 200 512")), (std::vector<size_t>{0, 2}));
    EXPECT_EQ(indices(s.matches("POST: error, timeout")), (std::vector<size_t>{1, 3}));
    EXPECT_EQ(indices(s.matches("")), std::vector<size_t>{});
    EXPECT_TRUE(s.contains("x error"));
    EXPECT_FALSE(s.contains("x"));
    const char* p = "GET /";
    EXPECT_EQ(indices(s.matches(p)), std::vector<size_t>{0});
    EXPECT_TRUE(s.contains(p));
    EXPECT_EQ(indices(s.matches(string("Timeout"))), std::vector<size_t>{3});
    // an empty set matches nothing; a pattern of nothing matches everything
    txt::regex_set none{};
    EXPECT_EQ(none.size(), 0u);
    EXPECT_TRUE(none.matches("abc").empty());
    EXPECT_FALSE(none.contains(""));
    txt::regex_set empty{"", "x*", "$", "^"};
    EXPECT_EQ(indices(empty.matches("")), (std::vector<size_t>{0, 1, 2, 3}));
    EXPECT_EQ(indices(empty.matches("abc")), (std::vector<size_t>{0, 1, 2, 3}));
    // the same pattern twice: both indices
    txt::regex_set twice{"a", "a"};
    EXPECT_EQ(indices(twice.matches("a")), (std::vector<size_t>{0, 1}));
    // a copy is the same set
    txt::regex_set copy = s;
    EXPECT_EQ(indices(copy.matches("error")), std::vector<size_t>{1});
}

TEST(RegexSet_Tests, Compile) {
    auto s = txt::regex_set::compile({string("a+"), string("(?i)b"), string("^c$")});
    ASSERT_TRUE(s);
    EXPECT_EQ(indices(s->matches("xB")), std::vector<size_t>{1});
    EXPECT_EQ(indices(s->matches("c")), std::vector<size_t>{2});
    auto none = txt::regex_set::compile({});
    ASSERT_TRUE(none);
    EXPECT_EQ(none->size(), 0u);
    auto bad = txt::regex_set::compile({string("a"), string("b"), string("x(")});
    ASSERT_FALSE(bad);
    EXPECT_EQ(text(bad.error().message()).rfind("sgcl::txt::regex_set: pattern 2: ", 0), 0u) << text(bad.error().message());
    EXPECT_EQ(bad.error().offset(), txt::regex::compile("x(").error().offset());
    auto back = txt::regex_set::compile({string("(a)\\1")});
    ASSERT_FALSE(back);
    EXPECT_NE(text(back.error().message()).find("backreference"), std::string::npos);
    // many patterns, past 64 of them: the mask has words enough
    vector<string> many;
    for (int i = 0; i < 300; ++i) {
        many.push_back(string("w" + std::to_string(i) + "\\b"));
    }
    auto big = txt::regex_set::compile(many);
    ASSERT_TRUE(big);
    EXPECT_EQ(indices(big->matches("w7 w64 w299 w300 w1000")), (std::vector<size_t>{7, 64, 299}));
    // the sum of the programs has a limit of its own
    vector<string> huge;
    for (int i = 0; i < 40; ++i) {
        huge.push_back(string("a{1000}b{1000}c{1000}d{1000}x{4000}"));
    }
    auto past = txt::regex_set::compile(huge);
    ASSERT_FALSE(past);
}

// The sum of the programs at its edge (fix-jsonpath-repeat): sixteen times
// a regex's ceiling, 320 000 instructions' worth, a class counted by its
// bytes, 16 to an instruction (Program::units; before, the instructions
// alone). Sixteen patterns of 20 000 instructions each ((?:x{1000}){19}x{997},
// TheEdges' ceiling) are the sum exactly; a pattern of 3 more is refused at
// its index. One of them with a class first, [^\n\r] (48 bytes, 3 units, and
// its instruction): x{996} past the edge by 3, x{993} at it
TEST(RegexSet_Tests, TheProgramsSumAtItsEdge) {
    auto full = [](const char* first) {
        vector<string> v;
        v.push_back(string(first));
        for (int i = 1; i < 16; ++i) {
            v.push_back(string("(?:x{1000}){19}x{997}"));
        }
        return v;
    };
    EXPECT_TRUE(txt::regex_set::compile(full("(?:x{1000}){19}x{997}")));
    auto more = full("(?:x{1000}){19}x{997}");
    more.push_back(string(""));
    auto past = txt::regex_set::compile(more);
    ASSERT_FALSE(past);
    EXPECT_EQ(text(past.error().message()).rfind("sgcl::txt::regex_set: pattern 16: ", 0), 0u) << text(past.error().message());
    EXPECT_FALSE(txt::regex_set::compile(full("[^\\n\\r](?:x{1000}){19}x{996}")));
    auto at = txt::regex_set::compile(full("[^\\n\\r](?:x{1000}){19}x{993}"));
    ASSERT_TRUE(at);
    EXPECT_EQ(at->size(), 16u);
}

// The plain memory of a set's compile, a pattern of 5 000 instructions of
// 16 bytes ((?:x{1000}){4}x{997}) a unit: its own working program, 80 000
// bytes in a block of whole 16 KB pages (81 920), held until the set is
// made; the joined program and the instructions' owners are managed (DESIGN
// 1378), not counted here: 81 920 held, and the compile of a pattern makes
// and drops besides its tree, the program's length counted off it and the
// first-bytes walk, about 6 000: 88 000 held, 96 000 allocated. Measured
// unmanaged: 82 688 held and 88 928 allocated a pattern; with the joined
// program plain (722e5efc8), 184 363 and 190 603; before
// fix-jsonpath-reserve, whose joined program grew by doubling beside the
// parts, 296 427 and 417 888. The meter cuts a plain new block of 32 KiB or
// more to its request's size class (DESIGN 1109, memory_meter_new.cpp,
// to_size_class), so the figure does not depend on the allocator's cache
TEST(RegexSet_Tests, CompileMemoryAPattern) {
    auto patterns = [](size_t k) {
        vector<string> v;
        for (size_t i = 0; i < k; ++i) {
            v.push_back(string("(?:x{1000}){4}x{997}"));
        }
        return v;
    };
    EXPECT_MEMORY_LINEAR(patterns, [](const vector<string>& v) { return txt::regex_set::compile(v).has_value(); },
                         memory_linearity::Options{.n = 2, .peak_per_unit = 88000, .allocated_per_unit = 96000,
                                                   .which = memory_linearity::memory::unmanaged});
}

// What a set let go of keeps until the collector takes its state (DESIGN
// 1378, RULES 3.2): its joined program is managed memory, as a regex's is
// (Regex_Tests.ARegexLetGoOfKeepsNoPlainMemory, whose bound this is), and
// the patterns' programs, plain, are the compile's own and freed by it. The
// unit is a set of one pattern of 19 003 instructions ((?:a{1000}){19})
// compiled and let go of: allocated, the pattern's working program (304
// 048 bytes), its first-bytes walk (19 003) and its tree's few nodes,
// 330 000, so 340 000 a set. At 722e5efc8 the joined program was plain
// memory, freed by the sweep alone: the peak grew by 304 KB a set, and this
// test fails there (the figures in the progress file). The control is a set
// of "a"
namespace {
    size_t sets_let_go(const vector<string>& one, size_t count) {
        size_t ok = 0;
        for (size_t i = 0; i < count; ++i) {
            auto s = txt::regex_set::compile(one);
            ok += s ? s->size() : 0;
        }
        return ok;
    }
}

TEST(RegexSet_Tests, ASetLetGoOfKeepsNoPlainMemory) {
    auto bound = [](size_t allocated) {
        return memory_linearity::Options{.n = 16, .peak_per_unit = 4096, .allocated_per_unit = double(allocated),
                                         .which = memory_linearity::memory::unmanaged, .resolution = size_t(256) << 10};
    };
    const vector<string> large{string("(?:a{1000}){19}")}, small{string("a")};
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [&](size_t n) { return sets_let_go(large, n); }, bound(340000));
    EXPECT_MEMORY_LINEAR([](size_t n) { return n; }, [&](size_t n) { return sets_let_go(small, n); }, bound(4096));
}

// Each set of eight patterns drawn from the oracle's, over each pattern's own
// text: the indices are those whose regex alone contains a match
TEST(RegexSet_Tests, AsEachPatternAlone) {
    std::mt19937_64 rng(1);
    size_t n = std::size(ucd::RegexFindCases);
    size_t checked = 0, hits = 0;
    for (int round = 0; round < 600; ++round) {
        vector<string> patterns;
        vector<txt::regex> alone;
        for (int k = 0; k < 8; ++k) {
            const auto& c = ucd::RegexFindCases[rng() % n];
            patterns.push_back(with_flags(c.flags, c.pattern));
            alone.push_back(*txt::regex::compile(patterns.back()));
        }
        auto s = txt::regex_set::compile(patterns);
        ASSERT_TRUE(s);
        for (int t = 0; t < 8; ++t) {
            string subject(ucd::RegexFindCases[rng() % n].text);
            std::vector<size_t> want;
            for (size_t k = 0; k < alone.size(); ++k) {
                if (alone[k].contains(subject)) {
                    want.push_back(k);
                }
            }
            ASSERT_EQ(indices(s->matches(subject)), want) << "round " << round << " text " << text(subject);
            ASSERT_EQ(s->contains(subject), !want.empty());
            hits += want.size();
            ++checked;
        }
    }
    EXPECT_GT(hits, checked);   // the sets did match
}

// Assertions at either end, multiline, word edges and UTF-8 in sets
TEST(RegexSet_Tests, Assertions) {
    txt::regex_set s{"^a", "a$", "(?m)^b", "(?m)b$", "\\bc\\b", "\\Bd", "\\Aé", "ż\\z", "[α-ω]+"};
    EXPECT_EQ(indices(s.matches("a")), (std::vector<size_t>{0, 1}));
    EXPECT_EQ(indices(s.matches("x\nb\ny")), (std::vector<size_t>{2, 3}));
    EXPECT_EQ(indices(s.matches("a c d")), (std::vector<size_t>{0, 4}));
    EXPECT_EQ(indices(s.matches("xd")), std::vector<size_t>{5});
    EXPECT_EQ(indices(s.matches("é..ż")), (std::vector<size_t>{6, 7}));
    EXPECT_EQ(indices(s.matches("xé")), std::vector<size_t>{});
    EXPECT_EQ(indices(s.matches("λ")), std::vector<size_t>{8});
    // bytes that are not UTF-8 are code points of their own, as for a regex
    std::string bad = "\xff\xfe" "a";
    EXPECT_EQ(indices(s.matches(string(bad))), std::vector<size_t>{1});
}

// After the walk skips to the next byte a match may begin with, an
// instruction visited at the old place is asked again at the new one:
// "a?\\bb" over "ax b" took the 'a', found no boundary after it, skipped
// to the 'b' and passed its \\b over as visited, so the 'b' was missed
// (the regex_set fuzz run of 2026-10-11, there with U+FFFD for 'a' and 'b')
TEST(RegexSet_Tests, AnAssertionIsAskedAgainPastASkip) {
    txt::regex_set s{"a?\\bb"};
    EXPECT_EQ(indices(s.matches("ax b")), std::vector<size_t>{0});
    EXPECT_TRUE(s.contains("ax b"));
    // and as the regex alone answers
    auto re = txt::regex::compile(string("a?\\bb"));
    ASSERT_TRUE(re.has_value());
    EXPECT_TRUE(re->contains("ax b"));
    auto found = re->find(string("ax b"));
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->begin_at(), 3u);
    // the input the fuzzer found: U+FFFD of an ill-formed byte, a text with
    // a NUL, beside seven empty patterns
    std::string bad = std::string("\xfe", 1) + std::string(1, '\0') + "o\x8e";
    auto ill = txt::regex::compile(string(std::string("\x81?\\b\xff")));
    ASSERT_TRUE(ill.has_value());
    EXPECT_TRUE(ill->contains(string(bad)));
}

// Many threads ask one set at once
TEST(RegexSet_Tests, Threads) {
    txt::regex_set s{"foo", "bar\\d", "^baz"};
    std::atomic<int> wrong{0};
    sgcl::thread a([&] {
        for (int i = 0; i < 2000; ++i) {
            if (indices(s.matches("baz foo bar1")) != std::vector<size_t>{0, 1, 2}) {
                ++wrong;
            }
        }
    });
    sgcl::thread b([&] {
        for (int i = 0; i < 2000; ++i) {
            if (indices(s.matches("x bar2")) != std::vector<size_t>{1}) {
                ++wrong;
            }
        }
    });
    a.join();
    b.join();
    EXPECT_EQ(wrong.load(), 0);
}

TEST(RegexReplaceFunc_Tests, AsTheTemplate) {
    std::mt19937_64 rng(3);
    size_t n = std::size(ucd::RegexAllCases);
    for (size_t i = 0; i < n; ++i) {
        const auto& c = ucd::RegexAllCases[i];
        auto re = txt::regex::compile(with_flags(c.flags, c.pattern));
        ASSERT_TRUE(re);
        string subject(c.text);
        // the whole match put back: the text itself
        EXPECT_EQ(re->replace(subject, [](const txt::match& m) { return m.text(); }), subject) << c.pattern;
        // the same as the template "<$0|$1>"
        auto put = [](const txt::match& m) {
            std::string out = "<" + std::string(m[0].data(), m[0].size()) + "|";
            out += std::string(m[1].data(), m[1].size());
            return string(out + ">");
        };
        EXPECT_EQ(re->replace(subject, put), re->replace(subject, string("<$0|$1>"))) << c.pattern;
        EXPECT_EQ(re->replace_first(subject, put), re->replace_first(subject, string("<$0|$1>"))) << c.pattern;
    }
}

TEST(RegexReplaceFunc_Tests, Forms) {
    txt::regex word("\\w+");
    int calls = 0;
    auto upper = [&calls](const txt::match& m) {
        ++calls;
        std::string s(m.text().data(), m.text().size());
        for (auto& ch : s) {
            ch = char(std::toupper(static_cast<unsigned char>(ch)));
        }
        return s;   // a std::string
    };
    EXPECT_EQ(word.replace(string("ab cd"), upper), "AB CD");   // the function's form keeps the text: a slice with its owner
    EXPECT_EQ(calls, 2);
    EXPECT_EQ(word.replace(string("ab cd"), upper), "AB CD");
    EXPECT_EQ(word.replace(string("ab cd").as_slice(), upper), "AB CD");
    const char* p = "ab cd";
    EXPECT_EQ(word.replace(string(p), upper), "AB CD");
    EXPECT_EQ(word.replace_first(string("ab cd"), upper), "AB cd");
    EXPECT_EQ(word.replace_first(string(p), upper), "AB cd");
    // a literal returned, which has no $ read in it
    EXPECT_EQ(word.replace(string("ab cd"), [](const txt::match&) { return "$1"; }), "$1 $1");
    // a std::string_view and an sgcl::string
    EXPECT_EQ(word.replace(string("ab"), [](const txt::match&) { return std::string_view("x"); }), "x");
    EXPECT_EQ(word.replace(string("ab"), [](const txt::match&) { return string("y"); }), "y");
    // no match: the text, f never called
    calls = 0;
    EXPECT_EQ(word.replace(string("  "), upper), "  ");
    EXPECT_EQ(calls, 0);
    // a match of no width is replaced too and the search moves on by a code point
    EXPECT_EQ(txt::regex("x*").replace(string("aż"), [](const txt::match& m) { return m.empty() ? "-" : "+"; }), "-a-ż-");
    // the groups, by name
    txt::regex date("(?<d>\\d{2})\\.(?<m>\\d{2})\\.(?<y>\\d{4})");
    EXPECT_EQ(date.replace(string("01.10.2026"), [](const txt::match& m) {
        return string(std::string(m.group("y")->data(), 4) + "-" + std::string(m.group("m")->data(), 2));
    }), "2026-10");
    // what f throws passes through
    EXPECT_THROW(word.replace(string("a"), [](const txt::match&) -> std::string { throw std::runtime_error("no"); }), std::runtime_error);
    // a match outlives the call it was given in
    txt::regex dig("\\d");
    vector<txt::match> kept;
    dig.replace(string("a1b2"), [&kept](const txt::match& m) {
        kept.push_back(m);
        return "";
    });
    ASSERT_EQ(kept.size(), 2u);
    EXPECT_EQ(std::string(kept[1].text().data(), 1), "2");
    EXPECT_EQ(kept[1].begin_at(), 3u);
    static_assert(!std::is_invocable_v<decltype([](int) { return 1; }), const txt::match&>);
}

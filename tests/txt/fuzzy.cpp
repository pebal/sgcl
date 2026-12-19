//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::fuzzy_pattern, fuzzy_score and fuzzy_find. No fuzzy matcher is on this
// machine to hold it to (fzf is not installed; Go and Python have none), so
// the alignment is held to its own definition: every placement of the
// pattern in short texts enumerated and scored by the rules the header
// states, the best of them the score; the positions a placement of that
// score; and the rankings a person expects.
#include <sgcl/txt.h>
#include <sgcl/txt/fuzzy.h>
#include <tests/types.h>

#include <random>
#include <string>
#include <vector>

namespace {
    namespace d = txt::detail;

    // The score of one placement, by the rules: positions are code points
    int placement_score(const d::FuzzyText& t, const std::vector<size_t>& at) {
        int s = 0;
        for (size_t i = 0; i < at.size(); ++i) {
            s += d::FuzzyMatch + t.bonus[at[i]] * (i == 0 ? 2 : 1);
            if (i > 0) {
                size_t gap = at[i] - at[i - 1] - 1;
                if (gap == 0) {
                    s += d::FuzzyTogether;
                } else {
                    s -= d::FuzzyGapOpen + int(gap - 1) * d::FuzzyGapExtend;
                }
            }
        }
        return s;
    }

    // The best placement, every one tried
    bool brute(const std::vector<char32_t>& p, const d::FuzzyText& t, int& best) {
        bool any = false;
        std::vector<size_t> at;
        auto walk = [&](auto&& self, size_t i, size_t from) -> void {
            if (i == p.size()) {
                int s = placement_score(t, at);
                if (!any || s > best) {
                    best = s;
                    any = true;
                }
                return;
            }
            for (size_t j = from; j < t.keys.size(); ++j) {
                if (t.keys[j] == p[i]) {
                    at.push_back(j);
                    self(self, i + 1, j + 1);
                    at.pop_back();
                }
            }
        };
        walk(walk, 0, 0);
        return any;
    }

    std::vector<size_t> positions(const txt::fuzzy_match& m) {
        return std::vector<size_t>(m.positions.begin(), m.positions.end());
    }
}

TEST(Fuzzy_Tests, Basics) {
    auto m = txt::fuzzy_find("fb", "foo_bar");
    ASSERT_TRUE(m);
    EXPECT_EQ(positions(*m), (std::vector<size_t>{0, 4}));
    EXPECT_EQ(txt::fuzzy_score("fb", "foo_bar"), m->score);
    EXPECT_FALSE(txt::fuzzy_find("bf", "foo_bar"));
    EXPECT_FALSE(txt::fuzzy_score("x", ""));
    EXPECT_EQ(txt::fuzzy_score("", "anything"), 0);
    EXPECT_EQ(txt::fuzzy_score("", ""), 0);
    EXPECT_TRUE(txt::fuzzy_find("", "abc")->positions.empty());
    // a word start beats the middle of a word, together beats apart
    EXPECT_GT(*txt::fuzzy_score("b", "foo_bar"), *txt::fuzzy_score("b", "foobar"));
    EXPECT_GT(*txt::fuzzy_score("ab", "xabx"), *txt::fuzzy_score("ab", "xaxb"));
    // camel case
    auto camel = txt::fuzzy_find("gN", "getName");
    ASSERT_TRUE(camel);
    EXPECT_EQ(positions(*camel), (std::vector<size_t>{0, 3}));
}

TEST(Fuzzy_Tests, Case) {
    // no capital in the pattern: without case; a capital: with it
    EXPECT_TRUE(txt::fuzzy_score("abc", "ABC"));
    EXPECT_FALSE(txt::fuzzy_score("Abc", "abc"));
    EXPECT_TRUE(txt::fuzzy_score("Abc", "Abc"));
    EXPECT_TRUE(txt::fuzzy_score("Abc", "abc", txt::fuzzy_options{.smart_case = false}));
    // beyond ASCII
    EXPECT_TRUE(txt::fuzzy_score("żółw", "ŻÓŁW"));
    EXPECT_FALSE(txt::fuzzy_score("Ż", "ż"));
}

TEST(Fuzzy_Tests, Accents) {
    EXPECT_TRUE(txt::fuzzy_score("lodz", "Łódź"));
    EXPECT_TRUE(txt::fuzzy_score("łódź", "Lodz"));
    EXPECT_TRUE(txt::fuzzy_score("creme", "Crème brûlée"));
    EXPECT_FALSE(txt::fuzzy_score("lodz", "Łódź", txt::fuzzy_options{.ignore_accents = false}));
    auto m = txt::fuzzy_find("od", "Łódź");
    ASSERT_TRUE(m);
    EXPECT_EQ(positions(*m), (std::vector<size_t>{2, 4}));   // bytes: Ł is two, ó two
}

// The score is the best placement's, every placement tried; the positions are
// a placement of that score
TEST(Fuzzy_Tests, AsEveryPlacement) {
    std::mt19937_64 rng(4);
    const char* alphabet = "abAB_ .1";
    size_t found = 0;
    for (int round = 0; round < 20000; ++round) {
        std::string text, pattern;
        size_t n = rng() % 12, m = 1 + rng() % 4;
        for (size_t i = 0; i < n; ++i) {
            text += alphabet[rng() % 8];
        }
        for (size_t i = 0; i < m; ++i) {
            pattern += "abAB"[rng() % 4];
        }
        txt::fuzzy_options o{.smart_case = bool(round & 1), .ignore_accents = true};
        txt::fuzzy_pattern fp(string(pattern), o);
        bool with_case = o.smart_case && pattern.find_first_of("AB") != std::string::npos;
        d::FuzzyText t;
        d::fuzzy_prepare(t, text, with_case, true);
        std::vector<char32_t> keys;
        for (char c : pattern) {
            keys.push_back(d::fuzzy_key(char32_t(c), with_case, true));
        }
        int best = 0;
        bool any = brute(keys, t, best);
        auto s = fp.score(string(text));
        ASSERT_EQ(s.has_value(), any) << pattern << " in " << text;
        if (!any) {
            continue;
        }
        ++found;
        ASSERT_EQ(*s, best) << pattern << " in " << text;
        auto mm = fp.match(string(text));
        ASSERT_TRUE(mm);
        ASSERT_EQ(mm->score, best);
        ASSERT_EQ(mm->positions.size(), keys.size());
        std::vector<size_t> at;
        for (size_t b : mm->positions) {
            at.push_back(size_t(std::find(t.at.begin(), t.at.end(), b) - t.at.begin()));
        }
        for (size_t i = 0; i < at.size(); ++i) {
            ASSERT_EQ(t.keys[at[i]], keys[i]);
            if (i) {
                ASSERT_LT(at[i - 1], at[i]);
            }
        }
        ASSERT_EQ(placement_score(t, at), best) << pattern << " in " << text;
    }
    EXPECT_GT(found, 5000u);
}

// Past the limit of the trace the score is still the best, the positions the
// leftmost placement's
TEST(Fuzzy_Tests, LongTexts) {
    std::string text(600000, 'x');   // two characters by 600003: past the trace's limit of 2^20
    text[100] = 'a';
    text[200000] = 'a';
    text[200001] = 'b';
    text += "_ab";
    auto m = txt::fuzzy_find("ab", string(text));
    ASSERT_TRUE(m);
    EXPECT_EQ(m->score, *txt::fuzzy_score("ab", string(text)));
    EXPECT_EQ(m->score, 2 * d::FuzzyMatch + 2 * d::FuzzyWord + d::FuzzyTogether);   // the _ab at the end
    EXPECT_EQ(positions(*m), (std::vector<size_t>{100, 200001}));   // leftmost
    std::string short_text = "xa" + std::string(10, 'x') + "_ab";
    auto s = txt::fuzzy_find("ab", string(short_text));
    EXPECT_EQ(positions(*s), (std::vector<size_t>{13, 14}));   // the best, traced
}

TEST(Fuzzy_Tests, Rank) {
    vector<string> files = {"src/main.cpp", "docs/manual.md", "sgcl/txt/fuzzy.h", "tests/txt/fuzzy.cpp", "Makefile",
                            "sgcl/core/vector.h"};
    txt::fuzzy_pattern p("fuzh");
    vector<size_t> order = p.rank(files);
    ASSERT_EQ(order.size(), 1u);
    EXPECT_EQ(order[0], 2u);
    txt::fuzzy_pattern m("mai");
    order = m.rank(files);
    ASSERT_GE(order.size(), 2u);
    EXPECT_EQ(order[0], 0u);   // main at a word's start, together
    EXPECT_EQ(txt::fuzzy_pattern("").rank(files).size(), files.size());
    EXPECT_TRUE(txt::fuzzy_pattern("zzz").rank(files).empty());
    EXPECT_TRUE(txt::fuzzy_pattern("a").rank({}).empty());
    // equal scores: the shorter first, then the earlier
    vector<string> same = {"abc_x", "abc", "abc_y"};
    order = txt::fuzzy_pattern("abc").rank(same);
    EXPECT_EQ(std::vector<size_t>(order.begin(), order.end()), (std::vector<size_t>{1, 0, 2}));
    EXPECT_EQ(p.pattern(), "fuzh");
}

// Bytes that are not UTF-8 are code points of their own and match only themselves
TEST(Fuzzy_Tests, Malformed) {
    std::string bad = "a\xff" "b";
    EXPECT_TRUE(txt::fuzzy_score("ab", string(bad)));
    EXPECT_TRUE(txt::fuzzy_score(string(std::string("\xff")), string(bad)));
}

TEST(Fuzzy_Tests, Threads) {
    txt::fuzzy_pattern p("fb");
    std::atomic<int> wrong{0};
    sgcl::thread a([&] {
        for (int i = 0; i < 20000; ++i) {
            if (!p.score("foo_bar")) {
                ++wrong;
            }
        }
    });
    sgcl::thread b([&] {
        for (int i = 0; i < 20000; ++i) {
            if (p.score("bar")) {
                ++wrong;
            }
        }
    });
    a.join();
    b.join();
    EXPECT_EQ(wrong.load(), 0);
}

// The audit of 2026-10-09, txt-unicode 21: the thread's buffers of a score
// stayed at the size of the largest text the thread ever scored (16 bytes a
// code point and more: 1.6 GB after one text of 100 MB). Past what the lent
// scratch keeps (256 KB) they are let go when the call ends.
TEST(Fuzzy_Tests, TheThreadsBuffersAreLetGoPastWhatTheScratchKeeps) {
    std::vector<int> large(size_t(1) << 20);
    txt::detail::fuzzy_trim(large);
    EXPECT_EQ(large.capacity(), 0u);
    std::vector<int> small(1000);
    txt::detail::fuzzy_trim(small);
    EXPECT_GE(small.capacity(), 1000u);                  // under the bound: kept for the next call
    txt::detail::FuzzyText text;
    text.keys.resize(size_t(1) << 18);
    text.at.resize(10);
    {
        txt::detail::FuzzyTrimmed trimmed(text);
    }
    EXPECT_EQ(text.keys.capacity(), 0u);
    EXPECT_GE(text.at.capacity(), 10u);
    // and the scores are the same before and after a large text went through
    txt::fuzzy_pattern pattern(string("abc"));
    auto before = pattern.score(string("xaxbxc"));
    std::string big(size_t(1) << 20, 'x');
    big += "abc";
    auto large_score = pattern.score(string(big.data(), big.size()));
    EXPECT_TRUE(large_score.has_value());
    auto found = pattern.match(string(big.data(), big.size()));
    ASSERT_TRUE(found.has_value());
    EXPECT_EQ(found->positions.size(), 3u);
    EXPECT_EQ(pattern.score(string("xaxbxc")), before);
}

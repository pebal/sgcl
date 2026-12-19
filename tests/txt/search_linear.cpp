//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The searches blind to case, to the way a text is written and by
// collation in linear time (module review txt, finding 4; DESIGN 1013):
// each compared up to the whole pattern at every place its first code point
// or element stood, so a text a^n and a pattern a^(n/2) b cost n·n/2 (a
// mebibyte of 'a' and a^1000 b: find_fold 350 ms, collator::find 3 083 ms).
// A pattern longer than eight code points now goes to the failure function
// of Knuth, Morris and Pratt once the walk's own work passes twice the
// places it passed and four patterns, one longer than eight elements of the
// collation by that function from the start; the answers are the walk's,
// held equal here by a walk of the test's own over the mapped code points
// and, for the collation, by the library's walk (short_wanted SIZE_MAX)
// against its table (short_wanted 0) on random texts.
#include <sgcl/txt/txt.h>
#include <src/txt/collate_state.h>
#include <tests/common/linearity.h>
#include <tests/types.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {
    // the text a^n and the pattern a^(n/2) b
    vector<string> worst(size_t n) {
        std::string t(n, 'a');
        std::string p(n / 2, 'a');
        p += 'b';
        return {string(t), string(p)};
    }

    const linearity::Options Search{.n = 1000, .max_n = size_t(1) << 20};

    // The walk of the test's own: every place from `i` on, the pattern
    // compared whole, then the two ends asked whether a character and a
    // combining sequence begin there (search.h's whole_here)
    size_t walk(const txt::mapped_text& t, const std::vector<char32_t>& p, size_t i) {
        const size_t n = t.points.size(), m = p.size();
        auto whole = [&](size_t k) {
            return k == 0 || k == n || (t.at[k] != t.at[k - 1] && txt::detail::opens_sequence(t.points[k]));
        };
        if (m == 0 || m > n) {
            return npos;
        }
        for (; i + m <= n; ++i) {
            bool equal = true;
            for (size_t k = 0; k < m && equal; ++k) {
                equal = t.points[i + k] == p[k];
            }
            if (equal && whole(i) && whole(i + m)) {
                return i;
            }
        }
        return npos;
    }

    // text from a small alphabet where matches, near misses, characters
    // that fold to two and marks that join the letter before are frequent
    std::string random_text(std::mt19937& rng, size_t max) {
        static const char* const pieces[] = {"a", "a", "A", "b", "s", "S", "\xC3\x9F" /* ß */,
                                             "\xCC\x81" /* U+0301 */, "\xC3\xA9" /* é */, "e", "\xE1\xBA\x9E" /* ẞ */, " "};
        std::string out;
        for (size_t i = 0, n = rng() % (max + 1); i < n; ++i) {
            out += pieces[rng() % (sizeof pieces / sizeof *pieces)];
        }
        return out;
    }

    // a pattern cut out of the text (a whole occurrence somewhere), or made up
    std::string random_pattern(std::mt19937& rng, const std::string& text) {
        if (!text.empty() && rng() % 3) {
            size_t a = rng() % text.size();
            size_t b = a + rng() % (text.size() - a + 1);
            return text.substr(a, b - a);
        }
        return random_text(rng, 24);
    }
}

TEST(SearchLinear_Tests, TheMappedSearchesAreLinear) {
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::find_fold(v[0], v[1]).has_value(); }, Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::find_normalized(v[0], v[1]).has_value(); }, Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::fold_searcher(v[1]).find(v[0]).has_value(); },
                  Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::normalized_searcher(v[1]).count(v[0]); }, Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::folded_text(v[0].as_slice()).count(v[1]); },
                  Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) {
        return txt::normalized_text(v[0].as_slice()).find(v[1]).has_value();
    }, Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::fold_matches(v[0], v[1]).count(); }, Search);
    EXPECT_LINEAR(worst, [](const vector<string>& v) { return txt::normalized_matches(v[0], v[1]).empty(); }, Search);
}

TEST(SearchLinear_Tests, TheCollatedSearchesAreLinear) {
    const txt::collator root;
    EXPECT_LINEAR(worst, [&](const vector<string>& v) { return root.find(v[0], v[1]).has_value(); }, Search);
    EXPECT_LINEAR(worst, [&](const vector<string>& v) { return root.contains(v[0], v[1]); }, Search);
    EXPECT_LINEAR(worst, [&](const vector<string>& v) { return txt::collated_text(root, v[0]).find(v[1]).has_value(); },
                  Search);
    EXPECT_LINEAR(worst, [&](const vector<string>& v) { return txt::collated_text(root, v[0]).count(v[1]); }, Search);
    EXPECT_LINEAR(worst, [&](const vector<string>& v) { return txt::collated_matches(root, v[0], v[1]).count(); },
                  Search);
}

TEST(SearchLinear_Tests, TheTableFindsWhatTheWalkFinds) {
    std::mt19937 rng(1013);
    size_t found = 0, long_patterns = 0;
    for (int round = 0; round < 3000; ++round) {
        const std::string text = random_text(rng, 60);
        const std::string pattern = random_pattern(rng, text);
        txt::folded_text ft(string(text).as_slice());
        txt::normalized_text nt(string(text).as_slice());
        const txt::fold_searcher fp{string(pattern)};
        const txt::normalized_searcher np{string(pattern)};
        const std::vector<char32_t> fpp(fp.points().begin(), fp.points().end());
        const std::vector<char32_t> npp(np.points().begin(), np.points().end());
        long_patterns += fpp.size() > txt::detail::ShortPattern;
        const size_t from = text.empty() ? 0 : rng() % (text.size() + 1);
        for (int kind = 0; kind < 2; ++kind) {
            const txt::mapped_text& t = kind ? nt.points() : ft.points();
            const std::vector<char32_t>& p = kind ? npp : fpp;
            if (p.empty()) {
                continue;
            }
            // from every place: the public find over the gate, and the
            // table alone for every length (detail::match_linear)
            for (size_t i = 0; i <= t.points.size(); ++i) {
                const size_t want = walk(t, p, i);
                ASSERT_EQ(txt::detail::match_linear(t.points.data(), t.at.data(), t.points.size(), p.data(), p.size(), i),
                          want) << text << " / " << pattern << " at " << i;
                ASSERT_EQ(txt::detail::match_from(t, p, i), want);
                found += want != npos;
            }
        }
        // the public forms agree with the walk from a byte position
        auto f = ft.find(fp, from);
        size_t w = fpp.empty() ? npos : walk(ft.points(), fpp, txt::detail::point_at(ft.points(), from));
        if (!fpp.empty()) {
            ASSERT_EQ(f ? f->pos : npos, w == npos ? npos : ft.points().at[w]) << text << " / " << pattern;
        }
        auto g = txt::find_fold(text, pattern, from);
        ASSERT_EQ(g.has_value(), f.has_value());
        if (f) {
            ASSERT_EQ(g->pos, f->pos);
            ASSERT_EQ(g->size, f->size);
        }
        ASSERT_EQ(txt::fold_matches(string(text), string(pattern)).count(), ft.count(fp));
        ASSERT_EQ(txt::normalized_matches(string(text), string(pattern)).count(), nt.count(np));
    }
    // runs that take the scan past its room, so that the rest goes to the
    // table from the place it stopped at (search.h, ScanRoom): the answer
    // still the walk's, a match before, at and after the hand-over
    for (size_t n : {40, 200, 1000}) {
        for (size_t m : {9, 20, 64}) {
            const std::string run(n, 'a');
            for (const std::string& text : {run + "b" + run, run + std::string(m, 'a') + "b", "b" + run + "ab"}) {
                txt::folded_text ft(string(text).as_slice());
                for (const std::string& pattern : {std::string(m - 1, 'a') + "b", std::string(m, 'a'), "a" + std::string(m - 1, 'b')}) {
                    const txt::fold_searcher fp{string(pattern)};
                    const std::vector<char32_t> fpp(fp.points().begin(), fp.points().end());
                    for (size_t i = 0; i <= ft.points().points.size(); ++i) {
                        ASSERT_EQ(txt::detail::match_from(ft.points(), fpp, i), walk(ft.points(), fpp, i))
                            << n << " " << m << " " << pattern << " at " << i;
                    }
                }
            }
        }
    }
    // the cases reached the long patterns and found occurrences
    EXPECT_GT(long_patterns, 500u);
    EXPECT_GT(found, 10000u);
}

TEST(SearchLinear_Tests, TheCollatedTableFindsWhatTheWalkFinds) {
    std::mt19937 rng(1013);
    const txt::collator collators[] = {
        txt::collator(),
        txt::collator(txt::strength::primary),
        txt::collator(txt::strength::secondary),
        txt::collator(txt::collator::options{.strength = txt::strength::quaternary, .punctuation = txt::punctuation::shifted}),
        txt::collator(string("cs")),
        txt::collator(string("da"), txt::strength::primary),
    };
    struct Answers {
        std::vector<size_t> finds;
        size_t count = 0;
        std::vector<std::string> matches;
        bool one_shot = false;
    };
    auto answer = [](const txt::collator& c, const std::string& text, const std::string& pattern) {
        Answers a;
        txt::collated_text t(c, string(text));
        for (size_t from = 0; from <= text.size(); ++from) {
            auto m = t.find(string_view(pattern), from);
            a.finds.push_back(m ? m->at * 1000 + m->size : npos);
        }
        a.count = t.count(string_view(pattern));
        for (auto piece : txt::collated_matches(c, string(text), string(pattern))) {
            a.matches.emplace_back(piece.as_string_view());
        }
        a.one_shot = c.contains(text, pattern);
        return a;
    };
    static const char* const pieces[] = {"a", "a", "A", "\xC3\xA1" /* á */, "a\xCC\x81", "-", " ", "c", "h", "ch",
                                         "\xC3\xA6" /* æ */, "ae", "\xC3\x9F", "ss", "b"};
    size_t long_patterns = 0, found = 0;
    for (int round = 0; round < 1200; ++round) {
        std::string text;
        for (size_t i = 0, n = rng() % 30; i < n; ++i) {
            text += pieces[rng() % (sizeof pieces / sizeof *pieces)];
        }
        std::string pattern;
        if (!text.empty() && rng() % 3) {
            size_t a = rng() % text.size();
            pattern = text.substr(a, rng() % (text.size() - a + 1));
        } else {
            for (size_t i = 0, n = rng() % 14; i < n; ++i) {
                pattern += pieces[rng() % (sizeof pieces / sizeof *pieces)];
            }
        }
        const txt::collator& c = collators[rng() % (sizeof collators / sizeof *collators)];
        txt::detail::short_wanted.store(SIZE_MAX);
        const Answers walked = answer(c, text, pattern);
        txt::detail::short_wanted.store(0);
        const Answers tabled = answer(c, text, pattern);
        txt::detail::short_wanted.store(txt::detail::CollatorState::ShortWanted);
        ASSERT_EQ(walked.finds, tabled.finds) << text << " / " << pattern;
        ASSERT_EQ(walked.count, tabled.count) << text << " / " << pattern;
        ASSERT_EQ(walked.matches, tabled.matches) << text << " / " << pattern;
        ASSERT_EQ(walked.one_shot, tabled.one_shot) << text << " / " << pattern;
        long_patterns += pattern.size() > 8;
        found += walked.count;
    }
    EXPECT_GT(long_patterns, 300u);
    EXPECT_GT(found, 500u);
}

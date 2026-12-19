//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::multi_searcher (Aho–Corasick) against the definition of a leftmost
// search written out plainly (at each place from the left, the patterns in
// order, or the longest), over random patterns and texts of a small
// alphabet; txt::replacer against Go's strings.NewReplacer
// (tools/replacer_oracle.go); and the boundaries.
#include <sgcl/txt.h>
#include <src/txt/multi_search_state.h>   // the automaton's table (the library's, DESIGN 571)
#include <tests/common/linearity.h>
#include <tests/txt/replacer_cases.h>
#include <tests/types.h>

#include <random>
#include <string>
#include <vector>

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    // The leftmost occurrence at or after `from`, written out
    bool reference_find(const std::vector<std::string>& patterns, std::string_view t, size_t from, bool longest,
                        txt::literal_match& out, bool empty_here = true) {
        // an empty pattern counts at one place: `from`, or after an empty
        // match there the start of the next code point
        size_t empty_at = from;
        if (!empty_here) {
            if (from >= t.size()) {
                return false;
            }
            empty_at = from + utf8::decode(t, from).second;
        }
        for (size_t at = from; at <= t.size(); ++at) {
            bool found = false;
            for (size_t k = 0; k < patterns.size(); ++k) {
                const auto& p = patterns[k];
                if (p.empty() && at != empty_at) {
                    continue;
                }
                if (t.substr(at, p.size()) == p) {
                    if (!found || (longest && at + p.size() > out.end)) {
                        out = txt::literal_match{k, at, at + p.size()};
                        found = true;
                        if (!longest) {
                            break;
                        }
                    }
                }
            }
            if (found) {
                return true;
            }
        }
        return false;
    }

    std::vector<txt::literal_match> reference_all(const std::vector<std::string>& patterns, std::string_view t, bool longest) {
        std::vector<txt::literal_match> out;
        size_t from = 0;
        bool empty_here = true;
        txt::literal_match m;
        while (from <= t.size() && reference_find(patterns, t, from, longest, m, empty_here)) {
            out.push_back(m);
            from = m.end;
            empty_here = m.begin != m.end;
        }
        return out;
    }

    std::vector<txt::literal_match> occurrences(const vector<txt::literal_match>& v) {
        return std::vector<txt::literal_match>(v.begin(), v.end());
    }
}

namespace sgcl::txt {
    std::ostream& operator<<(std::ostream& os, const literal_match& m) {
        return os << "{" << m.pattern << " " << m.begin << " " << m.end << "}";
    }
}

TEST(MultiSearch_Tests, Basics) {
    txt::multi_searcher s{"he", "she", "his", "hers"};
    EXPECT_EQ(s.size(), 4u);
    EXPECT_EQ(s.pattern(3), "hers");
    EXPECT_EQ(occurrences(s.all("ushers and his")), (std::vector<txt::literal_match>{{1, 1, 4}, {2, 11, 14}}));
    EXPECT_EQ(s.count("ushers and his"), 2u);
    EXPECT_TRUE(s.contains("ahe"));
    EXPECT_FALSE(s.contains("xyz"));
    EXPECT_EQ(s.find("ushers"), (txt::literal_match{1, 1, 4}));
    EXPECT_EQ(s.find("ushers", 2), (txt::literal_match{0, 2, 4}));   // "he" listed before "hers"
    EXPECT_EQ(s.find("ushers", 7), nullopt);                           // past the end
    EXPECT_EQ(s.find("ushers", 6), nullopt);                           // at the end
    txt::multi_searcher longest({"he", "she", "his", "hers"}, true);
    EXPECT_EQ(longest.find("ushers", 2), (txt::literal_match{3, 2, 6}));
    // the forms of a text
    const char* p = "she";
    EXPECT_EQ(s.find(p), (txt::literal_match{1, 0, 3}));
    EXPECT_EQ(s.count(string("hehe")), 2u);
    EXPECT_TRUE(s.contains(string("his").as_slice()));
    EXPECT_EQ(occurrences(s.all(p)).size(), 1u);
    // a copy is the same automaton
    txt::multi_searcher copy = s;
    EXPECT_EQ(copy.count("hehe"), 2u);
}

TEST(MultiSearch_Tests, Boundaries) {
    // no patterns: nothing anywhere
    txt::multi_searcher none(vector<string>{});
    EXPECT_EQ(none.size(), 0u);
    EXPECT_EQ(none.find("abc"), nullopt);
    EXPECT_EQ(none.count(""), 0u);
    EXPECT_EQ(none.replace("abc", {}), "abc");
    // an empty text
    txt::multi_searcher s{"a"};
    EXPECT_EQ(s.find(""), nullopt);
    EXPECT_TRUE(s.all("").empty());
    // a pattern of no bytes: at every code point
    txt::multi_searcher empty{""};
    EXPECT_EQ(occurrences(empty.all("aż")), (std::vector<txt::literal_match>{{0, 0, 0}, {0, 1, 1}, {0, 3, 3}}));
    EXPECT_EQ(empty.count(""), 1u);
    // first listed against longest at one place
    txt::multi_searcher first{"a", "ab"};
    EXPECT_EQ(first.find("ab"), (txt::literal_match{0, 0, 1}));
    txt::multi_searcher both({"a", "ab"}, true);
    EXPECT_EQ(both.find("ab"), (txt::literal_match{1, 0, 2}));
    txt::multi_searcher with_empty{"", "a"};
    EXPECT_EQ(with_empty.find("a"), (txt::literal_match{0, 0, 0}));
    txt::multi_searcher empty_later{"a", ""};
    EXPECT_EQ(empty_later.find("ba"), (txt::literal_match{1, 0, 0}));
    EXPECT_EQ(empty_later.find("ab"), (txt::literal_match{0, 0, 1}));
    // the same pattern twice: the first index
    txt::multi_searcher twice{"x", "x"};
    EXPECT_EQ(twice.find("x"), (txt::literal_match{0, 0, 1}));
    // all 256 bytes, NUL among them
    vector<string> bytes;
    for (int b = 0; b < 256; ++b) {
        bytes.push_back(string(std::string(1, char(b))));
    }
    txt::multi_searcher every(bytes);
    std::string all_bytes;
    for (int b = 255; b >= 0; --b) {
        all_bytes += char(b);
    }
    auto found = every.all(string(all_bytes));
    ASSERT_EQ(found.size(), 256u);
    EXPECT_EQ(found[0].pattern, 255u);
    EXPECT_EQ(found[255].pattern, 0u);
    // a long pattern, longer than the text
    txt::multi_searcher long_one{string(std::string(1000, 'a'))};
    EXPECT_EQ(long_one.find(string(std::string(999, 'a'))), nullopt);
    EXPECT_EQ(long_one.count(string(std::string(2500, 'a'))), 2u);
    // from in the middle of an occurrence
    txt::multi_searcher abc{"abc"};
    EXPECT_EQ(abc.find("abcabc", 1), (txt::literal_match{0, 3, 6}));
}

// Against the definition, over random sets of patterns and texts of an
// alphabet of three letters, where occurrences overlap and nest; patterns
// of one byte (the single-byte path), of several, with empty ones
TEST(MultiSearch_Tests, AsTheDefinition) {
    std::mt19937_64 rng(11);
    const char* alphabet = "abc";
    auto word = [&](size_t max) {
        std::string w;
        size_t n = rng() % (max + 1);
        for (size_t i = 0; i < n; ++i) {
            w += alphabet[rng() % 3];
        }
        return w;
    };
    size_t total = 0;
    for (int round = 0; round < 6000; ++round) {
        std::vector<std::string> patterns;
        size_t n = 1 + rng() % 8;
        int shape = round % 3;
        for (size_t k = 0; k < n; ++k) {
            std::string w = shape == 0 ? std::string(1, alphabet[rng() % 3]) : word(shape == 1 ? 6 : 3);
            if (w.empty() && rng() % 3) {
                w = "a";
            }
            patterns.push_back(w);
        }
        vector<string> ps;
        for (auto& p : patterns) {
            ps.push_back(string(p));
        }
        bool longest = round % 2;
        txt::multi_searcher s(ps, longest);
        std::string t = word(60);
        string subject(t);
        auto want = reference_all(patterns, t, longest);
        ASSERT_EQ(occurrences(s.all(subject)), want) << "round " << round << " text " << t;
        ASSERT_EQ(s.count(subject), want.size());
        ASSERT_EQ(s.contains(subject), !want.empty());
        size_t from = t.empty() ? 0 : rng() % (t.size() + 1);
        txt::literal_match m;
        bool any = reference_find(patterns, t, from, longest, m);
        auto got = s.find(subject, from);
        ASSERT_EQ(got.has_value(), any) << round;
        if (any) {
            ASSERT_EQ(*got, m) << round;
        }
        total += want.size();
    }
    EXPECT_GT(total, 50000u);
}

TEST(Replacer_Tests, AsGo) {
    for (const auto& c : oracle::ReplacerCases) {
        vector<pair<string, string>> pairs;
        for (size_t k = 0; c.pairs[k]; k += 2) {
            pairs.push_back({string(c.pairs[k]), string(c.pairs[k + 1])});
        }
        txt::replacer r(pairs);
        ASSERT_EQ(text(r.replace(c.text)), std::string(c.want)) << c.text;
    }
}

TEST(Replacer_Tests, Forms) {
    txt::replacer html{{"&", "&amp;"}, {"<", "&lt;"}, {">", "&gt;"}, {"\"", "&quot;"}};
    EXPECT_EQ(html.size(), 4u);
    EXPECT_EQ(html.replace("a < b && \"c\" > d"), "a &lt; b &amp;&amp; &quot;c&quot; &gt; d");
    EXPECT_EQ(html.replace(""), "");
    EXPECT_EQ(html.replace("plain"), "plain");
    const char* p = "<";
    EXPECT_EQ(html.replace(p), "&lt;");
    EXPECT_EQ(html.replace(string("&")), "&amp;");
    // what is put in is not searched again
    txt::replacer swap{{"a", "b"}, {"b", "a"}};
    EXPECT_EQ(swap.replace("abba"), "baab");
    // an empty old text: at every place no other is
    txt::replacer between{{"", "|"}};
    EXPECT_EQ(between.replace("ab"), "|a|b|");
    EXPECT_EQ(between.replace(""), "|");
    EXPECT_EQ(between.replace("ż"), "|ż|");   // a code point at a time
    txt::replacer words{{"{name}", "Ola"}, {"{city}", "Kraków"}};
    EXPECT_EQ(words.replace("{name} z {city}, {name}!"), "Ola z Kraków, Ola!");
    txt::replacer none(vector<pair<string, string>>{});
    EXPECT_EQ(none.replace("abc"), "abc");
    // multi_searcher::replace: a pattern with no text in `with` puts nothing
    txt::multi_searcher s{"x", "y"};
    EXPECT_EQ(s.replace("axbyc", {string("1")}), "a1bc");
}

// Many threads search with one automaton at once
TEST(MultiSearch_Tests, Threads) {
    txt::multi_searcher s{"needle", "pin", "thread"};
    std::atomic<int> wrong{0};
    sgcl::thread a([&] {
        for (int i = 0; i < 5000; ++i) {
            if (s.count("a needle and a pin, a thread") != 3) {
                ++wrong;
            }
        }
    });
    sgcl::thread b([&] {
        for (int i = 0; i < 5000; ++i) {
            if (s.find("hay pin")->begin != 4) {
                ++wrong;
            }
        }
    });
    a.join();
    b.join();
    EXPECT_EQ(wrong.load(), 0);
}

// The table grows a state at a time while it is built; what the searcher
// keeps is its entries and no more (the review of 2026-10-10): 1 + 3 + 1 + 1
// states of 6 classes, 36 entries, where the growth by doubling left 48.
TEST(MultiSearch_Tests, TheTableKeepsNoMoreThanItsEntries) {
    vector<string> ps;
    for (const char* p : {"abc", "abd", "x"}) {
        ps.push_back(string(p));
    }
    auto d = txt::detail::build_multi_search(ps, false);
    // the room a managed vector made at once for n elements has: n rounded
    // up to the allocator's size class (the tables are managed, DESIGN 886)
    auto room_for = []<class T>(const vector<T>& v) {
        vector<T> fresh;
        fresh.reserve(v.size());
        return fresh.capacity();
    };
    EXPECT_EQ(d->next.size(), 36u);
    EXPECT_EQ(d->next.capacity(), room_for(d->next));
    EXPECT_EQ(d->output.capacity(), room_for(d->output));
    EXPECT_EQ(d->depth.capacity(), room_for(d->depth));
    // the ends no pattern goes on from: abc, abd and x (not the root, a, ab)
    EXPECT_EQ(d->leaf.size(), d->depth.size());
    EXPECT_EQ(d->leaf.capacity(), room_for(d->leaf));
    EXPECT_EQ(std::count(d->leaf.begin(), d->leaf.end(), uint8_t(1)), 3);
}

// The table is built in place since the audit of 2026-10-09 (txt-unicode
// 10): the trie's edges written into the table itself and the failures
// filling its gaps, without a second table of states × classes beside it.
// Many classes and deep patterns, against the definition.
TEST(MultiSearch_Tests, TheTableBuiltInPlaceAsTheDefinition) {
    std::mt19937_64 rng(10);
    const char* alphabet = "abcdefghijklmnopqrst";
    auto word = [&](size_t letters, size_t max) {
        std::string w;
        size_t n = 1 + rng() % max;
        for (size_t i = 0; i < n; ++i) {
            w += alphabet[rng() % letters];
        }
        return w;
    };
    for (int round = 0; round < 400; ++round) {
        size_t letters = 2 + rng() % 19;
        std::vector<std::string> patterns;
        size_t n = 1 + rng() % 40;
        for (size_t k = 0; k < n; ++k) {
            patterns.push_back(word(letters, 1 + rng() % 9));
        }
        vector<string> ps;
        for (auto& p : patterns) {
            ps.push_back(string(p));
        }
        bool longest = round % 2;
        txt::multi_searcher s(ps, longest);
        std::string t = word(letters, 300);
        string subject(t);
        auto want = reference_all(patterns, t, longest);
        ASSERT_EQ(occurrences(s.all(subject)), want) << "round " << round;
        ASSERT_EQ(s.count(subject), want.size());
    }
}

// The classes of the bytes were a uint8_t counted from 1 (the memory survey's
// side finding, close-txt): patterns that use all 256 byte values gave the
// 256th distinct byte class 0, a byte of no pattern, and the classes after
// it collided with the first ones. Every byte value one pattern of its own,
// then two-byte patterns over the highest bytes, against the definition.
TEST(MultiSearch_Tests, EveryByteValueIsAClassOfItsOwn) {
    std::vector<std::string> patterns;
    for (int b = 0; b < 256; ++b) {
        patterns.push_back(std::string(1, char(b)));
    }
    patterns.push_back(std::string("\xFF\xFE"));
    vector<string> ps;
    for (auto& p : patterns) {
        ps.push_back(string(std::string_view(p)));
    }
    auto d = txt::detail::build_multi_search(ps, false);
    EXPECT_EQ(d->classes, 257u);
    for (int b = 0; b < 256; ++b) {
        EXPECT_EQ(d->class_of[b], uint32_t(b + 1)) << b;
    }
    std::string t;
    for (int b = 255; b >= 0; --b) {
        t += char(b);
    }
    for (bool longest : {false, true}) {
        txt::multi_searcher s(ps, longest);
        string subject{std::string_view(t)};
        EXPECT_EQ(occurrences(s.all(subject)), reference_all(patterns, t, longest)) << longest;
    }
    // a byte of no pattern among them: patterns of the byte values but 'x'
    std::vector<std::string> all_but_x;
    vector<string> qs;
    for (int b = 0; b < 256; ++b) {
        if (b != 'x') {
            all_but_x.push_back(std::string(1, char(b)) + "y");
            qs.push_back(string(std::string_view(all_but_x.back())));
        }
    }
    txt::multi_searcher q(qs);
    const std::string u = "xyxy\xFFyx\x01yy";
    EXPECT_EQ(occurrences(q.all(string(std::string_view(u)))), reference_all(all_but_x, u, false));
}

// Past 128 KiB of rows and 8 bytes a pattern byte the deeper states keep
// their edges sparse (close-txt T6: a dense row of 4 bytes a class for every
// state was 1 KB a pattern byte over patterns of every byte value). Random
// patterns over all 256 byte values, deep enough that most states are past
// the dense rows, against the definition; the automaton's states, its dense
// rows and what it keeps a state.
TEST(MultiSearch_Tests, SparseStatesAsTheDefinition) {
    std::mt19937_64 rng(6);
    std::vector<std::string> patterns;
    for (int k = 0; k < 64; ++k) {
        std::string p;
        size_t n = 1 + rng() % 200;
        for (size_t i = 0; i < n; ++i) {
            p += char(rng() % 256);
        }
        patterns.push_back(p);
    }
    // patterns that share prefixes, so that the failures go deep
    for (int k = 0; k < 64; ++k) {
        patterns.push_back(patterns[size_t(k)].substr(0, patterns[size_t(k)].size() / 2) + char(rng() % 256));
    }
    vector<string> ps;
    for (auto& p : patterns) {
        ps.push_back(string(std::string_view(p)));
    }
    auto d = txt::detail::build_multi_search(ps, false);
    EXPECT_LT(d->dense, d->states) << "the test no longer reaches the sparse states";
    EXPECT_EQ(d->next.size(), size_t(d->dense) * d->classes);
    size_t total = 0;
    for (auto& p : patterns) {
        total += p.size();
    }
    EXPECT_LE(d->next.size() * 4, std::max<size_t>(txt::detail::DenseRowsFloor, txt::detail::DenseRowsPerByte * total));
    for (bool longest : {false, true}) {
        txt::multi_searcher s(ps, longest);
        for (int round = 0; round < 20; ++round) {
            // a text of pieces of the patterns and of noise
            std::string t;
            while (t.size() < 4000) {
                if (rng() % 2) {
                    const std::string& p = patterns[rng() % patterns.size()];
                    size_t a = rng() % (p.size() + 1);
                    t += p.substr(a, rng() % (p.size() - a + 1));
                } else {
                    t += char(rng() % 256);
                }
            }
            string subject{std::string_view(t)};
            ASSERT_EQ(occurrences(s.all(subject)), reference_all(patterns, t, longest)) << round << " " << longest;
        }
    }
}

// Long runs of a letter inside long patterns of it, beside short and empty
// ones and two-byte code points: many occurrences found while a longer one
// is still being read (more than the eight kept in place: the vector they
// move to, and its moves down), against the definition (close-txt2)
TEST(MultiSearch_Tests, OccurrencesInsideLongerOnesAsTheDefinition) {
    std::mt19937_64 rng(12);
    const char* pieces[] = {"a", "a", "a", "b", "\xc3\xa9"};
    auto word = [&](size_t max) {
        std::string w;
        size_t n = rng() % (max + 1);
        for (size_t i = 0; i < n; ++i) {
            w += pieces[rng() % 5];
        }
        return w;
    };
    for (int round = 0; round < 3000; ++round) {
        std::vector<std::string> patterns;
        size_t n = 1 + rng() % 6;
        for (size_t k = 0; k < n; ++k) {
            switch (rng() % 4) {
            case 0: patterns.push_back(""); break;
            case 1: patterns.push_back(std::string(1 + rng() % 40, 'a') + (rng() % 2 ? "b" : "")); break;
            default: patterns.push_back(word(3)); break;
            }
        }
        vector<string> ps;
        for (auto& p : patterns) {
            ps.push_back(string(p));
        }
        bool longest = round % 2;
        txt::multi_searcher s(ps, longest);
        std::string t = round % 3 ? std::string(rng() % 100, 'a') + word(20) + std::string(rng() % 100, 'a') : word(200);
        string subject(t);
        auto want = reference_all(patterns, t, longest);
        ASSERT_EQ(occurrences(s.all(subject)), want) << "round " << round << " text " << t;
        ASSERT_EQ(s.count(subject), want.size());
    }
}

// all(), count() and replace() read the text once: a search per match
// started over from the match's end and read on to the longest pattern's
// length, n x the longest beside an empty pattern or one of a byte (the
// multi_search fuzzing's timeout of close-txt: 101 821 bytes, 23 s in the
// fuzzing build, 0.16 s now; the input is a seed,
// large-regression-empty-beside-long). A run of n bytes
// and a pattern of the run's letter longer than it, 4 times n must take
// about 4 times as long, not 16 (close-txt2)
TEST(MultiSearch_Tests, AllIsLinearBesideALongPattern) {
    struct Input {
        txt::multi_searcher searcher;
        string text;
    };
    for (bool longest : {true, false}) {
        for (const char* other : {"", "x"}) {
            for (int what = 0; what < 3; ++what) {
                auto gen = [&](size_t n) {
                    std::string run;
                    for (size_t i = 0; i < n; ++i) {
                        run += other[0] == 'x' && i % 2 ? 'x' : 'a';
                    }
                    std::string pattern = run + "b";   // read along the whole run, never found
                    return Input{txt::multi_searcher({string(pattern), string(other)}, longest), string(run)};
                };
                auto work = [&](const Input& in) -> size_t {
                    if (what == 0) {
                        return in.searcher.all(in.text).size();
                    }
                    if (what == 1) {
                        return in.searcher.count(in.text);
                    }
                    return in.searcher.replace(in.text, {string("1"), string("2")}).size();
                };
                SCOPED_TRACE(std::string("longest ") + (longest ? "1" : "0") + " other '" + other + "' what " + std::to_string(what));
                EXPECT_LINEAR(gen, work, linearity::Options{.n = 1000, .max_n = size_t(1) << 18});
            }
        }
    }
}

// The skip to the next start byte, sixteen bytes a step (src/core/detail/
// text_simd.h): two or three start bytes by compares, four and more by the
// class's nibble tables, every pattern one byte by the same class. Long
// texts of a filler no pattern begins with, the occurrences at every place
// around the blocks of 16 and 64 bytes
TEST(MultiSearch_Tests, SkipsOverLongTextsAsTheDefinition) {
    std::mt19937_64 rng(14);
    const char* alphabet = "abcdefgh";
    size_t total = 0;
    for (int round = 0; round < 3000; ++round) {
        size_t letters = 2 + round % 7;   // 2 to 8 start bytes
        std::vector<std::string> patterns;
        size_t n = 1 + rng() % 8;
        bool single = round % 5 == 0;
        for (size_t k = 0; k < n; ++k) {
            std::string w(single ? 1 : 1 + rng() % 4, 'a');
            for (char& c : w) {
                c = alphabet[rng() % letters];
            }
            patterns.push_back(w);
        }
        vector<string> ps;
        for (auto& p : patterns) {
            ps.push_back(string(p));
        }
        bool longest = round % 2;
        txt::multi_searcher s(ps, longest);
        std::string t(rng() % 300, 'z');
        for (char& c : t) {
            unsigned r = unsigned(rng() % 100);
            c = r < 3 ? alphabet[rng() % letters] : r < 6 ? char(0x80 + rng() % 0x40) : char('i' + rng() % 17);
        }
        string subject(t);
        auto want = reference_all(patterns, t, longest);
        ASSERT_EQ(occurrences(s.all(subject)), want) << "round " << round << " text " << t;
        ASSERT_EQ(s.count(subject), want.size());
        size_t from = t.empty() ? 0 : rng() % (t.size() + 1);
        txt::literal_match m;
        bool any = reference_find(patterns, t, from, longest, m);
        auto got = s.find(subject, from);
        ASSERT_EQ(got.has_value(), any) << round;
        if (any) {
            ASSERT_EQ(*got, m) << round;
        }
        total += want.size();
    }
    EXPECT_GT(total, 3000u);
}

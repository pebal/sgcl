//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt diff, patch and merge: apply_patch against /usr/bin/patch and merge3
// against git merge-file over the cases of tests/txt/diff_vectors.h
// (tools/diff_vectors.py, which also checks unified_diff through patch(1));
// edit scripts that rebuild the new text and, by Myers, are shortest (a
// dynamic program here); then the formats, the options and the boundaries.
// unified_diff's patches applied by /usr/bin/patch and by git apply, live,
// over the vectors' pairs of texts and the forms that break a reader of
// patches (inventory 1273, txt.6).
#include <tests/types.h>
#include <tests/txt/diff_vectors.h>
#include <tests/common/linearity.h>
#include <tests/common/temp_dir.h>
#include <src/txt/detail/diff.h>
#include <src/txt/detail/diff_budget.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>

#include <chrono>
#include <cmath>
#include <random>
#include <string>
#include <vector>

namespace {
    string s(const char* t) {
        return string(t);
    }

    std::string str(const string& t) {
        return std::string(t.as_string_view());
    }

    // the new text rebuilt from the old one and the edits, which must cover
    // both texts in order
    std::string rebuild(const std::string& a, const std::string& b, const vector<txt::diff_edit>& edits, bool& ok) {
        std::string out;
        size_t pa = 0, pb = 0;
        ok = true;
        for (const auto& e : edits) {
            ok = ok && e.old_begin == pa && e.new_begin == pb && e.old_begin <= e.old_end && e.new_begin <= e.new_end;
            switch (e.kind) {
                case txt::diff_kind::equal:
                    ok = ok && a.substr(e.old_begin, e.old_end - e.old_begin) == b.substr(e.new_begin, e.new_end - e.new_begin);
                    out += a.substr(e.old_begin, e.old_end - e.old_begin);
                    break;
                case txt::diff_kind::insert:
                    ok = ok && e.old_begin == e.old_end;
                    out += b.substr(e.new_begin, e.new_end - e.new_begin);
                    break;
                case txt::diff_kind::remove:
                    ok = ok && e.new_begin == e.new_end;
                    break;
            }
            pa = e.old_end;
            pb = e.new_end;
        }
        ok = ok && pa == a.size() && pb == b.size();
        return out;
    }

    std::vector<std::string> lines(const std::string& t) {
        std::vector<std::string> out;
        size_t b = 0;
        while (b < t.size()) {
            size_t e = t.find('\n', b);
            e = e == std::string::npos ? t.size() : e + 1;
            out.push_back(t.substr(b, e - b));
            b = e;
        }
        return out;
    }

    size_t lcs(const std::vector<std::string>& a, const std::vector<std::string>& b) {
        std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
        for (size_t i = 0; i < a.size(); ++i) {
            for (size_t j = 0; j < b.size(); ++j) {
                cur[j + 1] = a[i] == b[j] ? prev[j] + 1 : std::max(prev[j + 1], cur[j]);
            }
            std::swap(prev, cur);
        }
        return prev[b.size()];
    }

    const char* const Words[] = {"alpha", "beta", "gamma", "x", "", "  indented", "}", "{", "ąę"};

    std::string random_text(std::mt19937& g, size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += Words[g() % 9];
            t += '\n';
        }
        if (!t.empty() && g() % 5 == 0) {
            t.pop_back();
        }
        return t;
    }

    std::string mutate(std::mt19937& g, const std::string& t) {
        std::vector<std::string> ls = lines(t);
        for (int k = int(g() % 6); k > 0; --k) {
            size_t at = ls.empty() ? 0 : g() % (ls.size() + 1);
            switch (g() % 3) {
                case 0:
                    ls.insert(ls.begin() + long(at), std::string(Words[g() % 9]) + "\n");
                    break;
                case 1:
                    if (!ls.empty()) {
                        ls.erase(ls.begin() + long(std::min(at, ls.size() - 1)));
                    }
                    break;
                default:
                    if (!ls.empty()) {
                        ls[std::min(at, ls.size() - 1)] = std::string(Words[g() % 9]) + "!\n";
                    }
            }
        }
        std::string out;
        for (auto& l : ls) {
            out += l;
        }
        if (!out.empty() && out.back() == '\n' && g() % 8 == 0) {
            out.pop_back();
        }
        if (!out.empty() && out.back() != '\n' && g() % 2 == 0) {
            out += '\n';
        }
        return out;
    }
}

TEST(Diff_Tests, PatchVectors) {
    size_t n = 0;
    for (const auto& v : PatchVectors) {
        auto r = txt::apply_patch(s(v.text), s(v.patch), {.fuzz = v.fuzz, .reverse = v.reverse});
        if (v.result == nullptr) {
            EXPECT_FALSE(r.has_value()) << v.patch << "\non\n" << v.text << "\ngave\n" << (r ? str(*r) : "");
        } else {
            ASSERT_TRUE(r.has_value()) << v.patch << "\non\n" << v.text << "\n" << r.error().message().c_str();
            EXPECT_EQ(str(*r), v.result) << v.patch << "\non\n" << v.text;
        }
        ++n;
    }
    EXPECT_GT(n, 300u);
}

TEST(Diff_Tests, MergeVectors) {
    size_t n = 0;
    for (const auto& v : MergeVectors) {
        auto m = txt::merge3(s(v.base), s(v.ours), s(v.theirs), {.diff3 = v.diff3});
        EXPECT_EQ(str(m.text), v.merged) << "base\n" << v.base << "\nours\n" << v.ours << "\ntheirs\n" << v.theirs;
        EXPECT_EQ(m.conflicts, v.conflicts);
        ++n;
    }
    EXPECT_GT(n, 350u);
}

TEST(Diff_Tests, ScriptsRebuildAndMyersIsShortest) {
    std::mt19937 g(2026);
    for (int round = 0; round < 600; ++round) {
        std::string a = random_text(g, g() % 30);
        std::string b = round % 4 == 0 ? random_text(g, g() % 30) : mutate(g, a);
        for (auto alg : {txt::diff_algorithm::myers, txt::diff_algorithm::patience}) {
            auto edits = txt::diff_lines(string(a), string(b), {.algorithm = alg});
            bool ok;
            EXPECT_EQ(rebuild(a, b, edits, ok), b);
            EXPECT_TRUE(ok) << a << "\n--\n" << b;
            size_t changed = 0;
            for (const auto& e : edits) {
                if (e.kind == txt::diff_kind::remove) {
                    changed += lines(a.substr(e.old_begin, e.old_end - e.old_begin)).size();
                } else if (e.kind == txt::diff_kind::insert) {
                    changed += lines(b.substr(e.new_begin, e.new_end - e.new_begin)).size();
                }
                // runs alternate: no two edits of the same kind in a row
            }
            for (size_t k = 1; k < edits.size(); ++k) {
                EXPECT_FALSE(edits[k].kind == edits[k - 1].kind);
            }
            auto la = lines(a), lb = lines(b);
            if (alg == txt::diff_algorithm::myers) {
                EXPECT_EQ(changed, la.size() + lb.size() - 2 * lcs(la, lb)) << a << "\n--\n" << b;
            }
            // the unified diff of the two applied to a gives b
            auto patch = txt::unified_diff(string(a), string(b), {.algorithm = alg});
            if (a == b) {
                EXPECT_TRUE(patch.empty());
                continue;
            }
            auto back = txt::apply_patch(string(a), patch, {.fuzz = 0});
            ASSERT_TRUE(back.has_value()) << str(patch);
            EXPECT_EQ(str(*back), b) << str(patch);
            auto undo = txt::apply_patch(string(b), patch, {.fuzz = 0, .reverse = true});
            ASSERT_TRUE(undo.has_value()) << str(patch);
            EXPECT_EQ(str(*undo), a) << str(patch);
        }
    }
}

TEST(Diff_Tests, Lines) {
    auto e = txt::diff_lines(s("a\nb\nc\n"), s("a\nx\nc\n"));
    ASSERT_EQ(e.size(), 4u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::equal);
    EXPECT_EQ(e[0].old_end, 2u);
    EXPECT_EQ(e[1].kind, txt::diff_kind::remove);
    EXPECT_EQ(e[1].old_begin, 2u);
    EXPECT_EQ(e[1].old_end, 4u);
    EXPECT_EQ(e[2].kind, txt::diff_kind::insert);
    EXPECT_EQ(e[2].new_begin, 2u);
    EXPECT_EQ(e[2].new_end, 4u);
    EXPECT_EQ(e[3].kind, txt::diff_kind::equal);
    // the same texts: one equal run; empty texts: no run
    e = txt::diff_lines(s("a\nb\n"), s("a\nb\n"));
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::equal);
    EXPECT_EQ(e[0].new_end, 4u);
    EXPECT_TRUE(txt::diff_lines(s(""), s("")).empty());
    e = txt::diff_lines(s(""), s("a\nb"));
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::insert);
    EXPECT_EQ(e[0].new_end, 3u);
    e = txt::diff_lines(s("a\nb"), s(""));
    ASSERT_EQ(e.size(), 1u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::remove);
    // a last line without its line feed is another line than with it
    e = txt::diff_lines(s("a\nb"), s("a\nb\n"));
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[1].kind, txt::diff_kind::remove);
    EXPECT_EQ(e[2].kind, txt::diff_kind::insert);
    // an insertion among equal lines slides down to the canonical place
    e = txt::diff_lines(s("a\nb\n"), s("a\nb\nb\n"));
    ASSERT_EQ(e.size(), 2u);
    EXPECT_EQ(e[1].kind, txt::diff_kind::insert);
    EXPECT_EQ(e[1].new_begin, 4u);
    // CR LF lines compare whole
    e = txt::diff_lines(s("a\r\nb\r\n"), s("a\r\nc\r\n"));
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0].old_end, 3u);
}

TEST(Diff_Tests, WordsAndChars) {
    string a = s("the quick brown fox"), b = s("the slow brown  fox!");
    auto e = txt::diff_words(a, b);
    bool ok;
    EXPECT_EQ(rebuild(str(a), str(b), e, ok), str(b));
    EXPECT_TRUE(ok);
    std::string removed, inserted;
    for (const auto& x : e) {
        if (x.kind == txt::diff_kind::remove) {
            removed += str(a).substr(x.old_begin, x.old_end - x.old_begin) + "|";
        } else if (x.kind == txt::diff_kind::insert) {
            inserted += str(b).substr(x.new_begin, x.new_end - x.new_begin) + "|";
        }
    }
    EXPECT_EQ(removed, "quick| |");
    EXPECT_EQ(inserted, "slow|  |!|");
    // words of letters beyond ASCII stay whole; code points never split
    e = txt::diff_words(s("zażółć gęślą"), s("zażółć jaźń"));
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[1].old_begin, 11u);
    EXPECT_EQ(e[1].old_end, 19u);
    e = txt::diff_chars(s("kąt"), s("kot"));
    ASSERT_EQ(e.size(), 4u);
    EXPECT_EQ(e[1].kind, txt::diff_kind::remove);
    EXPECT_EQ(e[1].old_end - e[1].old_begin, 2u);
    EXPECT_EQ(e[2].new_end - e[2].new_begin, 1u);
    // invalid UTF-8 still covered byte for byte
    std::string bad = "a\xC3\xFF\xE2\x82";
    e = txt::diff_chars(string(bad), s("a"));
    EXPECT_EQ(rebuild(bad, "a", e, ok), "a");
    EXPECT_TRUE(ok);
    e = txt::diff_words(string(bad), s("b"));
    EXPECT_EQ(rebuild(bad, "b", e, ok), "b");
    EXPECT_TRUE(ok);
}

TEST(Diff_Tests, Patience) {
    // patience keeps the unique lines (the functions) aligned where Myers
    // matches the braces
    std::string a = "int f()\n{\n    return 1;\n}\n\nint g()\n{\n    return 2;\n}\n";
    std::string b = "int g()\n{\n    return 2;\n}\n\nint f()\n{\n    return 1;\n}\n\nint h()\n{\n    return 3;\n}\n";
    for (auto alg : {txt::diff_algorithm::myers, txt::diff_algorithm::patience}) {
        auto e = txt::diff_lines(string(a), string(b), {.algorithm = alg});
        bool ok;
        EXPECT_EQ(rebuild(a, b, e, ok), b);
        EXPECT_TRUE(ok);
    }
    // no unique line: Myers' answer
    auto p = txt::diff_lines(s("x\nx\ny\ny\n"), s("y\ny\nx\nx\n"), {.algorithm = txt::diff_algorithm::patience});
    auto m = txt::diff_lines(s("x\nx\ny\ny\n"), s("y\ny\nx\nx\n"));
    ASSERT_EQ(p.size(), m.size());
    for (size_t k = 0; k < p.size(); ++k) {
        EXPECT_EQ(p[k].kind, m[k].kind);
        EXPECT_EQ(p[k].old_begin, m[k].old_begin);
        EXPECT_EQ(p[k].new_begin, m[k].new_begin);
    }
    // patience aligns the unique lines: "f" moved down shows as one block
    auto e = txt::diff_lines(s("f\na\nb\nc\n"), s("a\nb\nc\nf\n"), {.algorithm = txt::diff_algorithm::patience});
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::remove);
    EXPECT_EQ(e[2].kind, txt::diff_kind::insert);
}

TEST(Diff_Tests, IgnoreWhitespace) {
    auto e = txt::diff_lines(s("a b\n  c\nd\n"), s("a  b\nc\t\nD\n"), {.ignore_whitespace = true});
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0].kind, txt::diff_kind::equal);
    EXPECT_EQ(e[0].old_end, 8u);     // "a b\n  c\n"
    EXPECT_EQ(e[0].new_end, 8u);     // "a  b\nc\t\n"
    EXPECT_EQ(e[1].kind, txt::diff_kind::remove);
    // words: only white space between them differs
    auto w = txt::diff_words(s("a b"), s("a   b"), {.ignore_whitespace = true});
    ASSERT_EQ(w.size(), 1u);
    EXPECT_EQ(w[0].kind, txt::diff_kind::equal);
    // a unified diff that ignores white space is empty for such texts
    EXPECT_TRUE(txt::unified_diff(s("a b\n"), s("a  b \n"), {.ignore_whitespace = true}).empty());
}

TEST(Diff_Tests, UnifiedFormat) {
    EXPECT_EQ(str(txt::unified_diff(s("a\nb\nc\nd\ne\nf\ng\nh\n"), s("a\nb\nc\nD\ne\nf\ng\nh\n"))),
              "--- a\n+++ b\n@@ -1,7 +1,7 @@\n a\n b\n c\n-d\n+D\n e\n f\n g\n");
    // names; no context: ranges of no lines name the line before
    EXPECT_EQ(str(txt::unified_diff(s("a\nb\nc\n"), s("a\nc\n"), {.context = 0, .old_name = s("x/f"), .new_name = s("y/f")})),
              "--- x/f\n+++ y/f\n@@ -2 +1,0 @@\n-b\n");
    EXPECT_EQ(str(txt::unified_diff(s("a\nc\n"), s("a\nb\nc\n"), {.context = 0})), "--- a\n+++ b\n@@ -1,0 +2 @@\n+b\n");
    // from and to an empty text
    EXPECT_EQ(str(txt::unified_diff(s(""), s("a\n"))), "--- a\n+++ b\n@@ -0,0 +1 @@\n+a\n");
    EXPECT_EQ(str(txt::unified_diff(s("a\nb\n"), s(""))), "--- a\n+++ b\n@@ -1,2 +0,0 @@\n-a\n-b\n");
    // a last line without its line feed
    EXPECT_EQ(str(txt::unified_diff(s("a\nb"), s("a\nb\n"))),
              "--- a\n+++ b\n@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+b\n");
    EXPECT_EQ(str(txt::unified_diff(s("a"), s("b"))),
              "--- a\n+++ b\n@@ -1 +1 @@\n-a\n\\ No newline at end of file\n+b\n\\ No newline at end of file\n");
    // changes closer than twice the context share a hunk; farther apart, two
    std::string base;
    for (int i = 0; i < 20; ++i) {
        base += std::to_string(i) + "\n";
    }
    std::string near = base, far = base;
    near.replace(near.find("5\n"), 2, "five\n");
    near.replace(near.find("11\n"), 3, "eleven\n");
    far.replace(far.find("2\n"), 2, "two\n");
    far.replace(far.find("15\n"), 3, "fifteen\n");
    std::string p1 = str(txt::unified_diff(string(base), string(near)));
    std::string p2 = str(txt::unified_diff(string(base), string(far)));
    auto count = [](const std::string& p) {
        size_t n = 0;
        for (size_t at = p.find("@@ -"); at != std::string::npos; at = p.find("@@ -", at + 1)) {
            ++n;
        }
        return n;
    };
    EXPECT_EQ(count(p1), 1u);
    EXPECT_EQ(count(p2), 2u);
    EXPECT_NE(p2.find("@@ -13,7 +13,7 @@"), std::string::npos);
    // equal texts
    EXPECT_TRUE(txt::unified_diff(s("a\n"), s("a\n")).empty());
    EXPECT_TRUE(txt::unified_diff(s(""), s("")).empty());
}

TEST(Diff_Tests, ApplyPatch) {
    string text = s("one\ntwo\nthree\nfour\nfive\nsix\nseven\n");
    string patch = s("--- a\n+++ b\n@@ -2,3 +2,3 @@\n two\n-three\n+THREE\n four\n");
    EXPECT_EQ(str(*txt::apply_patch(text, patch)), "one\ntwo\nTHREE\nfour\nfive\nsix\nseven\n");
    // at an offset
    EXPECT_EQ(str(*txt::apply_patch(s("zero\n") + text, patch)), "zero\none\ntwo\nTHREE\nfour\nfive\nsix\nseven\n");
    // a context line changed: fuzz 1 applies it, fuzz 0 does not
    string changed = s("one\nTWO\nthree\nfour\nfive\nsix\nseven\n");
    EXPECT_EQ(str(*txt::apply_patch(changed, patch)), "one\nTWO\nTHREE\nfour\nfive\nsix\nseven\n");
    auto r = txt::apply_patch(changed, patch, {.fuzz = 0});
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().hunk(), 1u);
    EXPECT_EQ(r.error().line(), 3u);
    // reversed
    EXPECT_EQ(str(*txt::apply_patch(s("one\ntwo\nTHREE\nfour\n"), patch, {.reverse = true})), "one\ntwo\nthree\nfour\n");
    // without the file lines, and two hunks, the second shifted by the first
    string two = s("@@ -1,2 +1,3 @@\n one\n+one and a half\n two\n@@ -6,2 +7,2 @@\n six\n-seven\n+SEVEN\n");
    EXPECT_EQ(str(*txt::apply_patch(text, two)), "one\none and a half\ntwo\nthree\nfour\nfive\nsix\nSEVEN\n");
    // a hunk at the start stays there: context at its end only
    r = txt::apply_patch(s("zero\none\ntwo\n"), s("@@ -1,2 +1,2 @@\n-one\n+ONE\n two\n"));
    EXPECT_FALSE(r.has_value());
    EXPECT_EQ(str(*txt::apply_patch(s("one\ntwo\n"), s("@@ -1,2 +1,2 @@\n-one\n+ONE\n two\n"))), "ONE\ntwo\n");
    // ... and one at the end
    EXPECT_FALSE(txt::apply_patch(s("one\ntwo\nthree\n"), s("@@ -1,2 +1,2 @@\n one\n-two\n+TWO\n")).has_value());
    EXPECT_EQ(str(*txt::apply_patch(s("zero\none\ntwo\n"), s("@@ -1,2 +1,2 @@\n one\n-two\n+TWO\n"))), "zero\none\nTWO\n");
    // fuzz keeps the text's context lines
    EXPECT_EQ(str(*txt::apply_patch(s("a\nB\nc\nd\nE\n"), s("@@ -1,5 +1,5 @@\n a\n b\n-c\n+C\n d\n e\n"), {.fuzz = 2})),
              "a\nB\nC\nd\nE\n");
    // no newline at the end, both ways
    EXPECT_EQ(str(*txt::apply_patch(s("a\nb"), s("@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+b\n"))), "a\nb\n");
    EXPECT_EQ(str(*txt::apply_patch(s("a\nb\n"), s("@@ -1,2 +1,2 @@\n a\n-b\n\\ No newline at end of file\n+b\n"),
                                    {.reverse = true})),
              "a\nb");
    // only the first file of a multi-file patch
    string files = s("diff --git a/x b/x\n--- a/x\n+++ b/x\n@@ -1 +1 @@\n-x\n+X\ndiff --git a/y b/y\n--- a/y\n+++ b/y\n"
                     "@@ -1 +1 @@\n-y\n+Y\n");
    EXPECT_EQ(str(*txt::apply_patch(s("x\n"), files)), "X\n");
    // to and from the empty text
    EXPECT_EQ(str(*txt::apply_patch(s(""), s("@@ -0,0 +1,2 @@\n+a\n+b\n"))), "a\nb\n");
    EXPECT_EQ(str(*txt::apply_patch(s("a\nb\n"), s("@@ -1,2 +0,0 @@\n-a\n-b\n"))), "");
}

TEST(Diff_Tests, PatchErrors) {
    auto fails = [](const char* text, const char* patch, size_t hunk, size_t line) {
        auto r = txt::apply_patch(s(text), s(patch));
        ASSERT_FALSE(r.has_value()) << patch;
        EXPECT_EQ(r.error().hunk(), hunk) << patch;
        EXPECT_EQ(r.error().line(), line) << patch;
        EXPECT_FALSE(r.error().message().empty());
    };
    fails("a\n", "", 0, 0);                                           // no hunk
    fails("a\n", "just text\n", 0, 0);
    fails("a\n", "--- a\n+++ b\n", 0, 0);
    fails("a\n", "@@ -1 +1\n-a\n+b\n", 1, 1);                          // a broken header
    fails("a\n", "@@ -x +1 @@\n-a\n+b\n", 1, 1);
    fails("a\n", "@@ -1,99999999999999999999999 +1 @@\n-a\n", 1, 1);   // a count past size_t
    fails("a\n", "@@ -1,2 +1,2 @@\n-a\n+b\n", 1, 1);                  // shorter than its header
    fails("a\n", "@@ -1 +1 @@\n*a\n+b\n", 1, 2);                       // a line of no mark
    fails("a\nb\n", "@@ -1 +1 @@\n-a\n+A\n@@ -2 +2 @@\n-c\n+C\n", 2, 4);   // the second hunk not in the text
}

TEST(Diff_Tests, Merge) {
    string base = s("a\nb\nc\nd\ne\n");
    // changes of different lines: taken both
    auto m = txt::merge3(base, s("A\nb\nc\nd\ne\n"), s("a\nb\nc\nd\nE\n"));
    EXPECT_EQ(m.conflicts, 0u);
    EXPECT_EQ(str(m.text), "A\nb\nc\nd\nE\n");
    // the same change on both: once
    m = txt::merge3(base, s("a\nB\nc\nd\ne\n"), s("a\nB\nc\nd\ne\n"));
    EXPECT_EQ(m.conflicts, 0u);
    EXPECT_EQ(str(m.text), "a\nB\nc\nd\ne\n");
    // one side unchanged: the other
    m = txt::merge3(base, base, s("x\n"));
    EXPECT_EQ(m.conflicts, 0u);
    EXPECT_EQ(str(m.text), "x\n");
    // different changes of one line: a conflict, with the labels
    m = txt::merge3(base, s("a\nb\nmine\nd\ne\n"), s("a\nb\nyours\nd\ne\n"),
                    {.ours_label = s("HEAD"), .theirs_label = s("feature")});
    EXPECT_EQ(m.conflicts, 1u);
    EXPECT_EQ(str(m.text), "a\nb\n<<<<<<< HEAD\nmine\n=======\nyours\n>>>>>>> feature\nd\ne\n");
    m = txt::merge3(base, s("a\nb\nmine\nd\ne\n"), s("a\nb\nyours\nd\ne\n"), {.diff3 = true});
    EXPECT_EQ(str(m.text), "a\nb\n<<<<<<< ours\nmine\n||||||| base\nc\n=======\nyours\n>>>>>>> theirs\nd\ne\n");
    // changes of touching lines conflict too (git's rule)
    m = txt::merge3(base, s("a\nB\nc\nd\ne\n"), s("a\nb\nC\nd\ne\n"));
    EXPECT_EQ(m.conflicts, 1u);
    // a conflict trimmed to the lines that differ (git's zealous merge), not with diff3
    m = txt::merge3(base, s("a\nX\nc\nY\ne\n"), s("a\nX\nc\nZ\ne\n"));
    EXPECT_EQ(m.conflicts, 1u);
    EXPECT_EQ(str(m.text), "a\nX\nc\n<<<<<<< ours\nY\n=======\nZ\n>>>>>>> theirs\ne\n");
    // a side ending without its line feed: the markers stay on their lines
    m = txt::merge3(s("a\n"), s("b"), s("c"));
    EXPECT_EQ(m.conflicts, 1u);
    EXPECT_EQ(str(m.text), "<<<<<<< ours\nb\n=======\nc\n>>>>>>> theirs\n");
    // empty texts
    m = txt::merge3(s(""), s(""), s(""));
    EXPECT_EQ(m.conflicts, 0u);
    EXPECT_TRUE(m.text.empty());
    m = txt::merge3(s(""), s("a\n"), s(""));
    EXPECT_EQ(str(m.text), "a\n");
    m = txt::merge3(s(""), s("a\n"), s("b\n"));
    EXPECT_EQ(m.conflicts, 1u);
    // two conflicts
    m = txt::merge3(s("1\n2\n3\n4\n5\n6\n7\n8\n"), s("x\n2\n3\n4\n5\n6\n7\ny\n"), s("X\n2\n3\n4\n5\n6\n7\nY\n"));
    EXPECT_EQ(m.conflicts, 2u);
}

// merge_options: the labels in the order of merge3(base, ours, theirs),
// set by name or in braces without names, each where the merge writes it
TEST(Diff_Tests, MergeOptionsOrder) {
    txt::merge_options named{.base_label = s("B"), .ours_label = s("O"), .theirs_label = s("T"), .diff3 = true};
    EXPECT_EQ(str(named.base_label), "B");
    EXPECT_EQ(str(named.ours_label), "O");
    EXPECT_EQ(str(named.theirs_label), "T");
    txt::merge_options braced{s("B"), s("O"), s("T"), true};
    EXPECT_EQ(str(braced.base_label), "B");
    EXPECT_EQ(str(braced.ours_label), "O");
    EXPECT_EQ(str(braced.theirs_label), "T");
    EXPECT_TRUE(braced.diff3);
    const char* want = "<<<<<<< O\nmine\n||||||| B\nx\n=======\nyours\n>>>>>>> T\n";
    EXPECT_EQ(str(txt::merge3(s("x\n"), s("mine\n"), s("yours\n"), named).text), want);
    EXPECT_EQ(str(txt::merge3(s("x\n"), s("mine\n"), s("yours\n"), braced).text), want);
    // one label named, the others their defaults
    EXPECT_EQ(str(txt::merge3(s("x\n"), s("mine\n"), s("yours\n"), {.base_label = s("merge-base"), .diff3 = true}).text),
              "<<<<<<< ours\nmine\n||||||| merge-base\nx\n=======\nyours\n>>>>>>> theirs\n");
    txt::merge_options defaults;
    EXPECT_EQ(str(defaults.base_label), "base");
    EXPECT_EQ(str(defaults.ours_label), "ours");
    EXPECT_EQ(str(defaults.theirs_label), "theirs");
    EXPECT_FALSE(defaults.diff3);
}

TEST(Diff_Tests, Large) {
    // 20,000 lines, 40 scattered changes: fast, and the round trip holds
    std::mt19937 g(7);
    std::string a, b;
    for (int i = 0; i < 20000; ++i) {
        std::string l = "line " + std::to_string(g() % 5000) + "\n";
        a += l;
        b += i % 500 == 17 ? "changed " + l : l;
    }
    auto patch = txt::unified_diff(string(a), string(b));
    auto r = txt::apply_patch(string(a), patch);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(str(*r), b);
    auto e = txt::diff_lines(string(a), string(b), {.algorithm = txt::diff_algorithm::patience});
    bool ok;
    EXPECT_EQ(rebuild(a, b, e, ok), b);
    EXPECT_TRUE(ok);
    auto m = txt::merge3(string(a), string(b), string(a));
    EXPECT_EQ(m.conflicts, 0u);
    EXPECT_EQ(str(m.text), b);
}

//------------------------------------------------------------------------------
// The audit of 2026-10-09, txt-unicode 19 (DESIGN 540, decision 57): Myers'
// search had no cost limit, O((N+M)·D) on unrelated texts. diff_options::
// max_cost, git's own by default (the square root of the units, at least
// 256): past it the part is cut where the paths reached furthest, a script
// still right if not always the shortest.
//------------------------------------------------------------------------------
namespace {
    std::string random_chars(std::mt19937& g, size_t n, const char* alphabet) {
        std::string out;
        size_t k = std::char_traits<char>::length(alphabet);
        for (size_t i = 0; i < n; ++i) {
            out.push_back(alphabet[g() % k]);
        }
        return out;
    }

    size_t changed_units(const vector<txt::diff_edit>& edits) {
        size_t n = 0;
        for (const auto& e : edits) {
            n += e.kind == txt::diff_kind::remove ? e.old_end - e.old_begin
               : e.kind == txt::diff_kind::insert ? e.new_end - e.new_begin : 0;
        }
        return n;
    }
}

TEST(Diff_Tests, UnrelatedTextsAreDiffedWithinTheCost) {
    std::mt19937 g(19);
    std::string a = random_chars(g, 60000, "ab"), b = random_chars(g, 60000, "ab");
    auto edits = txt::diff_chars(string(a.data(), a.size()), string(b.data(), b.size()));
    bool ok;
    EXPECT_EQ(rebuild(a, b, edits, ok), b);
    EXPECT_TRUE(ok);
    // within the cost as growth, not against the clock (RULES, tests
    // under load): texts 4 times longer, about 4 times the time; Myers
    // without the cost is N·D, 16 times
    auto pair_of = [](size_t n) {
        std::mt19937 r(19);
        const std::string x = random_chars(r, n, "ab"), y = random_chars(r, n, "ab");
        vector<string> two;   // on the stack: handles never in a std::pair
        two.push_back(string(x.data(), x.size()));
        two.push_back(string(y.data(), y.size()));
        return two;
    };
    EXPECT_LINEAR(pair_of, [](const vector<string>& p) { return txt::diff_chars(p[0], p[1]).size(); },
                  linearity::Options{.n = 3750, .max_n = 60000, .repeats = 3});
    // lines too, and patience over them (Myers inside it)
    auto lines_of = [](size_t n) {
        std::mt19937 r(23);
        std::string la, lb;
        for (size_t i = 0; i < n; ++i) {
            la += std::to_string(r() % 1000) + "\n";
            lb += std::to_string(r() % 1000) + "\n";
        }
        vector<string> two;
        two.push_back(string(la.data(), la.size()));
        two.push_back(string(lb.data(), lb.size()));
        return two;
    };
    const auto lines = lines_of(20000);
    const std::string la(lines[0].as_string_view()), lb(lines[1].as_string_view());
    for (auto alg : {txt::diff_algorithm::myers, txt::diff_algorithm::patience}) {
        auto by_lines = txt::diff_lines(lines[0], lines[1], {.algorithm = alg});
        EXPECT_EQ(rebuild(la, lb, by_lines, ok), lb);
        EXPECT_TRUE(ok);
    }
    EXPECT_LINEAR(lines_of, [](const vector<string>& p) { return txt::diff_lines(p[0], p[1], {.algorithm = txt::diff_algorithm::myers}).size(); },
                  linearity::Options{.n = 1250, .max_n = 20000, .repeats = 3});
    // patience against Myers over the same lines: about as long (measured
    // 1.0); its own growth is no measure, the few unique lines of a small
    // text and the many of a large one change its work. Myers inside it
    // without the cost was N·D, hundreds of times Myers within it
    EXPECT_TIME_RATIO([&] { return txt::diff_lines(lines[0], lines[1], {.algorithm = txt::diff_algorithm::myers}).size(); },
                      [&] { return txt::diff_lines(lines[0], lines[1], {.algorithm = txt::diff_algorithm::patience}).size(); }, 4.0,
                      linearity::Options{.repeats = 3});
}

// A hunk whose numbers stand far past the text: the search for its place
// stepped from there towards the text one line at a time, 10^15 steps for a
// start of 10^15, and a start of 2^63 was a signed overflow (the audit of
// 2026-10-09, txt-unicode 5; the diff fuzz run of 2026-10-11)
TEST(Diff_Tests, AHunkFarPastTheTextIsPlacedOrRefusedAtOnce) {
    auto far = txt::apply_patch(string("x\n"), string("@@ -1000000000000000,1 +1,1 @@\n-x\n+y\n"));
    ASSERT_TRUE(far.has_value());               // placed where its line stands, as patch(1) does
    EXPECT_EQ(str(*far), "y\n");
    // at once: against a hunk 1000 lines past, not against the clock
    // (RULES, tests under load); the old search was 10^15 steps.
    // Times under 0.1 ms count as 0.1 ms
    EXPECT_TIME_RATIO([] { return txt::apply_patch(string("x\n"), string("@@ -1000,1 +1,1 @@\n-x\n+y\n")).has_value(); },
                      [] { return txt::apply_patch(string("x\n"), string("@@ -1000000000000000,1 +1,1 @@\n-x\n+y\n")).has_value(); },
                      10.0, linearity::Options{.repeats = 3, .resolution = 1e-4});
    // past 2^62 a number is refused when the patch is read
    for (const char* start : {"9223372036854775808", "4611686018427387904", "18446744073709551615"}) {
        std::string patch = std::string("@@ -") + start + ",1 +1,1 @@\n-x\n+y\n";
        EXPECT_FALSE(txt::apply_patch(string("x\n"), string(patch)).has_value()) << start;
    }
    // a hunk of no old lines goes only where its numbers say
    EXPECT_FALSE(txt::apply_patch(string("x\n"), string("@@ -1000000000000000,0 +1,1 @@\n+y\n")).has_value());
    // and one just under the bound still reads
    EXPECT_TRUE(txt::apply_patch(string("x\n"), string("@@ -461168601842738790,1 +1,1 @@\n-x\n+y\n")).has_value());
}

// A small cost cuts many parts: about one for every max_cost units of two
// unrelated texts. Each cleared both vectors of the paths whole, of the size
// of the part, which was the square of the texts over the cost; they are kept
// for the cost's steps only and one entry is cleared.
TEST(Diff_Tests, ASmallCostCutsUnrelatedTextsInLinearTime) {
    EXPECT_LINEAR([](size_t n) { return std::string(n, 'a') + std::string(n, 'b'); },
                  [](const std::string& s) {
                      size_t half = s.size() / 2;
                      return txt::diff_chars(string(s.data(), half), string(s.data() + half, half), {.max_cost = 8});
                  });
    // and the script is still right
    std::string a(3000, 'a'), b(2000, 'b');
    for (size_t cost : {size_t(1), size_t(8)}) {
        auto edits = txt::diff_chars(string(a.data(), a.size()), string(b.data(), b.size()), {.max_cost = cost});
        bool ok;
        EXPECT_EQ(rebuild(a, b, edits, ok), b) << cost;
        EXPECT_TRUE(ok) << cost;
    }
}

TEST(Diff_Tests, TheCostCutsAPartAndTheScriptStaysRight) {
    std::mt19937 g(57);
    for (int round = 0; round < 50; ++round) {
        // at most 500 units together: half of any script is under 256
        std::string a = random_chars(g, 100 + g() % 150, "abc");
        std::string b = random_chars(g, 100 + g() % 150, "abc");
        string sa(a.data(), a.size()), sb(b.data(), b.size());
        auto exact = txt::diff_chars(sa, sb, {.max_cost = SIZE_MAX});
        auto by_default = txt::diff_chars(sa, sb);
        bool ok;
        for (size_t cost : {size_t(1), size_t(2), size_t(7), size_t(40)}) {
            auto cut = txt::diff_chars(sa, sb, {.max_cost = cost});
            EXPECT_EQ(rebuild(a, b, cut, ok), b) << cost;
            EXPECT_TRUE(ok) << cost;
            EXPECT_GE(changed_units(cut), changed_units(exact)) << cost;
            for (size_t k = 1; k < cut.size(); ++k) {
                EXPECT_FALSE(cut[k].kind == cut[k - 1].kind);
            }
        }
        // the default's 256 is never reached here: the shortest
        EXPECT_EQ(changed_units(by_default), changed_units(exact));
        EXPECT_EQ(rebuild(a, b, exact, ok), b);
        // the unified form carries it, and the patch applies
        std::string la, lb;
        for (char c : a) {
            la += std::string(1, c) + "\n";
        }
        for (char c : b) {
            lb += std::string(1, c) + "\n";
        }
        auto patch = txt::unified_diff(string(la.data(), la.size()), string(lb.data(), lb.size()), {.max_cost = 3});
        auto back = txt::apply_patch(string(la.data(), la.size()), patch, {.fuzz = 0});
        ASSERT_TRUE(back.has_value());
        EXPECT_EQ(str(*back), lb);
    }
}

//------------------------------------------------------------------------------
// module review txt, finding 5 (DESIGN 1013): the cost per part alone left a
// diff of two unrelated texts at O(N^1.5) in all (two random megabytes by
// code points: 9.3 s). A budget of work per call, 2^20 and 64 a byte of the
// two texts (a unit until the review of the package, D3): past it every part
// left is cut at its first step.
//------------------------------------------------------------------------------
namespace {
    // the budget's figures set for one test, put back after it
    struct Budget {
        Budget(size_t floor, size_t per_byte) {
            txt::detail::diff::diff_work_floor.store(floor);
            txt::detail::diff::diff_work_per_byte.store(per_byte);
        }
        ~Budget() {
            txt::detail::diff::diff_work_floor.store(txt::detail::diff::DiffWorkFloor);
            txt::detail::diff::diff_work_per_byte.store(txt::detail::diff::DiffWorkPerByte);
        }
    };
}

TEST(Diff_Tests, TwoUnrelatedMegabytesAreDiffedInLinearWork) {
    auto pair_of = [](size_t n) {
        std::mt19937 r(1013);
        const std::string x = random_chars(r, n, "abcdefghijklmnopqrstuvwxyz"), y = random_chars(r, n, "abcdefghijklmnopqrstuvwxyz");
        vector<string> two;
        two.push_back(string(x.data(), x.size()));
        two.push_back(string(y.data(), y.size()));
        return two;
    };
    // counted by the search itself: the work of Myers over two random
    // texts of n and of 4n units (26 values, a byte each), against the
    // budget's 2^20 + 64 a byte; without the budget the work at 4n was about 8 times n's
    auto work_at = [](size_t n) {
        std::mt19937 r(1013);
        std::vector<int> a(n), b(n);
        for (size_t i = 0; i < n; ++i) {
            a[i] = int(r() % 26);
            b[i] = int(r() % 26);
        }
        std::vector<char> ca(n, 0), cb(n, 0);
        txt::detail::diff::Myers m(a, b, ca, cb, size_t(std::sqrt(double(2 * n + 3))), 2 * n);   // a byte a code point
        m.run(0, n, 0, n);
        return m.work();
    };
    const size_t w1 = work_at(250000), w4 = work_at(1000000);
    EXPECT_LE(double(w4) / double(w1), 4.5) << w1 << " " << w4;
    EXPECT_LE(w4, txt::detail::diff::DiffWorkFloor + txt::detail::diff::DiffWorkPerByte * 2000000 + 8000000);
    // the script past the budget still rebuilds the new text
    const auto two = pair_of(1000000);
    const auto edits = txt::diff_chars(two[0], two[1]);
    bool ok;
    EXPECT_EQ(rebuild(str(two[0]), str(two[1]), edits, ok), str(two[1]));
    EXPECT_TRUE(ok);
}

// the same through the public call, counted by the processor (the work of
// the search, the script and the texts' reading together): linear at n and
// 4n where the cost per part alone made it about 8 times
TEST(Diff_Tests, UnrelatedTextsAreLinearThroughThePublicCall) {
    auto pair_of = [](size_t n) {
        std::mt19937 r(1013);
        const std::string x = random_chars(r, n, "abcdefghijklmnopqrstuvwxyz"), y = random_chars(r, n, "abcdefghijklmnopqrstuvwxyz");
        vector<string> two;
        two.push_back(string(x.data(), x.size()));
        two.push_back(string(y.data(), y.size()));
        return two;
    };
    EXPECT_LINEAR(pair_of, [](const vector<string>& two) { return txt::diff_chars(two[0], two[1]).size(); },
                  linearity::Options{.n = 65536, .max_n = size_t(1) << 18, .repeats = 1});
}

TEST(Diff_Tests, AtAndPastTheBudgetTheScriptStaysRight) {
    std::mt19937 g(1013);
    for (int round = 0; round < 60; ++round) {
        std::string a = random_chars(g, 100 + g() % 400, "abc");
        std::string b = random_chars(g, 100 + g() % 400, "abc");
        string sa(a.data(), a.size()), sb(b.data(), b.size());
        const auto whole = txt::diff_chars(sa, sb);   // within the default budget at this size: as before
        for (size_t floor : {size_t(0), size_t(1), size_t(50), size_t(400), size_t(5000)}) {
            Budget small(floor, 0);
            for (auto alg : {txt::diff_algorithm::myers, txt::diff_algorithm::patience}) {
                auto cut = txt::diff_chars(sa, sb, {.algorithm = alg});
                bool ok;
                EXPECT_EQ(rebuild(a, b, cut, ok), b) << floor;
                EXPECT_TRUE(ok) << floor;
                EXPECT_GE(changed_units(cut), changed_units(whole) * (alg == txt::diff_algorithm::myers ? 1 : 0));
            }
            // the unified form of a budget passed applies back
            std::string la, lb;
            for (char c : a) {
                la += std::string(1, c) + "\n";
            }
            for (char c : b) {
                lb += std::string(1, c) + "\n";
            }
            auto patch = txt::unified_diff(string(la.data(), la.size()), string(lb.data(), lb.size()));
            auto back = txt::apply_patch(string(la.data(), la.size()), patch, {.fuzz = 0});
            ASSERT_TRUE(back.has_value());
            EXPECT_EQ(str(*back), lb);
        }
        // SIZE_MAX searches to the end whatever the budget
        Budget none(0, 0);
        EXPECT_EQ(changed_units(txt::diff_chars(sa, sb, {.max_cost = SIZE_MAX})),
                  changed_units(txt::diff_chars(sa, sb, {.max_cost = SIZE_MAX})));
    }
}

// Below the budget nothing changes: texts of thousands of units with the
// changes of an edit, by lines, words and code points, give the same script
// with the budget as with none (a floor of SIZE_MAX / 2 and 2^20 a byte)
TEST(Diff_Tests, SmallDiffsAreAsBefore) {
    std::mt19937 g(1014);
    for (int round = 0; round < 40; ++round) {
        std::string a;
        for (size_t i = 0, n = 200 + g() % 800; i < n; ++i) {
            a += "line " + std::to_string(g() % 50) + (g() % 3 ? " word" : "") + "\n";
        }
        std::string b = a;
        for (int k = 0; k < 20; ++k) {
            size_t at = g() % (b.size() + 1);
            if (g() % 2 && at < b.size()) {
                b.erase(at, 1 + g() % 20);
            } else {
                b.insert(at, random_chars(g, 1 + g() % 30, "ab\n "));
            }
        }
        string sa(a.data(), a.size()), sb(b.data(), b.size());
        vector<txt::diff_edit> with[3], without[3];
        with[0] = txt::diff_lines(sa, sb);
        with[1] = txt::diff_words(sa, sb);
        with[2] = txt::diff_chars(sa, sb);
        {
            Budget none(SIZE_MAX / 2, size_t(1) << 20);
            without[0] = txt::diff_lines(sa, sb);
            without[1] = txt::diff_words(sa, sb);
            without[2] = txt::diff_chars(sa, sb);
        }
        for (int k = 0; k < 3; ++k) {
            ASSERT_EQ(with[k].size(), without[k].size()) << k;
            for (size_t e = 0; e < with[k].size(); ++e) {
                EXPECT_TRUE(with[k][e].kind == without[k][e].kind && with[k][e].old_begin == without[k][e].old_begin
                            && with[k][e].old_end == without[k][e].old_end && with[k][e].new_begin == without[k][e].new_begin
                            && with[k][e].new_end == without[k][e].new_end);
            }
        }
    }
}

//------------------------------------------------------------------------------
// The review of the package (D3): the budget counted 64 a unit, so a diff of
// lines, few units of many bytes, was cut where the base finished in tens of
// milliseconds (the review's probe: 104 000 lines of 20-60 bytes with 10 %
// replaced, a script of 2 056 295 bytes against the shortest 842 719). By bytes the work stays
// linear in what the input holds and a diff of lines gets the room its bytes
// pay for.
//------------------------------------------------------------------------------
namespace {
    // lines of 20 to 60 random letters, and the text with a share of them
    // replaced at random places
    std::pair<std::string, std::string> replaced_lines(std::mt19937& g, size_t lines, double share) {
        auto line = [&] { return random_chars(g, 20 + g() % 41, "abcdefghijklmnopqrstuvwxyz") + "\n"; };
        std::string a, b;
        for (size_t i = 0; i < lines; ++i) {
            const std::string l = line();
            a += l;
            b += double(g() % 10000) < share * 10000 ? line() : l;
        }
        return {a, b};
    }

    // the work Myers' search needs for the diff of two texts by these units,
    // with the cost the public call uses and no budget (the floor at SIZE_MAX / 2)
    size_t work_needed(const std::string& a, const std::string& b, std::vector<txt::detail::diff::Unit> (*units)(std::string_view)) {
        namespace dd = txt::detail::diff;
        const auto ua = units(a), ub = units(b);
        const auto in = dd::intern(a, ua, b, ub, false);
        std::vector<char> ca(in.a.size(), 0), cb(in.b.size(), 0);
        size_t cost = size_t(std::sqrt(double(in.a.size() + in.b.size() + 3)));
        cost = cost < 256 ? 256 : cost;
        Budget none(SIZE_MAX / 2, 0);
        dd::Myers m(in.a, in.b, ca, cb, cost, a.size() + b.size());
        m.run(0, in.a.size(), 0, in.b.size());
        return m.work();
    }

    bool same_script(const vector<txt::diff_edit>& x, const vector<txt::diff_edit>& y) {
        if (x.size() != y.size()) {
            return false;
        }
        for (size_t e = 0; e < x.size(); ++e) {
            if (x[e].kind != y[e].kind || x[e].old_begin != y[e].old_begin || x[e].old_end != y[e].old_end
                || x[e].new_begin != y[e].new_begin || x[e].new_end != y[e].new_end) {
                return false;
            }
        }
        return true;
    }
}

TEST(Diff_Tests, ATenthOfLinesReplacedGivesTheShortestScript) {
    std::mt19937 g(1013);
    const auto [a, b] = replaced_lines(g, 104000, 0.10);
    const string sa(a.data(), a.size()), sb(b.data(), b.size());
    const auto with = txt::diff_lines(sa, sb);
    vector<txt::diff_edit> without;
    {
        Budget none(SIZE_MAX / 2, 0);
        without = txt::diff_lines(sa, sb);
    }
    // the shortest script, as with no budget (counted by units, on the
    // package's code before the review: 1 961 029 bytes changed against the
    // shortest 847 517)
    EXPECT_EQ(changed_units(with), changed_units(without));
    EXPECT_TRUE(same_script(with, without));
    // and what the search needed is within a tenth of the budget by bytes
    // (the review's four shapes: 0.03 to 0.06 of it, DESIGN 1013)
    const size_t need = work_needed(a, b, txt::detail::diff::lines_of);
    EXPECT_LT(need, (txt::detail::diff::DiffWorkFloor + txt::detail::diff::DiffWorkPerByte * (a.size() + b.size())) / 10)
        << need;
}

// the budget counted in bytes, at its edge: a budget of the work the search
// needs gives the shortest script; the least rate a byte that pays for that
// work by the bytes gives it too, where the same rate counted by units (the
// form before) cuts the script short; by lines and by code points of three
// bytes
TEST(Diff_Tests, TheBudgetsEdgeIsInBytes) {
    namespace dd = txt::detail::diff;
    std::mt19937 g(1063);
    const auto [la, lb] = replaced_lines(g, 2000, 0.20);
    // code points of three bytes: CJK ideographs, twelve of them
    const char* cjk[] = {"一", "二", "三", "四", "五", "六", "七", "八", "九", "十", "百", "千"};
    std::string ca, cb;
    for (size_t i = 0; i < 6000; ++i) {
        ca += cjk[g() % 12];
        cb += cjk[g() % 12];
    }
    struct Case {
        const std::string& a;
        const std::string& b;
        std::vector<dd::Unit> (*units)(std::string_view);
        vector<txt::diff_edit> (*diff)(string_view, string_view, const txt::diff_options&);
    };
    for (const Case& c : {Case{la, lb, dd::lines_of, txt::diff_lines}, Case{ca, cb, dd::chars_of, txt::diff_chars}}) {
        const string sa(c.a.data(), c.a.size()), sb(c.b.data(), c.b.size());
        const size_t bytes = c.a.size() + c.b.size(), units = c.units(c.a).size() + c.units(c.b).size();
        const size_t need = work_needed(c.a, c.b, c.units);
        vector<txt::diff_edit> shortest;
        {
            Budget none(SIZE_MAX / 2, 0);
            shortest = c.diff(sa, sb, {});
        }
        {
            Budget exact(need, 0);
            EXPECT_TRUE(same_script(c.diff(sa, sb, {}), shortest)) << need;
        }
        // the least rate a byte that pays for the work by bytes
        const size_t rate = (need + bytes - 1) / bytes;
        ASSERT_LT(rate * units, need) << rate << " " << units;
        {
            Budget by_bytes(0, rate);
            EXPECT_TRUE(same_script(c.diff(sa, sb, {}), shortest)) << rate;
        }
        {
            Budget by_units(rate * units, 0);   // what that rate gave counted by units
            const auto cut = c.diff(sa, sb, {});
            EXPECT_FALSE(same_script(cut, shortest)) << rate * units << " of " << need;
            EXPECT_GT(changed_units(cut), changed_units(shortest));
            bool ok;
            EXPECT_EQ(rebuild(c.a, c.b, cut, ok), c.b);   // still a script of the texts
            EXPECT_TRUE(ok);
        }
    }
}

#if !defined(_WIN32)
namespace {
    // Pairs of texts for unified_diff: every vector's text and the text
    // patch(1) made of it, every merge's base with each side, and the forms
    // that break a reader of patches: no line feed at the end of either
    // side, an empty side, one line, changes at the first and the last
    // line (context cut by the file's ends), lines that begin with `-`, `+`,
    // `\\`, a space, `---`, `+++` or `@@`, empty and blank lines, CRLF and a
    // lone CR
    std::vector<std::pair<std::string, std::string>> patch_pairs() {
        std::vector<std::pair<std::string, std::string>> out;
        for (const auto& v : PatchVectors) {
            if (v.result != nullptr) {
                out.emplace_back(v.text, v.result);
            }
        }
        for (const auto& m : MergeVectors) {
            out.emplace_back(m.base, m.ours);
            out.emplace_back(m.base, m.theirs);
        }
        std::string ten, ten_first, ten_last, ten_both;
        for (int i = 0; i < 10; ++i) {
            ten += "line " + std::to_string(i) + "\n";
        }
        ten_first = "LINE 0\n" + ten.substr(7);
        ten_last = ten.substr(0, ten.size() - 7) + "LINE 9\n";
        ten_both = "LINE 0\n" + ten.substr(7, ten.size() - 14) + "LINE 9\n";
        const std::pair<std::string, std::string> forms[] = {
            {"a\nb", "a\nb\n"}, {"a\nb\n", "a\nb"}, {"a", "b"}, {"a", ""}, {"", "a"}, {"", "a\nb"}, {"a\nb\n", ""}, {"", "\n"},
            {"\n", ""}, {"x\n", "y\n"}, {"x", "x\n"}, {"x\n", "x"},
            {ten, ten_first}, {ten, ten_last}, {ten, ten_both}, {ten_first, ten_last}, {ten, ten + "after\n"}, {ten, "before\n" + ten},
            {ten, ten.substr(0, ten.size() - 1)}, {ten.substr(0, ten.size() - 1), ten_both},
            {"-a\n+b\n\\ c\n d\n", "+a\n-b\n\\ No newline at end of file\n  d\n"},
            {"-- a\n++ b\n@@ -1 +1 @@\nkeep\n", "--- x\n+++ y\n@@ -1,2 +1,2 @@\nkeep\n"},
            {"keep\n--- a\n+++ b\n", "keep\n"}, {"\\\n\\\\\n", "\\ \n\\\n"}, {" \n  \n\t\n", "\n \n\t \n"},
            {"\n\n\n", "\n\nx\n\n"}, {"a\n\n\nb\n", "a\n\nb\n"},
            {"a\r\nb\r\nc\r\n", "a\r\nB\r\nc\r\n"}, {"a\r\nb\nc\r\n", "a\nb\r\nc\n"}, {"a\r", "a\n"}, {"a\rb\n", "a\rB\n"},
            {"a\r\n", "a\r\n\r\n"}, {"x\r\ny", "x\r\ny\r\n"},
        };
        for (const auto& f : forms) {
            out.push_back(f);
        }
        return out;
    }

    std::string read_file(const std::filesystem::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
}

// unified_diff's patches handed to /usr/bin/patch and to git apply, the two
// readers of patches on this machine, live: every pair's patch, written for
// a/f<n> and b/f<n>, in one patch of many files, applied to the old texts
// with no fuzz (patch -F 0; git apply has none); each patched file is the new
// text byte for byte, and patch(1) reports no hunk applied at an offset (the
// line numbers of a hunk are where its lines are). With 3 lines of context
// and with none (git apply --unidiff-zero), by Myers and by patience
TEST(Diff_Tests, UnifiedDiffAppliedByPatchAndGit) {
    const bool patch = std::system("command -v patch > /dev/null 2>&1") == 0;
    const bool git = std::system("command -v git > /dev/null 2>&1") == 0;
    if (!patch && !git) {
        GTEST_SKIP() << "neither patch nor git on this machine";
    }
    const auto pairs = patch_pairs();
    size_t files = 0, runs = 0, dropped = 0;
    for (size_t context : {size_t(3), size_t(0)}) {
        for (auto algorithm : {txt::diff_algorithm::myers, txt::diff_algorithm::patience}) {
            sgcl_test::TempDir dir("diff_readers");
            std::filesystem::create_directories(dir.path() / "p");
            std::filesystem::create_directories(dir.path() / "g");
            std::string all;
            std::vector<size_t> asked;
            for (size_t i = 0; i < pairs.size(); ++i) {
                const auto& [a, b] = pairs[i];
                if (a == b) {
                    continue;
                }
                const std::string name = "f" + std::to_string(i);
                const string p = txt::unified_diff(string(std::string_view(a)), string(std::string_view(b)),
                                                   {.context = context, .old_name = string("a/" + name), .new_name = string("b/" + name), .algorithm = algorithm});
                ASSERT_FALSE(p.empty()) << i;
                all += std::string(p.as_string_view());
                for (const char* side : {"p", "g"}) {
                    std::ofstream(dir.path() / side / name, std::ios::binary) << a;
                }
                asked.push_back(i);
            }
            std::ofstream(dir.path() / "all.patch", std::ios::binary) << all;
            const std::string patch_file = "'" + (dir.path() / "all.patch").string() + "'";
            if (patch) {
                auto r = sgcl_test::run_capped("patch -f -F 0 -p1 -i " + patch_file, 120, {.dir = dir.path() / "p", .merge_err = true});
                ++runs;
                dropped += r.capped;
                EXPECT_EQ(r.status, 0) << "context " << context << ": patch(1) refused a hunk\n" << r.out.substr(0, 4000);
                EXPECT_EQ(r.out.find("offset"), std::string::npos) << "context " << context << ": a hunk applied away from its lines\n"
                                                                    << r.out.substr(0, 4000);
            }
            if (git) {
                auto r = sgcl_test::run_capped(std::string("env GIT_CONFIG_NOSYSTEM=1 GIT_CONFIG_GLOBAL=/dev/null git apply -p1 --whitespace=nowarn ") +
                                                   (context == 0 ? "--unidiff-zero " : "") + patch_file,
                                               120, {.dir = dir.path() / "g", .merge_err = true});
                ++runs;
                dropped += r.capped;
                EXPECT_EQ(r.status, 0) << "context " << context << ": git apply refused the patch\n" << r.out.substr(0, 4000);
            }
            for (size_t i : asked) {
                const std::string name = "f" + std::to_string(i);
                if (patch) {
                    EXPECT_TRUE(read_file(dir.path() / "p" / name) == pairs[i].second)
                        << "patch(1), context " << context << ", pair " << i << ":\n" << pairs[i].first << "\n---\n" << pairs[i].second;
                }
                if (git) {
                    EXPECT_TRUE(read_file(dir.path() / "g" / name) == pairs[i].second)
                        << "git apply, context " << context << ", pair " << i << ":\n" << pairs[i].first << "\n---\n" << pairs[i].second;
                }
                ++files;
            }
        }
    }
    std::printf("[ patch(1), git apply ] %zu patched files in %zu runs of %s%s; %zu dropped queries\n", files, runs, patch ? "patch " : "",
                git ? "git apply" : "", dropped);
    EXPECT_EQ(dropped, 0u) << "a reader past its cap of 120 s";
}
#endif

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include <unistd.h>

namespace {
    using namespace sgcl::io;
    namespace io = sgcl::io;

    std::string_view v(const sgcl::string& s) {
        return std::string_view(s);
    }
}

TEST(IoPath_Tests, Clean) {
    EXPECT_EQ(v(path::clean("")), ".");
    EXPECT_EQ(v(path::clean("abc")), "abc");
    EXPECT_EQ(v(path::clean("abc/def")), "abc/def");
    EXPECT_EQ(v(path::clean("a/b/c")), "a/b/c");
    EXPECT_EQ(v(path::clean(".")), ".");
    EXPECT_EQ(v(path::clean("..")), "..");
    EXPECT_EQ(v(path::clean("../..")), "../..");
    EXPECT_EQ(v(path::clean("../../abc")), "../../abc");
    EXPECT_EQ(v(path::clean("/abc")), "/abc");
    EXPECT_EQ(v(path::clean("/")), "/");
    EXPECT_EQ(v(path::clean("abc/")), "abc");
    EXPECT_EQ(v(path::clean("abc/def/")), "abc/def");
    EXPECT_EQ(v(path::clean("a/b/c/")), "a/b/c");
    EXPECT_EQ(v(path::clean("./")), ".");
    EXPECT_EQ(v(path::clean("../")), "..");
    EXPECT_EQ(v(path::clean("../../")), "../..");
    EXPECT_EQ(v(path::clean("/abc/")), "/abc");
    EXPECT_EQ(v(path::clean("abc//def//ghi")), "abc/def/ghi");
    EXPECT_EQ(v(path::clean("//abc")), "/abc");
    EXPECT_EQ(v(path::clean("///abc")), "/abc");
    EXPECT_EQ(v(path::clean("//abc//")), "/abc");
    EXPECT_EQ(v(path::clean("abc//")), "abc");
    EXPECT_EQ(v(path::clean("abc/./def")), "abc/def");
    EXPECT_EQ(v(path::clean("/./abc/def")), "/abc/def");
    EXPECT_EQ(v(path::clean("abc/.")), "abc");
    EXPECT_EQ(v(path::clean("abc/def/ghi/../jkl")), "abc/def/jkl");
    EXPECT_EQ(v(path::clean("abc/def/../ghi/../jkl")), "abc/jkl");
    EXPECT_EQ(v(path::clean("abc/def/..")), "abc");
    EXPECT_EQ(v(path::clean("abc/def/../..")), ".");
    EXPECT_EQ(v(path::clean("/abc/def/../..")), "/");
    EXPECT_EQ(v(path::clean("abc/def/../../..")), "..");
    EXPECT_EQ(v(path::clean("/abc/def/../../..")), "/");
    EXPECT_EQ(v(path::clean("abc/def/../../../ghi/jkl/../../../mno")), "../../mno");
    EXPECT_EQ(v(path::clean("/../abc")), "/abc");
    EXPECT_EQ(v(path::clean("abc/./../def")), "def");
    EXPECT_EQ(v(path::clean("abc//./../def")), "def");
    EXPECT_EQ(v(path::clean("abc/../../././../def")), "../../def");
}

TEST(IoPath_Tests, CleanGivesACleanPathBack) {
    // a clean path is the same string, no copy; any other one cleaned, and
    // its cleaning clean (a second clean the same string)
    for (const char* text : {".", "/", "..", "../..", "../../a", "a", "a/b", "/a/b", "/a/b/c.txt", ".hidden", "a/..b", "a/b..", "...", "a/.../b"}) {
        const sgcl::string p(text);
        const sgcl::string c = path::clean(p);
        EXPECT_EQ(v(c), text);
        EXPECT_EQ(c.data(), p.data()) << text;
    }
    for (const char* text : {"", "./", "./a", "a/.", "a/./b", "a//b", "a/", "//a", "/..", "/../a", "a/..", "a/../..", "../a/..", "a/b/../c", "/a/./b/"}) {
        const sgcl::string c = path::clean(text);
        const sgcl::string again = path::clean(c);
        EXPECT_EQ(again.data(), c.data()) << text;
        EXPECT_NE(v(c), text);
    }
}

TEST(IoPath_Tests, JoinBaseDirExtStemSplit) {
    EXPECT_EQ(v(path::join("a", "b", "c")), "a/b/c");
    EXPECT_EQ(v(path::join("a", "")), "a");
    EXPECT_EQ(v(path::join("", "")), "");
    EXPECT_EQ(v(path::join("/", "a")), "/a");
    EXPECT_EQ(v(path::join("a/", "/b")), "a/b");
    EXPECT_EQ(v(path::join("a/../", "b")), "b");
    EXPECT_EQ(v(path::join({"x", "y"})), "x/y");
    EXPECT_EQ(v(path::base("")), "");
    EXPECT_EQ(v(path::base("/")), "/");
    EXPECT_EQ(v(path::base("a/b/c.txt")), "c.txt");
    EXPECT_EQ(v(path::base("a/b/")), "b");
    EXPECT_EQ(v(path::base("c")), "c");
    EXPECT_EQ(v(path::dir("")), ".");
    EXPECT_EQ(v(path::dir("a")), ".");
    EXPECT_EQ(v(path::dir("a/b/c")), "a/b");
    EXPECT_EQ(v(path::dir("/a")), "/");
    EXPECT_EQ(v(path::dir("/")), "/");
    EXPECT_EQ(v(path::dir("a/b/")), "a/b");
    EXPECT_EQ(v(path::ext("a/b.tar.gz")), ".gz");
    EXPECT_EQ(v(path::ext("a.b/c")), "");
    EXPECT_EQ(v(path::ext(".bashrc")), ".bashrc");
    EXPECT_EQ(v(path::stem("a/b.tar.gz")), "b.tar");
    EXPECT_EQ(v(path::stem("a/b")), "b");
    auto [d, f] = path::split("a/b/c.txt");
    EXPECT_EQ(v(d), "a/b/");
    EXPECT_EQ(v(f), "c.txt");
    auto [d2, f2] = path::split("c.txt");
    EXPECT_EQ(v(d2), "");
    EXPECT_EQ(v(f2), "c.txt");
    auto list = path::split_list("/usr/bin::/bin:");
    ASSERT_EQ(list.size(), 2u);
    EXPECT_EQ(v(list[0]), "/usr/bin");
    EXPECT_EQ(v(list[1]), "/bin");
    EXPECT_TRUE(path::is_abs("/x"));
    EXPECT_FALSE(path::is_abs("x"));
    EXPECT_FALSE(path::is_abs(""));
}

TEST(IoPath_Tests, AbsAndRel) {
    auto a = path::abs("/x/../y");
    ASSERT_TRUE(a);
    EXPECT_EQ(v(*a), "/y");
    auto r = path::abs("z");
    ASSERT_TRUE(r);
    EXPECT_TRUE(path::is_abs(*r));
    EXPECT_TRUE(r->ends_with("/z"));
    EXPECT_EQ(v(value_of(path::rel("a/b", "a/b/c/d"))), "c/d");
    EXPECT_EQ(v(value_of(path::rel("a/b/c", "a/b"))), "..");
    EXPECT_EQ(v(value_of(path::rel("a/b", "a/b"))), ".");
    EXPECT_EQ(v(value_of(path::rel("a", "b"))), "../b");
    EXPECT_EQ(v(value_of(path::rel("/a/b", "/a/c/d"))), "../c/d");
    EXPECT_EQ(v(value_of(path::rel("/", "/a"))), "a");
    EXPECT_EQ(v(value_of(path::rel(".", "a/b"))), "a/b");
    EXPECT_EQ(v(value_of(path::rel("a/b", "."))), "../..");
    EXPECT_EQ(v(value_of(path::rel("a/../b", "c"))), "../c");
    EXPECT_EQ(v(value_of(path::rel("ab", "abc"))), "../abc");   // not a prefix of elements
    auto bad = path::rel("/a", "b");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), make_error_code(errc::invalid_path));
    auto up = path::rel("..", "a");
    ASSERT_FALSE(up);
}

// Found by the fuzzer of the paths (tests/io/fuzz/path_fuzz.cpp): a base
// with ".." left past the common part and more after it ("../z") gave an
// answer — "../.." from "../z" to "." — that joined to the base is not the
// target. As Go's Rel: an error; a ".." both share still walks
TEST(IoPath_Tests, RelFromABaseThatClimbs) {
    for (auto [base, target] : {std::pair{"../z", ""}, {"../z", "."}, {"../../x", "../y"}, {"../z", "a"}}) {
        auto r = path::rel(base, target);
        ASSERT_FALSE(r) << base << " to " << target;
        EXPECT_EQ(r.error().code(), make_error_code(errc::invalid_path));
    }
    EXPECT_EQ(v(value_of(path::rel("../a", "../b"))), "../b");
    EXPECT_EQ(v(value_of(path::rel("../z", "../z/q"))), "q");
    EXPECT_EQ(v(value_of(path::rel("a", "../b"))), "../../b");
}

TEST(IoPath_Tests, Match) {
    EXPECT_TRUE(value_of(path::match("abc", "abc")));
    EXPECT_TRUE(value_of(path::match("*", "abc")));
    EXPECT_TRUE(value_of(path::match("*c", "abc")));
    EXPECT_TRUE(value_of(path::match("a*", "a")));
    EXPECT_TRUE(value_of(path::match("a*", "abc")));
    EXPECT_FALSE(value_of(path::match("a*", "ab/c")));   // '*' stops at the separator
    EXPECT_TRUE(value_of(path::match("a*/b", "abc/b")));
    EXPECT_FALSE(value_of(path::match("a*/b", "a/c/b")));
    EXPECT_TRUE(value_of(path::match("a*b*c*d*e*/f", "axbxcxdxe/f")));
    EXPECT_TRUE(value_of(path::match("a*b*c*d*e*/f", "axbxcxdxexxx/f")));
    EXPECT_FALSE(value_of(path::match("a*b*c*d*e*/f", "axbxcxdxe/xxx/f")));
    EXPECT_TRUE(value_of(path::match("a*b?c*x", "abxbbxdbxebxczzx")));
    EXPECT_FALSE(value_of(path::match("a*b?c*x", "abxbbxdbxebxczzy")));
    EXPECT_TRUE(value_of(path::match("ab[c]", "abc")));
    EXPECT_TRUE(value_of(path::match("ab[b-d]", "abc")));
    EXPECT_FALSE(value_of(path::match("ab[e-g]", "abc")));
    EXPECT_FALSE(value_of(path::match("ab[^c]", "abc")));
    EXPECT_TRUE(value_of(path::match("ab[^b-d]", "abz")));
    EXPECT_TRUE(value_of(path::match("a\\*b", "a*b")));
    EXPECT_FALSE(value_of(path::match("a\\*b", "ab")));
    EXPECT_TRUE(value_of(path::match("a?b", "a☺b")));   // a character is a code point
    EXPECT_FALSE(value_of(path::match("a?b", "a☺☺b")));
    EXPECT_TRUE(value_of(path::match("[a-ζ]*", "α")));
    EXPECT_FALSE(value_of(path::match("[a-ζ]", "ω")));
    EXPECT_TRUE(value_of(path::match("*ω", "αβω")));
    EXPECT_FALSE(value_of(path::match("*x", "xxx/")));
    EXPECT_FALSE(value_of(path::match("a", "")));
    EXPECT_TRUE(value_of(path::match("", "")));
    auto bad = path::match("[", "a");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), make_error_code(errc::invalid_pattern));
    EXPECT_FALSE(path::match("a[", "a"));
    EXPECT_FALSE(path::match("a\\", "a"));
    EXPECT_FALSE(path::match("[z-a]", "a"));
}

TEST(IoPath_Tests, Glob) {
    auto d = make_temp_dir(sgcl_test::temp_root_str(), "sgcl-glob-*");
    ASSERT_TRUE(d);
    string dir = *d;
    ASSERT_TRUE(io::mkdir_all(path::join(dir, "a/x")));
    ASSERT_TRUE(io::mkdir_all(path::join(dir, "b/x")));
    ASSERT_TRUE(write_file(path::join(dir, "a/x/1.txt"), ""));
    ASSERT_TRUE(write_file(path::join(dir, "a/x/2.log"), ""));
    ASSERT_TRUE(write_file(path::join(dir, "b/x/3.txt"), ""));
    ASSERT_TRUE(write_file(path::join(dir, "top.txt"), ""));
    auto g = path::glob(dir + "/*/x/*.txt");
    ASSERT_TRUE(g);
    ASSERT_EQ(g->size(), 2u);
    EXPECT_EQ((*g)[0], dir + "/a/x/1.txt");
    EXPECT_EQ((*g)[1], dir + "/b/x/3.txt");
    g = path::glob(dir + "/*.txt");
    ASSERT_EQ(g->size(), 1u);
    g = path::glob(dir + "/top.txt");   // no meta: the file if it exists
    ASSERT_EQ(g->size(), 1u);
    g = path::glob(dir + "/none.txt");
    ASSERT_EQ(g->size(), 0u);
    g = path::glob(dir + "/nodir/*");
    ASSERT_EQ(g->size(), 0u);
    // a link whose target is gone is a name that is there (Go's Lstat; audit io-slog 17)
    ASSERT_EQ(::symlink("nowhere", (dir + "/dangling").c_str()), 0);
    g = path::glob(dir + "/dangling");
    ASSERT_EQ(g->size(), 1u);
    EXPECT_EQ((*g)[0], dir + "/dangling");
    g = path::glob(dir + "/dang*");
    ASSERT_EQ(g->size(), 1u);
    auto bad = path::glob("src/[");   // the operation is glob's own, the pattern its path
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), make_error_code(errc::invalid_pattern));
    EXPECT_EQ(bad.error().op(), "glob");
    EXPECT_EQ(bad.error().path(), "src/[");
    io::remove_all(dir);
}

// Go's filepath.IsLocal table (the POSIX half), and under() on it: a local
// name joined and cleaned, any other errc::insecure_path with nothing
// joined; "..%2fsecret.txt" as a route decodes it
TEST(IoPath_Tests, IsLocalAndUnder) {
    for (const char* name : {"a", "a/b", "a/b/c", "a/../b", "a/./b", "./a", ".", "a/.", "a/b/../c/..", "a..b", "..a"}) {
        EXPECT_TRUE(path::is_local(name)) << name;
    }
    for (const char* name : {"", "..", "../a", "a/../..", "a/../../b", "/", "/a", "a\\b", "..\\a"}) {
        EXPECT_FALSE(path::is_local(name)) << name;
    }
    EXPECT_FALSE(path::is_local(sgcl::string(std::string_view("a\0b", 3))));
    auto inside = path::under("public", "a/../b.txt");
    ASSERT_TRUE(inside);
    EXPECT_EQ(v(*inside), "public/b.txt");
    EXPECT_EQ(v(*path::under("/srv/files", ".")), "/srv/files");
    auto escaped = path::under("public", "../secret.txt");
    ASSERT_FALSE(escaped);
    EXPECT_EQ(escaped.error().code(), io::errc::insecure_path);
    EXPECT_FALSE(path::under("public", "/etc/passwd"));
}

// fix-glob-dos: one element against a name as the matching was before, a
// backtracking to the last '*' at each failure (sgcl/io/path.cpp at
// a6df0142f), the model of the tests below: |pattern| x |name| steps for a
// '*' before a long part that fails at its end
namespace {
sgcl::optional<bool> model_match_element(std::string_view pat, std::string_view name) {
        size_t p = 0, n = 0;
        size_t star_p = std::string_view::npos, star_n = 0;
        while (n < name.size() || p < pat.size()) {
            if (p < pat.size()) {
                char c = pat[p];
                if (c == '*') {
                    star_p = ++p;
                    star_n = n;
                    continue;
                }
                if (n < name.size()) {
                    auto [nc, nl] = sgcl::utf8::decode(name, n);
                    if (c == '?') {
                        ++p;
                        n += nl;
                        continue;
                    }
                    if (c == '[') {
                        size_t q = p + 1;
                        bool negate = false;
                        if (q < pat.size() && (pat[q] == '^' || pat[q] == '!')) {
                            negate = true;
                            ++q;
                        }
                        bool matched = false;
                        bool any = false;
                        for (;;) {
                            if (q >= pat.size()) {
                                return sgcl::nullopt;
                            }
                            if (pat[q] == ']' && any) {
                                break;
                            }
                            auto range_end = [&](size_t& at) -> sgcl::optional<char32_t> {
                                if (pat[at] == '\\') {
                                    if (++at >= pat.size()) {
                                        return sgcl::nullopt;
                                    }
                                }
                                auto [cp, len] = sgcl::utf8::decode(pat, at);
                                at += len;
                                return cp;
                            };
                            auto lo = range_end(q);
                            if (!lo) {
                                return sgcl::nullopt;
                            }
                            char32_t hi = *lo;
                            if (q + 1 < pat.size() && pat[q] == '-' && pat[q + 1] != ']') {
                                ++q;
                                auto h = range_end(q);
                                if (!h) {
                                    return sgcl::nullopt;
                                }
                                hi = *h;
                            }
                            if (*lo > hi) {
                                return sgcl::nullopt;
                            }
                            if (*lo <= nc && nc <= hi) {
                                matched = true;
                            }
                            any = true;
                        }
                        if (matched != negate) {
                            p = q + 1;
                            n += nl;
                            continue;
                        }
                    } else {
                        if (c == '\\') {
                            if (++p >= pat.size()) {
                                return sgcl::nullopt;
                            }
                        }
                        auto [pc, pl] = sgcl::utf8::decode(pat, p);
                        // An invalid byte decodes as U+FFFD on both sides:
                        // it matches only the same byte, not another one
                        if (pc == nc && pl == nl && (pc != sgcl::utf8::replacement || pl != 1 || pat[p] == name[n])) {
                            p += pl;
                            n += nl;
                            continue;
                        }
                    }
                }
            }
            if (star_p != std::string_view::npos && star_n < name.size()) {
                p = star_p;
                star_n += sgcl::utf8::decode(name, star_n).second;
                n = star_n;
                continue;
            }
            return false;
        }
        return true;
    }

}

// fix-glob-dos (the third path the fuzz finding of glob led to): an element
// "*" + "a" x k + "b" against a name of n "a" was tried from each of the
// name's characters to the "b": a pattern of 4000 characters and a name of
// 500 000 took 4.3 s. Past 4 steps a byte of the two the parts between the
// '*' are matched in place, linear. Counted as the processor's
// instructions, the pattern and the name growing together (the old ratio
// at 4n: 16); a '?' and a class in the part looked for, which is then
// looked for by its blocks of literals and a test of the class at the
// places they agree on
TEST(IoPath_Tests, StarBeforeALongPartIsLinear) {
    struct Input {
        sgcl::string pattern;
        sgcl::string name;
    };
    auto gen = [](const char* front, const char* back) {
        return [=](size_t n) {
            return Input{sgcl::string(std::string(front) + std::string(n / 4, 'a') + back), sgcl::string(std::string(n, 'a'))};
        };
    };
    auto f = [](const Input& in) { return value_of(path::match(in.pattern, in.name)); };
    const linearity::Options o{.n = 2000, .max_n = 1u << 16};   // names within the 64 KiB a subject may have
    EXPECT_LINEAR(gen("*", "b"), f, o);
    EXPECT_LINEAR(gen("*a?", "b*"), f, o);
    EXPECT_LINEAR(gen("*[ab]", "b*a"), f, o);
    EXPECT_LINEAR(gen("*?*", "b*"), f, o);
    // the answers: the part found, and not
    auto m = [](const std::string& p, const std::string& n) { return value_of(path::match(sgcl::string(p), sgcl::string(n))); };
    const std::string k(1000, 'a'), a3(3000, 'a');
    EXPECT_TRUE(m("*" + k + "b", a3 + "b"));
    EXPECT_FALSE(m("*" + k + "b", a3));
    EXPECT_TRUE(m("*a?" + k + "b*", a3 + "b"));
    EXPECT_FALSE(m("*a?" + k + "b*", a3 + "xb"));
    EXPECT_TRUE(m("*a[!a]" + k + "b*a", a3 + "b" + k + "ba"));
    EXPECT_FALSE(m("*a[!a]" + k + "b*a", a3 + "a" + k + "ba"));
}

// fix-glob-dos: the parts between two '*' hold at most 64 '?' and classes
// (each one more is a pass over the name more); the first and the last
// part, matched in place, any number; a separator begins a new element
TEST(IoPath_Tests, WildcardsBetweenTwoStarsAreBounded) {
    static_assert(path::detail::MaxSegmentWildcards == 64);
    auto qs = [](size_t n) { return std::string(n, '?'); };
    auto m = [](const std::string& p, const std::string& n) { return path::match(sgcl::string(p), sgcl::string(n)); };
    EXPECT_TRUE(m("*" + qs(64) + "*", "a"));
    auto refused = m("*" + qs(65) + "*", "a");
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), make_error_code(errc::invalid_pattern));
    EXPECT_FALSE(m("*" + qs(32) + "[a]" + qs(32) + "*", "a"));          // a class is one of them
    EXPECT_TRUE(m("*" + qs(32) + "*" + qs(64) + "*", "a"));            // each part between two '*' on its own
    EXPECT_TRUE(m(qs(1000) + "*" + qs(1000), "a"));                     // the first and the last: any number
    EXPECT_TRUE(m("*" + qs(64) + "*/*" + qs(64) + "*", "a/b"));        // each element on its own
    EXPECT_FALSE(m("*" + qs(64) + "*/*" + qs(65) + "*", "a/b"));
    EXPECT_TRUE(m("*" + std::string(10000, 'a') + "*", "a"));          // literals: any number
    EXPECT_TRUE(m("*\\?" + qs(64) + "*", "a"));                         // an escaped '?' is a literal
    EXPECT_TRUE(m("*[?*]" + qs(63) + "*", "a"));                        // '?' and '*' in a class are its characters
    EXPECT_TRUE(value_of(m("*" + qs(64) + "*", std::string(64, 'x'))));
    EXPECT_FALSE(value_of(m("*" + qs(64) + "*", std::string(63, 'x'))));
    EXPECT_FALSE(path::detail::match_element_linear("*" + qs(65) + "*", "a"));
}

// fix-glob-dos: match_element (backtracking, then the parts in place past
// its share) and match_element_linear answer as the model, over patterns
// of literals ("a", "b", "é", an invalid byte), '?', classes ("[ab]",
// "[!a]", "[a-é]", "[\x80]") and '*', against names of the same
// characters; mostly "a" in some rounds, so that the backtracking passes
// its share and the parts are looked for in place
TEST(IoPath_Tests, MatchElementAnswersAsTheBacktracking) {
    // (review: top-level escapes, several and overlapping ranges, ']' first, '^')
    const char* atoms[] = {"a", "b", "\xc3\xa9", "\x80", "?", "[ab]", "[!a]", "[a-\xc3\xa9]", "[\\\x80]", "*",
                           "\\*", "\\?", "\\[", "\\a", "[a-cb-d]", "[a-bx-z]", "[]a]", "[^a]", "[^]b]", "[\\]]", "**"};
    constexpr uint64_t atom_count = sizeof atoms / sizeof atoms[0];
    const char* chars[] = {"a", "b", "\xc3\xa9", "\x80", "\xc3", "]", "*", "?", "[", "c", "x", "z"};
    constexpr uint64_t char_count = sizeof chars / sizeof chars[0];
    uint64_t state = 0x2545F4914F6CDD1Dull;
    auto next = [&](uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    size_t matched = 0, total = 0;
    for (int round = 0; round < 20000; ++round) {
        const uint64_t other = uint64_t(1) << next(6);   // a character other than "a" one time in 1 to 32
        std::string pat, name;
        const size_t pn = 1 + next(40), nn = next(120);
        for (size_t i = 0; i < pn; ++i) {
            pat += next(other) == 0 || next(4) == 0 ? atoms[next(atom_count)] : "a";
        }
        for (size_t i = 0; i < nn; ++i) {
            name += next(other) == 0 ? chars[next(char_count)] : "a";
        }
        const auto model = model_match_element(pat, name);
        ASSERT_TRUE(model.has_value()) << pat;
        EXPECT_EQ(path::detail::match_element(pat, name), model) << pat << " " << name;
        if (path::detail::valid_pattern(pat)) {
            EXPECT_EQ(path::detail::match_element_linear(pat, name), model) << pat << " " << name;
        }
        matched += *model;
        ++total;
    }
    std::printf("fix-glob-dos: %zu of %zu matched\n", matched, total);
    EXPECT_GT(matched, 200u);   // 269 of this sequence: both answers seen
    EXPECT_LT(matched, 19800u);
}

// DESIGN 603: a name longer than 64 KiB (detail::MaxMatchSubject) is not a
// path and matches nothing (no error: the pattern is well formed), refused
// before anything of it is read; a malformed pattern is still the error
TEST(IoPath_Tests, NamesPast64KiBMatchNothing) {
    constexpr size_t most = path::detail::MaxMatchSubject;
    static_assert(most == 65536);
    EXPECT_TRUE(value_of(path::match("*", sgcl::string(std::string(most, 'a')))));
    auto past = path::match("*", sgcl::string(std::string(most + 1, 'a')));
    ASSERT_TRUE(past);
    EXPECT_FALSE(*past);
    std::string deep;
    while (deep.size() + 2 <= most) {
        deep += deep.empty() ? "a" : "/a";
    }
    std::string pattern;
    for (size_t i = 0; i < deep.size(); i += 2) {
        pattern += i ? "/?" : "?";
    }
    EXPECT_TRUE(value_of(path::match(sgcl::string(pattern), sgcl::string(deep))));
    EXPECT_FALSE(path::match("[", sgcl::string(std::string(most + 1, 'a'))));
}

// fix-glob-dos review: the memory of match_element_linear, a unit one
// character of the name: the name's characters, 4 bytes each, reserved at
// the name's bytes (one a character here, "a"), and the pattern's atoms (a
// few, the same at every size). Bound: 4 a unit, peak and allocated.
// Unmanaged, counted in Release too
TEST(IoPath_Tests, MatchElementLinearMemoryPerCharacter) {
    const auto r = memory_linearity::measure([](size_t n) { return std::string(n, 'a'); },
                                             [](const std::string& name) { return path::detail::match_element_linear("*a?b*", name).value_or(false); },
                                             memory_linearity::Options{.n = 10000, .peak_per_unit = 4, .allocated_per_unit = 4,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("match_element_linear: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// fix-glob-dos review B2: valid_pattern reads a pattern whole, so a class or
// an escape across a separator passes it ("b[/]", "a\/b"), and path::match
// splits it into a malformed element ("b[", "a\"): the backtracking answers
// false where it fails before the bad byte, the matching in place refuses
// the element (nullopt). The fuzzing's check compares the two only where
// every element is well formed (path_fuzz.cpp); the seeds
// regression_split_class and regression_split_escape keep these inputs
TEST(IoPath_Tests, ClassOrEscapeAcrossASeparator) {
    EXPECT_TRUE(path::detail::valid_pattern("b[/]"));
    EXPECT_TRUE(path::detail::valid_pattern("a\\/b"));
    EXPECT_FALSE(path::detail::valid_pattern("b["));
    EXPECT_FALSE(path::detail::valid_pattern("a\\"));
    auto m = path::match("b[/]", "a");
    ASSERT_TRUE(m);
    EXPECT_FALSE(*m);
    auto e = path::match("a\\/b", "x");
    ASSERT_TRUE(e);
    EXPECT_FALSE(*e);
    EXPECT_EQ(path::detail::match_element("b[", "a"), sgcl::optional<bool>(false));   // fails at 'b' first
    EXPECT_FALSE(path::detail::match_element_linear("b[", "a").has_value());
    EXPECT_FALSE(path::detail::match_element_linear("a\\", "x").has_value());
}

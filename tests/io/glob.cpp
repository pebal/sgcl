//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::glob and io::glob_pattern: `**`, braces, the hidden rule, a trailing
// "/". Python's glob (recursive=True, include_hidden) is the oracle of the
// walk, path for path on a tree made here, and glob.translate's regular
// expression the oracle of match() on pairs of patterns and paths; Python
// has no braces, so a pattern with them is held to the union of Python's
// results for its alternatives written out by hand. Then what Python has no
// counterpart of: links not followed by `**`, the limits, the errors.
// Audit io-slog 17: braces and classes that never close compiled in linear
// time; one directory stream open at a time under `**`, whatever the depth.
#include <tests/types.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>   // POSIX only
#endif
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/plain_per_object.h>
#include <tests/source_root.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>

namespace {
    namespace io = sgcl::io;
    namespace fs = std::filesystem;
    using sgcl::string;
    using sgcl::vector;

    // python3 under the tests' time cap (tests/common/capped_run.h; DESIGN
    // 1604): 30 s for the probe, 120 s for one run of the oracle, generous
    // nets; a run the cap ended fails the test as a dropped query. The
    // helper is POSIX only: on Windows the oracle's tests skip as without
    // python3
    bool have_python() {
#if defined(_WIN32)
        return false;
#else
        const sgcl_test::capped_run r = sgcl_test::run_capped("python3 -c 'import glob; glob.translate'", 30);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: python3's probe past its cap of 30 s";
        }
        return r.status == 0;
#endif
    }

    // The script run on the input, in a directory of its own (not the tree's)
    std::string run_python(const std::string& script, const std::string& input) {
        const fs::path dir = fs::path(io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-glob-oracle-*").value().str());
        {
            std::ofstream s(dir / "oracle.py");
            s << script;
            std::ofstream i(dir / "oracle.in", std::ios::binary);
            i << input;
        }
#if !defined(_WIN32)
        // its standard error into the file too (merge_err: after the
        // file's redirection, as the 2>&1 of the line before)
        std::string cmd = "python3 '" + (dir / "oracle.py").string() + "' < '" + (dir / "oracle.in").string() + "' > '" + (dir / "oracle.out").string() + "'";
        const sgcl_test::capped_run r = sgcl_test::run_capped(cmd, 120, {.merge_err = true});
        EXPECT_FALSE(r.capped) << "a dropped query: python3's glob past its cap of 120 s";
        EXPECT_EQ(r.status, 0);
        if (r.capped) {
            fs::remove_all(dir);
            return std::string();
        }
#endif
        std::ifstream o(dir / "oracle.out", std::ios::binary);
        std::stringstream ss;
        ss << o.rdbuf();
        fs::remove_all(dir);
        return ss.str();
    }

    // The sections ("== pattern" and its lines) that differ, for the failure's message
    std::string differences(const std::string& ours, const std::string& theirs) {
        auto sections = [](const std::string& text) {
            std::vector<std::string> out;
            size_t at = 0;
            while (at < text.size()) {
                size_t next = text.find("==", at + 2);
                while (next != std::string::npos && next > 0 && text[next - 1] != '\n') {
                    next = text.find("==", next + 2);
                }
                out.push_back(text.substr(at, next == std::string::npos ? std::string::npos : next - at));
                at = next == std::string::npos ? text.size() : next;
            }
            return out;
        };
        auto a = sections(ours), b = sections(theirs);
        std::string d;
        for (size_t k = 0; k < std::max(a.size(), b.size()); ++k) {
            std::string x = k < a.size() ? a[k] : "", y = k < b.size() ? b[k] : "";
            if (x != y) {
                d += "ours:\n" + x + "python:\n" + y;
            }
        }
        return d;
    }

    std::string joined(const vector<string>& paths) {
        std::string out;
        for (auto& p : paths) {
            out += std::string(p.as_string_view()) + "\n";
        }
        return out;
    }

    struct Tree {
        fs::path root;

        Tree() {
            root = fs::path(io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-glob-*").value().str());
            for (const char* d : {"a/b/c", "a/.h/x", "a/b c", "d", "e/f/g/h", ".top/i", "j[k]", "{x}"}) {
                fs::create_directories(root / d);
            }
            for (const char* f : {"a/f.txt", "a/b/g.txt", "a/b/c/h.txt", "a/b/c/h.cpp", "a/.hid", "a/.h/x/y.txt", "a/b c/s p.txt",
                                  "d/z.cpp", "d/z.h", "top.txt", ".dot", "e/f/g/h/deep.txt", ".top/i/j.txt", "j[k]/l.txt",
                                  "{x}/m.txt", "a/b/ä.txt", "a/b/q?.txt", "e/f/g/x.h"}) {
                std::ofstream(root / f) << "x";
            }
        }

        ~Tree() {
            fs::remove_all(root);
        }

        string at(const std::string& pattern) const {
            return string(root.string() + "/" + pattern);
        }
    };

    const std::vector<std::string> Patterns = {
        "*", "**", "**/", "*/", "**/*", "**/*.txt", "a/**", "a/**/", "a/**/*.txt", "a/*/**", "a/**/c/*", "**/c/**",
        "a/b/*.txt", "a/[bc]*", "a/[!b]*", "a/?", "*/*/*", "**/*.h", "**/**/*.txt", "a/**/**", "e/**/h/*",
        ".*", "a/.*", "**/.*", ".top/**", "a/.h/**", "a/b/c", "a/b/c/", "a/f.txt", "a/f.txt/", "missing", "missing/*",
        "a/b c/*", "a/b/[ä]*", "a/b/q[?].txt", "j[[]k]/*", "{x}/*", "*.txt", "**/[a-d]", "a/b/**/*.cpp",
    };
}

TEST(IoGlob_Tests, AsPythonWalks) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3 with glob.translate (3.13)";
    }
    Tree t;
    std::string input;
    for (bool hidden : {false, true}) {
        for (auto& p : Patterns) {
            input += (hidden ? "1" : "0") + t.at(p).str() + "\n";
        }
    }
    std::string py = run_python(R"(
import glob, sys
for line in sys.stdin.read().split('\n'):
    if not line:
        continue
    hidden, pattern = line[0] == '1', line[1:]
    print('== ' + pattern)
    for p in sorted(set(glob.glob(pattern, recursive=True, include_hidden=hidden))):
        print(p)
)", input);
    std::string ours;
    for (bool hidden : {false, true}) {
        for (auto& p : Patterns) {
            ours += "== " + t.at(p).str() + "\n";
            auto r = io::glob(t.at(p), {.hidden = hidden});
            EXPECT_TRUE(r) << p;
            if (r) {
                ours += joined(*r);
            }
        }
    }
    EXPECT_EQ(ours, py) << differences(ours, py);
}

// A compiled pattern keeps a NUL (parse takes one, and its match works on
// it): glob of the pattern refuses it as glob of the text does, invalid_path
// before the walk, whose stat and opendir would end the path at the NUL. On
// the old code "<root>/d\0x/*" walked <root>/d and gave "<root>/d\0x/z.cpp",
// a path that is not there (DESIGN 1512)
TEST(IoGlob_Tests, ACompiledPatternWithANulIsRefusedAsItsText) {
    Tree t;
    const std::string cut = t.root.string() + "/d" + std::string("\0x", 2);
    for (const std::string& text : {cut + "/*", cut, cut + "/{z.cpp,z.h}", cut + "/**"}) {
        auto direct = io::glob(std::string_view(text));
        ASSERT_FALSE(direct);
        EXPECT_EQ(direct.error().code(), io::errc::invalid_path);
        auto p = io::glob_pattern::parse(string(text));
        ASSERT_TRUE(p) << p.error().message();
        auto walked = io::glob(*p);
        ASSERT_FALSE(walked) << "a path through the directory cut at the NUL: " << (walked && !walked->empty() ? walked->front().str() : std::string());
        EXPECT_EQ(walked.error().code(), io::errc::invalid_path);
        EXPECT_EQ(walked.error().op(), "glob");
        EXPECT_EQ(std::string(walked.error().path().as_string_view()), text);
    }
    // the pattern's match is lexical and keeps the NUL as a byte
    EXPECT_TRUE(io::glob_pattern::parse(string(cut + "/*")).value().match(cut + "/z.cpp"));
    EXPECT_FALSE(io::glob_pattern::parse(string(cut + "/*")).value().match(t.root.string() + "/d/z.cpp"));
}

// match() against glob.translate's expression (Python 3.13), the same
// pairs with the hidden rule and without
TEST(IoGlob_Tests, MatchAsPythonTranslates) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3 with glob.translate (3.13)";
    }
    const std::vector<std::string> patterns = {
        "*", "**", "*/*", "**/*", "**/*.txt", "a/**", "a/**/b", "a/**/b/**", "**/b/**", "a/*/c", "a/?/c", "[ab]/**",
        ".*", "**/.*", "a/.*/c", "*.txt", "a**b", "**b", "a/**/**/c", "a/b", "*/**/*/*", "**/x/*.h",
    };
    const std::vector<std::string> paths = {
        "a", "a/", "b/", "a/b/", "a/b", "a/b/c", "a/x/b", "a/x/y/b", "a/.x/b", ".a", ".a/b", "a/b/.c", "x.txt", ".x.txt", "a/x.txt",
        "a/.b/x.txt", "ab", "axxb", "a/bb", "c", "a/b/c/d/e", "x/y.h", "p/x/y.h", "p/.x/y.h", "a/xb", "b/b/b", "q/a/b/c",
    };
    std::string input;
    for (bool hidden : {false, true}) {
        for (auto& p : patterns) {
            for (auto& q : paths) {
                input += (hidden ? "1" : "0") + p + "\t" + q + "\n";
            }
        }
    }
    std::string py = run_python(R"(
import glob, re, sys
out = []
for line in sys.stdin.read().split('\n'):
    if not line:
        continue
    hidden = line[0] == '1'
    pattern, path = line[1:].split('\t')
    rx = glob.translate(pattern, recursive=True, include_hidden=hidden, seps='/')
    out.append('1' if re.fullmatch(rx, path) else '0')
print(''.join(out))
)", input);
    std::string ours;
    for (bool hidden : {false, true}) {
        for (auto& p : patterns) {
            io::glob_pattern g(string(p), {.hidden = hidden});
            for (auto& q : paths) {
                ours += g.match(string(q)) ? '1' : '0';
            }
        }
    }
    ours += '\n';
    ASSERT_EQ(ours.size(), py.size()) << py;
    // where Python's own two disagree, the walk's is this one's: a class
    // that begins a component takes no hidden name in glob.glob, and does
    // in glob.translate ("[!a]*" against ".x")
    EXPECT_FALSE(io::glob_pattern(string("[!a]*")).match(string(".x")));
    EXPECT_TRUE(io::glob_pattern(string("[!a]*"), {.hidden = true}).match(string(".x")));
    size_t k = 0;
    for (bool hidden : {false, true}) {
        for (auto& p : patterns) {
            for (auto& q : paths) {
                EXPECT_EQ(ours[k], py[k]) << "hidden " << hidden << " pattern " << p << " path " << q;
                ++k;
            }
        }
    }
}

// A part of a pattern is a plain name or not by its bytes, looked for
// sixteen at a time: each of * ? [ and a backslash on every place of a long
// part, and the part without one (compared as a name)
TEST(IoGlob_Tests, MetaOnEveryPlaceOfALongPart) {
    for (size_t place = 0; place < 40; ++place) {
        const std::string head(place, 'n'), tail(40 - place, 'm');
        const std::string name = head + "Z" + tail;
        EXPECT_TRUE(io::glob_pattern(string("d/" + head + "?" + tail)).match(string("d/" + name))) << place;
        EXPECT_TRUE(io::glob_pattern(string("d/" + head + "*" + tail)).match(string("d/" + name))) << place;
        EXPECT_TRUE(io::glob_pattern(string("d/" + head + "[XYZ]" + tail)).match(string("d/" + name))) << place;
        EXPECT_FALSE(io::glob_pattern(string("d/" + head + "[XY]" + tail)).match(string("d/" + name))) << place;
        EXPECT_TRUE(io::glob_pattern(string("d/" + head + "\\?" + tail)).match(string("d/" + head + "?" + tail))) << place;
        EXPECT_FALSE(io::glob_pattern(string("d/" + head + "\\?" + tail)).match(string("d/" + name))) << place;
        EXPECT_TRUE(io::glob_pattern(string("d/" + name)).match(string("d/" + name))) << place;
        EXPECT_FALSE(io::glob_pattern(string("d/" + name)).match(string("d/" + head + "Y" + tail))) << place;
    }
}

// Whether a part has a meta byte is found once when the pattern is
// compiled (a bit of the alternative for its first 32 parts, the part's
// bytes past them): a wildcard or a literal part on each place around the
// 32nd, with and without `**` before it
TEST(IoGlob_Tests, MetaOfEachPartFoundOnce) {
    for (size_t at = 0; at < 40; ++at) {
        for (bool star : {false, true}) {
            std::string pattern = star ? "**/" : "", path = "z/", other = "z/";
            for (size_t i = 0; i < 40; ++i) {
                pattern += i == at ? "c?d" : "p" + std::to_string(i);
                path += i == at ? "cXd" : "p" + std::to_string(i);
                other += i == at ? "cXYd" : "p" + std::to_string(i);
                if (i + 1 < 40) {
                    pattern += '/';
                    path += '/';
                    other += '/';
                }
            }
            if (!star) {
                pattern = "z/" + pattern;
            }
            io::glob_pattern g{string(pattern)};
            EXPECT_TRUE(g.match(string(path))) << at << " " << star;
            EXPECT_FALSE(g.match(string(other))) << at << " " << star;
            // the part literal: the same name only
            std::string literal = pattern;
            literal.replace(literal.find("c?d"), 3, "cXd");
            EXPECT_TRUE(io::glob_pattern{string(literal)}.match(string(path))) << at;
            EXPECT_FALSE(io::glob_pattern{string(literal)}.match(string(other))) << at;
        }
    }
}

TEST(IoGlob_Tests, BracesAsTheUnionOfTheirAlternatives) {
    if (!have_python()) {
        GTEST_SKIP() << "no python3";
    }
    Tree t;
    struct Case {
        std::string pattern;
        std::vector<std::string> alternatives;
    };
    const std::vector<Case> cases = {
        {"**/*.{txt,cpp}", {"**/*.txt", "**/*.cpp"}},
        {"{a,d}/*", {"a/*", "d/*"}},
        {"a/{b/{c,x},f.txt}", {"a/b/c", "a/b/x", "a/f.txt"}},
        {"{a,a}/f.txt", {"a/f.txt"}},
        {"{,a/}*.txt", {"*.txt", "a/*.txt"}},
        {"e/**/{g,h}/*", {"e/**/g/*", "e/**/h/*"}},
        {"{x}/*", {"{x}/*"}},          // no comma: braces as they are
        {"[{]x}/*", {"{x}/*"}},        // a brace in a class is the character
    };
    std::string input;
    for (auto& c : cases) {
        input += "==\n";
        for (auto& a : c.alternatives) {
            input += t.at(a).str() + "\n";
        }
    }
    std::string py = run_python(R"(
import glob, sys
groups = sys.stdin.read().split('==\n')[1:]
for g in groups:
    found = set()
    for pattern in g.split('\n'):
        if pattern:
            found |= set(glob.glob(pattern, recursive=True))
    print('==')
    for p in sorted(found):
        print(p)
)", input);
    std::string ours;
    for (auto& c : cases) {
        ours += "==\n";
        auto r = io::glob(t.at(c.pattern));
        EXPECT_TRUE(r) << c.pattern;
        if (r) {
            ours += joined(*r);
        }
    }
    EXPECT_EQ(ours, py) << differences(ours, py);
}

TEST(IoGlob_Tests, LinksAreNotFollowedByDoubleStar) {
    Tree t;
    fs::create_directory_symlink(t.root / "a", t.root / "d/loop");   // a loop for a walk that follows links
    auto all = io::glob(t.at("d/**"));
    ASSERT_TRUE(all);
    EXPECT_EQ(joined(*all), t.at("d/").str() + "\n" + t.at("d/loop").str() + "\n" + t.at("d/z.cpp").str() + "\n" + t.at("d/z.h").str() + "\n");
    // a wildcard in the middle goes through it, as Go and Python do
    auto through = io::glob(t.at("d/*/f.txt"));
    ASSERT_TRUE(through);
    EXPECT_EQ(joined(*through), t.at("d/loop/f.txt").str() + "\n");
    // and a trailing "/" takes the link for the directory it is
    auto dirs = io::glob(t.at("d/*/"));
    ASSERT_TRUE(dirs);
    EXPECT_EQ(joined(*dirs), t.at("d/loop/").str() + "\n");
}

TEST(IoGlob_Tests, MalformedPatterns) {
    for (const char* bad : {"a/[b", "[z-a]", "x\\", "a/[]"}) {
        auto r = io::glob(string(bad));
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), io::errc::invalid_pattern);
        EXPECT_EQ(r.error().path(), string(bad));
        EXPECT_FALSE(io::glob_pattern::parse(string(bad)));
        EXPECT_THROW(io::glob_pattern(string(bad)), sgcl::bad_expected_access<io::error>);
    }
    // braces past 1024 alternatives: eleven pairs are 2048
    std::string many;
    for (int i = 0; i < 11; ++i) {
        many += "{a,b}";
    }
    EXPECT_EQ(io::glob(string(many)).error().code(), io::errc::invalid_pattern);
    std::string ten;
    for (int i = 0; i < 10; ++i) {
        ten += "{a,b}";
    }
    EXPECT_TRUE(io::glob_pattern::parse(string(ten)));   // 1024: the most
    // the empty pattern names nothing; unmatched braces are characters
    EXPECT_TRUE(io::glob(string())->empty());
    EXPECT_TRUE(io::glob_pattern(string("{a,b")).match(string("{a,b")));
    EXPECT_TRUE(io::glob_pattern(string("a,b}")).match(string("a,b}")));
    EXPECT_TRUE(io::glob_pattern(string("\\{a,b}")).match(string("{a,b}")));   // escaped
}

TEST(IoGlob_Tests, ThePattern) {
    io::glob_pattern p(string("src/**/*.{cpp,h}"));
    EXPECT_EQ(p.text(), "src/**/*.{cpp,h}");
    EXPECT_FALSE(p.is_literal());
    EXPECT_TRUE(p.match(string("src/a.cpp")));
    EXPECT_TRUE(p.match(string("src/x/y/z.h")));
    EXPECT_FALSE(p.match(string("src/x/y/z.hpp")));
    EXPECT_FALSE(p.match(string("src/.x/z.h")));    // hidden
    EXPECT_FALSE(p.match(string("/src/a.cpp")));    // rooted is another path
    EXPECT_FALSE(p.match(string("lib/a.cpp")));
    EXPECT_TRUE(io::glob_pattern(string("a/b.txt")).is_literal());
    EXPECT_FALSE(io::glob_pattern(string("a/{b,c}")).is_literal());
    EXPECT_TRUE(io::glob_pattern(string("a/{b}")).is_literal());
    io::glob_pattern copy = p;
    EXPECT_EQ(copy.text(), p.text());
    // hidden names by the option, never "." and ".."
    io::glob_pattern all(string("**/*"), {.hidden = true});
    EXPECT_TRUE(all.match(string(".x/.y")));
    EXPECT_FALSE(all.match(string("a/../b")));
    EXPECT_FALSE(io::glob_pattern(string(".*")).match(string("..")));
    EXPECT_TRUE(io::glob_pattern(string(".*")).match(string(".x")));
    // a trailing "/": directories
    io::glob_pattern dirs(string("a/**/"));
    EXPECT_TRUE(dirs.match(string("a/")));
    EXPECT_TRUE(dirs.match(string("a/b/")));
    EXPECT_FALSE(dirs.match(string("a/b")));
    // the root
    EXPECT_TRUE(io::glob_pattern(string("/")).match(string("/")));
    auto root = io::glob(string("/"));
    ASSERT_TRUE(root);
    EXPECT_EQ(joined(*root), "/\n");
    // many `**`: no blow-up on a long path that does not match
    io::glob_pattern stars(string("**/a/**/a/**/a/**/a/**/a/**/b"));
    std::string long_path;
    for (int i = 0; i < 200; ++i) {
        long_path += "a/";
    }
    long_path += "c";
    EXPECT_FALSE(stars.match(string(long_path)));
}

namespace {
    sgcl::async::task<std::string> glob_in_a_task(string pattern) {
        auto r = co_await io::async_glob(pattern);
        co_return r ? std::to_string(r->size()) : std::string(r.error().message().as_string_view());
    }
}

TEST(IoGlob_Tests, FromATask) {
    Tree t;
    EXPECT_EQ(sgcl::async::spawn(glob_in_a_task(t.at("**/*.txt"))).wait(), "10");
    EXPECT_EQ(sgcl::async::spawn(glob_in_a_task(string("[x"))).wait(), "glob [x: invalid pattern");
    // the glob of a compiled pattern
    io::glob_pattern p(t.at("a/b/*"));
    auto r = io::glob(p);
    ASSERT_TRUE(r);
    EXPECT_EQ(joined(*r), t.at("a/b/c").str() + "\n" + t.at("a/b/g.txt").str() + "\n" + t.at("a/b/q?.txt").str() + "\n" + t.at("a/b/ä.txt").str() + "\n");
}

// Audit io-slog 17: a '{' that never closes, or holds no comma, was searched
// for its '}' to the end of the pattern, each one: "{"×100000 took 5·10^9
// steps. Linear now, with the unclosed classes ("["×n) too, and the
// braces that do close expanded as before
TEST(IoGlob_Tests, PathologicalBracesInLinearTime) {
    auto parse = [](const std::string& p) { return io::glob_pattern::parse(string(p)).has_value(); };
    EXPECT_LINEAR([](size_t n) { return std::string(n, '{'); }, parse, linearity::Options{.n = 2000, .max_n = 1u << 20});
    EXPECT_LINEAR([](size_t n) { return std::string(n, '['); }, parse, linearity::Options{.n = 2000, .max_n = 1u << 20});
    EXPECT_LINEAR([](size_t n) {
        std::string p;
        for (size_t i = 0; i < n / 3; ++i) {
            p += "{a,";   // commas, never a '}'
        }
        return p;
    }, parse, linearity::Options{.n = 3000, .max_n = 1u << 20});
    EXPECT_LINEAR([](size_t n) { return std::string(n, '{') + "a,b}"; }, parse, linearity::Options{.n = 2000, .max_n = 1u << 20});
    const std::string braces(100000, '{');
    auto p = io::glob_pattern::parse(string(braces));
    // the work of a parse, not its wall-clock time (a second before, which
    // a loaded machine stretches): 5 * 10^9 steps on the old code, a
    // linear walk now; the bound 100 ms of nominal work (instructions / 8e9)
    EXPECT_LT(linearity::work_of([&] { (void)io::glob_pattern::parse(string(braces)); }), 0.1 * sanitizer::work_factor);
    ASSERT_TRUE(p);
    EXPECT_TRUE(p->is_literal());   // braces that never close are characters
    EXPECT_FALSE(p->match(string(braces)));   // a subject past 64 KiB is not a path (DESIGN 603)
    const std::string most(io::path::detail::MaxMatchSubject, '{');
    EXPECT_TRUE(io::glob_pattern(string(most)).match(string(most)));
    // the expansion as before: nested, escaped, a comma inside a class or an inner brace
    auto alternatives = [](const char* pattern, std::initializer_list<const char*> paths) {
        io::glob_pattern g{string(pattern)};
        for (const char* path : paths) {
            EXPECT_TRUE(g.match(string(path))) << pattern << " " << path;
        }
    };
    alternatives("{a,{b,c}}", {"a", "b", "c"});
    alternatives("{a,b}{c,d}", {"ac", "ad", "bc", "bd"});
    alternatives("x{a\\,b,c}", {"xa,b", "xc"});
    alternatives("{[,]a,b}", {",a", "b"});
    alternatives("{{a,b}", {"{a", "{b"});
    alternatives("{a}{b,c}", {"{a}b", "{a}c"});
    EXPECT_FALSE(io::glob_pattern(string("{a,{b,c}}")).match(string("{b,c}")));
    EXPECT_FALSE(io::glob_pattern(string("x{a\\,b,c}")).match(string("xa")));
    // braces that do close, one after another or nested: the limits
    // counted from the pattern before anything is expanded (final review of
    // P27: "{a,b}"×20000 paired the pattern again at every level of the
    // expansion before a limit was looked at: billions of steps, gigabytes)
    EXPECT_LINEAR([](size_t n) {
        std::string p;
        for (size_t i = 0; i < n / 5; ++i) {
            p += "{a,b}";
        }
        return p;
    }, parse, linearity::Options{.n = 5000, .max_n = 1u << 20});
    EXPECT_LINEAR([](size_t n) {
        std::string p;
        for (size_t i = 0; i < n / 4; ++i) {
            p += "{a,";
        }
        p += "z";
        for (size_t i = 0; i < n / 4; ++i) {
            p += "}";
        }
        return p;
    }, parse, linearity::Options{.n = 4000, .max_n = 1u << 20});
    std::string sequence;
    for (int i = 0; i < 20000; ++i) {
        sequence += "{a,b}";
    }
    EXPECT_EQ(io::glob_pattern::parse(string(sequence)).error().code(), io::errc::invalid_pattern);
    EXPECT_LT(linearity::work_of([&] { (void)io::glob_pattern::parse(string(sequence)); }), 0.1 * sanitizer::work_factor);
    // 1023 braces nested: 1024 alternatives, the most; 1024 nested: refused
    auto nested = [](int depth) {
        std::string p;
        for (int i = 0; i < depth; ++i) {
            p += "{" + std::to_string(i) + ",";
        }
        p += "z";
        p += std::string(size_t(depth), '}');
        return p;
    };
    auto deepest = io::glob_pattern::parse(string(nested(1023)));
    ASSERT_TRUE(deepest);
    EXPECT_TRUE(deepest->match(string("0")));
    EXPECT_TRUE(deepest->match(string("1022")));
    EXPECT_TRUE(deepest->match(string("z")));
    EXPECT_FALSE(deepest->match(string("1023")));
    EXPECT_EQ(io::glob_pattern::parse(string(nested(1024))).error().code(), io::errc::invalid_pattern);
    // past 16 MB of alternatives in all: refused, as past 1024 of them
    std::string big(5u << 20, 'x');
    EXPECT_EQ(io::glob_pattern::parse(string((big + "{a,b}{c,d}").c_str())).error().code(), io::errc::invalid_pattern);
    EXPECT_TRUE(io::glob_pattern::parse(string((big + "{a,b}").c_str())));
}

// Audit io-slog 17: `**` held a directory stream open at every level of
// the tree, so past the limit of descriptors the deeper directories were
// skipped without an error; one stream at a time now. 100 levels under a
// limit of 16 descriptors more than the process has
TEST(IoGlob_Tests, DeepTreeUnderFewDescriptors) {
    const std::string root = io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-glob-deep-*").value().str();
    std::string dir = root;
    for (int i = 0; i < 100; ++i) {
        dir += "/d";
        ASSERT_EQ(::mkdir(dir.c_str(), 0755), 0);
    }
    ASSERT_TRUE(io::write_file(string((dir + "/leaf.txt").c_str()), string("x")));
    struct rlimit old;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &old), 0);
    int highest = 0;
    for (int fd = 0; fd < 4096; ++fd) {
        if (::fcntl(fd, F_GETFD) != -1) {
            highest = fd;
        }
    }
    struct rlimit low = old;
    low.rlim_cur = rlim_t(highest + 1 + 16);
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &low), 0);
    auto found = io::glob(string((root + "/**/leaf.txt").c_str()));
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &old), 0);
    ASSERT_TRUE(found);
    ASSERT_EQ(found->size(), 1u);
    EXPECT_EQ((*found)[0], string((dir + "/leaf.txt").c_str()));
    io::remove_all(string(root.c_str()));
}

// `**` at the sizes where its memo (gone since fuzz-caps, which matches the
// runs between `**` in place) went from the object to vectors, 16 parts and
// 256 bits: the same answers on both sides of each, and a reused pattern
// answering each path afresh
TEST(IoGlob_Tests, DoubleStarMemoAtItsInlineLimits) {
    auto path_of = [](size_t n, const char* last) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += "a/";
        }
        return p + last;
    };
    // 15 and 16 parts (inline rows), 17 (vector rows): "**/a/.../x"
    for (size_t parts : {15u, 16u, 17u}) {
        std::string pat = "**";
        for (size_t i = 1; i + 1 < parts; ++i) {
            pat += "/a";
        }
        pat += "/x";
        io::glob_pattern g{string(pat)};
        EXPECT_TRUE(g.match(string(path_of(parts - 2, "x")))) << parts;
        EXPECT_TRUE(g.match(string(path_of(parts + 5, "x")))) << parts;
        EXPECT_FALSE(g.match(string(path_of(parts - 3, "x")))) << parts;
        EXPECT_FALSE(g.match(string(path_of(parts + 5, "y")))) << parts;
    }
    // two `**`: rows * (names + 1) bits at 256 (inline) and past it
    io::glob_pattern two{string("**/b/**/x")};
    for (size_t names : {126u, 127u, 128u, 200u}) {   // (names + 1) * 2 = 254, 256, 258, 402 bits
        std::string p = path_of(names - 3, "b/a/x");
        EXPECT_TRUE(two.match(string(p))) << names;
        EXPECT_FALSE(two.match(string(path_of(names - 1, "x")))) << names;
    }
}

// glob-bound (fuzz finding crash-49f3223e, the seed nested-braces-long-components):
// 612 alternatives of 33 components each, the braces nested in a few of
// them, took 3.74 MB in the fuzz's memory mode where its row
// (tests/fuzz/memory_bounds.txt, io/glob: 8 bytes a byte of the expansion,
// counted as the harness counts it, + 1 MiB) allows 3.41 MB. Every
// component was a string of its own (20 196) and every alternative's
// vector of them grew a buffer after another (the old ones left to the
// next collection, which an input's managed bytes count whole). Now a
// component already made in the compile (the previous alternative's at
// its place, or one in the compile's tables) is that string, and the
// vectors are made once at their size: 0.71 MB in the fuzz's memory mode
// (managed 3.56 MB -> 0.49 MB). In Release (unmanaged only) the peak
// measured 1.51 MB before, 0.57 MB now.
// The memory is counted as the harness does: the pattern compiled twice
// (parse, then the constructor), the unit the expansion's bytes and a
// std::string per alternative. Managed memory is counted in Debug and the
// fuzz build only (memory_meter.h); the state's own words and strings are
// counted from the state, in every build.
TEST(IoGlob_Tests, ExpansionMemoryOfTheFuzzFinding) {
    std::ifstream f(std::string(source_root_text()) + "/tests/io/fuzz/seeds/glob/nested-braces-long-components", std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string input = ss.str();
    ASSERT_EQ(input.size(), 661u);
    const std::string p1 = input.substr(0, input.find('\0'));   // the harness's first pattern
    std::vector<std::string> expanded;
    ASSERT_TRUE(io::detail::glob_expand(p1, expanded));
    size_t unit = 0;
    for (const std::string& a : expanded) {
        unit += a.size() + sizeof(std::string);
    }
    ASSERT_EQ(expanded.size(), 612u);
    const string text(p1);
    memory_meter m;
    auto parsed = io::glob_pattern::parse(text);
    io::glob_pattern again(text);
    m.stop();
    ASSERT_TRUE(parsed);
    std::printf("glob-bound: unit=%zu peak=%zu (managed %zu, counted: %d) bound=%zu\n", 2 * unit, m.peak_bytes(), m.managed().peak_bytes,
                int(memory_meter::managed_counted), 8 * 2 * unit + (size_t(1) << 20));
    EXPECT_LE(m.peak_bytes(), 8 * 2 * unit + (size_t(1) << 20));
    // the state: one word a component, made once, and a string only for a
    // component that differs from the previous alternative's at its place
    // (from the start or from the end)
    const io::detail::GlobState& s = io::detail::GlobAccess::state(*parsed);
    size_t components = 0, words = 0;
    std::set<const char*> strings;
    for (const io::detail::GlobAlternative& a : s.alternatives) {
        components += a.parts.size();
        words += a.parts.capacity();
        for (const string& part : a.parts) {
            strings.insert(part.data());
        }
    }
    std::printf("glob-bound: alternatives=%zu components=%zu words=%zu strings=%zu\n", s.alternatives.size(), components, words, strings.size());
    EXPECT_EQ(components, 612u * 33);
    // a buffer's size class is at most 1.5 times the one below it
    // (core/detail/maker.h: 33 words take the class of 42)
    EXPECT_LE(words, components * 3 / 2);
    EXPECT_LE(strings.size(), 2 * s.alternatives.size());   // 20 196 before
}

// The memory of a compiled pattern a component of its alternatives: a
// prefix of n components under 100 braces nested, 101 alternatives of n + 1
// components. One more component is 2 bytes of each alternative's text
// (202 a unit, the fuzz row's unit), a word in each one's vector (808) and
// one string shared by all; the bound is the row's 8 a byte of the
// expansion, 1616, for the peak and the total (a doubling's old buffers
// and a string a component were 3.4 KB a unit). Managed memory is counted
// in Debug only: skipped in Release
TEST(IoGlob_Tests, ExpansionMemoryLinearInTheComponents) {
    auto gen = [](size_t n) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += "z/";
        }
        for (int i = 0; i < 100; ++i) {
            p += "{a,";
        }
        p += "q";
        p += std::string(100, '}');
        return string(p);
    };
    EXPECT_MEMORY_LINEAR(gen, [](const string& p) { return io::glob_pattern::parse(p).has_value(); },
                         // n up to 600: 101 alternatives of 601 components, within the 64 Ki of DESIGN 603
                         memory_linearity::Options{.n = 150, .peak_per_unit = 1616, .allocated_per_unit = 1616});
}

// Review G2 of glob-bound: one alternative of 1-character components,
// "a/" x 200 000 (the seed large-one-alternative-short-components), had a
// string for every component (12 bytes for 2 of the expansion: 6 a byte on
// top of the word's 4) and a vector of views beside them, 16 bytes a
// component grown by doubling (4.2 MB here). Now a component of one
// character is made once in a compile (any other one too while it keeps its
// slot of the keyed table), and the components are counted before their
// vector is made, without a vector of views. What stays a component: its
// word (managed, counted in Debug only) and its 2 bytes of the expansion.
// Unmanaged (counted in Release too): the expansion's text, built in a
// std::string and copied once into the expansion's vector (2 + up to 4 of
// the doubling at the copy), and the tables of a fixed size (256 + 4096
// pointers, 34 KB): the bounds 8 bytes a component (peak and allocated;
// measured 3.1 and 4.1), and 6 a component + 64 KB at 200 000 (measured
// 0.82 MB). Before: 16 a component of views (32 allocated, the doubling's
// sum) on top: 41 a component of peak, 6.7 MB at 200 000.
// DESIGN 603: 200 000 components are past GlobMaxComponents (64 Ki, the
// separators and one more an alternative): the input is refused now, and
// the most one alternative may hold, 65 535 separators, is measured.
TEST(IoGlob_Tests, ExpansionMemoryOfOneAlternative) {
    auto gen = [](size_t n) {
        std::string p;
        p.reserve(2 * n);
        for (size_t i = 0; i < n; ++i) {
            p += "a/";
        }
        return string(p);
    };
    const auto r = memory_linearity::measure(gen, [](const string& p) { return io::glob_pattern::parse(p).has_value(); },
                                             memory_linearity::Options{.n = 10000, .peak_per_unit = 8, .allocated_per_unit = 8,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
    std::printf("glob-bound G2: %s\n", r.describe().c_str());
    // the reviewer's input, 200 000 components, refused; the most there may
    // be: one string for 65 536 components, a word each
    EXPECT_FALSE(io::glob_pattern::parse(gen(200000)));
    EXPECT_FALSE(io::glob_pattern::parse(gen(65536)));   // 65 536 separators and the alternative: one past
    const string text = string(gen(65535).as_string_view().substr(0, 2 * 65535 - 1)) + string("/a");   // "a/" x 65 535 + "a"
    ASSERT_EQ(std::count(text.as_string_view().begin(), text.as_string_view().end(), '/'), 65535);
    memory_meter m;
    auto g = io::glob_pattern::parse(text);
    m.stop();
    ASSERT_TRUE(g);
    const io::detail::GlobState& s = io::detail::GlobAccess::state(*g);
    ASSERT_EQ(s.alternatives.size(), 1u);
    const vector<string>& parts = s.alternatives[0].parts;
    ASSERT_EQ(parts.size(), 65536u);
    // a range of pages rounded up, at most a page of 64 KB (8192 words) more
    // (73 726; 204 798 for 200 000 before), never a doubling's 131 072
    EXPECT_LE(parts.capacity(), parts.size() + 8192);
    std::set<const char*> strings;
    for (const string& part : parts) {
        strings.insert(part.data());
    }
    EXPECT_EQ(strings.size(), 1u);   // a string each before
    std::printf("glob-bound G2: unmanaged peak=%zu managed=%zu (counted: %d) strings=%zu\n", m.unmanaged().peak_bytes, m.managed().allocated_bytes,
                int(memory_meter::managed_counted), strings.size());
    EXPECT_LE(m.unmanaged().peak_bytes, 6 * parts.size() + 64 * 1024);
    // the fuzz row, one compile: 8 a byte of the expansion and its std::string, + 1 MiB
    EXPECT_LE(m.peak_bytes(), 8 * (text.size() + sizeof(std::string)) + (size_t(1) << 20));
}

// fuzz-caps: a match with `**` kept a bit for each pair of a `**` and a
// component of the path, allocated and cleared before the search: the
// fuzzing's seed large-double-stars, 20 000 runs "a" between `**` against
// 100 001 components, held 252 MB (2 x 10^9 bits) for 300 KB of input. Now
// the runs are matched each where it first fits after the one before:
// nothing but the path's components, 8 bytes each (240 KB here for 30 001,
// the most a path of 64 KiB holds of them with the runs' 20 000: DESIGN 603;
// its vector grown by doubling: up to 3 x at the last growth), and the work
// a try a run (counted by the tests of deep_walks.cpp). Unmanaged, counted
// in Release too
TEST(IoGlob_Tests, DoubleStarMatchMemoryIsThePathsComponents) {
    std::string pattern;
    for (int i = 0; i < 20000; ++i) {
        pattern += "a/**/";
    }
    pattern += "x";
    std::string path;
    for (int i = 0; i < 30000; ++i) {
        path += "a/";
    }
    path += "x";
    auto g = io::glob_pattern::parse(string(pattern));
    ASSERT_TRUE(g);
    const string p(path);
    memory_meter m;
    const bool matched = g->match(p);
    m.stop();
    EXPECT_TRUE(matched);
    std::printf("fuzz-caps glob: unmanaged peak=%zu for %zu components\n", m.unmanaged().peak_bytes, size_t(30001));
    EXPECT_LE(m.unmanaged().peak_bytes, 3 * 8 * size_t(30001) + 64 * 1024);   // 250 MB before, for 100 001
    // and with a hidden name the `**` may not pass: no match, as before
    std::string hidden = path;
    hidden.replace(2 * 15000, 1, ".h");
    EXPECT_FALSE(g->match(string(hidden)));
}

// fix-glob-dos (fuzz finding timeout-f7b0a6f2, the final fuzz run of
// 2026-10-17): a run of 38 119 literal parts between two `**`, a "za" near
// its end, against a path of 100 000 components "a" was tried at each
// component, its parts compared until the "za": 4 x 10^9 comparisons,
// still running after 4 minutes. A run of literal parts whose tries
// compare more than 4 parts a place is searched in the path's bytes from
// there on (Knuth, Morris and Pratt), linear in them and in the run's. The
// work counted: a run of n/2 parts "a" and a last "z" against n
// components "a" (on the old search, quadratic: the ratio 16 for 4n)
TEST(IoGlob_Tests, LongLiteralRunBetweenDoubleStarsIsLinear) {
    struct Input {
        io::glob_pattern pattern;
        string path;
    };
    auto gen = [](size_t n) {
        std::string p = "**/";
        for (size_t i = 0; i + 1 < n / 2; ++i) {
            p += "a/";
        }
        p += "z/**";
        std::string q;
        for (size_t i = 0; i < n; ++i) {
            q += "a/";
        }
        q += "x";
        return Input{io::glob_pattern(string(p)), string(q)};
    };
    // paths up to 30 000 components (60 001 bytes): within the 64 KiB a subject may have
    EXPECT_LINEAR(gen, [](const Input& in) { return in.pattern.match(in.path); }, linearity::Options{.n = 2000, .max_n = 30000});
    // the finding's shape: the run found where it ends the path
    Input in = gen(2000);
    EXPECT_FALSE(in.pattern.match(in.path));
    std::string found = "**/";
    for (int i = 0; i < 999; ++i) {
        found += "a/";
    }
    found += "z/**";
    std::string path;
    for (int i = 0; i < 2000; ++i) {
        path += "a/";
    }
    EXPECT_TRUE(io::glob_pattern(string(found)).match(string(path + "z/x")));
    EXPECT_FALSE(io::glob_pattern(string(found)).match(string(path + "z")));   // the last `**` asks for one component more
    EXPECT_TRUE(io::glob_pattern(string(found)).match(string(path + "z/")));   // or the directory itself
    // the count: a run failing at its second part is tried at each place,
    // nothing more (37 places for "a/b/c/d" before the tail, among 40
    // components "a"); the finding's shape, 99 parts "a" and a last "z"
    // against 1000 components "a", is tried at 5 places (500 tests, past 4
    // a place: 4 x (5 + 100)), then searched in the bytes from the sixth
    // on, a count a component (995): 1000, where the tries alone took 901
    // places of 100 tests each
    auto count = [](const char* pattern, size_t components) {
        io::glob_pattern g{string(pattern)};
        const auto& a = io::detail::GlobAccess::state(g).alternatives[0];
        std::string q;
        for (size_t i = 0; i < components; ++i) {
            q += "a/";
        }
        q += "x";
        std::vector<io::detail::GlobName> names;
        for (uint32_t at = 0; at < q.size(); at += 2) {
            names.push_back(io::detail::GlobName{at, 1});
        }
        size_t tries = 0;
        EXPECT_FALSE(io::detail::glob_match_stars(a, q, names, false, false, &tries));
        return tries;
    };
    EXPECT_EQ(count("**/a/b/c/d/**/x", 40), 37u);
    std::string long_run = "**/";
    for (int i = 0; i < 99; ++i) {
        long_run += "a/";
    }
    long_run += "z/**/x";
    EXPECT_EQ(count(long_run.c_str(), 1000), 1000u);
}

// fix-glob-dos: the search in the bytes answers as the tries at each
// component. Runs of 2 to 31 literal parts over "a", "b" and "ab" written
// twice, as they are and with each part a class ("[a]", "[a]b": a
// wildcard, so tried at each component to the end), against paths of
// "a", "b", "ab", "ba" (a run's first part is a suffix of it, never the
// whole), ".h" (a hidden name the `**` may not pass), "" (an empty
// component, "a//b") and their ends: the same answer each time. Mostly
// "a" on both sides in most rounds, so that the tries compare many parts
// a place and the literal run goes to the search in the bytes (counted:
// the rounds where its count of tries differs from the class's)
TEST(IoGlob_Tests, LiteralRunSearchAnswersAsTheTries) {
    const char* parts[] = {"a", "b", "ab"};
    const char* classes[] = {"[a]", "[b]", "[a]b"};
    const char* names[] = {"a", "b", "ab", "ba", ".h", ""};
    uint64_t state = 0x9E3779B97F4A7C15ull;
    auto next = [&](uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    // a part or a name other than "a" one time in `other`
    auto pick = [&](uint64_t other, uint64_t choices) { return next(other) == 0 ? next(choices) : 0; };
    size_t matched = 0, searched = 0;
    for (int round = 0; round < 4000; ++round) {
        std::string literal = "**/", wildcard = "**/";
        const uint64_t other = uint64_t(2) << next(5);   // 2, 4, ..., 32
        const size_t run = 2 + next(30);
        std::vector<std::string> run_names;
        for (size_t i = 0; i < run; ++i) {
            const size_t k = pick(other, 3);
            run_names.push_back(parts[k]);
            literal += std::string(parts[k]) + "/";
            wildcard += std::string(classes[k]) + "/";
        }
        const char* ends[] = {"**", "**/x", "**/b"};
        const char* end = ends[next(3)];
        literal += end;
        wildcard += end;
        std::vector<std::string> path_names;
        const size_t count = 4 + next(200);
        for (size_t i = 0; i < count; ++i) {
            path_names.push_back(names[pick(other, next(8) == 0 ? 6 : 4)]);
        }
        if (next(2)) {   // the run in the path, at a place of its own
            const size_t at = next(count + 1);
            for (size_t i = run; i-- > 0;) {
                path_names.insert(path_names.begin() + at, run_names[i]);
            }
        }
        std::string path;
        for (const std::string& n : path_names) {
            path += n + "/";
        }
        path += next(2) ? "x" : "b";
        if (next(4) == 0) {
            path += "/";
        }
        io::glob_pattern l{string(literal)}, w{string(wildcard)};
        const bool m = l.match(string(path));
        EXPECT_EQ(m, w.match(string(path))) << literal << " " << path;
        matched += m;
        // the tries of the run alone, as glob_match makes them (a path not rooted)
        std::vector<io::detail::GlobName> components;
        for (size_t at = 0; at < path.size();) {
            size_t stop = path.find('/', at);
            stop = stop == std::string::npos ? path.size() : stop;
            if (stop > at) {
                components.push_back(io::detail::GlobName{uint32_t(at), uint32_t(stop - at)});
            }
            at = stop + 1;
        }
        const bool trailing = path.back() == '/';
        size_t tries_l = 0, tries_w = 0;
        const bool ml = io::detail::glob_match_stars(io::detail::GlobAccess::state(l).alternatives[0], path, components, false, trailing, &tries_l);
        const bool mw = io::detail::glob_match_stars(io::detail::GlobAccess::state(w).alternatives[0], path, components, false, trailing, &tries_w);
        EXPECT_EQ(ml, mw) << literal << " " << path;
        searched += tries_l != tries_w;
    }
    std::printf("fix-glob-dos: %zu of 4000 matched, %zu searched in the bytes\n", matched, searched);
    EXPECT_GT(matched, 400u);   // both answers seen
    EXPECT_LT(matched, 3600u);
    EXPECT_GT(searched, 200u);   // 328 of this sequence (1249 matched)
}

// fix-glob-dos: the search over `**` as it was at a6df0142f, each run tried
// at each place in turn (sgcl/io/glob.cpp), the model of the tests below
namespace {
    bool model_match_stars(const io::detail::GlobAlternative& a, std::string_view path, const std::vector<io::detail::GlobName>& names,
                           bool hidden, bool trailing, size_t* tries = nullptr) {
        auto name = [&](size_t k) noexcept {
            return path.substr(names[k].at, names[k].size);
        };
        auto star = [](const string& part) noexcept {
            return part.as_string_view() == "**";
        };
        const sgcl::vector<string>& parts = a.parts;
        const size_t count = parts.size();
        const size_t total = names.size();
        // the parts before the first `**`, from the path's first component
        size_t head = 0;
        while (head < count && !star(parts[head])) {
            ++head;
        }
        // the parts after the last `**`, up to the path's last component
        size_t tail_at = count;
        while (tail_at > head && !star(parts[tail_at - 1])) {
            --tail_at;
        }
        const size_t tail = count - tail_at;
        if (head + tail > total) {
            return false;
        }
        const size_t limit = total - tail;
        for (size_t i = 0; i < head; ++i) {
            if (!io::detail::glob_component(a.parts[i].as_string_view(), name(i), hidden)) {
                return false;
            }
        }
        for (size_t i = 0; i < tail; ++i) {
            if (!io::detail::glob_component(a.parts[tail_at + i].as_string_view(), name(limit + i), hidden)) {
                return false;
            }
        }
        // each run of parts between two `**`, where it first begins after
        // the run before: a `**` passes over visible components only
        size_t at = head;
        for (size_t p = head + 1; p + 1 < tail_at;) {
            if (star(parts[p])) {
                ++p;
                continue;
            }
            size_t end = p;
            while (!star(parts[end])) {
                ++end;
            }
            const size_t run = end - p;
            bool found = false;
            for (size_t j = at; j + run <= limit; ++j) {
                if (tries) {
                    ++*tries;
                }
                size_t i = 0;
                while (i < run && io::detail::glob_component(a.parts[p + i].as_string_view(), name(j + i), hidden)) {
                    ++i;
                }
                if (i == run) {
                    at = j + run;
                    found = true;
                    break;
                }
                if (!io::detail::glob_visible("", name(j), hidden)) {
                    break;
                }
            }
            if (!found) {
                return false;
            }
            p = end;
        }
        // the last `**`: the components left before the tail, visible,
        // and one at least where it ends the pattern of a path without
        // a trailing "/"
        if (tail == 0 && !trailing && at == limit) {
            return false;
        }
        for (size_t k = at; k < limit; ++k) {
            if (!io::detail::glob_visible("", name(k), hidden)) {
                return false;
            }
        }
        return true;
    }


    // a path's components as glob_match makes them (a path not rooted)
    std::vector<io::detail::GlobName> components_of(const std::string& path) {
        std::vector<io::detail::GlobName> names;
        for (size_t at = 0; at < path.size();) {
            size_t stop = path.find('/', at);
            stop = stop == std::string::npos ? path.size() : stop;
            if (stop > at) {
                names.push_back(io::detail::GlobName{uint32_t(at), uint32_t(stop - at)});
            }
            at = stop + 1;
        }
        return names;
    }
}

// fix-glob-dos (a): a run between two `**` with a wildcard part was tried
// at each component, its parts compared until one failed: "**/a*/" + "a/" x k
// + "z*/**" against n components "a", |run| x |path|. Past 4 tests a place
// the run is searched by its blocks of literal parts in the path's bytes,
// its wildcard parts tested where those agree: linear, counted as the
// processor's instructions with the run and the path growing together (the
// old ratio at 4n: 16)
TEST(IoGlob_Tests, WildcardRunBetweenDoubleStarsIsLinear) {
    struct Input {
        io::glob_pattern pattern;
        string path;
    };
    auto gen = [](const char* front, const char* middle, const char* back) {
        return [=](size_t n) {
            std::string p = std::string("**/") + front;
            for (size_t i = 0; i < n / 8; ++i) {
                p += "a/";
            }
            p += middle;
            for (size_t i = 0; i < n / 8; ++i) {
                p += "a/";
            }
            p += back;
            std::string q;
            for (size_t i = 0; i < n; ++i) {
                q += "a/";
            }
            return Input{io::glob_pattern(string(p)), string(q + "x")};
        };
    };
    auto f = [](const Input& in) { return in.pattern.match(in.path); };
    const linearity::Options o{.n = 2000, .max_n = 30000};   // paths within the 64 KiB a subject may have
    EXPECT_LINEAR(gen("a*/", "", "z*/**"), f, o);
    EXPECT_LINEAR(gen("", "[a]/", "z/**"), f, o);
    EXPECT_LINEAR(gen("?/", "*/", "b/**/x"), f, o);
    // the answers: found where it fits, and not
    auto g = [](const std::string& pattern, const std::string& path) { return io::glob_pattern(string(pattern)).match(string(path)); };
    std::string ks, ps;
    for (int i = 0; i < 500; ++i) {
        ks += "a/";
    }
    for (int i = 0; i < 2000; ++i) {
        ps += "a/";
    }
    EXPECT_TRUE(g("**/a*/" + ks + "z*/**", ps + "zz/x"));
    EXPECT_FALSE(g("**/a*/" + ks + "z*/**", ps + "x"));
    EXPECT_TRUE(g("**/[a]/" + ks + "b/**", ps + "b/x"));
    EXPECT_FALSE(g("**/[a]/" + ks + "b/**", ps + ".h/b/x"));   // a hidden name the run may not pass over
}

// fix-glob-dos (a): the runs between two `**` hold at most 64 parts with a
// wildcard (each tested at a place where the literal parts agree); the
// parts before the first `**` and after the last one, and literal parts,
// any number
TEST(IoGlob_Tests, WildcardPartsOfARunAreBounded) {
    static_assert(io::detail::GlobMaxRunWildcards == 64);
    auto rep = [](size_t n, const char* part) {
        std::string p;
        for (size_t i = 0; i < n; ++i) {
            p += part;
            p += "/";
        }
        return p;
    };
    auto parses = [](const std::string& p) { return io::glob_pattern::parse(string(p)).has_value(); };
    EXPECT_TRUE(parses("**/" + rep(64, "a*") + "**"));
    auto refused = io::glob_pattern::parse(string("**/" + rep(65, "a*") + "**"));
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), io::errc::invalid_pattern);
    EXPECT_TRUE(parses("**/" + rep(64, "a*") + rep(1000, "a") + "**"));
    EXPECT_FALSE(parses("**/" + rep(32, "a*") + rep(1000, "a") + rep(33, "?") + "**"));
    EXPECT_TRUE(parses("**/" + rep(64, "a*") + "**/" + rep(64, "[a]") + "**"));   // each run on its own
    EXPECT_TRUE(parses(rep(1000, "a*") + "**/" + rep(1000, "a*") + "x"));         // before the first, after the last
    EXPECT_TRUE(parses("**/{" + rep(64, "a*") + "b,c}/**"));                       // in each alternative
}

// fix-glob-dos (a): glob_match_stars answers as the tries at each place
// (the model), over runs of literal parts ("a", "b", "ab") and wildcard ones
// ("*", "a*", "?", "[ab]", ".*" which may take a hidden name) against paths
// of "a", "b", "ab", "ba", ".h" (hidden), "" and their ends; mostly "a" in
// most rounds, so that the tries pass their share and the blocks search
TEST(IoGlob_Tests, RunSearchAnswersAsTheTries) {
    // (review: a literal hidden part ".h"; several and overlapping ranges, ']' first, '^', escapes)
    const char* literal[] = {"a", "b", "ab", ".h"};
    const char* wild[] = {"*", "a*", "?", "[ab]", ".*", "[a-cb-d]", "[^b]", "[]a]", "\\*", "?*", "*[a-bx-z]*"};
    constexpr uint64_t wild_count = sizeof wild / sizeof wild[0];
    const char* names[] = {"a", "b", "ab", "ba", ".h", ""};
    uint64_t state = 0x853C49E6748FEA9Bull;
    auto next = [&](uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    auto pick = [&](uint64_t other, uint64_t choices) { return next(other) == 0 ? next(choices) : 0; };
    size_t matched = 0, searched = 0;
    for (int round = 0; round < 6000; ++round) {
        const uint64_t other = uint64_t(2) << next(5);
        std::string pattern = next(3) ? "**/" : "a/**/";
        const size_t runs = 1 + next(3);
        for (size_t r = 0; r < runs; ++r) {
            const size_t run = 1 + next(24);
            for (size_t i = 0; i < run; ++i) {
                pattern += next(6) == 0 ? wild[next(wild_count)] : literal[pick(other, next(10) == 0 ? 4 : 3)];
                pattern += "/";
            }
            pattern += "**/";
        }
        const char* ends[] = {"", "x", "b"};
        pattern += ends[next(3)];
        if (pattern.back() == '/') {
            pattern.pop_back();
        }
        std::string path;
        const size_t count = 2 + next(150);
        for (size_t i = 0; i < count; ++i) {
            path += names[pick(other, next(8) == 0 ? 6 : 4)];
            path += "/";
        }
        path += next(2) ? "x" : "b";
        if (next(5) == 0) {
            path += "/";
        }
        for (bool hidden : {false, true}) {
            io::glob_pattern g{string(pattern), io::glob_options{.hidden = hidden}};
            const auto& a = io::detail::GlobAccess::state(g).alternatives[0];
            const auto names_of = components_of(path);
            const bool trailing = path.size() > 1 && path.back() == '/';
            size_t tries = 0;
            const bool got = io::detail::glob_match_stars(a, path, names_of, hidden, trailing, &tries);
            size_t model_tries = 0;   // the same count unless the blocks searched
            const bool want = model_match_stars(a, path, names_of, hidden, trailing, &model_tries);
            EXPECT_EQ(got, want) << pattern << " " << path << " hidden " << hidden;
            // and with the hidden components found once, as glob_match gives them (b)
            std::vector<uint32_t> hidden_names;
            for (size_t k = 0; k < names_of.size(); ++k) {
                if (!io::detail::glob_visible("", std::string_view(path).substr(names_of[k].at, names_of[k].size), hidden)) {
                    hidden_names.push_back(uint32_t(k));
                }
            }
            EXPECT_EQ(io::detail::glob_match_stars(a, path, names_of, hidden, trailing, nullptr, &hidden_names), want) << pattern << " " << path;
            matched += want;
            searched += tries != model_tries;
        }
    }
    std::printf("fix-glob-dos (a): %zu of 12000 matched, %zu searched by the blocks\n", matched, searched);
    EXPECT_GT(searched, 300u);
    EXPECT_GT(matched, 600u);
    EXPECT_LT(matched, 11400u);
}

// fix-glob-dos (b): every alternative with `**` read the path's components
// after its last run again to see none of them hidden: 1024 alternatives
// "a^k*/**" ("{,a}" x 10 "*/**") against a path ending in ".h" read all of
// its components 1024 times, and a path of no component ("////...") was
// split again for each alternative. The path is split once, its hidden
// components found then, and each alternative asks them by a search: the
// work of the 1024 alternatives against the work of one, the same path
// (instructions counted; 1024 times before)
TEST(IoGlob_Tests, AlternativesDoNotReadThePathAgain) {
    std::string many;
    for (int i = 0; i < 10; ++i) {
        many += "{,a}";
    }
    many += "*/**";
    const io::glob_pattern all{string(many)}, one{string("*/**")};
    const io::glob_pattern rooted_all{string("/" + many)}, rooted_one{string("/*/**")};   // a path of slashes alone is rooted
    ASSERT_EQ(io::detail::GlobAccess::state(all).alternatives.size(), 1024u);
    std::string q = "aaaaaaaaaaaa/";
    for (int i = 0; i < 32000; ++i) {   // 64 015 bytes: within the 64 KiB a subject may have
        q += "b/";
    }
    const string hidden_last(q + ".h"), slashes(std::string(io::path::detail::MaxMatchSubject, '/'));
    EXPECT_FALSE(all.match(hidden_last));
    EXPECT_TRUE(all.match(string(q + "b")));
    EXPECT_FALSE(rooted_all.match(slashes));
    EXPECT_TIME_RATIO([&] { return one.match(hidden_last); }, [&] { return all.match(hidden_last); }, 3.0);
    EXPECT_TIME_RATIO([&] { return rooted_one.match(slashes); }, [&] { return rooted_all.match(slashes); }, 3.0);
}

// DESIGN 603: a path longer than 64 KiB (path::detail::MaxMatchSubject) is
// not a path and matches nothing, refused before anything of it is read; at
// 64 KiB it is matched as any other
TEST(IoGlob_Tests, SubjectsPast64KiBMatchNothing) {
    constexpr size_t most = io::path::detail::MaxMatchSubject;
    static_assert(most == 65536);
    const io::glob_pattern any{string("**")}, star{string("*")};
    EXPECT_TRUE(star.match(string(std::string(most, 'a'))));
    EXPECT_FALSE(star.match(string(std::string(most + 1, 'a'))));
    std::string deep;   // 32 767 components "a" and a last one of two
    while (deep.size() + 2 <= most) {
        deep += deep.empty() ? "a" : "/a";
    }
    deep += std::string(most - deep.size(), 'a');
    ASSERT_EQ(deep.size(), most);
    EXPECT_TRUE(any.match(string(deep)));
    EXPECT_FALSE(any.match(string(deep + "a")));
    EXPECT_TRUE(io::glob_pattern(string("**/a*")).match(string(deep)));
    EXPECT_FALSE(io::glob_pattern(string("**/a*")).match(string(deep + "a")));
}

// DESIGN 603: what a pattern's alternatives may cost together against the
// longest path, the worst shapes the limits leave, counted as instructions
// (Release): 1024 alternatives each scanning a path of 32 767 components
// for a run of one literal part; and 64 alternatives each searching a run
// of 64 wildcard parts that pass but the last (4096, the most the
// alternatives may hold together, GlobMaxRunWildcardsTotal). The bounds
// sit above the counts printed here (Release, arm64) by about a quarter,
// times sanitizer::work_factor under a sanitizer (the undefined behaviour
// sanitizer's optimized build: 6.92e9 and 4.74e10 printed)
TEST(IoGlob_Tests, AlternativesAgainstTheLongestPathAreBounded) {
#ifndef NDEBUG
    GTEST_SKIP() << "the instruction bounds are stated for a Release build";
#else
    const linearity::WorkMeter meter;
    if (!meter.counts_instructions()) {
        GTEST_SKIP() << "no instruction counter: the bounds are stated in instructions";
    }
    std::string path;   // 32 767 components "a" and an "x": 65 535 bytes
    for (int i = 0; i < 32767; ++i) {
        path += "a/";
    }
    path += "x";
    const string subject(path);
    auto count = [&](const std::string& pattern) {
        io::glob_pattern g{string(pattern)};
        EXPECT_FALSE(g.match(subject));   // warmed up
        const double start = meter.read();
        const bool m = g.match(subject);
        const double stop = meter.read();
        EXPECT_FALSE(m);
        return meter.delta(start, stop) * linearity::WorkMeter::nominal_rate;
    };
    std::string literal = "**/{";
    for (int i = 0; i < 1024; ++i) {
        literal += (i ? "," : "") + std::string("b") + std::to_string(i);
    }
    literal += "}/**";
    std::string wild = "**/";
    for (int i = 0; i < 63; ++i) {
        wild += "a*/";
    }
    wild += "{";
    for (int i = 0; i < 64; ++i) {
        wild += (i ? "," : "") + std::string("z") + std::to_string(i);
    }
    wild += "}*/**";
    EXPECT_FALSE(io::glob_pattern::parse(string(std::string(wild).replace(wild.find('{') + 1, 0, "y,"))));   // 65 alternatives: 4160
    const double literal_work = count(literal), wild_work = count(wild);
    std::printf("DESIGN 603: 1024 literal runs %.3g instructions, 64 x 64 wildcard parts %.3g\n", literal_work, wild_work);
    EXPECT_LE(literal_work, 2.8e9 * sanitizer::work_factor);   // 2.18e9 printed; 6.92e9 under -fsanitize=undefined
    EXPECT_LE(wild_work, 2.5e10 * sanitizer::work_factor);     // 2.11e10 printed; 4.74e10 under -fsanitize=undefined
#endif
}

// DESIGN 603: the components of all the alternatives, counted before
// anything is expanded as the separators and one more an alternative, are
// at most 64 Ki (GlobMaxComponents): each is a word the collector reads at
// every cycle. The final fuzzing's two compile timeouts (seeds
// large-regression_components_188 and _484: 188 alternatives of 37 000
// components, 7 million, 6 s an input in the fuzzing's build) are refused
// now; the seed nested-braces-long-components (612 x 33) compiles
TEST(IoGlob_Tests, ComponentsOfTheAlternativesAreBounded) {
    static_assert(io::detail::GlobMaxComponents == 65536);
    auto pattern = [](size_t separators) {   // 64 alternatives, each "aN/" + "x/" x (separators - 1) + "x"
        std::string p = "{";
        for (int i = 0; i < 64; ++i) {
            p += (i ? ",a" : "a") + std::to_string(i);
        }
        p += "}";
        for (size_t i = 0; i < separators; ++i) {
            p += "/x";
        }
        return string(p);
    };
    auto most = io::glob_pattern::parse(pattern(1023));   // 64 x 1023 + 64 = 65 536
    ASSERT_TRUE(most);
    size_t components = 0;
    for (const auto& a : io::detail::GlobAccess::state(*most).alternatives) {
        components += a.parts.size();
    }
    EXPECT_EQ(components, 65536u);
    auto past = io::glob_pattern::parse(pattern(1024));   // 65 600
    ASSERT_FALSE(past);
    EXPECT_EQ(past.error().code(), io::errc::invalid_pattern);
    auto seed = [](const char* name) {
        std::ifstream f(std::string(source_root_text()) + "/tests/io/fuzz/seeds/glob/" + name, std::ios::binary);
        std::string d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return string(d.substr(0, d.find('\0')));
    };
    EXPECT_FALSE(io::glob_pattern::parse(seed("large-regression_components_188")));
    EXPECT_FALSE(io::glob_pattern::parse(seed("large-regression_components_484")));
    EXPECT_TRUE(io::glob_pattern::parse(seed("nested-braces-long-components")));
}

namespace {
    // The instructions of one match (warmed up first), for the bounds below
    // (Release only: the counts are a Release build's), the least of
    // `rounds` matches: the count is the whole process's, so the other
    // threads' work only adds to a match's (a short match's single count
    // read up to a fifth above its least)
    double match_instructions(const linearity::WorkMeter& meter, const io::glob_pattern& g, const string& path, int rounds = 1) {
        (void)g.match(path);
        double least = 1e300;
        for (int k = 0; k < rounds; ++k) {
            const double start = meter.read();
            const bool m = g.match(path);
            const double stop = meter.read();
            EXPECT_FALSE(m);
            least = std::min(least, meter.delta(start, stop) * linearity::WorkMeter::nominal_rate);
        }
        return least;
    }

    // "b/" x 32 767 + "b": the longest path, 65 535 bytes
    string longest_b_path() {
        std::string q;
        for (int i = 0; i < 32767; ++i) {
            q += "b/";
        }
        return string(q + "b");
    }
}

// fix-glob-dos review B1: a class in a run between two `**` was read to its
// ']' at each component the run was tried at: "**/[" + 65 000 "a" + "]/**"
// against the longest path of components "b" took about 2 x 10^9 steps. A
// part with a wildcard is compiled once now (glob_compile: its classes as
// sets, its runs of '*' as one step), so a test of a component reads the
// component, not the class. Instructions of one match (the least of three), Release
TEST(IoGlob_Tests, ClassInARunIsReadOnce) {
#ifndef NDEBUG
    GTEST_SKIP() << "the instruction bound is stated for a Release build";
#else
    const linearity::WorkMeter meter;
    if (!meter.counts_instructions()) {
        GTEST_SKIP() << "no instruction counter: the bound is stated in instructions";
    }
    const io::glob_pattern g{string("**/[" + std::string(65000, 'a') + "]/**")};
    const string path = longest_b_path();
    const double work = match_instructions(meter, g, path, 3);   // the least of three: a millisecond each
    std::printf("review B1: one class of 65 000 bytes against 32 767 components: %.3g instructions\n", work);
    EXPECT_LE(work, 1e7 * sanitizer::work_factor);   // 8.22e6 printed, the least of three (Release, arm64; one count read 8.1e6-9.6e6, the stage close's logs 8.1e6), 1.9e7 under -fsanitize=undefined (one count, 727bb02dd); 5.75e10 on the code before
    // the same answers as the class read from its text
    EXPECT_TRUE(g.match(string("b/b/a/b")));
    EXPECT_FALSE(g.match(string("b/b/b")));
#endif
}

// fix-glob-dos review B1, its second shape: 1024 alternatives, each with the
// class of 16 366 bytes first in its run ("**/[" + 16 366 "a" + "]" +
// "{0,1}" x 10 + "/**", 16 KB of pattern, every limit passed): about
// 5.5 x 10^11 class steps for one match before. Each alternative's run is
// one part, its class compiled once for all of them (one text)
TEST(IoGlob_Tests, ClassInEveryAlternativeIsCompiledOnce) {
#ifndef NDEBUG
    GTEST_SKIP() << "the instruction bound is stated for a Release build";
#else
    const linearity::WorkMeter meter;
    if (!meter.counts_instructions()) {
        GTEST_SKIP() << "no instruction counter: the bound is stated in instructions";
    }
    std::string p = "**/[" + std::string(16366, 'a') + "]";
    for (int i = 0; i < 10; ++i) {
        p += "{0,1}";
    }
    p += "/**";
    const io::glob_pattern g{string(p)};
    const auto& state = io::detail::GlobAccess::state(g);
    ASSERT_EQ(state.alternatives.size(), 1024u);
    const double work = match_instructions(meter, g, longest_b_path());
    std::printf("review B1: 1024 alternatives with the class: %.3g instructions\n", work);
    EXPECT_LE(work, 4.2e9 * sanitizer::work_factor);   // 2.02e9 printed (Release, arm64), 6.31e9 under -fsanitize=undefined: 1024 x 32 767 tests of a component, each refused by the characters the part needs before a call; 5.5e11 class steps before
#endif
}

// fix-glob-dos review B1: a part with a wildcard answers by its compiled form
// as by its text (io::detail::glob_component, the text read at each test),
// over parts of literals, '?', escapes, classes (several and overlapping
// ranges, ']' first, '^' and '!', a non-ASCII range, an escaped ']') and runs
// of '*', against names mostly "a" (the backtracking passing its share in
// some rounds), hidden or not
TEST(IoGlob_Tests, CompiledPartAnswersAsItsText) {
    const char* atoms[] = {"a", "b", "?", "*", "**", "[ab]", "[!a]", "[^a]", "[a-cb-d]", "[a-bx-z]", "[]a]", "[^]b]",
                           "[a-\xc3\xa9]", "[\\]]", "\\*", "\\a", "\xc3\xa9", ".", "\x80", "[\\\x80]"};
    constexpr uint64_t atom_count = sizeof atoms / sizeof atoms[0];
    const char* chars[] = {"a", "b", "c", "x", "]", "\xc3\xa9", "\x80", ".", "*"};
    constexpr uint64_t char_count = sizeof chars / sizeof chars[0];
    uint64_t state = 0xDA942042E4DD58B5ull;
    auto next = [&](uint64_t bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return state % bound;
    };
    size_t matched = 0;
    for (int round = 0; round < 20000; ++round) {
        const uint64_t other = uint64_t(1) << next(6);
        std::string part = next(3) == 0 ? "*" : "";
        const size_t pn = 1 + next(30), nn = next(150);
        for (size_t i = 0; i < pn; ++i) {
            part += next(other) == 0 || next(4) == 0 ? atoms[next(atom_count)] : "a";
        }
        if (!io::path::detail::valid_pattern(part) || part == "**" || std::string_view(part).find_first_of("*?[\\") == std::string_view::npos) {
            continue;
        }
        std::string name = next(8) == 0 ? "." : "";
        for (size_t i = 0; i < nn; ++i) {
            name += next(other) == 0 ? chars[next(char_count)] : "a";
        }
        if (name.empty()) {
            name = "a";
        }
        for (bool hidden : {false, true}) {
            const io::glob_pattern g{string(part), io::glob_options{.hidden = hidden}};
            const bool want = io::detail::glob_component(part, name, hidden);
            EXPECT_EQ(g.match(string(name)), want) << part << " " << name << " hidden " << hidden;
            matched += want;
        }
    }
    std::printf("fix-glob-dos review B1: %zu matched\n", matched);
    EXPECT_GT(matched, 1000u);
}

// perf-mem-misc: a part whose last '*' is followed by ASCII literals only
// ("[a-m]*_test.go") is answered at that '*' by the name's end. The
// characters before the tail are a multi-byte one, a lead byte cut short,
// a lone continuation byte, or none; the tail longer than what is left,
// equal to it, overlapping a class's character; each against the matching
// as text (glob_component, the backtracking of path::detail::match_element)
TEST(IoGlob_Tests, LiteralTailAnswersAsItsText) {
    const char* parts[] = {"*", "**", "*.go", "[a-m]*_test.go", "?*_test.go", "a*b*c", "*[\xc3\xa9]*x", "[^a]*a", "*a*",
                           "\xc3\xa9*.go", "*\\**.go", "*?", "a*", "*ab*ab", "[a-c]*[a-c]*.c", "*.", ".*.go"};
    const char* heads[] = {"", "a", "m", "z", "ab", "\xc3\xa9", "\xe2\x82", "\xc3", "\x80", ".", "\xe2\x82\xac", "aab", "c"};
    const char* tails[] = {"", "_test.go", ".go", "go", "o", "c", "b", "x", "abab", "ab", "a", ".", "*.go", "\x80.go", "a_test.go"};
    size_t matched = 0, checked = 0;
    for (const char* part : parts) {
        for (const char* h1 : heads) {
            for (const char* h2 : heads) {
                for (const char* t : tails) {
                    const std::string name = std::string(h1) + h2 + t;
                    if (name.empty()) {
                        continue;
                    }
                    for (bool hidden : {false, true}) {
                        const io::glob_pattern g{string(part), io::glob_options{.hidden = hidden}};
                        const bool want = io::detail::glob_component(part, name, hidden);
                        EXPECT_EQ(g.match(string(name)), want) << part << " " << name << " hidden " << hidden;
                        matched += want;
                        ++checked;
                    }
                }
            }
        }
    }
    std::printf("perf-mem-misc literal tail: %zu of %zu matched\n", matched, checked);
    EXPECT_GT(matched, 1000u);
}

// fix-glob-dos review: the memory of the compiled parts, a unit 8 bytes of
// one part, "*[NNNNN]", each class its own: its class (24 bytes: 16 of the
// set of code points below 128, the ranges' bounds and the negation), two
// spans of 12 (the '*' and the class), the vectors made at their sizes (no
// doubling): 48 a unit; and the expansion's text, built in a std::string
// (up to 2 x 8 by its doubling) and copied once (8): 72 a unit at most, peak
// and allocated (measured 57.3 and 65.5). Unmanaged, counted in Release too
TEST(IoGlob_Tests, CompiledPartsMemoryPerClass) {
    auto gen = [](size_t n) {
        std::string p;
        char buf[16];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(buf, sizeof buf, "*[%05zu]", i % 100000);
            p += buf;
        }
        return string(p);
    };
    const auto r = memory_linearity::measure(gen, [](const string& p) { return io::glob_pattern::parse(p).has_value(); },
                                             memory_linearity::Options{.n = 2000, .peak_per_unit = 72, .allocated_per_unit = 72,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("compiled parts: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// fix-glob-dos review: the memory of a run searched in the path's bytes
// (glob_find_run), a unit one component "a" of the path and one part "a" of
// the run ("**/" + "a/" x (n - 1) + "z/**" against n components "a"): the
// path's components, 8 bytes each in a vector grown by doubling (16 a unit
// allocated over its growth, up to 24 held at the last one); the run's
// bytes (2 a part, "a/") and its table (4 a byte, 8 a part). Bound: 16 + 10
// = 26 allocated, 24 + 10 = 34 peak. Unmanaged, counted in Release too
TEST(IoGlob_Tests, RunSearchMemoryPerComponent) {
    struct Input {
        io::glob_pattern pattern;
        string path;
    };
    auto gen = [](size_t n) {
        std::string p = "**/", q;
        for (size_t i = 0; i + 1 < n; ++i) {
            p += "a/";
        }
        p += "z/**";
        for (size_t i = 0; i < n; ++i) {
            q += "a/";
        }
        return Input{io::glob_pattern(string(p)), string(q + "x")};
    };
    const auto r = memory_linearity::measure(gen, [](const Input& in) { return in.pattern.match(in.path); },
                                             memory_linearity::Options{.n = 2000, .peak_per_unit = 34, .allocated_per_unit = 26,
                                                                       .which = memory_linearity::memory::unmanaged});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("run search: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}

// A compiled pattern keeps its forms, spans and classes in managed memory
// (DESIGN 886): the plain memory a glob_pattern keeps, held (on the base,
// ef05910dd, by malloc's count of its bytes in use over the same objects, a
// probe: 339 B for this pattern)
TEST(GlobMemory, ACompiledPatternKeepsItsFormsInManagedMemory) {
    EXPECT_LT(plain_bytes_per_object("glob_pattern", 1000, [](size_t i) {
        return io::glob_pattern::parse(sgcl::string(std::string_view("src/[a-m]*_" + std::to_string(i % 10) + "/{a,b,c}[0-9]*.go"))).value();
    }), 64.0);
}

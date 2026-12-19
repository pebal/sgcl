//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ini: the INI of Python's configparser as ini.h states it. Against
// configparser (tools/ini_oracle.py writes ini_tests.h): the sections of the
// edge cases of every construct, valid and not, and of 300 documents the
// writer here wrote of random sections, read here as configparser reads them,
// the stated differences by name. Then the errors and their places, the
// options, the typed lookups, the writer and its refusals, new versions, and
// the boundaries. The 300 documents of the header are the text the writer
// wrote when the header was made; what the writer writes today is read by
// configparser live (WrittenTodayReadByConfigparser).
#include <tests/encoding/common.h>
#include <tests/encoding/ini_tests.h>
#if !defined(_WIN32)
#include <tests/encoding/reference_runs.h>
#endif

#include <map>
#include <iterator>
#include <random>
#include <sstream>
#include <string>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    std::string escape(std::string_view s) {
        std::string out;
        for (unsigned char c : s) {
            if (c >= 0x20 && c < 0x7F && c != ';' && c != '[' && c != ']' && c != '=' && c != '\\') {
                out += char(c);
            } else {
                char b[8];
                std::snprintf(b, sizeof b, "\\x%02x", c);
                out += b;
            }
        }
        return out;
    }

    // The sections in the oracle's form (tools/ini_oracle.py)
    std::string value_of(std::string_view text) {
        auto v = ini::parse(sgcl::string(text));
        if (!v) {
            return "error";
        }
        std::string out;
        for (auto& s : v->sections()) {
            out += "[" + escape(s.name.as_string_view()) + "]";
            for (auto& m : s.members) {
                out += escape(m.key.as_string_view()) + "=" + escape(m.value.as_string_view()) + ";";
            }
        }
        return out;
    }

    ini i(const char* text) {
        auto v = ini::parse(sgcl::string(text));
        if (!v) {
            throw std::runtime_error(std::string("bad test INI: ") + text + ": " + std::string(v.error().message().as_string_view()));
        }
        return *v;
    }
}

TEST(Ini_Tests, AsConfigparserReadsThem) {
    // the stated difference: after a section's ']' only blanks or a comment
    // (configparser passes over whatever follows)
    std::map<std::string_view, std::string> differs = {
        {"keys with spaces and symbols", "error"},
    };
    size_t compared = 0, refused = 0;
    for (auto& c : ini_oracle::reads) {
        auto it = differs.find(c.name);
        std::string want = it == differs.end() ? std::string(c.value) : it->second;
        EXPECT_EQ(value_of(c.text), want) << c.name << "\n" << c.text;
        ++compared;
        refused += want == "error";
    }
    EXPECT_GT(compared, 330u);
    EXPECT_GE(refused, 6u);
}

TEST(Ini_Tests, Errors) {
    struct {
        const char* text;
        errc code;
        uint32_t line;
        uint32_t column;
    } cases[] = {
        {"[a]\nx = 1\n[a]", errc::duplicate_key, 3, 1},
        {"[a]\nx = 1\ny = 2\nx = 3", errc::duplicate_key, 4, 1},
        {"[s]\nlonely", errc::syntax, 2, 1},
        {"[s]\n  = 1", errc::syntax, 2, 3},
        {"[s] x", errc::syntax, 1, 5},
        {"[]", errc::syntax, 1, 1},
        {"a = \xff", errc::invalid_utf8, 1, 5},
    };
    for (auto& c : cases) {
        auto r = ini::parse(sgcl::string(c.text));
        ASSERT_FALSE(r) << c.text;
        EXPECT_EQ(r.error().code(), c.code) << c.text << ": " << r.error().message();
        EXPECT_EQ(r.error().line(), c.line) << c.text;
        EXPECT_EQ(r.error().column(), c.column) << c.text;
    }
    auto nul = ini::parse(sgcl::string(std::string("a = x\0y", 7)));
    ASSERT_FALSE(nul);
    EXPECT_EQ(nul.error().code(), errc::invalid_character);
    EXPECT_EQ(nul.error().column(), 6u);
    // a line deeper than its key's continues the key's value, whatever it holds
    EXPECT_EQ(i("[a]\nx = 1\n  x = 2").get("a", "x"), "1\nx = 2");
}

TEST(Ini_Tests, Options) {
    ini::options o;
    o.allow_duplicates = true;
    auto d = ini::parse("[a]\nx = 1\ny = 2\n[b]\n[a]\nx = 3\nz = 4", o);
    ASSERT_TRUE(d);
    EXPECT_EQ(d->size(), 2u);
    EXPECT_EQ(d->get("a", "x"), "3");
    EXPECT_EQ(d->sections()[0].members.size(), 3u);
    EXPECT_EQ(d->sections()[0].members[0].key, "x");   // the first place kept
    ini::options n;
    n.allow_no_value = true;
    auto v = ini::parse("[s]\nlonely\nother = 1", n);
    ASSERT_TRUE(v);
    EXPECT_EQ(v->get("s", "lonely"), "");
    EXPECT_EQ(v->get("s", "other"), "1");
}

TEST(Ini_Tests, Lookups) {
    ini c = i("top = yes\n[server]\nhost = example.com\nport = 8080\nratio = 0.25\ntls = On\nbad = 12x\nneg = -7\nplus = +3\n");
    EXPECT_EQ(c.size(), 2u);
    EXPECT_EQ(c.sections()[0].name, "");
    EXPECT_TRUE(c.contains(""));
    EXPECT_TRUE(c.contains("server"));
    EXPECT_FALSE(c.contains("Server"));   // exact
    EXPECT_TRUE(c.contains("server", "host"));
    EXPECT_FALSE(c.contains("server", "HOST"));
    EXPECT_FALSE(c.contains("none", "host"));
    EXPECT_EQ(c.get("server", "host"), "example.com");
    EXPECT_FALSE(c.get("server", "missing"));
    EXPECT_EQ(c.get("server", "missing", "dflt"), "dflt");
    EXPECT_EQ(c.get("server", "host", "dflt"), "example.com");
    EXPECT_EQ(c.get_int("server", "port"), 8080);
    EXPECT_EQ(c.get_int("server", "neg"), -7);
    EXPECT_EQ(c.get_int("server", "plus"), 3);
    EXPECT_FALSE(c.get_int("server", "bad"));
    EXPECT_FALSE(c.get_int("server", "host"));
    EXPECT_EQ(c.get_int("server", "bad", 5), 5);
    EXPECT_EQ(c.get_int("none", "x", 6), 6);
    EXPECT_EQ(c.get_double("server", "ratio"), 0.25);
    EXPECT_EQ(c.get_double("server", "port"), 8080.0);
    EXPECT_EQ(c.get_double("server", "host", 1.5), 1.5);
    EXPECT_EQ(c.get_bool("server", "tls"), true);
    EXPECT_EQ(c.get_bool("", "top"), true);
    EXPECT_FALSE(c.get_bool("server", "port"));
    EXPECT_EQ(c.get_bool("server", "port", false), false);
    for (const char* t : {"true", "TRUE", "Yes", "on", "1"}) {
        EXPECT_EQ(ini().set("s", "b", t).get_bool("s", "b"), true) << t;
    }
    for (const char* f : {"false", "No", "OFF", "0"}) {
        EXPECT_EQ(ini().set("s", "b", f).get_bool("s", "b"), false) << f;
    }
    EXPECT_FALSE(ini().set("s", "b", "2").get_bool("s", "b"));
    EXPECT_FALSE(ini().set("s", "n", "99999999999999999999").get_int("s", "n"));
    EXPECT_FALSE(ini().set("s", "n", "+-1").get_int("s", "n"));
}

TEST(Ini_Tests, Writing) {
    ini c = ini().set("server", "host", "example.com").set("server", "port", "8080").set("", "name", "app").set("empty", "k", "").set("multi", "text", "one\ntwo");
    EXPECT_EQ(std::string(c.to_string().as_string_view()), "name = app\n\n[server]\nhost = example.com\nport = 8080\n\n[empty]\nk =\n\n[multi]\ntext = one\n    two\n");
    EXPECT_EQ(c.sections()[0].name, "");   // the section "" made first
    auto back = ini::parse(c.to_string());
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, c);
    EXPECT_EQ(ini().to_string(), "");
    EXPECT_EQ(ini().set("s", "k", "v").erase("s", "k").to_string(), "[s]\n");
    // what would read back otherwise is refused
    for (auto [key, value] : std::initializer_list<std::pair<const char*, const char*>>{
             {"", "v"}, {" k", "v"}, {"k ", "v"}, {"a=b", "v"}, {"a:b", "v"}, {"a\nb", "v"}, {";k", "v"}, {"#k", "v"}, {"[k]", "v"},
             {"[k", "v]"}, {"k", " v"}, {"k", "v "}, {"k", "a\n"}, {"k", "a\n\n"}, {"k", "a\n b"}, {"k", "a\n;b"}, {"k", "a\r\nb"}, {"k", "a\r"}}) {
        EXPECT_THROW(ini().set("s", key, value).to_string(), sgcl::invalid_argument) << "[" << key << "] [" << value << "]";
    }
    EXPECT_THROW(ini().set("a\nb", "k", "v").to_string(), sgcl::invalid_argument);
    EXPECT_THROW(ini().set("", "\xEF\xBB\xBFk", "v").to_string(), sgcl::invalid_argument);   // the reading would pass over it
    EXPECT_EQ(ini().set("s", "\xEF\xBB\xBFk", "v").to_string(), "[s]\n\xEF\xBB\xBFk = v\n");
    EXPECT_THROW(ini().set("s", "k", sgcl::string(std::string("a\0b", 3))).to_string(), sgcl::invalid_argument);
    // a value whose first line is empty reads back, a key of '[' first without a ']', a carriage return inside a line,
    // empty lines inside a value (configparser's empty_lines_in_values)
    for (ini e : {ini().set("s", "k", "\nsecond"), ini().set("s", "[k", "v"), ini().set("s", "k", "a\rb"), ini().set("s\r", "k\rx", "v"),
                  ini().set("s", "k", "a\n\nb"), ini().set("s", "k", "\n\n\nb")}) {
        EXPECT_EQ(*ini::parse(e.to_string()), e) << e.to_string();
    }
}

TEST(Ini_Tests, WrittenReadsBack) {
    std::mt19937_64 r(11);
    const char* parts[] = {"a", "b c", "x.y", "[", "]", ";", "#", "=", ":", " ", "\n", "日本", "?"};
    auto word = [&](size_t max) {
        std::string s;
        for (size_t n = r() % max; n > 0; --n) {
            s += parts[r() % (sizeof parts / sizeof *parts)];
        }
        return sgcl::string(s);
    };
    size_t written = 0;
    for (int k = 0; k < 3000; ++k) {
        ini v;
        for (int n = int(r() % 6); n > 0; --n) {
            v = v.set(word(3), word(3), word(5));
        }
        sgcl::string text;
        try {
            text = v.to_string();
        } catch (const sgcl::invalid_argument&) {
            continue;
        }
        ++written;
        auto back = ini::parse(text);
        ASSERT_TRUE(back) << text << back.error().message();
        // an empty section "" is not written: compared without it
        ini want = v;
        if (want.contains("") && want.sections()[0].members.empty()) {
            want = want.erase("");
        }
        EXPECT_EQ(*back, want) << text;
        EXPECT_EQ(back->to_string(), text);
    }
    EXPECT_GT(written, 300u);
}

TEST(Ini_Tests, NewVersions) {
    ini c = i("[a]\nx = 1\ny = 2\n[b]\nz = 3");
    EXPECT_EQ(c.set("a", "x", "9").get("a", "x"), "9");
    EXPECT_EQ(c.set("a", "x", "9").sections()[0].members[0].key, "x");   // in its place
    EXPECT_EQ(c.set("a", "w", "0").sections()[0].members[2].key, "w");   // at the end
    EXPECT_EQ(c.set("new", "k", "v").sections()[2].name, "new");
    EXPECT_EQ(c.erase("a", "x").get("a", "x"), nullopt);
    EXPECT_EQ(c.erase("a", "missing"), c);
    EXPECT_EQ(c.erase("a").size(), 1u);
    EXPECT_EQ(c.erase("missing"), c);
    EXPECT_EQ(c.get("a", "x"), "1");   // unchanged
    EXPECT_NE(c, c.set("a", "x", "9"));
    EXPECT_NE(c, i("[b]\nz = 3\n[a]\nx = 1\ny = 2"));   // order counts
}

TEST(Ini_Tests, Boundaries) {
    ini none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.size(), 0u);
    EXPECT_TRUE(none.sections().empty());
    EXPECT_FALSE(none.contains(""));
    EXPECT_FALSE(none.get("", "k"));
    EXPECT_EQ(none, i(""));
    EXPECT_EQ(none, i("; only a comment\n\n"));
    EXPECT_EQ(i("\xEF\xBB\xBF[s]\nk = v").get("s", "k"), "v");
    EXPECT_EQ(i("[s]").sections()[0].members.size(), 0u);
    // configparser's white space: carriage returns, form feeds, vertical tabs and 0x1C to 0x1F at a line's ends too
    EXPECT_EQ(i("[s]\na = \r \x1f\nb =\f1\v\n").get("s", "a"), "");
    EXPECT_EQ(i("[s]\na = \r \nb =\f1\v\n").get("s", "b"), "1");
    ini a = i("[s]\nk = v");
    ini b = std::move(a);
    EXPECT_EQ(b.get("s", "k"), "v");
    // every prefix of a document fails or reads, never faults
    std::string text = "top = 1\n[server]\nhost = x\nmulti = a\n    b\n; c\n[t] ; d\nk:v\n";
    for (size_t n = 0; n <= text.size(); ++n) {
        (void)ini::parse(sgcl::string(text.substr(0, n)));
    }
    std::string doc = "[a]\nx = 1\n";
    for (size_t piece : {1, 3, 4096}) {
        sgcl::io::reader in(make_tracked<dribble>(doc, piece));
        auto r = ini::parse(in);
        ASSERT_TRUE(r);
        EXPECT_EQ(r->get("a", "x"), "1");
    }
    sgcl::io::reader bad(make_tracked<failing>("[a]"));
    EXPECT_EQ(ini::parse(bad).error().code(), errc::io);
    auto task = sgcl::async::spawn([](std::string doc) -> sgcl::async::task<int> {
        sgcl::io::reader in(make_tracked<dribble>(doc, 2));
        auto r = co_await ini::async_parse(in);
        co_return r && r->get("a", "x") == "1" ? 1 : -1;
    }(doc));
    EXPECT_EQ(task.wait(), 1);
    sgcl::async::scheduler::stop();
}

// Review M1 (2026-10-14): members keep their places in the text in 32 bits,
// and a value of UINT32_MAX bytes is the mark of a joined one (read out of
// _joined's bounds): a text of 4 GiB or more is refused before it is read.
// The parser is given a view whose size says 4 GiB over a few real bytes
// (the old code read past them)
TEST(Ini_Tests, TextOf4GiBRefused) {
    if constexpr (sizeof(size_t) < 8) {
        GTEST_SKIP() << "a 32-bit size cannot say 4 GiB";
    } else {
        const char bytes[] = "[a]\nk = v\n";
        const sgcl::string located("[a]");
        ini::options o;
        for (size_t n : {size_t(UINT32_MAX), size_t(UINT32_MAX) + 1, size_t(1) << 33}) {
            auto r = sgcl::encoding::detail::IniParser(std::string_view(bytes, n), o).run(located);
            ASSERT_FALSE(r) << n;
            EXPECT_EQ(r.error().code(), errc::out_of_range) << n;
            EXPECT_EQ(r.error().line(), 1u) << n;   // located like the other errors: offset 0, line 1, column 1
            EXPECT_EQ(r.error().column(), 1u) << n;
        }
        // the same bytes at their real size: parsed
        auto ok = sgcl::encoding::detail::IniParser(std::string_view(bytes, sizeof bytes - 1), o).run(located);
        ASSERT_TRUE(ok);
        auto v = ok->get("a", "k");
        ASSERT_TRUE(v);
        EXPECT_EQ(v->as_string_view(), "v");
    }
}

#if !defined(_WIN32)
// What the writer writes today read by configparser (inventory 1273,
// encoding.18, part 6 point 2: the header holds the text the writer wrote
// when it was made; tests/encoding/ini/configparser_sections.py, the
// dialect of tools/ini_oracle.py). The documents: the 300 of the header's
// generator (tools/ini_written.cpp), each read here from the header's text
// and written again; 3000 random sets of sections of WrittenReadsBack's
// parts ('[', ']', ';', '#', '=', ':', blanks, line feeds), of which the
// writer refuses those that would read back otherwise (to_string's page:
// counted, not written); and section and key names holding the delimiters,
// values that start with them, values of several lines and of empty lines.
// Each document configparser reads is held equal to the sections written,
// an empty section "" left out as the writer leaves it out. One query.
// Runs in about 0.5 s.
TEST(Ini_Tests, WrittenTodayReadByConfigparser) {
    const std::string python = enc_ref::first_of({"python3.14", "python3.15", "python3.13", "python3.12", "python3"});
    if (python.empty()) {
        GTEST_SKIP() << "no python3";
    }
    // the sections in the oracle's form, the empty section "" left out
    auto form_of = [](const ini& v) {
        std::string out;
        for (auto& s : v.sections()) {
            if (s.name.empty() && s.members.empty()) {
                continue;
            }
            out += "[" + escape(s.name.as_string_view()) + "]";
            for (auto& m : s.members) {
                out += escape(m.key.as_string_view()) + "=" + escape(m.value.as_string_view()) + ";";
            }
        }
        return out;
    };
    sgcl::vector<ini> values;
    std::vector<std::string> named;
    for (auto& c : ini_oracle::reads) {
        if (std::string_view(c.name).rfind("written ", 0) == 0) {
            named.emplace_back(c.name);
            values.push_back(i(std::string(c.text).c_str()));
        }
    }
    ASSERT_EQ(values.size(), 300u);
    std::mt19937_64 r(15990018);
    const char* parts[] = {"a", "b c", "x.y", "[", "]", ";", "#", "=", ":", " ", "\n", "\xe6\x97\xa5\xe6\x9c\xac", "?", "%(x)s", "\t"};
    auto word = [&](size_t max) {
        std::string s;
        for (size_t n = r() % max; n > 0; --n) {
            s += parts[r() % std::size(parts)];
        }
        return sgcl::string(s);
    };
    for (int k = 0; k < 3000; ++k) {
        ini v;
        for (int n = int(r() % 6); n > 0; --n) {
            v = v.set(word(3), word(3), word(5));
        }
        named.push_back("random " + std::to_string(k));
        values.push_back(v);
    }
    named.push_back("names with the delimiters");
    values.push_back(ini()
                         .set("a]b", "k", "1")
                         .set("[x", "k", "2")
                         .set("s;c", "k", "3")
                         .set("#h", "k", "4")
                         .set("k=v", "k", "5")
                         .set("a:b", "k", "6")
                         .set(" lead", "k", "7")
                         .set("s", "a]", "1")
                         .set("s", "b[c", "2")
                         .set("s", "q?", "3")
                         .set("s", "x;y", "4")
                         .set("s", "k#", "5")
                         .set("s", "[k", "6")
                         .set("s", "%(name)s", "7"));
    named.push_back("values with the delimiters");
    values.push_back(ini()
                         .set("", "top", "before any header")
                         .set("v", "eq", "= x")
                         .set("v", "colon", ": x")
                         .set("v", "semi", "; not a comment")
                         .set("v", "hash", "# not a comment")
                         .set("v", "bracket", "[x]")
                         .set("v", "empty", "")
                         .set("v", "lines", "one\ntwo\n\nfour")
                         .set("v", "first empty", "\nsecond")
                         .set("v", "inner", "a\n\n\nb")
                         .set("v", "interp", "%(x)s and %%")
                         .set("v", "cr", "a\rb"));
    std::string list;
    std::vector<std::string> want, names, written;
    size_t refused = 0;
    for (size_t k = 0; k < values.size(); ++k) {
        sgcl::string text;
        try {
            text = values[k].to_string();
        } catch (const sgcl::invalid_argument&) {
            ++refused;
            continue;
        }
        list += "#%%% " + named[k] + "\n" + std::string(text.as_string_view());
        want.push_back(named[k] + "\t" + form_of(values[k]));
        names.push_back(named[k]);
        written.emplace_back(text.as_string_view());
    }
    list += "#%%% end\n";
    sgcl_test::TempDir dir("ini-configparser");
    enc_ref::put(dir.path() / "written.ini-list", list);
    enc_ref::runs runs("ini by configparser");
    auto res = runs(python + " -I " + enc_ref::q(enc_ref::source("tests/encoding/ini/configparser_sections.py")) + " " +
                    enc_ref::q((dir.path() / "written.ini-list").string()), 120);
    ASSERT_EQ(res.status, 0) << res.err;
    std::istringstream got(res.out);
    std::string line;
    size_t k = 0;
    for (; std::getline(got, line); ++k) {
        ASSERT_LT(k, want.size());
        EXPECT_EQ(line, want[k]) << names[k] << ":\n" << written[k];
    }
    EXPECT_EQ(k, want.size());
    std::printf("[ refs     ] ini: %zu documents read by configparser, %zu the writer refused\n", want.size(), refused);
    EXPECT_GT(want.size(), 600u);
    EXPECT_EQ(names.back(), "values with the delimiters");
}
#endif

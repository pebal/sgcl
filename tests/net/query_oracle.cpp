//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::query_params' written form (application/x-www-form-urlencoded, the
// WHATWG URL Standard §5) read by two independent implementations, and
// theirs read by the library: Python's urllib.parse (parse_qsl, urlencode)
// and Go's net/url (ParseQuery, Values.Encode), each a program of the
// test's own beside it (query_oracle/query.py, query_oracle/main.go), run
// under the time cap of tests/common/capped_run.h, never read. The set is
// generated: every byte value in a name and in a value, empty names and
// values, repeated names, '+', ' ', '%' that is no escape, '&' and '=' in
// a name or a value, text beyond ASCII, and random pairs of every byte.
//
// What the references do differently, and which the library follows:
// - Bytes that are not UTF-8 after the unescaping: Python and the standard
//   (§5.1 step 3.5, UTF-8 decode without BOM, U+FFFD for an invalid
//   sequence) replace them; Go keeps the bytes. The library follows the
//   standard: what it writes carries the bytes (Go reads them back exactly),
//   what it reads replaces them (as Python).
// - ';' Go's ParseQuery refuses a text holding one (an error, the pair
//   dropped); the standard and Python split on '&' alone, and so does the
//   library ("a;b=c" is the name "a;b").
// - '%' not followed by two hex digits: Go refuses the pair; the standard
//   (percent-decode, §1.3 of the URL Standard) and Python keep it as
//   written, and so does the library.
// - A leading '?': the library takes it off, as URLSearchParams' constructor
//   does (its page says so); the form's parser of the standard and both
//   references keep it in the first name.
// - The written text: the standard leaves * - . _ and the alphanumerics
//   as they are and writes a space as '+'; Python and Go escape '*' and
//   leave '~', which the library escapes. Each reads the other's text to
//   the same pairs.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/net/go_module.h>
#include <tests/source_root.h>
#include <sgcl/net/url.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
    using Pairs = std::vector<std::pair<std::string, std::string>>;
    using Multi = std::map<std::string, std::vector<std::string>>;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string hex(const std::string& s) {
        static const char* digits = "0123456789abcdef";
        std::string out;
        for (unsigned char c : s) {
            out += digits[c >> 4];
            out += digits[c & 15];
        }
        return out;
    }

    std::string unhex(const std::string& h) {
        std::string out;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            out += char(std::stoi(h.substr(i, 2), nullptr, 16));
        }
        return out;
    }

    std::string line_of(const Pairs& p) {
        std::string out;
        for (const auto& [k, v] : p) {
            out += (out.empty() ? "" : ",") + hex(k) + "=" + hex(v);
        }
        return out.empty() ? "-" : out;
    }

    // A line of an oracle's pairs; err set when Go reported an error
    Pairs pairs_of(std::string line, bool* err = nullptr) {
        if (err) {
            *err = false;
        }
        if (line.size() >= 4 && line.compare(line.size() - 4, 4, " ERR") == 0) {
            line.resize(line.size() - 4);
            if (err) {
                *err = true;
            }
        }
        Pairs out;
        if (line == "-" || line.empty()) {
            return out;
        }
        std::istringstream in(line);
        std::string p;
        while (std::getline(in, p, ',')) {
            const size_t eq = p.find('=');
            out.emplace_back(unhex(p.substr(0, eq)), unhex(p.substr(eq + 1)));
        }
        return out;
    }

    Multi multi(const Pairs& p) {
        Multi m;
        for (const auto& [k, v] : p) {
            m[k].push_back(v);
        }
        return m;
    }

    bool utf8(const std::string& s) {
        // RFC 3629: the shortest form, no surrogates, at most U+10FFFF
        for (size_t i = 0; i < s.size();) {
            const unsigned char c = s[i];
            size_t n = c < 0x80 ? 1 : c >= 0xC2 && c <= 0xDF ? 2 : c >= 0xE0 && c <= 0xEF ? 3 : c >= 0xF0 && c <= 0xF4 ? 4 : 0;
            if (n == 0 || i + n > s.size()) {
                return false;
            }
            for (size_t k = 1; k < n; ++k) {
                if ((uint8_t(s[i + k]) & 0xC0) != 0x80) {
                    return false;
                }
            }
            const unsigned char d = n > 1 ? s[i + 1] : 0;
            if ((c == 0xE0 && d < 0xA0) || (c == 0xED && d > 0x9F) || (c == 0xF0 && d < 0x90) || (c == 0xF4 && d > 0x8F)) {
                return false;
            }
            i += n;
        }
        return true;
    }

    bool all_utf8(const Pairs& p) {
        return std::all_of(p.begin(), p.end(), [](const auto& kv) { return utf8(kv.first) && utf8(kv.second); });
    }

    Pairs parsed(const std::string& text) {
        auto q = net::query_params::parse(text);
        EXPECT_TRUE(q) << text;
        Pairs out;
        if (q) {
            for (const auto& [k, v] : *q) {
                out.emplace_back(str(k), str(v));
            }
        }
        return out;
    }

    std::string written(const Pairs& p) {
        net::query_params q;
        for (const auto& [k, v] : p) {
            EXPECT_TRUE(q.add(sgcl::string(k), sgcl::string(v)));
        }
        return str(q.to_string());
    }

    // The generated set
    std::vector<Pairs> cases() {
        std::vector<Pairs> out;
        for (int b = 0; b < 256; ++b) {
            const std::string one(1, char(b));
            out.push_back({{"k" + one + "x", "v"}, {"k", "v" + one + "x"}});
            out.push_back({{one, one}});
        }
        out.push_back({});
        out.push_back({{"", ""}});
        out.push_back({{"", "v"}});
        out.push_back({{"k", ""}});
        out.push_back({{"", ""}, {"", ""}});
        out.push_back({{"a", "1"}, {"a", "2"}, {"b", "3"}, {"a", ""}});
        out.push_back({{"a+b", "c d"}, {" ", "+"}, {"++", "  "}});
        out.push_back({{"%", "%zz"}, {"x", "%4"}, {"%%", "%2"}, {"%41", "%g0"}});
        out.push_back({{"&=", "=&"}, {"a=b", "c&d"}, {";", "a;b"}});
        out.push_back({{"*-._~", "!'()"}, {"/?#[]@", ":$,"}});
        out.push_back({{"zażółć", "gęślą jaźń"}, {"日本語", "テキスト"}, {"😀", "\xF0\x9F\x98\x80\xE2\x80\x8D"}});
        out.push_back({{"e\xCC\x81", "\xEF\xBB\xBF" "bom"}});
        out.push_back({{"\xC3", "\xE2\x82"}, {"\xED\xA0\x80", "\xF4\x90\x80\x80"}});   // cut and invalid UTF-8
        std::mt19937 rng(1598);
        for (int i = 0; i < 300; ++i) {
            Pairs p;
            const int n = 1 + int(rng() % 4);
            for (int j = 0; j < n; ++j) {
                std::string k, v;
                const int kn = int(rng() % 13), vn = int(rng() % 13);
                for (int x = 0; x < kn; ++x) {
                    k += char(rng() % 3 == 0 ? rng() % 256 : "a=&+% %"[rng() % 7]);
                }
                for (int x = 0; x < vn; ++x) {
                    v += char(rng() % 3 == 0 ? rng() % 256 : "b=&+% %"[rng() % 7]);
                }
                p.emplace_back(k, v);
            }
            out.push_back(p);
        }
        return out;
    }

    struct Oracles {
        std::string go;
        std::string why;
        std::filesystem::path dir = sgcl_test::scratch_dir("query_oracle");

        Oracles() {
            go = go_module::build("tests/net/query_oracle/main.go", "query_oracle", "", &why);
        }

        bool python() const {
            return sgcl_test::run_capped("python3 -c pass", 30).status == 0;
        }

        // The lines an oracle prints for the lines given; empty when the
        // run failed or passed its cap (counted in dropped)
        std::vector<std::string> run(const std::string& program, const std::string& mode, const std::vector<std::string>& lines, int& dropped) {
            const auto in = dir / ("in_" + mode + ".txt");
            {
                std::ofstream f(in, std::ios::binary);
                for (const auto& l : lines) {
                    f << l << "\n";
                }
            }
            auto r = sgcl_test::run_capped(program + " " + mode + " '" + in.string() + "'", 120);
            std::vector<std::string> out;
            if (r.capped) {
                ++dropped;
                return out;
            }
            EXPECT_EQ(r.status, 0) << program << " " << mode << ": " << r.err;
            std::istringstream s(r.out);
            std::string l;
            while (std::getline(s, l)) {
                out.push_back(l);
            }
            return out;
        }
    };
}

// What the library writes, read by Python and Go
TEST(QueryParamsOracles_Tests, WhatTheLibraryWritesTheyRead) {
    Oracles o;
    if (!o.python() || o.go.empty()) {
        GTEST_SKIP() << "the oracles are python3's urllib.parse and Go's net/url: " << (o.go.empty() ? o.why : "no python3");
    }
    const auto set = cases();
    std::vector<std::string> texts, lines;
    for (const auto& p : set) {
        const std::string t = written(p);
        texts.push_back(t);
        lines.push_back(hex(t));
    }
    int dropped = 0;
    const std::string py = "python3 -I '" + (source_root() / "tests/net/query_oracle/query.py").string() + "'";
    auto by_python = o.run(py, "parse", lines, dropped);
    auto by_go = o.run("'" + o.go + "'", "parse", lines, dropped);
    std::printf("[ query oracles ] %zu cases written; dropped queries: %d\n", set.size(), dropped);
    ASSERT_EQ(dropped, 0) << "a dropped query: an oracle past its cap of 120 s";
    ASSERT_EQ(by_python.size(), set.size());
    ASSERT_EQ(by_go.size(), set.size());
    size_t replaced = 0;
    for (size_t i = 0; i < set.size(); ++i) {
        // Go keeps the bytes: exactly the pairs written, by name
        bool err = false;
        const Pairs go = pairs_of(by_go[i], &err);
        EXPECT_FALSE(err) << i << ": " << texts[i];
        EXPECT_TRUE(multi(go) == multi(set[i])) << i << ": " << texts[i] << " -> " << by_go[i];
        // Python decodes as the standard does: the pairs in their order,
        // bytes that are not UTF-8 replaced as the library's reader does
        const Pairs py_pairs = pairs_of(by_python[i]);
        if (all_utf8(set[i])) {
            EXPECT_TRUE(py_pairs == set[i]) << i << ": " << texts[i] << " -> " << by_python[i];
        } else {
            ++replaced;
            EXPECT_TRUE(py_pairs == parsed(texts[i])) << i << ": " << texts[i] << " -> " << by_python[i];
        }
    }
    EXPECT_GT(replaced, 100u);   // the bytes past 0x7F alone, and the random pairs
    // the standard's written form (§5.2): * - . _ and the alphanumerics as
    // they are, a space '+', the rest %XX in upper case
    EXPECT_EQ(written({{"*-._~", "a b"}}), "*-._%7E=a+b");
    EXPECT_EQ(written({{"\xFF", "+%"}}), "%FF=%2B%25");
}

// What Python and Go write, read by the library
TEST(QueryParamsOracles_Tests, WhatTheyWriteTheLibraryReads) {
    Oracles o;
    if (!o.python() || o.go.empty()) {
        GTEST_SKIP() << "the oracles are python3's urllib.parse and Go's net/url: " << (o.go.empty() ? o.why : "no python3");
    }
    const auto set = cases();
    std::vector<std::string> lines;
    for (const auto& p : set) {
        lines.push_back(line_of(p));
    }
    int dropped = 0;
    const std::string py = "python3 -I '" + (source_root() / "tests/net/query_oracle/query.py").string() + "'";
    auto by_python = o.run(py, "encode", lines, dropped);
    auto by_go = o.run("'" + o.go + "'", "encode", lines, dropped);
    ASSERT_EQ(dropped, 0) << "a dropped query: an oracle past its cap of 120 s";
    ASSERT_EQ(by_python.size(), set.size());
    ASSERT_EQ(by_go.size(), set.size());
    // the texts of bytes that are not UTF-8, read by Python too: the
    // library's replacement against Python's
    std::vector<std::string> odd;
    std::vector<size_t> odd_at;
    for (size_t i = 0; i < set.size(); ++i) {
        const std::string py_text = by_python[i] == "-" ? "" : unhex(by_python[i]);
        const std::string go_text = by_go[i] == "-" ? "" : unhex(by_go[i]);
        if (all_utf8(set[i])) {
            EXPECT_TRUE(parsed(py_text) == set[i]) << i << ": " << py_text;
            EXPECT_TRUE(multi(parsed(go_text)) == multi(set[i])) << i << ": " << go_text;
        } else {
            odd.push_back(hex(py_text));
            odd_at.push_back(i);
            odd.push_back(hex(go_text));
            odd_at.push_back(i);
        }
    }
    auto read = o.run(py, "parse", odd, dropped);
    std::printf("[ query oracles ] %zu cases encoded, %zu texts of bytes outside UTF-8 read by both; dropped queries: %d\n", set.size(), odd.size(), dropped);
    ASSERT_EQ(dropped, 0);
    ASSERT_EQ(read.size(), odd.size());
    for (size_t i = 0; i < odd.size(); ++i) {
        const std::string t = unhex(odd[i]);
        EXPECT_TRUE(pairs_of(read[i]) == parsed(t)) << odd_at[i] << ": " << t << " -> " << read[i];
    }
}

// Texts no writer of the three makes, read by each: where Python, Go and
// the library differ, the standard decides (the head of this file)
TEST(QueryParamsOracles_Tests, TheReadersOnTextsOfEveryForm) {
    Oracles o;
    if (!o.python() || o.go.empty()) {
        GTEST_SKIP() << "the oracles are python3's urllib.parse and Go's net/url: " << (o.go.empty() ? o.why : "no python3");
    }
    // ASCII texts (query.py reads a text's bytes as Latin-1)
    const std::vector<std::string> texts = {"a=1&a=2", "=x", "x", "&&", "", "a+b=c+d", "a=b=c", "%2B=%20", "a=%C3%A9", "a=%ff%FE", "&a=1&&b=&",
                                            "%zz=1", "a=%", "a=%4", "a;b=c", "?a=1"};
    std::vector<std::string> lines;
    for (const auto& t : texts) {
        lines.push_back(hex(t));
    }
    int dropped = 0;
    const std::string py = "python3 -I '" + (source_root() / "tests/net/query_oracle/query.py").string() + "'";
    auto by_python = o.run(py, "parse", lines, dropped);
    auto by_go = o.run("'" + o.go + "'", "parse", lines, dropped);
    ASSERT_EQ(dropped, 0) << "a dropped query: an oracle past its cap of 120 s";
    ASSERT_EQ(by_python.size(), texts.size());
    ASSERT_EQ(by_go.size(), texts.size());
    for (size_t i = 0; i < texts.size(); ++i) {
        const Pairs ours = parsed(texts[i]);
        bool err = false;
        const Pairs go = pairs_of(by_go[i], &err);
        if (texts[i] == "?a=1") {
            // the library takes a leading '?' off (URLSearchParams); the form's parser and both references keep it
            EXPECT_TRUE(ours == (Pairs{{"a", "1"}}));
            EXPECT_TRUE(pairs_of(by_python[i]) == (Pairs{{"?a", "1"}})) << by_python[i];
            EXPECT_TRUE(go == (Pairs{{"?a", "1"}})) << by_go[i];
            continue;
        }
        // Python and the library: the standard's reading
        EXPECT_TRUE(pairs_of(by_python[i]) == ours) << texts[i] << " -> " << by_python[i];
        if (texts[i] == "%zz=1" || texts[i] == "a=%" || texts[i] == "a=%4" || texts[i] == "a;b=c") {
            // Go refuses a '%' that is no escape and a ';', the pair dropped
            EXPECT_TRUE(err) << texts[i];
            EXPECT_TRUE(go.empty()) << texts[i] << " -> " << by_go[i];
        } else if (texts[i] == "a=%ff%FE") {
            // Go keeps bytes that are not UTF-8; the standard replaces them
            EXPECT_FALSE(err);
            EXPECT_TRUE(go == (Pairs{{"a", "\xFF\xFE"}}));
            EXPECT_TRUE(ours == (Pairs{{"a", "\xEF\xBF\xBD\xEF\xBF\xBD"}}));
        } else {
            EXPECT_FALSE(err) << texts[i];
            EXPECT_TRUE(multi(go) == multi(ours)) << texts[i] << " -> " << by_go[i];
        }
    }
}

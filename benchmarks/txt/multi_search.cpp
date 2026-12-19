//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::replacer and txt::multi_searcher (Aho–Corasick) against Go
// (benchmarks/go/multi_search: the same bytes, drawn by splitmix64 from the
// same words). One case a run; prints "multi_search <case> ns/op=...".
//
//   multi_search <case>
//
//   replace_html   the five characters of HTML escaped over 4000 bytes of
//                  text with some of them (Go: strings.NewReplacer, its
//                  byte-to-string path)
//   replace_vars   eight {variables} of a template put in over 4000 bytes
//                  (Go: strings.NewReplacer, its trie)
//   count_words    the occurrences of 32 words over 4000 bytes counted (Go:
//                  the standard library has no Aho–Corasick; a regexp of the
//                  32 words' alternation, FindAllStringIndex)
//
// 64 texts walked in turn; two seconds after a quarter of one thrown away.
#include <benchmarks/common.h>
#include <sgcl/txt.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    volatile uint64_t sink;

    uint64_t splitmix(uint64_t& s) {
        s += 0x9e3779b97f4a7c15ull;
        uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }

    const char* const Words[] = {
        "ala", "ma", "kota", "a", "kot", "ma", "ale", "dom", "przy", "drodze", "<b>", "&amp;", "\"cytat\"", "{name}",
        "{city}", "{date}", "zielony", "las", "rzeka", "most", "miasto", "wieś", "pole", "droga", "słońce",
        "deszcz", "wiatr", "{id}", "{total}", "x<y", "a&b", "'tak'",
    };

    std::vector<std::string> texts() {
        uint64_t seed = 5;
        std::vector<std::string> out;
        for (int k = 0; k < 64; ++k) {
            std::string t;
            while (t.size() < 4000) {
                t += Words[splitmix(seed) % 32];
                t += ' ';
            }
            out.push_back(t);
        }
        return out;
    }

    template<class F>
    double run_for(F&& f, double seconds) {
        uint64_t calls = 0, acc = 0;
        auto t0 = bench::Clock::now();
        double wall = 0;
        size_t i = 0;
        do {
            for (int k = 0; k < 64; ++k) {
                acc += f(i++ & 63);
            }
            calls += 64;
            wall = bench::seconds_since(t0);
        } while (wall < seconds);
        sink = acc;
        return wall * 1e9 / double(calls);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: multi_search <replace_html|replace_vars|count_words>\n");
        return 2;
    }
    std::string what = argv[1];
    sgcl::vector<string> ts;
    for (auto& t : texts()) {
        ts.push_back(string(t));
    }
    double ns = 0;
    auto measure = [&](auto f) {
        run_for(f, 0.25);
        ns = run_for(f, 2.0);
    };
    if (what == "replace_html") {
        txt::replacer html{{"&", "&amp;"}, {"<", "&lt;"}, {">", "&gt;"}, {"\"", "&quot;"}, {"'", "&#39;"}};
        measure([&](size_t i) { return uint64_t(html.replace(ts[i]).size()); });
    } else if (what == "replace_vars") {
        txt::replacer vars{{"{name}", "Ola"}, {"{city}", "Kraków"}, {"{date}", "2026-10-06"}, {"{id}", "42"},
                           {"{total}", "12,50 zł"}, {"{user}", "ola"}, {"{mail}", "ola@example.com"}, {"{x}", "y"}};
        measure([&](size_t i) { return uint64_t(vars.replace(ts[i]).size()); });
    } else if (what == "count_words") {
        vector<string> words;
        for (const char* w : Words) {
            words.push_back(string(w));
        }
        txt::multi_searcher s(words);
        measure([&](size_t i) { return uint64_t(s.count(ts[i])); });
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    std::printf("multi_search %s variant=sgcl ns/op=%.2f\n", what.c_str(), ns);
    return 0;
}

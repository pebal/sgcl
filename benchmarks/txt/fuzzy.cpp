//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::fuzzy_pattern over the paths of a project, as a picker of files asks:
// 10000 paths of some 40 bytes drawn by splitmix64 from the words of a tree.
// No reference: Go's and Python's standard libraries have no fuzzy matcher and
// fzf is not installed here; the numbers are compared with earlier runs.
//
//   fuzzy <case>
//
//   score     score() of a pattern of five letters against each path, ns a path
//   match     match() with the positions, ns a path
//   rank      rank() of the 10000 paths, ns a path
#include <benchmarks/common.h>
#include <sgcl/txt.h>
#include <sgcl/txt/fuzzy.h>

#include <cstdint>
#include <cstdio>
#include <string>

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
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: fuzzy <score|match|rank>\n");
        return 2;
    }
    std::string what = argv[1];
    static const char* parts[] = {"sgcl", "txt", "core", "detail", "net", "http", "server", "fuzzy", "regex",
                                  "tests", "docs", "README", "main", "vector", "string", "Makefile", "src"};
    static const char* ends[] = {".h", ".cpp", ".md", ".txt", ""};
    uint64_t seed = 3;
    vector<string> paths;
    for (int i = 0; i < 10000; ++i) {
        std::string p;
        int depth = 1 + int(splitmix(seed) % 4);
        for (int k = 0; k < depth; ++k) {
            p += parts[splitmix(seed) % 17];
            p += k + 1 < depth ? "/" : "";
        }
        p += ends[splitmix(seed) % 5];
        paths.push_back(string(p));
    }
    txt::fuzzy_pattern pattern("srvht");
    auto run = [&](auto f, size_t per) {
        auto t0 = bench::Clock::now();
        uint64_t calls = 0, acc = 0;
        double wall = 0;
        do {
            acc += f();
            calls += per;
            wall = bench::seconds_since(t0);
        } while (wall < 2.0);
        sink = acc;
        return wall * 1e9 / double(calls);
    };
    double ns = 0;
    if (what == "score") {
        ns = run([&] {
            uint64_t acc = 0;
            for (const auto& p : paths) {
                acc += uint64_t(pattern.score(p).value_or(0));
            }
            return acc;
        }, paths.size());
    } else if (what == "match") {
        ns = run([&] {
            uint64_t acc = 0;
            for (const auto& p : paths) {
                auto m = pattern.match(p);
                acc += m ? m->positions.size() : 0;
            }
            return acc;
        }, paths.size());
    } else if (what == "rank") {
        ns = run([&] { return uint64_t(pattern.rank(paths).size()); }, paths.size());
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    std::printf("fuzzy %s variant=sgcl ns/op=%.2f\n", what.c_str(), ns);
    return 0;
}

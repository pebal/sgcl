//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tab writer over a table of 10,000 lines of four cells (a listing of
// files: a name, a size, permissions, a date):
//   tab_writer <whole|lines|biglines|letgo> [writers]
//   whole: align_tabs of the whole table
//   lines: a tab_writer fed the lines one by one, then flushed
//   biglines: one tab_writer fed the table 20 times (200 000 lines, a block
//          of about 7 MB), then flushed, 10 rounds: the block a live writer
//          takes and gives back each round, per line
//   letgo: `writers` tab_writers (1000) each fed 100 lines and let go of
//          unflushed: what they gathered waits for their sweep (DESIGN 1419)
// Prints milliseconds per table (letgo: per writer, no reference); the
// reference is Go's text/tabwriter over the same table (benchmarks/go/
// tab_writer). With SGCL_BENCH_GC=1 a line of the collector's cycles follows.
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/txt.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char** argv) {
    using namespace sgcl;
    const char* variant = argc > 1 ? argv[1] : "whole";
    if (!bench::has_variant(variant, {"whole", "lines", "biglines", "letgo"})) {
        std::fprintf(stderr, "usage: tab_writer <whole|lines|biglines|letgo> [writers]\n");
        return 2;
    }
    vector<string> lines;
    std::string whole;
    for (int i = 0; i < 10000; ++i) {
        char day[8];
        std::snprintf(day, sizeof day, "%02d", 1 + i % 28);
        std::string perm;
        for (int k = 0; k <= i % 3; ++k) {
            perm += "rw-";
        }
        std::string l = "file_" + std::to_string(i) + ".txt\t" + std::to_string(i * 37 % 100000) + "\t" + perm +
                        "\t2026-10-" + day + "\n";
        whole += l;
        lines.push_back(string(std::string_view(l)));
    }
    string text{std::string_view(whole)};
    size_t sink = 0;
    if (!std::strcmp(variant, "letgo")) {
        const size_t writers = argc > 2 ? size_t(std::atol(argv[2])) : 1000;
        bench::GcLine gc;
        auto t0 = bench::Clock::now();
        for (size_t i = 0; i < writers; ++i) {
            txt::tab_writer w;
            for (size_t k = 0; k < 100; ++k) {
                sink += w.write(lines[(i + k) % lines.size()]).size();
            }
        }
        double s = bench::seconds_since(t0);
        std::printf("letgo writers=%zu ms=%.4f (%zu)\n", writers, s * 1000 / double(writers), sink % 7);
        gc.print("letgo", double(writers));
        return 0;
    }
    if (!std::strcmp(variant, "biglines")) {
        const int rounds = 10;
        bench::GcLine gc;
        txt::tab_writer w;   // one live writer, its block taken and given back each round
        auto t0 = bench::Clock::now();
        for (int r = 0; r < rounds; ++r) {
            for (int k = 0; k < 20; ++k) {
                for (const auto& l : lines) {
                    sink += w.write(l).size();
                }
            }
            sink += w.flush().size();
        }
        double s = bench::seconds_since(t0);
        std::printf("biglines lines=%zu ns=%.2f (%zu)\n", lines.size() * 20, s * 1e9 / (double(rounds) * double(lines.size()) * 20), sink % 7);
        gc.print("biglines", rounds);
        return 0;
    }
    int rounds = 50;
    bench::GcLine gc;
    auto t0 = bench::Clock::now();
    for (int r = 0; r < rounds; ++r) {
        if (!std::strcmp(variant, "whole")) {
            sink += txt::align_tabs(text).size();
        } else {
            txt::tab_writer w;
            for (const auto& l : lines) {
                sink += w.write(l).size();
            }
            sink += w.flush().size();
        }
    }
    double s = bench::seconds_since(t0);
    std::printf("%s bytes=%zu ms=%.3f (%zu)\n", variant, whole.size(), s * 1000 / rounds, sink % 7);
    gc.print(variant, rounds);
    return 0;
}

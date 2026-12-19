//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// io::follow (DESIGN 625): a log read as a writer appends it. The Go side
// (benchmarks/go/follow) is a reader written on os (Go's standard library
// has no tail): the file read with bufio at its end, a stat and a millisecond's
// sleep when it reaches it — the waiting policies differ, so the figure is
// reported, not gated. Prints one line:
// case=io_follow_lines impl=sgcl ns=<per line> n=<lines>.
//
//   follow io_follow_lines DIR [n] [ms]   n lines (1 M) of 64 bytes appended by a writer thread in writes
//                                    of 1000 lines, read through a follower and a buffered_reader;
//                                    ms: follow_options::coalesce (50 by default: the reader that caught
//                                    up waits that long for the directory's event)
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

using namespace sgcl;

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[1]) != "io_follow_lines") {
        std::fprintf(stderr, "usage: follow io_follow_lines DIR [n]\n");
        return 2;
    }
    const string path(std::string(argv[2]) + "/app.log");
    const size_t n = argc > 3 ? size_t(std::atol(argv[3])) : 1000000;
    const long coalesce_ms = argc > 4 ? std::atol(argv[4]) : 50;
    (void)io::remove(path);
    (void)io::write_file(path, string());
    auto f = io::follow(path, {.coalesce = duration(std::chrono::milliseconds(coalesce_ms))}).value();
    std::string line(63, 'x');
    line += '\n';
    const auto t0 = bench::Clock::now();
    std::thread writer([&] {
        auto out = io::open(path, io::open_flags::write | io::open_flags::append).value();
        std::string batch;
        for (size_t i = 0; i < n; i += 1000) {
            batch.clear();
            for (size_t k = i; k < i + 1000 && k < n; ++k) {
                batch += line;
            }
            (void)out.write(span<const byte>(reinterpret_cast<const byte*>(batch.data()), batch.size()));
        }
        (void)out.close();
    });
    io::buffered_reader r(f);
    size_t got = 0;
    while (got < n) {
        auto l = r.read_line();
        if (!l || !*l) {
            break;
        }
        ++got;
    }
    const double wall = bench::seconds_since(t0);
    writer.join();
    f.close();
    std::printf("case=io_follow_lines impl=sgcl ns=%.2f n=%zu\n", wall * 1e9 / double(got ? got : 1), got);
    return got == n ? 0 : 1;
}

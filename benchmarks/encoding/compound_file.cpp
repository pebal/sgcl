//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compound file ([MS-CFB]) of the encoding module. No Go side: Go's
// standard library has no compound file reader.
//   compound_file sgcl [op=cfbopen] [streams=50] [count]
//
//   cfbopen  compound_file::read of a file made once by compound_file_writer
//            (`streams` mini streams of 100 to 4000 bytes, and streams of
//            9000 and 200 000 bytes in regular sectors), then stream() of
//            every stream: the checks of the opening and every byte read
//            (package 1599). Its MB/s are of the file's bytes
//
// A run takes about two seconds by default (the count is 2 GB over the
// file's size). Prints nanoseconds per call and megabytes per second.
#include <benchmarks/common.h>
#include <sgcl/encoding/compound_file.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    volatile size_t sink = 0;

    sgcl::vector<std::byte> pattern(size_t n, uint32_t seed) {
        sgcl::vector<std::byte> v(n);
        uint32_t x = 0x9E3779B9u * (seed + 1);
        for (size_t i = 0; i < n; ++i) {
            x = x * 1664525u + 1013904223u;
            v[i] = std::byte(x >> 24);
        }
        return v;
    }

    sgcl::vector<std::byte> made(int streams) {
        using sgcl::encoding::compound_file_writer;
        compound_file_writer w;
        for (int i = 0; i < streams; ++i) {
            (void)w.add_stream(sgcl::string("mini" + std::to_string(i)), pattern(size_t(100 + (i * 397) % 3900), uint32_t(i)));
        }
        (void)w.add_stream("Last", pattern(9000, 1000));
        (void)w.add_stream("Large", pattern(200000, 1001));
        return w.to_bytes().value();
    }

    double timed(long count, const sgcl::vector<std::byte>& file) {
        using sgcl::encoding::compound_file;
        auto once = [&] {
            auto f = compound_file::read(file.as_slice());
            if (!f) {
                std::fprintf(stderr, "compound_file: %s\n", std::string(f.error().message().as_string_view()).c_str());
                std::exit(1);
            }
            size_t n = 0;
            for (const auto& e : f->entries()) {
                if (!e.storage) {
                    n += f->stream(e.path).value().size();
                }
            }
            sink = sink + n;
        };
        for (long i = 0; i < std::min(count, 3L); ++i) {
            once();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < count; ++i) {
            once();
        }
        return bench::seconds_since(t0) / double(count) * 1e9;
    }
}

int main(int argc, char** argv) {
    const char* variant = argc > 1 ? argv[1] : "sgcl";
    if (!bench::has_variant(variant, {"sgcl"})) {
        std::fprintf(stderr, "usage: compound_file sgcl [cfbopen] [streams] [count]\n");
        return 2;
    }
    const char* op = argc > 2 ? argv[2] : "cfbopen";
    if (!bench::has_variant(op, {"cfbopen"})) {
        std::fprintf(stderr, "compound_file: no op called %s\n", op);
        return 2;
    }
    const int streams = argc > 3 ? std::atoi(argv[3]) : 50;
    const auto file = made(streams);
    const long count = argc > 4 ? std::atol(argv[4]) : long(2'000'000'000 / file.size()) + 1;
    const double ns = timed(count, file);
    std::printf("%s op=%s streams=%d bytes=%zu count=%ld ns/op=%.0f MB/s=%.0f\n", variant, op, streams, file.size(), count, ns, double(file.size()) / ns * 1e3);
    return 0;
}

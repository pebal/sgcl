//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The time of a heap snapshot (collector::write_heap_snapshot) of a heap of
// n objects: a binary tree of n nodes held from the stack, each node two
// tracked pointers and a number, so n objects and n - 1 edges.
//   heap_snapshot sgcl [n=1000000] [op=file|string]
//   file: the snapshot written to a file in the system's temporary directory
//   string: heap_snapshot(), the JSON as a string
// The best of three snapshots; one line: ns per snapshot, ns per object,
// the bytes of the JSON. Go's counterpart (benchmarks/go/heap_snapshot) is
// runtime/debug.WriteHeapDump of the same tree: a dump in Go's own binary
// format, the nearest thing Go has, for orientation.
#include <benchmarks/common.h>
#include <sgcl/core.h>

#include <filesystem>
#include <string>
#include <unistd.h>

namespace {
    struct Tree {
        sgcl::tracked_ptr<Tree> left;
        sgcl::tracked_ptr<Tree> right;
        long value;
    };

    // A tree of exactly n nodes
    sgcl::tracked_ptr<Tree> make(size_t n, long& next) {
        if (n == 0) {
            return nullptr;
        }
        sgcl::tracked_ptr t = sgcl::make_tracked<Tree>();
        t->value = next++;
        size_t left = (n - 1) / 2;
        t->left = make(left, next);
        t->right = make(n - 1 - left, next);
        return t;
    }
}

int main(int argc, char** argv) {
    if (argc < 2 || std::strcmp(argv[1], "sgcl")) {
        std::fprintf(stderr, "heap_snapshot sgcl [n=1000000] [op=file|string]\n");
        return 2;
    }
    size_t n = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 1000000;
    std::string op = argc > 3 ? argv[3] : "file";
    long next = 0;
    sgcl::tracked_ptr tree = make(n, next);
    auto path = std::filesystem::temp_directory_path() / ("sgcl_bench_heap_snapshot_" + std::to_string(::getpid()) + ".heapsnapshot");
    double best = 1e30;
    size_t bytes = 0;
    for (int round = 0; round < 3; ++round) {
        auto t0 = bench::Clock::now();
        if (op == "string") {
            auto json = sgcl::collector::heap_snapshot();
            bytes = json.size();
        } else {
            auto written = sgcl::collector::write_heap_snapshot(sgcl::string(path.string()));
            if (!written) {
                std::fprintf(stderr, "%s\n", written.error().message().c_str());
                return 1;
            }
            bytes = std::filesystem::file_size(path);
        }
        best = std::min(best, bench::seconds_since(t0));
    }
    std::filesystem::remove(path);
    std::printf("heap_snapshot op=%s objects=%zu ns/op=%.0f ns/object=%.1f bytes=%zu\n", op.c_str(), n, best * 1e9, best * 1e9 / double(n), bytes);
    return tree->value == 0 ? 0 : 1;
}

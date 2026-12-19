//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::audit_file and verify_audit (DESIGN 625): what a record of a
// tamper-evident log costs written (one SHA-256 of a line of ~150 bytes, an
// Ed25519 signature every 1000) and verified. The Go side (benchmarks/go/audit)
// is the same chain written by hand over log/slog's JSON lines with
// crypto/sha256 and crypto/ed25519. Prints one line:
// case=<name> impl=sgcl ns=<per record> n=<records>.
//
//   audit audit_write DIR [n]    n records (100 k) through a JSON logger into an audit file in DIR, a
//                                checkpoint every 1000, not synced (the medium's time is not the chain's)
//   audit audit_verify DIR [n]   the file of audit_write verified: per line
//   audit audit_letgo DIR [n]    n audit files (1000) each given a part line of 64 KiB and let go of
//                                unclosed: the line waits for the file's sweep (DESIGN 1419); per file, no
//                                reference; with SGCL_BENCH_GC=1 a line of the collector's cycles follows
#include <benchmarks/common.h>
#include <benchmarks/gc_line.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>
#include <sgcl/slog/audit.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    crypto::ed25519::private_key the_key() {
        std::vector<uint8_t> seed(32, 5);
        return crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), 32)).value();
    }
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: audit <case> DIR [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    const string path(std::string(argv[2]) + "/audit.log");
    const size_t n = argc > 3 ? size_t(std::atol(argv[3])) : 100000;
    if (what == "audit_write") {
        (void)io::remove(path);
        auto a = slog::audit_file::open(path, the_key(), {.checkpoint_every = 1000, .checkpoint_after = duration::zero(), .sync = false}).value();
        slog::logger log(slog::options{.out = a, .json = true, .utc = true});
        const string method = "GET";
        const auto took = 1500 * microsecond;
        bench::GcLine gc;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < n; ++i) {
            log.info("request", "method", method, "status", 200, "took", took, "id", i);
        }
        (void)a.close();
        const double wall = bench::seconds_since(t0);
        std::printf("case=audit_write impl=sgcl ns=%.2f n=%zu seq=%llu\n", wall * 1e9 / double(n), n, (unsigned long long)a.sequence());
        gc.print("audit_write", double(n));
        return 0;
    }
    if (what == "audit_letgo") {
        const size_t files = argc > 3 ? size_t(std::atol(argv[3])) : 1000;
        const std::string part = "{\"part\":\"" + std::string(size_t(64) << 10, 'p');
        const span<const byte> line(reinterpret_cast<const byte*>(part.data()), part.size());
        bench::GcLine gc;
        const auto t0 = bench::Clock::now();
        for (size_t i = 0; i < files; ++i) {
            const string p(std::string(argv[2]) + "/letgo-" + std::to_string(i) + ".log");
            auto a = slog::audit_file::open(p, the_key(), {.sync = false}).value();
            if (!a.write(line)) {
                std::fprintf(stderr, "write failed\n");
                return 1;
            }
        }
        const double wall = bench::seconds_since(t0);
        for (size_t i = 0; i < files; ++i) {
            (void)io::remove(string(std::string(argv[2]) + "/letgo-" + std::to_string(i) + ".log"));
        }
        std::printf("case=audit_letgo impl=sgcl ns=%.2f n=%zu\n", wall * 1e9 / double(files), files);
        gc.print("audit_letgo", double(files));
        return 0;
    }
    if (what == "audit_verify") {
        const auto t0 = bench::Clock::now();
        auto r = slog::verify_audit(path, the_key().public_key());
        const double wall = bench::seconds_since(t0);
        if (!r || r->broken) {
            std::fprintf(stderr, "verify failed\n");
            return 1;
        }
        std::printf("case=audit_verify impl=sgcl ns=%.2f n=%llu\n", wall * 1e9 / double(r->records), (unsigned long long)r->records);
        return 0;
    }
    std::fprintf(stderr, "no such case: %s\n", what.c_str());
    return 2;
}

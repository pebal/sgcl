//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::sealer and math::money (benchmarks/go/sealer has Go's side of the
// sealer's cases: the same formats by hand on golang.org/x/crypto). Prints
// one line: ns per call (MB/s and the peak resident memory for the stream).
//
//   sealer <case> [length=64]
//
//   seal open             sealed data of `length` bytes, and its opening
//   sign-token verify-token   a signed token of `length` bytes of payload
//   stream                100 MiB sealed through seal_stream into a writer
//                         that drops it (MB/s, the process's peak memory)
//   money-add             two amounts of PLN added
//   money-allocate3       100.00 PLN allocated by 1:1:1
//   openpgp-encrypt       10 MiB encrypted to one v6 certificate, binary
//   openpgp-decrypt       and decrypted (MB/s; sq's side: time sq encrypt/decrypt)
//   openpgp-decrypt-stream  the same 10 MiB armored, decrypted by decrypt_stream from a buffer into a writer that
//                         drops it (MB/s; no Go side: Go's standard library has no OpenPGP)
//   openpgp-verify        a detached signature of 1 KiB verified
#include <benchmarks/common.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/io.h>
#include <sgcl/math/money.h>

#include <sys/resource.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
    volatile uint64_t sink;

    template<class F>
    std::pair<uint64_t, double> run_for(F&& f, double seconds) {
        uint64_t calls = 0, acc = 0;
        auto t0 = bench::Clock::now();
        double wall = 0;
        do {
            for (int i = 0; i < 64; ++i) {
                acc += f();
            }
            calls += 64;
            wall = bench::seconds_since(t0);
        } while (wall < seconds);
        sink = acc;
        return {calls, wall};
    }
}

int main(int argc, char** argv) {
    using namespace sgcl;
    if (argc < 2) {
        std::fprintf(stderr, "usage: sealer <seal|open|sign-token|verify-token|stream|money-add|money-allocate3> [length]\n");
        return 2;
    }
    const std::string what = argv[1];
    const size_t n = argc > 2 ? size_t(std::atol(argv[2])) : 64;
    unsigned char key[32];
    for (int i = 0; i < 32; ++i) {
        key[i] = (unsigned char)i;
    }
    auto s = *crypto::sealer::from_key(span<const byte>(reinterpret_cast<const byte*>(key), 32));
    std::vector<unsigned char> data(n, 7);
    const span<const byte> d(reinterpret_cast<const byte*>(data.data()), n);
    const string purpose("session");
    auto report = [&](auto&& f) {
        run_for(f, 0.25);
        auto [calls, wall] = run_for(f, 2.0);
        std::printf("sealer %s sgcl length=%zu ns/op=%.1f\n", what.c_str(), n, wall * 1e9 / double(calls));
    };
    if (what == "seal") {
        report([&] { return uint64_t(s.seal(d, purpose).size()); });
    } else if (what == "open") {
        auto sealed = s.seal(d, purpose);
        report([&] { return uint64_t(s.open(sealed, purpose)->size()); });
    } else if (what == "sign-token") {
        const string payload(std::string(n, 'p'));
        report([&] { return uint64_t(s.sign_token(payload, purpose, std::chrono::minutes(1)).size()); });
    } else if (what == "verify-token") {
        auto t = s.sign_token(string(std::string(n, 'p')), purpose, std::chrono::hours(1));
        report([&] { return uint64_t(s.verify_token(t, purpose)->size()); });
    } else if (what == "stream") {
        // 100 MiB from a reader that makes it, to a writer that drops it
        struct Maker {
            using families = sgcl::families<sgcl::io::family::reader>;   // a stream of io's (DESIGN 763: membership is the line)
            uint64_t left = uint64_t(100) << 20;
            expected<size_t, io::error> read(span<byte> b) {
                const size_t k = b.size() < left ? b.size() : size_t(left);
                for (size_t i = 0; i < k; ++i) {
                    b[i] = byte(i);
                }
                left -= k;
                return k;
            }
        };
        auto t0 = bench::Clock::now();
        auto r = s.seal_stream(io::reader(make_tracked<Maker>()), io::discard, purpose);
        const double wall = bench::seconds_since(t0);
        struct rusage u {};
        getrusage(RUSAGE_SELF, &u);
        std::printf("sealer stream sgcl bytes=104857600 MB/s=%.0f peak_rss_kb=%ld ok=%d\n", 104857600.0 / wall / 1e6, long(u.ru_maxrss / 1024), int(r.has_value()));
    } else if (what == "money-add") {
        const math::money a(string("12.50 PLN")), b(string("0.75 PLN"));
        report([&] { return uint64_t((a + b).zero()); });
    } else if (what == "money-allocate3") {
        const math::money m(string("100.00 PLN"));
        vector<math::decimal> ratios;
        ratios.push_back(1);
        ratios.push_back(1);
        ratios.push_back(1);
        report([&] { return uint64_t(m.allocate(ratios).size()); });
    } else if (what.starts_with("openpgp-")) {
        namespace pgp = crypto::openpgp;
        pgp::key_options o;
        o.user_ids.push_back(string("Bench <b@example.org>"));
        auto k = pgp::secret_key::generate(o);
        vector<pgp::certificate> to;
        to.push_back(k.public_certificate());
        vector<pgp::secret_key> keys;
        keys.push_back(k.clone());
        std::vector<unsigned char> big(size_t(10) << 20);
        for (size_t i = 0; i < big.size(); ++i) {
            big[i] = (unsigned char)(i * 31 + (i >> 12));
        }
        const span<const byte> b(reinterpret_cast<const byte*>(big.data()), big.size());
        pgp::encrypt_options eo;
        eo.armor = false;
        if (what == "openpgp-verify") {
            const span<const byte> kib(reinterpret_cast<const byte*>(big.data()), 1024);
            auto sig = pgp::sign(kib, k);
            report([&] { return uint64_t(pgp::verify(kib, sig, to)[0].valid); });
            return 0;
        }
        if (what == "openpgp-decrypt-stream") {
            eo.armor = true;
            const auto armored = *pgp::encrypt(b, to, eo);
            for (int r = 0; r < 3; ++r) {
                io::buffer in(span<const byte>(armored.data(), armored.size()));
                auto t0 = bench::Clock::now();
                const bool ok = pgp::decrypt_stream(in, io::discard, keys).has_value();
                const double wall = bench::seconds_since(t0);
                std::printf("sealer %s sgcl bytes=%zu MB/s=%.0f ok=%d\n", what.c_str(), big.size(), double(big.size()) / wall / 1e6, int(ok));
            }
            return 0;
        }
        auto m = *pgp::encrypt(b, to, eo);
        for (int r = 0; r < 3; ++r) {
            auto t0 = bench::Clock::now();
            uint64_t got = 0;
            if (what == "openpgp-encrypt") {
                got = pgp::encrypt(b, to, eo)->size();
            } else {
                got = pgp::decrypt(m, keys)->data.size();
            }
            const double wall = bench::seconds_since(t0);
            std::printf("sealer %s sgcl bytes=%llu MB/s=%.0f\n", what.c_str(), (unsigned long long)got, double(big.size()) / wall / 1e6);
        }
    } else {
        std::fprintf(stderr, "unknown case %s\n", what.c_str());
        return 2;
    }
    return 0;
}

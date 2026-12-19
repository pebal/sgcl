//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The dudect series of an OpenSSH private key file's text (DESIGN 1579),
// DISABLED_, run by hand as tests/crypto/secret_dudect.cpp's are, on the old
// code and the new from one source: this file names the public interface
// and openssh_body alone, which both libraries export.
//   - the reader's base64 (openssh_body): bodies of an RSA-2048 file's size
//     in lines of 70, letters only against digits, '+' and '/' only;
//   - the writer (private_key::to_openssh): an Ed25519 key whose seed is
//     all 0x00 against one whose seed is all 0xff (the seed, and the public
//     key derived from it, written as 'A's or '/'s and others).
// What a series can show and cannot: secret_dudect.cpp's head. A table read
// at an index a character chooses (encoding's codec) costs no time once the
// table is in the cache, so a series under |t| 10 does not clear it; the
// path through the code does (the report of package 1579).
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/net/ssh.h>
#include <src/net/ssh/detail/keys.h>
#include <src/net/ssh/detail/wire.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    struct Welch {
        double n[2] = {}, mean[2] = {}, m2[2] = {};

        void add(int c, double x) {
            n[c] += 1;
            const double d = x - mean[c];
            mean[c] += d / n[c];
            m2[c] += d * (x - mean[c]);
        }

        double t() const {
            const double v0 = m2[0] / (n[0] - 1), v1 = m2[1] / (n[1] - 1);
            return (mean[0] - mean[1]) / std::sqrt(v0 / n[0] + v1 / n[1]);
        }
    };

    // op(class, sample) over the two classes in a random order, after
    // prepare(class, sample), untimed; the t statistic of the times below
    // the 90th percentile
    template<class Prepare, class Op>
    double dudect(size_t samples, Prepare prepare, Op op) {
        std::mt19937_64 rng(1579);
        std::vector<int> cls(samples);
        for (auto& c : cls) {
            c = int(rng() & 1);
        }
        std::vector<double> times(samples);
        for (size_t i = 0; i < samples; ++i) {
            prepare(cls[i], i);
            const auto t0 = std::chrono::steady_clock::now();
            op(cls[i], i);
            times[i] = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        }
        std::vector<double> sorted = times;
        std::nth_element(sorted.begin(), sorted.begin() + ptrdiff_t(samples * 9 / 10), sorted.end());
        const double cut = sorted[samples * 9 / 10];
        Welch w;
        for (size_t i = 0; i < samples; ++i) {
            if (times[i] < cut) {
                w.add(cls[i], times[i]);
            }
        }
        return w.t();
    }

    // An OpenSSH file's armor around `chars` characters drawn from `from`,
    // in lines of 70, a whole number of groups
    std::string file_of(std::mt19937_64& rng, const std::string& from, size_t chars) {
        std::string s = "-----BEGIN OPENSSH PRIVATE KEY-----\n";
        for (size_t i = 0; i < chars; ++i) {
            s += from[rng() % from.size()];
            if (i % 70 == 69) {
                s += '\n';
            }
        }
        return s + "\n-----END OPENSSH PRIVATE KEY-----\n";
    }
}

namespace {
    // The reader's base64 over two classes of 2600 characters (an RSA-2048
    // file's) in lines of 70. Every input lies at the start of a page of its
    // own in one arena, the classes' pages alternating, and is copied into
    // one buffer first, untimed: where the heap put a class's text (its
    // alignment, which a copy and the cache see) is not the class
    double reader_series(const std::string& a, const std::string& b) {
        std::mt19937_64 rng(5);
        constexpr size_t Page = 4096, Inputs = 64;
        std::vector<char> arena((2 * Inputs + 1) * Page);
        char* base = arena.data() + (Page - reinterpret_cast<uintptr_t>(arena.data()) % Page) % Page;
        size_t length = 0;
        for (size_t i = 0; i < Inputs; ++i) {
            for (int c = 0; c < 2; ++c) {
                const std::string f = file_of(rng, c ? b : a, 2600);
                sgcl::detail::copy_bytes(base + (2 * i + size_t(c)) * Page, f.data(), f.size());
                length = f.size();
            }
        }
        std::string cur(length, '\0');
        volatile size_t sink = 0;
        return dudect(200000, [&](int c, size_t i) { sgcl::detail::copy_bytes(cur.data(), base + (2 * (i % Inputs) + size_t(c)) * Page, length); }, [&](int, size_t) {
            net::ssh::detail::SecretBuffer out;
            bool found = false;
            sink = sink + size_t(net::ssh::detail::openssh_body(cur, out, found)) + out.b.size();
        });
    }
}

// The reader's base64: letters only against digits, '+' and '/' only
TEST(SshKeyText_Dudect, DISABLED_Reader) {
    const double t = reader_series("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", "0123456789+/");
    std::printf("dudect ssh key file reader (base64): t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

// The control: two classes of one alphabet (the series' own bias)
TEST(SshKeyText_Dudect, DISABLED_ReaderControl) {
    const std::string all = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const double t = reader_series(all, all);
    std::printf("dudect ssh key file reader, the control (one alphabet): t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

// The writer: to_openssh of an Ed25519 key whose seed is all 0x00 against
// one whose seed is all 0xff
TEST(SshKeyText_Dudect, DISABLED_Writer) {
    sgcl::vector<net::ssh::private_key> keys;
    for (int c = 0; c < 2; ++c) {
        std::vector<byte> seed(32, byte(c ? 0xff : 0x00));
        auto k = crypto::ed25519::private_key::from_seed(span<const byte>(seed.data(), seed.size())).value();
        keys.push_back(net::ssh::private_key::from_key(k, "dudect"));
    }
    volatile size_t sink = 0;
    const double t = dudect(200000, [](int, size_t) {}, [&](int c, size_t) {
        auto text = keys[size_t(c)].to_openssh();
        sink = sink + text.size();
    });
    std::printf("dudect ssh key file writer (to_openssh): t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

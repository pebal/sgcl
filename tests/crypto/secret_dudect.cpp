//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The dudect series of the secret paths (DESIGN 1484), DISABLED_, run by
// hand as the curves' are (ecc_dudect.cpp), on tests_crypto_portable and
// tests_crypto (base64's NEON road), on the old code and the new alike:
// this file names public interfaces only (and read_key_pem), so that the
// old library builds it.
// read_key_pem over two bodies of one length, letters only against
// digits, '+' and '/' only; an age identity whose groups are all 'q' (the
// alphabet's first) against all 'l' (its last) (C2); and OpenPGP's SEIPD
// v1 refused for its MDC (F2), the packet's two header bytes right against
// wrong, the digest wrong in both.
//
// What a series can show: a difference of the mean time between the two
// classes on this machine, under its load, at the samples taken (|t| above
// about 10 is a leak by dudect's reading). What it cannot: a difference
// below the noise of a timer read per call, one in what a cache-line
// observer sees without a change of time (a table read at an address the
// secret chooses, which hits the same lines for both classes once the
// table is in the cache), and another processor's or compiler's code.
#include <sgcl/crypto/aes.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/openpgp.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x25519.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;

namespace {
    span<const byte> view(const void* p, size_t n) {
        return span<const byte>(static_cast<const byte*>(p), n);
    }

    span<const byte> view(const std::string& s) {
        return view(s.data(), s.size());
    }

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

    // op over the inputs of two classes in a random order; the t statistic
    // of the times below the 90th percentile. Each input is copied first
    // into one buffer, untimed, so that both classes are read from the same
    // address: where the heap put a class's strings (their alignment) is
    // not the input's content
    template<class Op>
    double dudect(size_t samples, const std::vector<std::string> (&inputs)[2], Op op) {
        std::mt19937_64 rng(42);
        std::vector<int> cls(samples);
        for (auto& c : cls) {
            c = int(rng() & 1);
        }
        std::string cur;
        for (const auto& set : inputs) {
            for (const auto& s : set) {
                cur.reserve(s.size());
            }
        }
        std::vector<double> times(samples);
        for (size_t i = 0; i < samples; ++i) {
            cur.assign(inputs[cls[i]][i % inputs[cls[i]].size()]);
            const std::string& in = cur;
            const auto t0 = std::chrono::steady_clock::now();
            op(in);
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

    // A PEM body of `chars` characters drawn from `from`, in lines of 64
    std::string pem_of(std::mt19937_64& rng, const std::string& from, size_t chars) {
        std::string s = "-----BEGIN PRIVATE KEY-----\n";
        for (size_t i = 0; i < chars; ++i) {
            s += from[rng() % from.size()];
            if (i % 64 == 63) {
                s += '\n';
            }
        }
        return s + "\n-----END PRIVATE KEY-----\n";
    }
}

// read_key_pem: bodies of letters only against digits, '+' and '/' only,
// 1600 characters each (an RSA-2048 key's size)
TEST(Crypto_SecretDudect, DISABLED_KeyPem) {
    std::mt19937_64 rng(5);
    std::vector<std::string> inputs[2];
    for (int i = 0; i < 64; ++i) {
        inputs[0].push_back(pem_of(rng, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz", 1600));
        inputs[1].push_back(pem_of(rng, "0123456789+/", 1600));
    }
    volatile size_t sink = 0;
    const double t = dudect(200000, inputs, [&](const std::string& pem) {
        auto k = crypto::detail::read_key_pem(view(pem));
        sink = sink + (k ? k->der.size() : 0);
    });
    std::printf("dudect read_key_pem: t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

// age's identity: 52 data groups of 'q' (value 0) against of 'l' (31), the
// checksum right for each
TEST(Crypto_SecretDudect, DISABLED_AgeIdentity) {
    std::vector<std::string> inputs[2];
    for (int c = 0; c < 2; ++c) {
        unsigned char key[32];
        std::memset(key, c ? 0xff : 0x00, 32);
        auto id = crypto::age::identity(crypto::x25519::private_key::from_bytes(view(key, 32)).value());
        inputs[c].push_back(std::string(id.to_secret_text().as_string_view()));
    }
    volatile size_t sink = 0;
    const double t = dudect(400000, inputs, [&](const std::string& text) {
        auto id = crypto::age::identity::parse(view(text));
        sink = sink + size_t(id.has_value());
    });
    std::printf("dudect age identity parse: t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

namespace {
    void packet(std::string& out, unsigned tag, const std::string& body) {
        out += char(0xc0 | tag);
        out += char(body.size());   // under 192 bytes here
        out += body;
    }

    // A SKESK v4 (RFC 9580 §5.3) with no encrypted session key, its S2K
    // iterated and salted (§3.7.1.3: SHA-256, 1024 bytes), and a SEIPD v1
    // (§5.13.1) under the session key it derives: AES-128 CFB with a zero
    // IV of the prefix, a literal packet, the MDC packet's header and the
    // SHA-1, the header's second byte and the digest's first given
    std::string seipd1_message(const std::string& password, const std::string& salt, unsigned char header2, std::mt19937_64& rng) {
        std::string sp = salt + password, hashed;
        while (hashed.size() < 1024) {
            hashed += sp;
        }
        hashed.resize(std::max<size_t>(1024, sp.size()));
        const auto key = crypto::sha256::of(view(hashed));
        std::string skesk = {4, 7, 3, 8};
        skesk += salt;
        skesk += char(0);   // c = 0: (16 + 0) << 6 = 1024 bytes
        std::string plain;
        for (int i = 0; i < 16; ++i) {
            plain += char(rng());
        }
        plain += plain[14];
        plain += plain[15];
        packet(plain, 11, std::string("b\0\0\0\0\0", 6) + "the data");
        plain += char(0xd3);
        plain += char(header2);
        auto d = crypto::sha1::of(view(plain));
        d[0] = byte(uint8_t(d[0]) ^ 1);   // a digest that does not match
        plain.append(reinterpret_cast<const char*>(d.data()), 20);
        crypto::aes a(view(key.data(), 16));
        array<byte, 16> reg{};
        std::string ct(plain.size(), '\0');
        for (size_t i = 0; i < plain.size(); i += 16) {
            const auto ks = a.encrypt_block(reg);
            const size_t m = std::min<size_t>(16, plain.size() - i);
            for (size_t j = 0; j < m; ++j) {
                ct[i + j] = char(uint8_t(plain[i + j]) ^ uint8_t(ks[j]));
                reg[j] = byte(uint8_t(ct[i + j]));
            }
        }
        std::string msg;
        packet(msg, 3, skesk);
        packet(msg, 18, std::string(1, char(1)) + ct);
        return msg;
    }
}

// F2: the MDC's two header bytes chose a branch before the digest's
// comparison of constant time (RFC 9580 §13.4, §13.5); now the 22 bytes
// are one comparison. Both classes are refused with the one answer
TEST(Crypto_SecretDudect, DISABLED_SeipdV1Mdc) {
    std::mt19937_64 rng(6);
    const std::string password = "an MDC's password";
    std::vector<std::string> inputs[2];
    for (int i = 0; i < 64; ++i) {
        std::string salt;
        for (int k = 0; k < 8; ++k) {
            salt += char(rng());
        }
        inputs[0].push_back(seipd1_message(password, salt, 0x14, rng));
        inputs[1].push_back(seipd1_message(password, salt, 0x15, rng));
    }
    for (int c = 0; c < 2; ++c) {
        auto r = crypto::openpgp::decrypt_with_password(view(inputs[c][0]), view(password));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), crypto::errc::authentication) << r.error().message().as_string_view();
    }
    volatile size_t sink = 0;
    const double t = dudect(400000, inputs, [&](const std::string& m) {
        auto r = crypto::openpgp::decrypt_with_password(view(m), view(password));
        sink = sink + size_t(r.has_value());
    });
    std::printf("dudect SEIPD v1 MDC: t = %.2f\n", t);
    EXPECT_LT(std::fabs(t), 10.0);
}

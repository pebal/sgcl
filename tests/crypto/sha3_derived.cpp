//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// cSHAKE and KMAC (SP 800-185), TurboSHAKE and KangarooTwelve (RFC 9861):
// the standards' samples, Go's crypto/sha3 as the oracle of cSHAKE (built
// from tests/crypto/go_cshake, standard library only), OpenSSL's KMAC128 and
// KMAC256 and Wycheproof's KMAC files, and for TurboSHAKE, KT128 and KT256 an
// independent Keccak-p written in Python (tests/crypto/turboshake_oracle.py,
// its 24 rounds held to hashlib first) over every length about the rates
// and the chunks of 8192 bytes, fed in pieces of every size, the two leaves
// at once included; the shapes at their edges; the 12-round permutation and
// the two-lane absorb against the portable code.
#include <tests/common/text_bytes.h>
#include <tests/crypto/digest_common.h>
#include <tests/common/temp_dir.h>

#include <tests/source_root.h>
#include <tests/encoding/document_values.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

using namespace crypto_test;

namespace {
    // A helper process: one line of a case in, one line of its answer out
    struct Oracle {
        FILE* to = nullptr;
        FILE* from = nullptr;
        pid_t pid = -1;

        explicit Oracle(const std::vector<std::string>& argv) {
            int in[2], out[2];
            if (pipe(in) != 0 || pipe(out) != 0) {
                return;
            }
            std::vector<char*> args;
            for (auto& a : argv) {
                args.push_back(const_cast<char*>(a.c_str()));
            }
            args.push_back(nullptr);
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, in[0], 0);
            posix_spawn_file_actions_adddup2(&actions, out[1], 1);
            posix_spawn_file_actions_addclose(&actions, in[1]);
            posix_spawn_file_actions_addclose(&actions, out[0]);
            if (posix_spawnp(&pid, args[0], &actions, nullptr, args.data(), environ) != 0) {
                pid = -1;
            }
            posix_spawn_file_actions_destroy(&actions);
            close(in[0]);
            close(out[1]);
            to = fdopen(in[1], "w");
            from = fdopen(out[0], "r");
        }

        std::string ask(const std::string& line) {
            std::fputs((line + "\n").c_str(), to);
            std::fflush(to);
            std::string answer;
            int c;
            while ((c = std::fgetc(from)) != EOF && c != '\n') {
                answer += char(c);
            }
            return answer;
        }

        ~Oracle() {
            if (to) {
                std::fclose(to);
            }
            if (from) {
                std::fclose(from);
            }
            if (pid > 0) {
                int status;
                waitpid(pid, &status, 0);
            }
        }
    };

    std::string hx(const bytes_t& v) {
        return v.empty() ? "-" : hex(v);
    }

    template<class X>
    std::string read_hex(X& x, size_t n) {
        bytes_t out(n);
        x.read_to(sgcl::span<byte>(reinterpret_cast<byte*>(out.data()), n));
        return hex(out);
    }

    bytes_t ptn(size_t n) {
        bytes_t v(n);
        for (size_t i = 0; i < n; ++i) {
            v[i] = (unsigned char)(i % 251);
        }
        return v;
    }

    std::string wycheproof(const char* name) {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::ifstream in(std::string(home) + "/Programming/oracles/wycheproof/testvectors_v1/" + name, std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    std::string field(const sgcl::encoding::json& j, const char* name) {
        auto s = exact_string(j[sgcl::string(name)]);
        return s ? std::string(s->data(), s->size()) : std::string();
    }

    template<class K>
    bytes_t ossl_kmac(const char* name, const bytes_t& key, const bytes_t& msg, size_t n, const bytes_t& custom) {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, name, nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        size_t size = n;
        OSSL_PARAM params[] = {
            OSSL_PARAM_construct_size_t(OSSL_MAC_PARAM_SIZE, &size),
            OSSL_PARAM_construct_octet_string(OSSL_MAC_PARAM_CUSTOM, nonnull(custom), custom.size()),
            OSSL_PARAM_construct_end(),
        };
        EVP_MAC_init(ctx, nonnull(key), key.size(), params);
        EVP_MAC_update(ctx, nonnull(msg), msg.size());
        bytes_t out(n);
        size_t got = 0;
        EVP_MAC_final(ctx, out.data(), &got, n);
        EVP_MAC_CTX_free(ctx);
        EVP_MAC_free(mac);
        return out;
    }
}

// --- cSHAKE --------------------------------------------------------------------------------------

// SP 800-185's samples (cSHAKE_samples.pdf): the customization "Email Signature"
TEST(Crypto_Cshake, StandardsSamples) {
    const bytes_t four = unhex("00010203");
    bytes_t two_hundred(200);
    for (int i = 0; i < 200; ++i) {
        two_hundred[i] = (unsigned char)i;
    }
    crypto::cshake128 a(text_bytes("Email Signature"));
    a.update(view(four));
    EXPECT_EQ(read_hex(a, 32), "c1c36925b6409a04f1b504fcbca9d82b4017277cb5ed2b2065fc1d3814d5aaf5");
    crypto::cshake128 b(text_bytes("Email Signature"));
    b.update(view(two_hundred));
    EXPECT_EQ(read_hex(b, 32), "c5221d50e4f822d96a2e8881a961420f294b7b24fe3d2094baed2c6524cc166b");
    EXPECT_EQ(hex(crypto::cshake256::of(view(four), 64, text_bytes("Email Signature"))),
              "d008828e2b80ac9d2218ffee1d070c48b8e4c87bff32c9699d5b6896eee0edd164020e2be0560858d9c00c037e34a96937c561a74c412bb4c746469527281c8c");
    // no name and no customization: SHAKE itself (§3.3)
    EXPECT_EQ(hex(crypto::cshake128::of(view(four), 100)), hex(crypto::shake128::of(view(four), 100)));
    EXPECT_EQ(hex(crypto::cshake256::of(view(four), 100)), hex(crypto::shake256::of(view(four), 100)));
}

TEST(Crypto_Cshake, AgainstGo) {
    auto dir = sgcl_test::temp_root() / ("sgcl_cshake_go_" + std::to_string(getpid()));
    std::filesystem::create_directories(dir);
    std::filesystem::copy_file(source_root() / "tests/crypto/go_cshake/main.go", dir / "main.go", std::filesystem::copy_options::overwrite_existing);
    std::ofstream(dir / "go.mod") << "module cshakeoracle\n\ngo 1.24\n";
    const std::string tool = (dir / "go_cshake").string();
    if (std::system(("cd '" + dir.string() + "' && GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off go build -o '" + tool + "' . > build.log 2>&1").c_str()) != 0) {
        GTEST_SKIP() << "no Go toolchain with crypto/sha3's cSHAKE (Go 1.24 or later)";
    }
    {
        Oracle go({tool});
        random_source r(61);
        size_t cases = 0;
        for (int bits : {128, 256}) {
            for (size_t n : {size_t(0), size_t(1), size_t(135), size_t(136), size_t(137), size_t(167), size_t(168), size_t(169), size_t(500), size_t(1000)}) {
                for (int round = 0; round < 6; ++round) {
                    const bytes_t name = r.bytes(round == 0 ? 0 : r.below(round == 5 ? 400 : 30));
                    const bytes_t custom = r.bytes(round == 1 ? 0 : r.below(round == 4 ? 300 : 40));
                    const bytes_t data = r.bytes(n);
                    const size_t out = 1 + r.below(400);
                    const std::string want = go.ask(std::to_string(bits) + " " + hx(name) + " " + hx(custom) + " " + hx(data) + " " + std::to_string(out));
                    std::string got;
                    if (bits == 128) {
                        crypto::cshake128 x(view(custom), view(name));
                        feed(x, data, 1 + r.below(200));
                        got = read_hex(x, out);
                    } else {
                        crypto::cshake256 x(view(custom), view(name));
                        feed(x, data, 1 + r.below(200));
                        got = read_hex(x, out);
                    }
                    ASSERT_EQ(got, want) << bits << " " << n << " " << name.size() << " " << custom.size();
                    ++cases;
                }
            }
        }
        std::printf("[ go       ] cshake: %zu cases\n", cases);
    }
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

TEST(Crypto_Cshake, TheShape) {
    crypto::cshake128 x(text_bytes("domain"));
    x.update(text_bytes("abc"));
    crypto::cshake128 branch = x;   // a copy is a branch, as shake's
    const std::string first = read_hex(x, 40);
    EXPECT_EQ(read_hex(branch, 20) + read_hex(branch, 20), first);   // reads go on
    EXPECT_THROW(x.update(text_bytes("more")), std::invalid_argument);
    x.reset();   // the customization kept
    x.update(text_bytes("abc"));
    EXPECT_EQ(read_hex(x, 40), first);
    EXPECT_NE(hex(crypto::cshake128::of(text_bytes("abc"), 40, text_bytes("other"))), first);
    EXPECT_EQ(hex(crypto::cshake128::of(text_bytes("abc"), 0, text_bytes("domain"))), "");
    static_assert(std::is_nothrow_constructible_v<crypto::cshake256, sgcl::span<const sgcl::byte>> && !std::is_constructible_v<crypto::cshake256, const char (&)[4]>);
}

// --- KMAC ----------------------------------------------------------------------------------------

// SP 800-185's samples (KMAC_samples.pdf)
TEST(Crypto_Kmac, StandardsSamples) {
    bytes_t key(32);
    for (int i = 0; i < 32; ++i) {
        key[i] = (unsigned char)(0x40 + i);
    }
    const bytes_t four = unhex("00010203");
    bytes_t two_hundred(200);
    for (int i = 0; i < 200; ++i) {
        two_hundred[i] = (unsigned char)i;
    }
    EXPECT_EQ(hex(crypto::kmac128::of(view(four), view(key), 32)), "e5780b0d3ea6f7d3a429c5706aa43a00fadbd7d49628839e3187243f456ee14e");
    EXPECT_EQ(hex(crypto::kmac128::of(view(four), view(key), 32, text_bytes("My Tagged Application"))),
              "3b1fba963cd8b0b59e8c1a6d71888b7143651af8ba0a7070c0979e2811324aa5");
    EXPECT_EQ(hex(crypto::kmac128::of(view(two_hundred), view(key), 32, text_bytes("My Tagged Application"))),
              "1f5b4e6cca02209e0dcb5ca635b89a15e271ecc760071dfd805faa38f9729230");
    EXPECT_EQ(hex(crypto::kmac256::of(view(four), view(key), 64, text_bytes("My Tagged Application"))),
              "20c570c31346f703c9ac36c61c03cb64c3970d0cfc787e9b79599d273a68d2f7f69d4cc3de9d104a351689f27cf6f5951f0103f33f4f24871024d9c27773a8dd");
}

TEST(Crypto_Kmac, Wycheproof) {
    size_t total = 0;
    for (const char* file : {"kmac128_no_customization_test.json", "kmac256_no_customization_test.json"}) {
        const std::string text = wycheproof(file);
        if (text.empty()) {
            GTEST_SKIP() << "no " << file;
        }
        const bool k128 = std::string(file).starts_with("kmac128");
        auto doc = sgcl::encoding::json::parse(sgcl::string(text));
        ASSERT_TRUE(doc.has_value());
        const auto& groups = (*doc)["testGroups"];
        for (size_t g = 0; g < groups.size(); ++g) {
            const size_t tag_bytes = size_t(exact_int(groups[g]["tagSize"]).value_or(0) / 8);
            const auto& tests = groups[g]["tests"];
            for (size_t t = 0; t < tests.size(); ++t) {
                const auto& c = tests[t];
                const bytes_t key = unhex(field(c, "key")), msg = unhex(field(c, "msg")), tag = unhex(field(c, "tag"));
                const bool valid = field(c, "result") == "valid";
                bool ok;
                if (k128) {
                    crypto::kmac128 m(view(key), tag_bytes);
                    m.update(view(msg));
                    ok = m.verify(view(tag));
                } else {
                    crypto::kmac256 m(view(key), tag_bytes);
                    m.update(view(msg));
                    ok = m.verify(view(tag));
                }
                EXPECT_EQ(ok, valid) << file << " " << exact_int(c["tcId"]).value_or(-1);
                ++total;
            }
        }
    }
    std::printf("[ wycheproof ] kmac: %zu cases\n", total);
}

TEST(Crypto_Kmac, AgainstOpenSsl) {
    // OpenSSL takes keys of 4 bytes and more
    random_source r(62);
    for (size_t n : {size_t(0), size_t(1), size_t(135), size_t(136), size_t(137), size_t(167), size_t(168), size_t(169), size_t(1000), size_t(10000)}) {
        for (int round = 0; round < 5; ++round) {
            const bytes_t key = r.bytes(4 + r.below(round == 4 ? 300 : 70)), msg = r.bytes(n), custom = r.bytes(round == 0 ? 0 : r.below(200));
            const size_t out = 1 + r.below(round == 3 ? 300 : 64);
            crypto::kmac128 a(view(key), out, view(custom));
            feed(a, msg, 1 + r.below(100));
            ASSERT_EQ(hex(a.value()), hex(ossl_kmac<crypto::kmac128>("KMAC128", key, msg, out, custom))) << n;
            ASSERT_EQ(hex(crypto::kmac256::of(view(msg), view(key), out, view(custom))),
                      hex(ossl_kmac<crypto::kmac256>("KMAC256", key, msg, out, custom))) << n;
        }
    }
}

TEST(Crypto_Kmac, TheShape) {
    static_assert(!std::is_copy_constructible_v<crypto::kmac128>);
    // KMAC derives the hasher provider for its text forms and copy_from but
    // is no member of hash::family::hasher: its tag's length is chosen at
    // run time, so it has no digest_size (DESIGN 787)
    static_assert(std::derived_from<crypto::kmac256, sgcl::hash::mixin::hasher<crypto::kmac256>>);
    static_assert(!sgcl::req::declares<crypto::kmac256, sgcl::hash::family::hasher>);
    EXPECT_THROW((void)crypto::kmac128(view(bytes_t(16)), 0), std::invalid_argument);
    const bytes_t key = repeat(7, 32);
    crypto::kmac128 m(view(key), 16, text_bytes("app"));
    EXPECT_EQ(m.tag_size(), 16u);
    m.update("abc");
    crypto::kmac128 c = m.clone();
    m.update("def");
    EXPECT_EQ(hex(c.value()), hex(crypto::kmac128::of(text_bytes("abc"), view(key), 16, text_bytes("app"))));
    EXPECT_EQ(hex(m.value()), hex(crypto::kmac128::of(text_bytes("abcdef"), view(key), 16, text_bytes("app"))));
    EXPECT_EQ(hex(m.digest()), hex(m.value()));
    // the length is bound into the tag: 16 bytes are not the first half of 32
    EXPECT_NE(hex(crypto::kmac128::of(text_bytes("abcdef"), view(key), 32, text_bytes("app"))).substr(0, 32), hex(m.value()));
    auto tag = m.value();
    EXPECT_TRUE(m.verify(tag));
    EXPECT_FALSE(m.verify(sgcl::span<const byte>(tag.data(), 15)));
    tag[0] ^= byte(1);
    EXPECT_FALSE(m.verify(tag));
    m.reset();
    EXPECT_EQ(hex(m.value()), hex(crypto::kmac128::of(text_bytes(""), view(key), 16, text_bytes("app"))));
    // a tag longer than a block of output, verified in pieces
    crypto::kmac256 long_tag(view(key), 500);
    long_tag.update("x");
    EXPECT_TRUE(long_tag.verify(long_tag.value()));
    crypto::kmac128 moved = std::move(m);
    EXPECT_EQ(m.tag_size(), 0u);
    EXPECT_FALSE(m.verify(tag));
    EXPECT_EQ(moved.tag_size(), 16u);
}

// --- TurboSHAKE and KangarooTwelve ---------------------------------------------------------------

// RFC 9861 §5's vectors of the empty message and of ptn(17^i)
TEST(Crypto_Turboshake, RfcVectors) {
    EXPECT_EQ(hex(crypto::turboshake128::of(text_bytes(""), 32)), "1e415f1c5983aff2169217277d17bb538cd945a397ddec541f1ce41af2c1b74c");
    EXPECT_EQ(hex(crypto::kt128::of(text_bytes(""), 32)), "1ac2d450fc3b4205d19da7bfca1b37513c0803577ac7167f06fe2ce1f0ef39e5");
    EXPECT_EQ(hex(crypto::kt128::of(text_bytes(""), 64)),
              "1ac2d450fc3b4205d19da7bfca1b37513c0803577ac7167f06fe2ce1f0ef39e54269c056b8c82e48276038b6d292966cc07a3d4645272e31ff38508139eb0a71");
    EXPECT_EQ(hex(crypto::kt128::of(view(ptn(1)), 32)), "2bda92450e8b147f8a7cb629e784a058efca7cf7d8218e02d345dfaa65244a1f");
    EXPECT_EQ(hex(crypto::kt128::of(view(ptn(17)), 32)), "6bf75fa2239198db4772e36478f8e19b0f371205f6a9a93a273f51df37122888");
    // the last 32 of 10032 bytes of output
    auto long_out = crypto::kt128::of(text_bytes(""), 10032);
    EXPECT_EQ(hex(bytes_t(reinterpret_cast<const unsigned char*>(long_out.as_span().data()) + 10000,
                          reinterpret_cast<const unsigned char*>(long_out.as_span().data()) + 10032)),
              "e8dc563642f7228c84684c898405d3a834799158c079b12880277a1d28e2ff6d");
}

TEST(Crypto_Turboshake, AgainstTheOracle) {
    const std::string script = (source_root() / "tests/crypto/turboshake_oracle.py").string();
    Oracle py({"python3", script});
    random_source r(63);
    size_t cases = 0;
    // TurboSHAKE: domains, lengths about the rates, read in pieces
    for (int bits : {128, 256}) {
        for (size_t n : {size_t(0), size_t(1), size_t(135), size_t(136), size_t(137), size_t(167), size_t(168), size_t(169), size_t(336), size_t(1000)}) {
            for (unsigned domain : {0x01u, 0x06u, 0x0bu, 0x1fu, 0x7fu}) {
                const bytes_t data = r.bytes(n);
                const size_t out = 1 + r.below(500);
                const std::string want = py.ask("ts " + std::to_string(bits) + " " + std::to_string(domain) + " " + hx(data) + " " + std::to_string(out));
                ASSERT_FALSE(want.empty()) << "the oracle gave no answer";
                std::string got;
                if (bits == 128) {
                    crypto::turboshake128 x{uint8_t(domain)};
                    feed(x, data, 1 + r.below(200));
                    const size_t first = r.below(out + 1);
                    got = read_hex(x, first) + read_hex(x, out - first);
                } else {
                    crypto::turboshake256 x{uint8_t(domain)};
                    feed(x, data, 1 + r.below(200));
                    got = read_hex(x, out);
                }
                ASSERT_EQ(got, want) << bits << " " << n << " " << domain;
                ++cases;
            }
        }
    }
    // KT128, KT256: one chunk, its edge, two, three, five chunks; customizations
    // across the chunk's edge; pieces small, at the chunk's size, and of many chunks
    // (the two leaves at once)
    for (int bits : {128, 256}) {
        for (size_t n : {size_t(0), size_t(1), size_t(8190), size_t(8191), size_t(8192), size_t(8193), size_t(16383), size_t(16384), size_t(16385),
                         size_t(3 * 8192), size_t(3 * 8192 + 1), size_t(5 * 8192 + 77), size_t(9 * 8192)}) {
            for (size_t c : {size_t(0), size_t(1), size_t(41), size_t(9000)}) {
                const bytes_t m = ptn(n), custom = ptn(c);
                const size_t out = 1 + r.below(150);
                const std::string want = py.ask("ktp " + std::to_string(bits) + " " + std::to_string(n) + " " + std::to_string(c) + " " + std::to_string(out));
                for (size_t piece : {size_t(1) << 30, size_t(8192), size_t(1 + r.below(9000)), size_t(3 * 8192 + 5)}) {
                    if (piece == 1 && n > 20000) {
                        continue;
                    }
                    std::string got;
                    if (bits == 128) {
                        crypto::kt128 x(view(custom));
                        feed(x, m, piece);
                        got = read_hex(x, out);
                    } else {
                        crypto::kt256 x(view(custom));
                        feed(x, m, piece);
                        got = read_hex(x, out);
                    }
                    ASSERT_EQ(got, want) << bits << " " << n << " " << c << " " << piece;
                }
                ++cases;
            }
        }
    }
    std::printf("[ oracle   ] turboshake, kt: %zu cases\n", cases);
}

TEST(Crypto_Turboshake, TheShape) {
    EXPECT_THROW((void)crypto::turboshake128(0x00), std::invalid_argument);
    EXPECT_THROW((void)crypto::turboshake256(0x80), std::invalid_argument);
    EXPECT_THROW((void)crypto::turboshake128::of(text_bytes(""), 1, 0xff), std::invalid_argument);
    crypto::turboshake128 x(0x0b);
    x.update(text_bytes("abc"));
    const std::string a = read_hex(x, 32);
    EXPECT_THROW(x.update(text_bytes("d")), std::invalid_argument);
    x.reset();   // the domain kept
    x.update(text_bytes("abc"));
    EXPECT_EQ(read_hex(x, 32), a);
    EXPECT_NE(hex(crypto::turboshake128::of(text_bytes("abc"), 32)), a);   // another domain
    // KT: a copy is a branch, reset keeps the customization, update after read throws
    crypto::kt128 k(text_bytes("custom"));
    k.update(view(ptn(20000)));
    crypto::kt128 branch = k;
    const std::string first = read_hex(k, 32);
    EXPECT_EQ(read_hex(branch, 32), first);
    EXPECT_THROW(k.update(text_bytes("x")), std::invalid_argument);
    k.reset();
    k.update(view(ptn(20000)));
    EXPECT_EQ(read_hex(k, 32), first);
    EXPECT_EQ(hex(crypto::kt128::of(view(ptn(20000)), 32, text_bytes("custom"))), first);
    EXPECT_NE(hex(crypto::kt128::of(view(ptn(20000)), 32)), first);
}

// The 12 rounds and the two lanes against the portable code
TEST(Crypto_Turboshake, ThePathsAgree) {
    random_source r(64);
    for (size_t blocks : {size_t(1), size_t(2), size_t(48), size_t(49)}) {
        const bytes_t p = r.bytes(168 * blocks), q = r.bytes(168 * blocks);
        uint64_t a[25] = {}, b[25] = {}, c[25] = {}, d[25] = {};
        crypto::detail::keccak_absorb2<168, 12>(a, b, p.data(), q.data(), blocks);
        crypto::detail::keccak_absorb_portable<12>(c, p.data(), blocks, 168);
        crypto::detail::keccak_absorb_portable<12>(d, q.data(), blocks, 168);
        ASSERT_EQ(std::memcmp(a, c, sizeof a), 0);
        ASSERT_EQ(std::memcmp(b, d, sizeof b), 0);
        uint64_t e[25] = {};
        crypto::detail::keccak_absorb<136, 12>(e, p.data(), blocks * 168 / 136);
        uint64_t f[25] = {};
        crypto::detail::keccak_absorb_portable<12>(f, p.data(), blocks * 168 / 136, 136);
        ASSERT_EQ(std::memcmp(e, f, sizeof e), 0);
    }
}

// One to four states permuted side by side (keccak_permute_n: two a pass
// on arm64's SHA-3 instructions, four on AVX2) against the plain
// permutation of each, both round counts; sponges squeezed together
// (squeeze_n) against each squeezed alone, at lengths across block edges
TEST(Crypto_Keccak, StatesSideBySideAgreeWithOneAtATime) {
    random_source r(65);
    for (size_t count = 1; count <= 4; ++count) {
        for (int trial = 0; trial < 32; ++trial) {
            uint64_t a[4][25], c[4][25];
            for (size_t k = 0; k < count; ++k) {
                for (size_t i = 0; i < 25; ++i) {
                    a[k][i] = c[k][i] = r.g();
                }
            }
            uint64_t* s[4] = {a[0], a[1], a[2], a[3]};
            crypto::detail::keccak_permute_n(s, count);
            crypto::detail::keccak_permute_n<12>(s, count);
            for (size_t k = 0; k < count; ++k) {
                crypto::detail::keccak_permute_portable(c[k]);
                crypto::detail::keccak_permute_portable<12>(c[k]);
                ASSERT_EQ(std::memcmp(a[k], c[k], sizeof a[k]), 0) << count << " " << k;
            }
        }
    }
    uint64_t x[25], y[25], u[25], v[25];
    for (size_t i = 0; i < 25; ++i) {
        x[i] = u[i] = r.g();
        y[i] = v[i] = r.g();
    }
    crypto::detail::keccak_permute2(x, y);
    crypto::detail::keccak_permute_portable(u);
    crypto::detail::keccak_permute_portable(v);
    ASSERT_EQ(std::memcmp(x, u, sizeof x), 0);
    ASSERT_EQ(std::memcmp(y, v, sizeof y), 0);
    using Sponge = crypto::detail::KeccakSponge<168>;
    for (size_t count = 1; count <= 4; ++count) {
        for (size_t n : {size_t(0), size_t(1), size_t(167), size_t(168), size_t(169), size_t(840), size_t(1001)}) {
            Sponge many[4], one[4];
            Sponge* ps[4];
            bytes_t got[4], want[4];
            unsigned char* to[4];
            for (size_t k = 0; k < count; ++k) {
                const bytes_t m = r.bytes(34);
                many[k].init();
                many[k].absorb(m.data(), m.size());
                many[k].pad(0x1F);
                one[k] = many[k];
                ps[k] = &many[k];
                got[k].resize(n + 5);
                want[k].resize(n + 5);
                to[k] = got[k].data();
            }
            Sponge::squeeze_n(ps, to, count, 3);   // off a lane's edge first
            Sponge::squeeze_n(ps, to, count, n + 2);
            for (size_t k = 0; k < count; ++k) {
                one[k].squeeze(want[k].data(), n + 5);
                ASSERT_EQ(got[k], want[k]) << count << " " << n << " " << k;
            }
        }
    }
}

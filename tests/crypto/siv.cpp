//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::aes_siv (RFC 5297): RFC 5297 A.1 (the deterministic example; A.2
// has two components of associated data, which the public form does not
// take), Project Wycheproof's aes_siv_cmac_test.json (the deterministic
// form: one AD, no nonce) and aead_aes_siv_cmac_test.json (RFC 5116's AEAD:
// AD, nonce, plaintext; their ct and tag joined as SIV || C), OpenSSL's
// EVP AES-*-SIV as the differential oracle (each AD component one
// EVP_EncryptUpdate with no output, the nonce the second), and the
// contract of every public method at its boundaries. tests_crypto_portable
// runs the same over the bitsliced AES.
#include <tests/crypto/cipher_test.h>
#include <tests/encoding/document_values.h>

#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace cipher_test;

namespace {
    using sgcl::crypto::aes_siv;

    std::string read_wycheproof(const char* name) {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::ifstream in(std::string(home) + "/Programming/oracles/wycheproof/testvectors_v1/" + name, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    std::string field(const encoding::json& j, const char* name) {
        auto s = exact_string(j[string(name)]);
        return s ? std::string(s->data(), s->size()) : std::string();
    }

    sgcl::span<const std::byte> sl(const bytes& b) {
        return sgcl::span<const byte>(b.data(), b.size());
    }

#if SGCL_TEST_OPENSSL
    const EVP_CIPHER* siv_cipher(size_t key_size) {
        static EVP_CIPHER* c32 = EVP_CIPHER_fetch(nullptr, "AES-128-SIV", nullptr);
        static EVP_CIPHER* c48 = EVP_CIPHER_fetch(nullptr, "AES-192-SIV", nullptr);
        static EVP_CIPHER* c64 = EVP_CIPHER_fetch(nullptr, "AES-256-SIV", nullptr);
        return key_size == 32 ? c32 : key_size == 48 ? c48 : c64;
    }

    // OpenSSL's SIV: the AD components in order (the AD, then the nonce
    // when there is one), the tag asked after the final: SIV || C
    bytes ossl_siv_seal(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad) {
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, siv_cipher(key.size()), nullptr, u8(key), nullptr);
        int len = 0;
        EVP_EncryptUpdate(ctx, nullptr, &len, aad.empty() ? reinterpret_cast<const unsigned char*>("") : u8(aad), int(aad.size()));
        if (!nonce.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u8(nonce), int(nonce.size()));
        }
        bytes out(pt.size() + 16);
        int n = 0;
        EVP_EncryptUpdate(ctx, u8(out) + 16, &n, pt.empty() ? reinterpret_cast<const unsigned char*>("") : u8(pt), int(pt.size()));
        int m = 0;
        EVP_EncryptFinal_ex(ctx, u8(out) + 16 + n, &m);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, u8(out));
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }
#endif
}

TEST(Crypto_AesSiv, Rfc5297DeterministicExample) {
    // RFC 5297 Appendix A.1 (rfc5297.txt): the key, AD and plaintext, and the output V || C
    bytes key = hex("fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    bytes ad = hex("101112131415161718191a1b1c1d1e1f2021222324252627");
    bytes pt = hex("112233445566778899aabbccddee");
    aes_siv s(sl(key));
    auto out = s.seal({}, sl(pt), sl(ad));
    EXPECT_EQ(to_hex(out), "85632d07c6e8f37f950acd320a2ecc9340c02b9690c4dc04daef7f6afe5c");
    auto back = s.open({}, sgcl::span<const byte>(out.data(), out.size()), sl(ad));
    ASSERT_TRUE(back);
    EXPECT_EQ(to_hex(*back), to_hex(pt));
}

TEST(Crypto_AesSiv, WycheproofDeterministic) {
    std::string text = read_wycheproof("aes_siv_cmac_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no ~/Programming/oracles/wycheproof/testvectors_v1/aes_siv_cmac_test.json";
    }
    auto doc = encoding::json::parse(string(text));
    ASSERT_TRUE(doc);
    size_t valid = 0, invalid = 0;
    const auto& groups = (*doc)["testGroups"];
    for (size_t g = 0; g < groups.size(); ++g) {
        const auto& tests = groups[g]["tests"];
        for (size_t t = 0; t < tests.size(); ++t) {
            const auto& c = tests[t];
            const int64_t id = exact_int(c["tcId"]).value_or(-1);
            bytes key = hex(field(c, "key")), aad = hex(field(c, "aad")), msg = hex(field(c, "msg")), ct = hex(field(c, "ct"));
            const std::string result = field(c, "result");
            auto k = aes_siv::from_key(sl(key));
            if (!k) {
                EXPECT_NE(result, "valid") << "tcId " << id;
                ++invalid;
                continue;
            }
            auto opened = k->open({}, sl(ct), sl(aad));
            if (result == "valid") {
                ++valid;
                EXPECT_EQ(to_hex(k->seal({}, sl(msg), sl(aad))), to_hex(ct)) << "tcId " << id;
                ASSERT_TRUE(opened) << "tcId " << id;
                EXPECT_EQ(to_hex(*opened), to_hex(msg)) << "tcId " << id;
            } else if (result == "invalid") {
                ++invalid;
                EXPECT_FALSE(opened) << "tcId " << id;
            }
        }
    }
    EXPECT_EQ(valid + invalid, 442u);   // numberOfTests of the file
}

TEST(Crypto_AesSiv, WycheproofAead) {
    std::string text = read_wycheproof("aead_aes_siv_cmac_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no ~/Programming/oracles/wycheproof/testvectors_v1/aead_aes_siv_cmac_test.json";
    }
    auto doc = encoding::json::parse(string(text));
    ASSERT_TRUE(doc);
    size_t valid = 0, invalid = 0;
    const auto& groups = (*doc)["testGroups"];
    for (size_t g = 0; g < groups.size(); ++g) {
        const auto& tests = groups[g]["tests"];
        for (size_t t = 0; t < tests.size(); ++t) {
            const auto& c = tests[t];
            const int64_t id = exact_int(c["tcId"]).value_or(-1);
            bytes key = hex(field(c, "key")), iv = hex(field(c, "iv")), aad = hex(field(c, "aad")), msg = hex(field(c, "msg"));
            bytes sealed = concat(hex(field(c, "tag")), hex(field(c, "ct")));
            const std::string result = field(c, "result");
            auto k = aes_siv::from_key(sl(key));
            if (!k) {
                EXPECT_NE(result, "valid") << "tcId " << id;
                ++invalid;
                continue;
            }
            auto opened = k->open(sl(iv), sl(sealed), sl(aad));
            if (result == "valid") {
                ++valid;
                EXPECT_EQ(to_hex(k->seal(sl(iv), sl(msg), sl(aad))), to_hex(sealed)) << "tcId " << id;
                ASSERT_TRUE(opened) << "tcId " << id;
                EXPECT_EQ(to_hex(*opened), to_hex(msg)) << "tcId " << id;
            } else if (result == "invalid") {
                ++invalid;
                EXPECT_FALSE(opened) << "tcId " << id;
            }
        }
    }
    EXPECT_EQ(valid + invalid, 900u);
}

#if SGCL_TEST_OPENSSL
TEST(Crypto_AesSiv, AgainstOpenSsl) {
    std::mt19937_64 rng(5297);
    for (size_t key_size : {size_t(32), size_t(48), size_t(64)}) {
        for (size_t n : lengths(rng, 40)) {
            bytes key = random_bytes(rng, key_size);
            bytes nonce = random_bytes(rng, rng() % 3 == 0 ? 0 : 16);
            bytes aad = random_bytes(rng, rng() % 40);
            bytes pt = random_bytes(rng, n);
            aes_siv s(sl(key));
            auto mine = s.seal(sl(nonce), sl(pt), sl(aad));
            ASSERT_EQ(to_hex(mine), to_hex(ossl_siv_seal(key, nonce, pt, aad))) << key_size << " " << n;
            auto back = s.open(sl(nonce), sgcl::span<const byte>(mine.data(), mine.size()), sl(aad));
            ASSERT_TRUE(back);
            ASSERT_EQ(to_hex(*back), to_hex(pt));
        }
    }
}
#endif

TEST(Crypto_AesSiv, ConstructionAndMoves) {
    for (size_t n : {size_t(0), size_t(16), size_t(31), size_t(33), size_t(47), size_t(65)}) {
        bytes key(n, std::byte(1));
        EXPECT_THROW(aes_siv(sl(key)), std::invalid_argument) << n;
        auto k = aes_siv::from_key(sl(key));
        ASSERT_FALSE(k);
        EXPECT_EQ(k.error().code(), sgcl::crypto::errc::invalid_key);
    }
    bytes key(64, std::byte(7));
    aes_siv a(sl(key));
    EXPECT_EQ(a.key_size(), 64u);
    bytes pt = text("deterministic");
    auto sealed = a.seal({}, sl(pt));
    aes_siv b = a.clone();
    EXPECT_EQ(to_hex(b.seal({}, sl(pt))), to_hex(sealed));
    aes_siv c(std::move(a));
    EXPECT_EQ(a.key_size(), 0u);
    EXPECT_THROW((void)a.seal({}, sl(pt)), std::logic_error);
    EXPECT_THROW((void)a.open({}, sl(pt)), std::logic_error);
    EXPECT_THROW((void)a.clone(), std::logic_error);
    bytes out(64);
    EXPECT_THROW((void)a.seal_to(sgcl::span<byte>(out.data(), out.size()), {}, sl(pt)), std::logic_error);
    EXPECT_THROW((void)a.open_to(sgcl::span<byte>(out.data(), out.size()), {}, sl(pt)), std::logic_error);
    EXPECT_EQ(to_hex(c.seal({}, sl(pt))), to_hex(sealed));
    a = std::move(c);   // assignment into the moved-from one
    EXPECT_EQ(a.key_size(), 64u);
    EXPECT_EQ(c.key_size(), 0u);
    EXPECT_EQ(to_hex(a.seal({}, sl(pt))), to_hex(sealed));
    a = std::move(a);   // self-move keeps the key
    EXPECT_EQ(a.key_size(), 64u);
}

TEST(Crypto_AesSiv, Boundaries) {
    bytes key = hex("fffefdfcfbfaf9f8f7f6f5f4f3f2f1f0f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff");
    aes_siv s(sl(key));
    // empty plaintext, nonce, AD: the SIV alone, and it opens to nothing
    auto e = s.seal({}, {});
    ASSERT_EQ(e.size(), 16u);
    auto eo = s.open({}, sgcl::span<const byte>(e.data(), e.size()));
    ASSERT_TRUE(eo);
    EXPECT_TRUE(eo->empty());
    // the nonce is a component of S2V: another nonce, another output; an empty one is the deterministic form
    bytes pt = text("0123456789abcdef0123");
    bytes n1 = text("nonce one"), n2 = text("nonce two");
    auto a = s.seal(sl(n1), sl(pt));
    auto b = s.seal(sl(n2), sl(pt));
    EXPECT_NE(to_hex(a), to_hex(b));
    EXPECT_FALSE(s.open(sl(n2), sgcl::span<const byte>(a.data(), a.size())));
    EXPECT_FALSE(s.open({}, sgcl::span<const byte>(a.data(), a.size())));
    // fewer than 16 bytes: never opens
    for (size_t n = 0; n < 16; ++n) {
        bytes shortie(n, std::byte(0));
        auto r = s.open({}, sl(shortie));
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), sgcl::crypto::errc::authentication);
        bytes out(16);
        EXPECT_FALSE(s.open_to(sgcl::span<byte>(out.data(), out.size()), {}, sl(shortie)));
    }
    // a bit flipped anywhere (SIV, ciphertext, AD) fails, and open_to zeroes what it wrote
    bytes aad = text("header");
    auto sealed = s.seal(sl(n1), sl(pt), sl(aad));
    for (size_t i = 0; i < sealed.size(); ++i) {
        bytes bad(sealed.begin(), sealed.end());
        bad[i] ^= std::byte(1);
        bytes out(pt.size(), std::byte(0xAA));
        auto r = s.open_to(sgcl::span<byte>(out.data(), out.size()), sl(n1), sl(bad), sl(aad));
        ASSERT_FALSE(r) << i;
        EXPECT_TRUE(all_zero(out.data(), out.size())) << i;
    }
    bytes aad2 = text("headeR");
    EXPECT_FALSE(s.open(sl(n1), sgcl::span<const byte>(sealed.data(), sealed.size()), sl(aad2)));
    // seal_to / open_to: room, exact overlap (in place) and partial overlap
    bytes small(pt.size() + 15);
    EXPECT_THROW((void)s.seal_to(sgcl::span<byte>(small.data(), small.size()), sl(n1), sl(pt)), std::length_error);
    bytes tiny(pt.size() - 1);
    EXPECT_THROW((void)s.open_to(sgcl::span<byte>(tiny.data(), tiny.size()), sl(n1), sgcl::span<const byte>(sealed.data(), sealed.size()), sl(aad)), std::length_error);
    bytes buf(pt.size() + 32);
    std::memcpy(buf.data() + 8, pt.data(), pt.size());
    EXPECT_THROW((void)s.seal_to(sgcl::span<byte>(buf.data(), pt.size() + 16), sl(n1), sgcl::span<const byte>(buf.data() + 8, pt.size())), std::invalid_argument);
    // in place: the plaintext at the buffer's start becomes SIV || C
    bytes place(pt.size() + 16);
    std::memcpy(place.data(), pt.data(), pt.size());
    size_t w = s.seal_to(sgcl::span<byte>(place.data(), place.size()), sl(n1), sgcl::span<const byte>(place.data(), pt.size()), sl(aad));
    EXPECT_EQ(w, pt.size() + 16);
    EXPECT_EQ(to_hex(place), to_hex(sealed));
    auto r = s.open_to(sgcl::span<byte>(place.data(), place.size()), sl(n1), sgcl::span<const byte>(place.data(), place.size()), sl(aad));
    ASSERT_TRUE(r);
    EXPECT_EQ(*r, pt.size());
    EXPECT_EQ(to_hex(place.data(), pt.size()), to_hex(pt));
    // the output over the AD or the nonce is refused
    bytes joined = concat(aad, bytes(pt.size() + 16));
    EXPECT_THROW((void)s.seal_to(sgcl::span<byte>(joined.data(), joined.size()), sl(n1), sl(pt), sgcl::span<const byte>(joined.data(), aad.size())), std::invalid_argument);
}

TEST(Crypto_AesSiv, InPlaceAcrossSizes) {
    std::mt19937_64 rng(77);
    bytes key = random_bytes(rng, 48);
    aes_siv s(sl(key));
    for (size_t n : {size_t(1), size_t(15), size_t(16), size_t(17), size_t(127), size_t(128), size_t(129), size_t(1000), size_t(65536 + 3)}) {
        bytes pt = random_bytes(rng, n);
        bytes nonce = random_bytes(rng, 16);
        auto expect = s.seal(sl(nonce), sl(pt));
        bytes place(n + 16);
        std::memcpy(place.data(), pt.data(), n);
        s.seal_to(sgcl::span<byte>(place.data(), place.size()), sl(nonce), sgcl::span<const byte>(place.data(), n));
        ASSERT_EQ(to_hex(place), to_hex(expect)) << n;
        auto r = s.open_to(sgcl::span<byte>(place.data(), place.size()), sl(nonce), sgcl::span<const byte>(place.data(), place.size()));
        ASSERT_TRUE(r) << n;
        ASSERT_EQ(to_hex(place.data(), n), to_hex(pt)) << n;
    }
}

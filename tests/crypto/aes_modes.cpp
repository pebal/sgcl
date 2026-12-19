//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-CMAC, AES-CCM, AES-GCM-SIV and AES-XTS: the examples of RFC 4493 and
// SP 800-38B, RFC 3610 and SP 800-38C, RFC 8452 (POLYVAL's of Appendix A),
// Project Wycheproof's files (aes_cmac, aes_ccm, aes_gcm_siv, aes_xts, from
// ~/Programming/oracles/wycheproof/testvectors_v1, skipped when missing),
// OpenSSL 3 on random data (where the build has it) of every length about the block groups (EVP_MAC
// CMAC fed in pieces, EVP_aes_*_ccm with every nonce and tag size,
// AES-*-GCM-SIV, EVP_aes_*_xts), the contracts at their edges, and the
// processor's path against the portable one block by block. The file runs
// on both paths: tests_crypto_portable, built with SGCL_CRYPTO_PORTABLE.
#include <tests/common/text_bytes.h>
#include <tests/crypto/cipher_test.h>
#include <tests/encoding/document_values.h>

#include <sgcl/crypto/detail/aes_modes.h>
#include <src/crypto/detail/polyval.h>

#include <cstdlib>
#include <fstream>
#include <random>
#include <sstream>

using namespace sgcl;
using namespace cipher_test;
namespace d = crypto::detail;

namespace {
    sgcl::span<const std::byte> view(const bytes& v) {
        return sgcl::span<const byte>(v.data(), v.size());
    }

    sgcl::span<std::byte> out_view(bytes& v) {
        return sgcl::span<byte>(v.data(), v.size());
    }

    std::string read_vectors(const char* name) {
        const char* home = std::getenv("HOME");
        if (!home) {
            return {};
        }
        std::ifstream in(std::string(home) + "/Programming/oracles/wycheproof/testvectors_v1/" + name, std::ios::binary);
        if (!in) {
            return {};
        }
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    std::string field(const encoding::json& j, const char* name) {
        auto s = exact_string(j[string(name)]);
        return s ? std::string(s->data(), s->size()) : std::string();
    }

    struct Case {
        int64_t id;
        int64_t tag_bits;
        bytes key, iv, aad, msg, ct, tag;
        std::string result;
    };

    std::vector<Case> load(const std::string& text) {
        std::vector<Case> cases;
        auto doc = encoding::json::parse(string(text));
        if (!doc) {
            ADD_FAILURE() << "not JSON";
            return cases;
        }
        const auto& groups = (*doc)["testGroups"];
        for (size_t g = 0; g < groups.size(); ++g) {
            const auto& group = groups[g];
            const auto& tests = group["tests"];
            for (size_t t = 0; t < tests.size(); ++t) {
                const auto& c = tests[t];
                cases.push_back({exact_int(c["tcId"]).value_or(-1), exact_int(group["tagSize"]).value_or(0), hex(field(c, "key")), hex(field(c, "iv")),
                                 hex(field(c, "aad")), hex(field(c, "msg")), hex(field(c, "ct")), hex(field(c, "tag")), field(c, "result")});
            }
        }
        return cases;
    }

#if SGCL_TEST_OPENSSL
    // --- OpenSSL ------------------------------------------------------------

    bytes ossl_cmac(const bytes& key, const bytes& msg) {
        EVP_MAC* mac = EVP_MAC_fetch(nullptr, "CMAC", nullptr);
        EVP_MAC_CTX* ctx = EVP_MAC_CTX_new(mac);
        const char* cipher = key.size() == 16 ? "AES-128-CBC" : key.size() == 24 ? "AES-192-CBC" : "AES-256-CBC";
        OSSL_PARAM params[] = {OSSL_PARAM_construct_utf8_string(OSSL_MAC_PARAM_CIPHER, const_cast<char*>(cipher), 0), OSSL_PARAM_construct_end()};
        EVP_MAC_init(ctx, u8(key), key.size(), params);
        EVP_MAC_update(ctx, u8(msg), msg.size());
        bytes out(16);
        size_t n = 0;
        EVP_MAC_final(ctx, u8(out), &n, 16);
        EVP_MAC_CTX_free(ctx);
        EVP_MAC_free(mac);
        return out;
    }

    const EVP_CIPHER* ccm_cipher(size_t key_size) {
        return key_size == 16 ? EVP_aes_128_ccm() : key_size == 24 ? EVP_aes_192_ccm() : EVP_aes_256_ccm();
    }

    bytes ossl_ccm_seal(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad, size_t tag) {
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, ccm_cipher(key.size()), nullptr, nullptr, nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, int(nonce.size()), nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), nullptr);
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, u8(key), u8(nonce));
        int len = 0;
        EVP_EncryptUpdate(ctx, nullptr, &len, nullptr, int(pt.size()));
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u8(aad), int(aad.size()));
        }
        bytes out(pt.size() + tag);
        unsigned char none = 0;
        EVP_EncryptUpdate(ctx, pt.empty() ? &none : u8(out), &len, pt.empty() ? &none : u8(pt), int(pt.size()));
        EVP_EncryptFinal_ex(ctx, u8(out) + pt.size(), &len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, int(tag), u8(out) + pt.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    // AES-*-GCM-SIV of OpenSSL 3.2 and later; nullptr where it has none
    EVP_CIPHER* gcm_siv_cipher(size_t key_size) {
        static EVP_CIPHER* c128 = EVP_CIPHER_fetch(nullptr, "AES-128-GCM-SIV", nullptr);
        static EVP_CIPHER* c256 = EVP_CIPHER_fetch(nullptr, "AES-256-GCM-SIV", nullptr);
        return key_size == 16 ? c128 : c256;
    }

    bytes ossl_gcm_siv_seal(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad) {
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, gcm_siv_cipher(key.size()), nullptr, u8(key), u8(nonce));
        int len = 0;
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u8(aad), int(aad.size()));
        }
        bytes out(pt.size() + 16);
        unsigned char none = 0;
        EVP_EncryptUpdate(ctx, pt.empty() ? &none : u8(out), &len, pt.empty() ? &none : u8(pt), int(pt.size()));
        EVP_EncryptFinal_ex(ctx, &none, &len);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, 16, u8(out) + pt.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    bytes ossl_xts(const bytes& key, const bytes& tweak, const bytes& in, bool encrypt) {
        const EVP_CIPHER* c = key.size() == 32 ? EVP_aes_128_xts() : EVP_aes_256_xts();
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_CipherInit_ex(ctx, c, nullptr, u8(key), u8(tweak), encrypt ? 1 : 0);
        bytes out(in.size());
        int len = 0;
        EVP_CipherUpdate(ctx, u8(out), &len, u8(in), int(in.size()));
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

#endif

    std::vector<size_t> sizes() {
        std::vector<size_t> n;
        for (size_t i = 0; i <= 160; ++i) {
            n.push_back(i);
        }
        for (size_t i : {size_t(255), size_t(256), size_t(257), size_t(1023), size_t(1024), size_t(1029), size_t(4096), size_t(65536 + 7)}) {
            n.push_back(i);
        }
        return n;
    }
}

// --- CMAC ----------------------------------------------------------------------------------------

// RFC 4493 §4 (AES-128) and SP 800-38B's examples D.2, D.3 (AES-192, AES-256)
TEST(Crypto_AesCmac, StandardsExamples) {
    const bytes m = hex("6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e5130c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710");
    struct Example {
        const char* key;
        const char* tags[4];   // of 0, 16, 40 and 64 bytes
    };
    const Example examples[] = {
        {"2b7e151628aed2a6abf7158809cf4f3c",
         {"bb1d6929e95937287fa37d129b756746", "070a16b46b4d4144f79bdd9dd04a287c", "dfa66747de9ae63030ca32611497c827", "51f0bebf7e3b9d92fc49741779363cfe"}},
        {"8e73b0f7da0e6452c810f32b809079e562f8ead2522c6b7b",
         {"d17ddf46adaacde531cac483de7a9367", "9e99a7bf31e710900662f65e617c5184", "8a1de5be2eb31aad089a82e6ee908b0e", "a1d5df0eed790f794d77589659f39a11"}},
        {"603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4",
         {"028962f61b7bf89efc6b551f4667d983", "28a7023f452e8f82bd4bf28d8c37c35c", "aaf3d8f1de5640c232f5b169b9c911e6", "e1992190549f6ed5696a2c056c315410"}},
    };
    const size_t lengths[4] = {0, 16, 40, 64};
    for (const Example& e : examples) {
        const bytes key = hex(e.key);
        for (int i = 0; i < 4; ++i) {
            const bytes msg(m.begin(), m.begin() + lengths[i]);
            EXPECT_EQ(to_hex(crypto::aes_cmac::of(view(msg), view(key))), e.tags[i]) << e.key << " " << lengths[i];
            crypto::aes_cmac mac(view(key));
            for (std::byte b : msg) {
                mac.update(sgcl::span<const byte>(&b, 1));
            }
            EXPECT_EQ(to_hex(mac.value()), e.tags[i]);
            EXPECT_TRUE(mac.verify(view(hex(e.tags[i]))));
        }
    }
}

TEST(Crypto_AesCmac, Wycheproof) {
    const std::string text = read_vectors("aes_cmac_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no aes_cmac_test.json";
    }
    size_t valid = 0, invalid = 0;
    for (const Case& c : load(text)) {
        SCOPED_TRACE(c.id);
        auto mac = crypto::aes_cmac::from_key(view(c.key));
        if (!mac) {
            EXPECT_NE(c.result, "valid");
            EXPECT_EQ(mac.error().code(), crypto::errc::invalid_key);
            ++invalid;
            continue;
        }
        mac->update(view(c.msg));
        const bool ok = mac->verify(view(c.tag));
        EXPECT_EQ(ok, c.result == "valid");
        ++(ok ? valid : invalid);
    }
    std::printf("[ wycheproof ] aes_cmac: %zu valid, %zu invalid\n", valid, invalid);
}

// Random keys and messages of every length to 160 and beyond, fed at once
// and in random pieces, against EVP_MAC CMAC
#if SGCL_TEST_OPENSSL
TEST(Crypto_AesCmac, AgainstOpenSsl) {
    std::mt19937_64 rng(41);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        for (size_t n : sizes()) {
            const bytes msg = random_bytes(rng, n);
            const std::string want = to_hex(ossl_cmac(key, msg));
            ASSERT_EQ(to_hex(crypto::aes_cmac::of(view(msg), view(key))), want) << n;
            crypto::aes_cmac mac(view(key));
            size_t at = 0;
            while (at < n) {
                const size_t take = std::min(n - at, size_t(rng() % 40));
                mac.update(sgcl::span<const byte>(msg.data() + at, take));
                at += take;
            }
            ASSERT_EQ(to_hex(mac.value()), want) << n;
        }
    }
}
#endif

TEST(Crypto_AesCmac, TheShape) {
    static_assert(sgcl::req::declares<crypto::aes_cmac, sgcl::hash::family::hasher>);
    static_assert(!std::is_copy_constructible_v<crypto::aes_cmac>);
    static_assert(!crypto::detail::crypto_digest<crypto::aes_cmac>);
    const bytes key = hex("2b7e151628aed2a6abf7158809cf4f3c");
    EXPECT_THROW((void)crypto::aes_cmac(view(bytes(15))), std::invalid_argument);
    EXPECT_EQ(crypto::aes_cmac::from_key(view(bytes(17))).error().code(), crypto::errc::invalid_key);
    crypto::aes_cmac mac(view(key));
    mac.update("abc");
    crypto::aes_cmac branch = mac.clone();   // a copy is asked for by name
    mac.update("def");
    EXPECT_EQ(to_hex(branch.value()), to_hex(crypto::aes_cmac::of(text_bytes("abc"), view(key))));
    EXPECT_EQ(to_hex(mac.value()), to_hex(crypto::aes_cmac::of(text_bytes("abcdef"), view(key))));
    EXPECT_EQ(to_hex(mac.digest()), to_hex(mac.value()));
    // value() goes on; reset() starts again
    mac.update("g");
    EXPECT_EQ(to_hex(mac.value()), to_hex(crypto::aes_cmac::of(text_bytes("abcdefg"), view(key))));
    mac.reset();
    EXPECT_EQ(to_hex(mac.value()), "bb1d6929e95937287fa37d129b756746");
    // verify: the whole tag only, in constant time
    auto tag = mac.value();
    EXPECT_TRUE(mac.verify(tag));
    EXPECT_FALSE(mac.verify(sgcl::span<const byte>(tag.data(), 15)));
    EXPECT_FALSE(mac.verify(sgcl::slice<const std::byte>()));
    tag[3] ^= std::byte(1);
    EXPECT_FALSE(mac.verify(tag));
    // moved from: no key
    crypto::aes_cmac moved = std::move(mac);
    EXPECT_EQ(mac.key_size(), 0u);
    EXPECT_EQ(moved.key_size(), 16u);
    EXPECT_THROW((void)mac.clone(), std::logic_error);
    EXPECT_EQ(to_hex(moved.value()), "bb1d6929e95937287fa37d129b756746");
}

// A MAC moved from verifies nothing: its zeroed key schedule gives a tag
// anyone computes from the message alone (value() on the object moved from
// is that tag), and verify() took it before the fix (audit crypto-sym 3)
TEST(Crypto_AesCmac, VerifyAfterAMoveIsFalse) {
    const bytes key = hex("2b7e151628aed2a6abf7158809cf4f3c");
    crypto::aes_cmac mac(view(key));
    mac.update("a message");
    crypto::aes_cmac taken = std::move(mac);
    mac.update("a forged message");
    const auto public_tag = mac.value();   // no key in it
    EXPECT_FALSE(mac.verify(public_tag));
    EXPECT_FALSE(mac.verify(taken.value()));
    EXPECT_FALSE(mac.verify(sgcl::slice<const std::byte>()));
    // assigned again, it verifies as before
    mac = crypto::aes_cmac(view(key));
    mac.update("a forged message");
    EXPECT_TRUE(mac.verify(mac.value()));
    EXPECT_FALSE(mac.verify(public_tag));
    taken.update("x");
    EXPECT_TRUE(taken.verify(taken.value()));
}

// --- CCM -----------------------------------------------------------------------------------------

// RFC 3610 §8 packet vector 1 and SP 800-38C's examples C.1 to C.3
TEST(Crypto_AesCcm, StandardsExamples) {
    struct Example {
        const char *key, *nonce, *aad, *pt, *sealed;
        size_t tag;
    };
    const Example examples[] = {
        {"c0c1c2c3c4c5c6c7c8c9cacbcccdcecf", "00000003020100a0a1a2a3a4a5", "0001020304050607",
         "08090a0b0c0d0e0f101112131415161718191a1b1c1d1e", "588c979a61c663d2f066d0c2c0f989806d5f6b61dac38417e8d12cfdf926e0", 8},
        {"404142434445464748494a4b4c4d4e4f", "10111213141516", "0001020304050607", "20212223", "7162015b4dac255d", 4},
        {"404142434445464748494a4b4c4d4e4f", "1011121314151617", "000102030405060708090a0b0c0d0e0f",
         "202122232425262728292a2b2c2d2e2f", "d2a1f0e051ea5f62081a7792073d593d1fc64fbfaccd", 6},
        {"404142434445464748494a4b4c4d4e4f", "101112131415161718191a1b", "000102030405060708090a0b0c0d0e0f10111213",
         "202122232425262728292a2b2c2d2e2f3031323334353637", "e3b201a9f5b71a7a9b1ceaeccd97e70b6176aad9a4428aa5484392fbc1b09951", 8},
    };
    for (const Example& e : examples) {
        crypto::aes_ccm ccm(view(hex(e.key)), e.tag);
        const bytes nonce = hex(e.nonce), aad = hex(e.aad), pt = hex(e.pt);
        auto sealed = ccm.seal(view(nonce), view(pt), view(aad));
        EXPECT_EQ(to_hex(sealed), e.sealed);
        auto opened = ccm.open(view(nonce), view(hex(e.sealed)), view(aad));
        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(to_hex(*opened), e.pt);
    }
}

TEST(Crypto_AesCcm, Wycheproof) {
    const std::string text = read_vectors("aes_ccm_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no aes_ccm_test.json";
    }
    size_t valid = 0, invalid = 0, refused = 0;
    for (const Case& c : load(text)) {
        SCOPED_TRACE(c.id);
        const size_t tag = size_t(c.tag_bits / 8);
        if (c.tag_bits % 8 != 0 || tag < 4 || tag > 16 || tag % 2 != 0 || c.iv.size() < 7 || c.iv.size() > 13) {
            // a size the contract refuses: only an invalid case has one
            EXPECT_NE(c.result, "valid");
            ++refused;
            continue;
        }
        crypto::aes_ccm ccm(view(c.key), tag);
        const bytes sealed = concat(c.ct, c.tag);
        auto opened = ccm.open(view(c.iv), view(sealed), view(c.aad));
        if (c.result == "valid") {
            ASSERT_TRUE(opened.has_value());
            EXPECT_EQ(to_hex(*opened), to_hex(c.msg));
            EXPECT_EQ(to_hex(ccm.seal(view(c.iv), view(c.msg), view(c.aad))), to_hex(sealed));
            ++valid;
        } else {
            EXPECT_FALSE(opened.has_value());
            ++invalid;
        }
    }
    std::printf("[ wycheproof ] aes_ccm: %zu valid, %zu invalid, %zu refused by the contract\n", valid, invalid, refused);
}

// Every nonce and tag size, random texts of every length about the groups
// of eight blocks and AAD across the length encodings, against OpenSSL
#if SGCL_TEST_OPENSSL
TEST(Crypto_AesCcm, AgainstOpenSsl) {
    std::mt19937_64 rng(42);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        for (size_t tag : {size_t(4), size_t(8), size_t(10), size_t(16)}) {
            crypto::aes_ccm ccm(view(key), tag);
            for (size_t nonce_size = 7; nonce_size <= 13; ++nonce_size) {
                for (size_t n : {size_t(0), size_t(1), size_t(15), size_t(16), size_t(17), size_t(127), size_t(128), size_t(129), size_t(300), size_t(4099)}) {
                    const bytes nonce = random_bytes(rng, nonce_size), pt = random_bytes(rng, n), aad = random_bytes(rng, rng() % 40);
                    const bytes want = ossl_ccm_seal(key, nonce, pt, aad, tag);
                    ASSERT_EQ(to_hex(ccm.seal(view(nonce), view(pt), view(aad))), to_hex(want)) << key_size << " " << tag << " " << nonce_size << " " << n;
                    auto back = ccm.open(view(nonce), view(want), view(aad));
                    ASSERT_TRUE(back.has_value());
                    ASSERT_EQ(to_hex(*back), to_hex(pt));
                }
            }
        }
    }
    // the AAD's length in two bytes, in six (from 0xff00), and every length about a block
    const bytes key = random_bytes(rng, 16);
    crypto::aes_ccm ccm(view(key), 16);
    for (size_t a : {size_t(1), size_t(13), size_t(14), size_t(15), size_t(30), size_t(0xfeff), size_t(0xff00), size_t(0x10003)}) {
        const bytes nonce = random_bytes(rng, 12), pt = random_bytes(rng, 33), aad = random_bytes(rng, a);
        ASSERT_EQ(to_hex(ccm.seal(view(nonce), view(pt), view(aad))), to_hex(ossl_ccm_seal(key, nonce, pt, aad, 16))) << a;
    }
}
#endif

TEST(Crypto_AesCcm, TheContract) {
    std::mt19937_64 rng(43);
    const bytes key = random_bytes(rng, 16);
    for (size_t t : {size_t(0), size_t(2), size_t(3), size_t(5), size_t(17), size_t(18)}) {
        EXPECT_THROW((void)crypto::aes_ccm(view(key), t), std::invalid_argument) << t;
    }
    EXPECT_THROW((void)crypto::aes_ccm(view(bytes(20))), std::invalid_argument);
    EXPECT_EQ(crypto::aes_ccm::from_key(view(bytes(20))).error().code(), crypto::errc::invalid_key);
    crypto::aes_ccm ccm(view(key), 8);
    EXPECT_EQ(ccm.tag_size(), 8u);
    EXPECT_EQ(ccm.key_size(), 16u);
    // nonces of 7 to 13 bytes and no other
    for (size_t n : {size_t(0), size_t(6), size_t(14), size_t(16)}) {
        EXPECT_THROW((void)ccm.seal(view(bytes(n)), view(bytes(3))), std::invalid_argument) << n;
        EXPECT_THROW((void)ccm.open(view(bytes(n)), view(bytes(11))), std::invalid_argument) << n;
    }
    // the length field's room: 13 bytes of nonce leave two bytes, 65535
    static_assert(crypto::aes_ccm::max_plaintext_size(13) == 65535);
    static_assert(crypto::aes_ccm::max_plaintext_size(7) == ~uint64_t(0));
    const bytes nonce13 = random_bytes(rng, 13);
    EXPECT_NO_THROW((void)ccm.seal(view(nonce13), view(bytes(65535))));
    EXPECT_THROW((void)ccm.seal(view(nonce13), view(bytes(65536))), std::length_error);
    bytes big(65536 + 8);
    EXPECT_EQ(ccm.open(view(nonce13), view(big)).error().code(), crypto::errc::authentication);
    // shorter than the tag, a damaged tag, a damaged text, other AAD: authentication, out zeroed
    const bytes nonce = random_bytes(rng, 12), pt = random_bytes(rng, 100), aad = random_bytes(rng, 9);
    auto sealed = ccm.seal(view(nonce), view(pt), view(aad));
    ASSERT_EQ(sealed.size(), 108u);
    EXPECT_FALSE(ccm.open(view(nonce), view(bytes(7))).has_value());
    for (size_t at : {size_t(0), size_t(50), size_t(99), size_t(100), size_t(107)}) {
        auto damaged = sealed;
        damaged[at] ^= std::byte(0x40);
        bytes out(100, std::byte(0xee));
        auto r = ccm.open_to(out_view(out), view(nonce), sgcl::span<const byte>(damaged.data(), damaged.size()), view(aad));
        ASSERT_FALSE(r.has_value()) << at;
        EXPECT_EQ(r.error().code(), crypto::errc::authentication);
        EXPECT_TRUE(all_zero(out.data(), out.size())) << at;
    }
    EXPECT_FALSE(ccm.open(view(nonce), sealed).has_value());   // no AAD
    // in place both ways
    bytes buf = concat(pt, bytes(8));
    EXPECT_EQ(ccm.seal_to(out_view(buf), view(nonce), sgcl::span<const byte>(buf.data(), 100), view(aad)), 108u);
    EXPECT_EQ(to_hex(buf), to_hex(sealed));
    auto n = ccm.open_to(out_view(buf), view(nonce), view(buf), view(aad));
    ASSERT_TRUE(n.has_value());
    EXPECT_EQ(*n, 100u);
    EXPECT_EQ(to_hex(bytes(buf.begin(), buf.begin() + 100)), to_hex(pt));
    // an overlap other than exact, and an output too small
    bytes room(200);
    EXPECT_THROW((void)ccm.seal_to(sgcl::span<byte>(room.data() + 1, 150), view(nonce), sgcl::span<const byte>(room.data(), 100)), std::invalid_argument);
    EXPECT_THROW((void)ccm.seal_to(sgcl::span<byte>(room.data(), 107), view(nonce), view(pt)), std::length_error);
    // moved from
    crypto::aes_ccm other = std::move(ccm);
    EXPECT_THROW((void)ccm.seal(view(nonce), view(pt)), std::logic_error);
    EXPECT_EQ(to_hex(other.seal(view(nonce), view(pt), view(aad))), to_hex(sealed));
    crypto::aes_ccm copy = other.clone();
    EXPECT_EQ(copy.tag_size(), 8u);
}

// --- GCM-SIV -------------------------------------------------------------------------------------

// RFC 8452 Appendix A: POLYVAL's own example
TEST(Crypto_AesGcmSiv, PolyvalExample) {
    const bytes h = hex("25629347589242761d31f826ba4b757b");
    const bytes x = hex("4f4f95668c83dfb6401762bb2d01a262d1a24ddd2721d006bbe45f20d3c9f362");
    d::AesEncryptKey probe;
    const bytes k(16);
    d::aes_setup(probe, u8(k), 16);
    for (d::AesPath path : {d::AesPath::portable, probe.path}) {
        for (unsigned powers : {1u, 2u, 8u}) {
            d::PolyvalKey key;
            d::polyval_init(key, u8(h), path, powers);
            d::Field s = {0, 0};
            d::polyval_blocks(key, s, u8(x), 2);
            unsigned char out[16];
            d::polyval_store(out, s);
            EXPECT_EQ(to_hex(reinterpret_cast<const std::byte*>(out), 16), "f7a3b47b846119fae5b7866cf5e5b77e") << powers;
        }
    }
}

TEST(Crypto_AesGcmSiv, Wycheproof) {
    const std::string text = read_vectors("aes_gcm_siv_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no aes_gcm_siv_test.json";
    }
    size_t valid = 0, invalid = 0;
    for (const Case& c : load(text)) {
        SCOPED_TRACE(c.id);
        crypto::aes_gcm_siv siv(view(c.key));
        const bytes sealed = concat(c.ct, c.tag);
        auto opened = siv.open(view(c.iv), view(sealed), view(c.aad));
        if (c.result == "valid") {
            ASSERT_TRUE(opened.has_value());
            EXPECT_EQ(to_hex(*opened), to_hex(c.msg));
            EXPECT_EQ(to_hex(siv.seal(view(c.iv), view(c.msg), view(c.aad))), to_hex(sealed));
            ++valid;
        } else {
            EXPECT_FALSE(opened.has_value());
            ++invalid;
        }
    }
    std::printf("[ wycheproof ] aes_gcm_siv: %zu valid, %zu invalid\n", valid, invalid);
}

#if SGCL_TEST_OPENSSL
TEST(Crypto_AesGcmSiv, AgainstOpenSsl) {
    if (!gcm_siv_cipher(16) || !gcm_siv_cipher(32)) {
        GTEST_SKIP() << "this OpenSSL has no AES-GCM-SIV";
    }
    std::mt19937_64 rng(44);
    for (size_t key_size : {size_t(16), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        crypto::aes_gcm_siv siv(view(key));
        for (size_t n : sizes()) {
            const bytes nonce = random_bytes(rng, 12), pt = random_bytes(rng, n), aad = random_bytes(rng, rng() % 150);
            const bytes want = ossl_gcm_siv_seal(key, nonce, pt, aad);
            ASSERT_EQ(to_hex(siv.seal(view(nonce), view(pt), view(aad))), to_hex(want)) << key_size << " " << n;
            auto back = siv.open(view(nonce), view(want), view(aad));
            ASSERT_TRUE(back.has_value());
            ASSERT_EQ(to_hex(*back), to_hex(pt));
        }
    }
}
#endif

TEST(Crypto_AesGcmSiv, TheContract) {
    std::mt19937_64 rng(45);
    EXPECT_THROW((void)crypto::aes_gcm_siv(view(bytes(24))), std::invalid_argument);   // no AES-192 in RFC 8452
    EXPECT_EQ(crypto::aes_gcm_siv::from_key(view(bytes(24))).error().code(), crypto::errc::invalid_key);
    const bytes key = random_bytes(rng, 32);
    crypto::aes_gcm_siv siv(view(key));
    EXPECT_THROW((void)siv.seal(view(bytes(11)), view(bytes(3))), std::invalid_argument);
    const bytes nonce = random_bytes(rng, 12), pt = random_bytes(rng, 77), aad = random_bytes(rng, 5);
    auto sealed = siv.seal(view(nonce), view(pt), view(aad));
    // the same nonce twice: the same message gives the same bytes, another message others
    EXPECT_EQ(to_hex(siv.seal(view(nonce), view(pt), view(aad))), to_hex(sealed));
    // a failed open zeroes what it decrypted, in place too
    for (size_t at : {size_t(0), size_t(76), size_t(77), size_t(92)}) {
        bytes damaged(sealed.begin(), sealed.end());
        damaged[at] ^= std::byte(1);
        auto r = siv.open_to(out_view(damaged), view(nonce), view(damaged), view(aad));
        ASSERT_FALSE(r.has_value());
        EXPECT_TRUE(all_zero(damaged.data(), 77)) << at;
    }
    // empty plaintext, empty AAD
    auto tag_only = siv.seal(view(nonce), sgcl::slice<const std::byte>());
    EXPECT_EQ(tag_only.size(), 16u);
    EXPECT_TRUE(siv.open(view(nonce), tag_only).has_value());
    crypto::aes_gcm_siv moved = std::move(siv);
    EXPECT_EQ(siv.key_size(), 0u);
    EXPECT_THROW((void)siv.seal(view(nonce), view(pt)), std::logic_error);
    EXPECT_EQ(to_hex(moved.seal(view(nonce), view(pt), view(aad))), to_hex(sealed));
}

// A record [aad | nonce | ciphertext | tag] opened into a buffer that begins
// at the AAD: the plaintext lies over the AAD and the nonce, not over the
// sealed data, which the contract allows. Open read the nonce and the AAD
// after writing the plaintext and refused a genuine message (audit
// crypto-sym 4); it reads them first now. Every key size, AAD lengths about
// a block, plaintexts reaching into the nonce or over the whole of it
TEST(Crypto_AesGcmSiv, OpenIntoTheAadAndTheNonce) {
    std::mt19937_64 rng(46);
    for (size_t key_size : {size_t(16), size_t(32)}) {
        crypto::aes_gcm_siv siv(view(random_bytes(rng, key_size)));
        for (size_t aad_size : {size_t(1), size_t(15), size_t(16), size_t(17), size_t(32), size_t(40)}) {
            for (size_t n : {size_t(1), aad_size, aad_size + 5, aad_size + 12}) {
                const bytes aad = random_bytes(rng, aad_size), nonce = random_bytes(rng, 12), pt = random_bytes(rng, n);
                const auto sealed = siv.seal(view(nonce), view(pt), view(aad));
                bytes record(aad.begin(), aad.end());
                record.insert(record.end(), nonce.begin(), nonce.end());
                record.insert(record.end(), sealed.begin(), sealed.end());
                const std::byte* base = record.data();
                auto r = siv.open_to(sgcl::span<byte>(record.data(), n),
                                     sgcl::span<const byte>(base + aad_size, 12),
                                     sgcl::span<const byte>(base + aad_size + 12, sealed.size()),
                                     sgcl::span<const byte>(base, aad_size));
                ASSERT_TRUE(r.has_value()) << key_size << " " << aad_size << " " << n;
                EXPECT_EQ(*r, n);
                EXPECT_EQ(to_hex(bytes(record.begin(), record.begin() + n)), to_hex(pt));
            }
        }
    }
}

// RFC 8452 §6: at most 2^36 bytes of AAD; seal refuses more
// (std::length_error), open fails as authentication (audit crypto-sym 5).
// The slices only claim the length: the check comes before a byte is read
TEST(Crypto_AesGcmSiv, AadPastTwoToThe36) {
    static_assert(crypto::aes_gcm_siv::max_aad_size == uint64_t(1) << 36);
    if constexpr (sizeof(size_t) >= 8) {
        std::mt19937_64 rng(47);
        crypto::aes_gcm_siv siv(view(random_bytes(rng, 16)));
        const bytes nonce = random_bytes(rng, 12), pt = random_bytes(rng, 9);
        const auto sealed = siv.seal(view(nonce), view(pt));
        const std::byte one{0};
        const sgcl::span<const byte> huge(&one, size_t((uint64_t(1) << 36) + 1));
        EXPECT_THROW((void)siv.seal(view(nonce), view(pt), huge), std::length_error);
        bytes out(pt.size() + 16);
        EXPECT_THROW((void)siv.seal_to(out_view(out), view(nonce), view(pt), huge), std::length_error);
        auto opened = siv.open(view(nonce), sealed, huge);
        ASSERT_FALSE(opened.has_value());
        EXPECT_EQ(opened.error().code(), crypto::errc::authentication);
        auto into = siv.open_to(out_view(out), view(nonce), sealed, huge);
        ASSERT_FALSE(into.has_value());
        EXPECT_EQ(into.error().code(), crypto::errc::authentication);
    }
}

// --- XTS -----------------------------------------------------------------------------------------

// Wycheproof's tweak is its iv, zero-padded to 16 bytes
TEST(Crypto_AesXts, Wycheproof) {
    const std::string text = read_vectors("aes_xts_test.json");
    if (text.empty()) {
        GTEST_SKIP() << "no aes_xts_test.json";
    }
    size_t count = 0;
    for (const Case& c : load(text)) {
        SCOPED_TRACE(c.id);
        crypto::aes_xts xts(view(c.key));
        sgcl::array<std::byte, 16> tweak{};
        std::memcpy(tweak.data(), c.iv.data(), c.iv.size());
        bytes out(c.msg.size());
        xts.encrypt_to(out_view(out), view(c.msg), tweak);
        EXPECT_EQ(to_hex(out), to_hex(c.ct));
        xts.decrypt_to(out_view(out), view(out), tweak);
        EXPECT_EQ(to_hex(out), to_hex(c.msg));
        ++count;
    }
    std::printf("[ wycheproof ] aes_xts: %zu cases\n", count);
}

// Random keys, sectors and units of every length 16..160 and beyond (the
// stealing at every remainder), against EVP_aes_*_xts
#if SGCL_TEST_OPENSSL
TEST(Crypto_AesXts, AgainstOpenSsl) {
    std::mt19937_64 rng(46);
    for (size_t key_size : {size_t(32), size_t(64)}) {
        const bytes key = random_bytes(rng, key_size);
        crypto::aes_xts xts(view(key));
        for (size_t n : sizes()) {
            if (n < 16) {
                continue;
            }
            const uint64_t sector = rng();
            bytes tweak(16);
            for (int i = 0; i < 8; ++i) {
                tweak[i] = std::byte(sector >> (8 * i));
            }
            const bytes pt = random_bytes(rng, n);
            const bytes want = ossl_xts(key, tweak, pt, true);
            ASSERT_EQ(to_hex(xts.encrypt(view(pt), sector)), to_hex(want)) << key_size << " " << n;
            ASSERT_EQ(to_hex(xts.decrypt(view(want), sector)), to_hex(pt)) << key_size << " " << n;
        }
    }
}
#endif

TEST(Crypto_AesXts, TheContract) {
    std::mt19937_64 rng(47);
    for (size_t k : {size_t(16), size_t(31), size_t(33), size_t(65)}) {
        EXPECT_THROW((void)crypto::aes_xts(view(bytes(k))), std::invalid_argument) << k;
        EXPECT_EQ(crypto::aes_xts::from_key(view(bytes(k))).error().code(), crypto::errc::invalid_key);
    }
    bytes same = random_bytes(rng, 16);
    same = concat(same, same);
    EXPECT_THROW((void)crypto::aes_xts(view(same)), std::invalid_argument);
    EXPECT_EQ(crypto::aes_xts::from_key(view(same)).error().code(), crypto::errc::invalid_key);
    const bytes key = random_bytes(rng, 48);   // AES-192 halves
    crypto::aes_xts xts(view(key));
    EXPECT_EQ(xts.key_size(), 48u);
    EXPECT_THROW((void)xts.encrypt(view(bytes(15)), 0), std::invalid_argument);
    EXPECT_THROW((void)xts.encrypt(view(bytes(0)), 0), std::invalid_argument);
    bytes small(31);
    EXPECT_THROW(xts.encrypt_to(out_view(small), view(bytes(32)), 0), std::length_error);
    bytes room(100);
    EXPECT_THROW(xts.encrypt_to(sgcl::span<byte>(room.data() + 16, 64), sgcl::span<const byte>(room.data(), 64), 0), std::invalid_argument);
    // in place, and the length kept
    const bytes pt = random_bytes(rng, 4096 + 5);
    bytes buf = pt;
    xts.encrypt_to(out_view(buf), view(buf), 9);
    EXPECT_EQ(to_hex(buf), to_hex(xts.encrypt(view(pt), 9)));
    EXPECT_NE(to_hex(buf), to_hex(xts.encrypt(view(pt), 10)));
    xts.decrypt_to(out_view(buf), view(buf), 9);
    EXPECT_EQ(to_hex(buf), to_hex(pt));
    // the sector number is the tweak little-endian
    sgcl::array<std::byte, 16> tweak{};
    tweak[0] = std::byte(9);
    bytes via(pt.size());
    xts.encrypt_to(out_view(via), view(pt), tweak);
    EXPECT_EQ(to_hex(via), to_hex(xts.encrypt(view(pt), 9)));
    // the longest unit
    EXPECT_NO_THROW((void)xts.encrypt(view(bytes(crypto::aes_xts::max_unit_size)), 1));
    EXPECT_THROW((void)xts.encrypt(view(bytes(crypto::aes_xts::max_unit_size + 1)), 1), std::length_error);
    crypto::aes_xts moved = std::move(xts);
    EXPECT_THROW((void)xts.encrypt(view(pt), 1), std::logic_error);
    auto sealed = moved.encrypt(view(pt), 3);
    EXPECT_EQ(to_hex(moved.clone().decrypt(sealed, 3)), to_hex(pt));
}

// --- the paths -----------------------------------------------------------------------------------

// The processor's path against the portable one: CBC-MAC, CCM's loop,
// XTS's blocks both ways, the little-endian counter, POLYVAL
TEST(Crypto_AesModes, ThePathsAgree) {
    std::mt19937_64 rng(48);
    for (size_t key_size : {size_t(16), size_t(24), size_t(32)}) {
        const bytes key = random_bytes(rng, key_size);
        d::AesEncryptKey fast;
        d::aes_setup(fast, u8(key), key_size);
        d::AesEncryptKey plain;
        plain.path = d::AesPath::portable;
        plain.portable = d::AesPortableKey{};
        d::aes_setup_portable(plain.portable, u8(key), key_size);
        plain.rounds = plain.portable.rounds;
        d::XtsKey xf, xp;
        xf.data = fast;
        d::aes_setup_decrypt(xf.data_decrypt, fast);
        xp.data = plain;
        for (size_t blocks = 0; blocks <= 35; ++blocks) {
            SCOPED_TRACE(blocks);
            const bytes in = random_bytes(rng, 16 * blocks), start = random_bytes(rng, 16);
            unsigned char ca[16], cb[16];
            std::memcpy(ca, start.data(), 16);
            std::memcpy(cb, start.data(), 16);
            d::aes_cbc_mac(fast, ca, u8(in), blocks);
            d::aes_cbc_mac(plain, cb, u8(in), blocks);
            ASSERT_EQ(std::memcmp(ca, cb, 16), 0);
            for (bool encrypt : {true, false}) {
                bytes a(in.size()), b(in.size());
                d::Counter ka{rng(), rng() | 0xffull}, kb = ka;   // near a carry of the low half, now and then
                std::memcpy(ca, start.data(), 16);
                std::memcpy(cb, start.data(), 16);
                if (encrypt) {
                    d::aes_ccm_blocks<true>(fast, ka, ca, u8(in), u8(a), blocks);
                    d::aes_ccm_blocks<true>(plain, kb, cb, u8(in), u8(b), blocks);
                } else {
                    d::aes_ccm_blocks<false>(fast, ka, ca, u8(in), u8(a), blocks);
                    d::aes_ccm_blocks<false>(plain, kb, cb, u8(in), u8(b), blocks);
                }
                ASSERT_EQ(to_hex(a), to_hex(b));
                ASSERT_EQ(std::memcmp(ca, cb, 16), 0);
                ASSERT_TRUE(ka.hi == kb.hi && ka.lo == kb.lo);
                std::memcpy(ca, start.data(), 16);
                std::memcpy(cb, start.data(), 16);
                if (encrypt) {
                    d::aes_xts_blocks<true>(xf, ca, u8(in), u8(a), blocks);
                    d::aes_xts_blocks<true>(xp, cb, u8(in), u8(b), blocks);
                } else {
                    d::aes_xts_blocks<false>(xf, ca, u8(in), u8(a), blocks);
                    d::aes_xts_blocks<false>(xp, cb, u8(in), u8(b), blocks);
                }
                ASSERT_EQ(to_hex(a), to_hex(b));
                ASSERT_EQ(std::memcmp(ca, cb, 16), 0);
            }
            bytes a(in.size()), b(in.size());
            std::memcpy(ca, start.data(), 16);
            std::memcpy(cb, start.data(), 16);
            ca[0] = cb[0] = 0xfa;   // the 32-bit counter about to wrap
            ca[1] = cb[1] = ca[2] = cb[2] = ca[3] = cb[3] = 0xff;
            d::aes_ctr32le_blocks(fast, ca, u8(in), u8(a), blocks);
            d::aes_ctr32le_blocks(plain, cb, u8(in), u8(b), blocks);
            ASSERT_EQ(to_hex(a), to_hex(b));
            ASSERT_EQ(std::memcmp(ca, cb, 16), 0);
            if (blocks > 0) {
                const bytes h = random_bytes(rng, 16);
                for (unsigned powers : {1u, 3u, 8u}) {
                    d::PolyvalKey pf, pp;
                    d::polyval_init(pf, u8(h), fast.path, powers);
                    d::polyval_init(pp, u8(h), d::AesPath::portable, powers);
                    d::Field sf = {rng(), rng()}, sp = sf;
                    d::polyval_blocks(pf, sf, u8(in), blocks);
                    d::polyval_blocks(pp, sp, u8(in), blocks);
                    ASSERT_TRUE(sf.lo == sp.lo && sf.hi == sp.hi) << powers;
                }
            }
        }
    }
}

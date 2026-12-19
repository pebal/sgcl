//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-OCB (RFC 7253) against OpenSSL's EVP_aes_*_ocb, the oracle: every key
// length, every tag length (16, 12, 8), every nonce length (1..15), lengths
// 0..1024 and large ones (the paths' groups of 8 and 4 blocks and the
// partial block), with and without additional data; the RFC's iterated test
// of Appendix A (its procedure, the final tag computed by OpenSSL running
// the same procedure); the contract (lengths, damage, moves, in place).
#include <tests/crypto/cipher_test.h>

using namespace cipher_test;

namespace {
    size_t tag_of(size_t i) {
        return i % 3 == 0 ? 16 : i % 3 == 1 ? 12 : 8;
    }

#if SGCL_TEST_OPENSSL
    const EVP_CIPHER* ocb_cipher(size_t key_size) {
        return key_size == 16 ? EVP_aes_128_ocb() : key_size == 24 ? EVP_aes_192_ocb() : EVP_aes_256_ocb();
    }

    // OCB through OpenSSL: ciphertext || tag (tag bytes)
    bytes ossl_ocb_seal(const bytes& key, const bytes& nonce, const bytes& pt, const bytes& aad, size_t tag) {
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_EncryptInit_ex(ctx, ocb_cipher(key.size()), nullptr, nullptr, nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, int(nonce.size()), nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), nullptr);
        EVP_EncryptInit_ex(ctx, nullptr, nullptr, u8(key), u8(nonce));
        int len = 0;
        if (!aad.empty()) {
            EVP_EncryptUpdate(ctx, nullptr, &len, u8(aad), int(aad.size()));
        }
        bytes out(pt.size() + tag);
        int n = 0;
        if (!pt.empty()) {
            EVP_EncryptUpdate(ctx, u8(out), &n, u8(pt), int(pt.size()));
        }
        int m = 0;
        EVP_EncryptFinal_ex(ctx, u8(out) + n, &m);
        EXPECT_EQ(size_t(n + m), pt.size());
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_GET_TAG, int(tag), u8(out) + pt.size());
        EVP_CIPHER_CTX_free(ctx);
        return out;
    }

    bool ossl_ocb_open(const bytes& key, const bytes& nonce, const bytes& sealed, const bytes& aad, size_t tag, bytes& pt) {
        const size_t n = sealed.size() - tag;
        EVP_CIPHER_CTX* ctx = EVP_CIPHER_CTX_new();
        EVP_DecryptInit_ex(ctx, ocb_cipher(key.size()), nullptr, nullptr, nullptr);
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_IVLEN, int(nonce.size()), nullptr);
        bytes t(sealed.end() - ptrdiff_t(tag), sealed.end());
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), nullptr);
        EVP_DecryptInit_ex(ctx, nullptr, nullptr, u8(key), u8(nonce));
        int len = 0;
        if (!aad.empty()) {
            EVP_DecryptUpdate(ctx, nullptr, &len, u8(aad), int(aad.size()));
        }
        pt.assign(n + 16, std::byte(0));
        int k = 0;
        if (n > 0) {
            EVP_DecryptUpdate(ctx, u8(pt), &k, u8(sealed), int(n));
        }
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_AEAD_SET_TAG, int(tag), u8(t));
        int m = 0;
        const int ok = EVP_DecryptFinal_ex(ctx, u8(pt) + k, &m);
        EVP_CIPHER_CTX_free(ctx);
        pt.resize(n);
        return ok > 0;
    }

    void against_openssl(size_t key_size, uint64_t seed) {
        std::mt19937_64 rng(seed);
        size_t round = 0;
        for (size_t n : lengths(rng, 100)) {
            SCOPED_TRACE(n);
            const size_t tag = tag_of(round);
            const size_t nonce_size = 1 + round % 15;
            ++round;
            bytes key = random_bytes(rng, key_size);
            bytes nonce = random_bytes(rng, nonce_size);
            bytes pt = random_bytes(rng, n);
            bytes aad = random_bytes(rng, rng() % 3 == 0 ? 0 : rng() % 300);
            crypto::aes_ocb a(key, tag);
            auto sealed = a.seal(nonce, pt, aad);
            bytes theirs = ossl_ocb_seal(key, nonce, pt, aad, tag);
            ASSERT_EQ(to_hex(sealed), to_hex(theirs)) << "tag " << tag << " nonce " << nonce_size;
            bytes ours(sealed.begin(), sealed.end()), back;
            ASSERT_TRUE(ossl_ocb_open(key, nonce, ours, aad, tag, back));
            ASSERT_EQ(back, pt);
            auto opened = a.open(nonce, theirs, aad);
            ASSERT_TRUE(opened.has_value());
            ASSERT_EQ(to_hex(*opened), to_hex(pt));
            bytes in_place = theirs;
            auto m = a.open_to(in_place, nonce, in_place, aad);
            ASSERT_TRUE(m.has_value());
            ASSERT_EQ(*m, n);
            ASSERT_EQ(std::memcmp(in_place.data(), pt.data(), n), 0);
            bytes buffer = pt;
            buffer.resize(n + tag);
            EXPECT_EQ(a.seal_to(buffer, nonce, span<const byte>(buffer.data(), n), aad), n + tag);
            ASSERT_EQ(buffer, theirs);
        }
    }

#endif

    // RFC 7253 Appendix A's iterated test: for i = 0..127, S = zeros(8i),
    // N = num2str(3i+1, 96), C ||= OCB-ENCRYPT(K, N, S, S); N = num2str(3i+2,
    // 96), C ||= OCB-ENCRYPT(K, N, <empty>, S); N = num2str(3i+3, 96), C ||=
    // OCB-ENCRYPT(K, N, S, <empty>); the output is OCB-ENCRYPT(K,
    // num2str(385, 96), C, <empty>), K = zeros(KEYLEN - 8) || num2str(TAGLEN, 8)
    template<class Seal>
    bytes iterated(size_t key_size, size_t tag, Seal seal) {
        bytes key(key_size);
        key.back() = std::byte(tag * 8);
        bytes c;
        auto nonce = [](uint64_t v) {
            bytes n(12);
            for (int j = 0; j < 8; ++j) {
                n[11 - j] = std::byte(v >> (8 * j));
            }
            return n;
        };
        for (uint64_t i = 0; i < 128; ++i) {
            bytes s(i);
            c = concat(c, seal(key, nonce(3 * i + 1), s, s, tag));
            c = concat(c, seal(key, nonce(3 * i + 2), bytes(), s, tag));
            c = concat(c, seal(key, nonce(3 * i + 3), s, bytes(), tag));
        }
        return seal(key, nonce(385), c, bytes(), tag);
    }

    std::string lower(std::string s) {
        for (char& c : s) {
            c = char(std::tolower(static_cast<unsigned char>(c)));
        }
        return s;
    }
}

// RFC 7253 Appendix A as printed: the sixteen (N, A, P, C) tuples of AES-128
// with 128-bit tags, the one of 96-bit tags under another key, and the
// iterated test's nine outputs
TEST(CryptoOcb_Tests, Rfc7253AppendixA) {
    struct Tuple {
        const char *n, *a, *p, *c;
    };
    static const Tuple tuples[] = {
        {"BBAA99887766554433221100", "", "", "785407BFFFC8AD9EDCC5520AC9111EE6"},
        {"BBAA99887766554433221101", "0001020304050607", "0001020304050607", "6820B3657B6F615A5725BDA0D3B4EB3A257C9AF1F8F03009"},
        {"BBAA99887766554433221102", "0001020304050607", "", "81017F8203F081277152FADE694A0A00"},
        {"BBAA99887766554433221103", "", "0001020304050607", "45DD69F8F5AAE72414054CD1F35D82760B2CD00D2F99BFA9"},
        {"BBAA99887766554433221104", "000102030405060708090A0B0C0D0E0F", "000102030405060708090A0B0C0D0E0F",
         "571D535B60B277188BE5147170A9A22C3AD7A4FF3835B8C5701C1CCEC8FC3358"},
        {"BBAA99887766554433221105", "000102030405060708090A0B0C0D0E0F", "", "8CF761B6902EF764462AD86498CA6B97"},
        {"BBAA99887766554433221106", "", "000102030405060708090A0B0C0D0E0F", "5CE88EC2E0692706A915C00AEB8B2396F40E1C743F52436BDF06D8FA1ECA343D"},
        {"BBAA99887766554433221107", "000102030405060708090A0B0C0D0E0F1011121314151617", "000102030405060708090A0B0C0D0E0F1011121314151617",
         "1CA2207308C87C010756104D8840CE1952F09673A448A122C92C62241051F57356D7F3C90BB0E07F"},
        {"BBAA99887766554433221108", "000102030405060708090A0B0C0D0E0F1011121314151617", "", "6DC225A071FC1B9F7C69F93B0F1E10DE"},
        {"BBAA99887766554433221109", "", "000102030405060708090A0B0C0D0E0F1011121314151617",
         "221BD0DE7FA6FE993ECCD769460A0AF2D6CDED0C395B1C3CE725F32494B9F914D85C0B1EB38357FF"},
        {"BBAA9988776655443322110A", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
         "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
         "BD6F6C496201C69296C11EFD138A467ABD3C707924B964DEAFFC40319AF5A48540FBBA186C5553C68AD9F592A79A4240"},
        {"BBAA9988776655443322110B", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F", "", "FE80690BEE8A485D11F32965BC9D2A32"},
        {"BBAA9988776655443322110C", "", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F",
         "2942BFC773BDA23CABC6ACFD9BFD5835BD300F0973792EF46040C53F1432BCDFB5E1DDE3BC18A5F840B52E653444D5DF"},
        {"BBAA9988776655443322110D", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627",
         "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627",
         "D5CA91748410C1751FF8A2F618255B68A0A12E093FF454606E59F9C1D0DDC54B65E8628E568BAD7AED07BA06A4A69483A7035490C5769E60"},
        {"BBAA9988776655443322110E", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627", "",
         "C5CD9D1850C141E358649994EE701B68"},
        {"BBAA9988776655443322110F", "", "000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627",
         "4412923493C57D5DE0D700F753CCE0D1D2D95060122E9F15A5DDBFC5787E50B5CC55EE507BCB084E479AD363AC366B95A98CA5F3000B1479"},
    };
    const bytes key = hex("000102030405060708090a0b0c0d0e0f");
    crypto::aes_ocb a(key);
    for (const auto& t : tuples) {
        SCOPED_TRACE(t.n);
        const bytes n = hex(lower(t.n)), ad = hex(lower(t.a)), p = hex(lower(t.p));
        EXPECT_EQ(to_hex(a.seal(n, p, ad)), lower(t.c));
        auto opened = a.open(n, hex(lower(t.c)), ad);
        ASSERT_TRUE(opened);
        EXPECT_EQ(to_hex(*opened), lower(t.p));
    }
    // TAGLEN 96, K = 0F0E...00
    crypto::aes_ocb b(hex("0f0e0d0c0b0a09080706050403020100"), 12);
    EXPECT_EQ(to_hex(b.seal(hex("bbaa9988776655443322110d"), hex(lower("000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627")),
                            hex(lower("000102030405060708090A0B0C0D0E0F101112131415161718191A1B1C1D1E1F2021222324252627")))),
              lower("1792A4E31E0755FB03E31B22116E6C2DDF9EFD6E33D536F1A0124B0A55BAE884ED93481529C76B6AD0C515F4D1CDD4FDAC4F02AA"));
    struct Iterated {
        size_t key_size, tag;
        const char* output;
    };
    static const Iterated outputs[] = {
        {16, 16, "67E944D23256C5E0B6C61FA22FDF1EA2"}, {24, 16, "F673F2C3E7174AAE7BAE986CA9F29E17"}, {32, 16, "D90EB8E9C977C88B79DD793D7FFA161C"},
        {16, 12, "77A3D8E73589158D25D01209"},         {24, 12, "05D56EAD2752C86BE6932C5E"},         {32, 12, "5458359AC23B0CBA9E6330DD"},
        {16, 8, "192C9B7BD90BA06A"},                 {24, 8, "0066BC6E0EF34E24"},                 {32, 8, "7D4EA5D445501CBE"},
    };
    for (const auto& o : outputs) {
        const bytes ours = iterated(o.key_size, o.tag, [](const bytes& k, const bytes& n, const bytes& ad, const bytes& p, size_t t) {
            auto v = crypto::aes_ocb(k, t).seal(n, p, ad);
            return bytes(v.begin(), v.end());
        });
        EXPECT_EQ(to_hex(ours), lower(o.output)) << o.key_size << " " << o.tag;
    }
}

#if SGCL_TEST_OPENSSL
TEST(CryptoOcb_Tests, Aes128AgainstOpenssl) {
    against_openssl(16, 71);
}

TEST(CryptoOcb_Tests, Aes192AgainstOpenssl) {
    against_openssl(24, 72);
}

TEST(CryptoOcb_Tests, Aes256AgainstOpenssl) {
    against_openssl(32, 73);
}

// Every nonce length and every tag length on lengths around the paths'
// groups (8 blocks on arm64 and x86-64, 4 on the portable path), the
// partial block, and additional data of the same lengths
TEST(CryptoOcb_Tests, EveryNonceAndTagLength) {
    std::mt19937_64 rng(74);
    for (size_t nonce_size = 1; nonce_size <= 15; ++nonce_size) {
        for (size_t tag : {16, 12, 8}) {
            for (size_t n : {0, 1, 15, 16, 17, 63, 64, 65, 127, 128, 129, 143, 144, 255, 256, 257}) {
                SCOPED_TRACE(testing::Message() << nonce_size << " " << tag << " " << n);
                bytes key = random_bytes(rng, 16), nonce = random_bytes(rng, nonce_size);
                bytes pt = random_bytes(rng, n), aad = random_bytes(rng, n ^ 7);
                crypto::aes_ocb a(key, tag);
                ASSERT_EQ(to_hex(a.seal(nonce, pt, aad)), to_hex(ossl_ocb_seal(key, nonce, pt, aad, tag)));
            }
        }
    }
}

// Every bottom (the nonce's last six bits choose the stretch's shift, 0..63)
TEST(CryptoOcb_Tests, EveryStretchShift) {
    std::mt19937_64 rng(75);
    bytes key = random_bytes(rng, 32), pt = random_bytes(rng, 40), aad = random_bytes(rng, 20);
    crypto::aes_ocb a(key);
    for (unsigned bottom = 0; bottom < 64; ++bottom) {
        bytes nonce = random_bytes(rng, 12);
        nonce[11] = std::byte((unsigned(nonce[11]) & 0xc0) | bottom);
        ASSERT_EQ(to_hex(a.seal(nonce, pt, aad)), to_hex(ossl_ocb_seal(key, nonce, pt, aad, 16))) << bottom;
    }
}

TEST(CryptoOcb_Tests, IteratedTestOfAppendixA) {
    for (size_t key_size : {16, 24, 32}) {
        for (size_t tag : {16, 12, 8}) {
            SCOPED_TRACE(testing::Message() << key_size << " " << tag);
            const bytes ours = iterated(key_size, tag, [](const bytes& k, const bytes& n, const bytes& a, const bytes& p, size_t t) {
                auto v = crypto::aes_ocb(k, t).seal(n, p, a);
                return bytes(v.begin(), v.end());
            });
            const bytes theirs = iterated(key_size, tag, [](const bytes& k, const bytes& n, const bytes& a, const bytes& p, size_t t) {
                return ossl_ocb_seal(k, n, p, a, t);
            });
            ASSERT_EQ(ours.size(), tag);
            EXPECT_EQ(to_hex(ours), to_hex(theirs));
        }
    }
}
#endif

// A flipped bit anywhere (ciphertext, tag, nonce, additional data) fails to
// open, and the output's bytes are zeros
TEST(CryptoOcb_Tests, DamageAnywhereFailsAndZeroes) {
    std::mt19937_64 rng(76);
    bytes key = random_bytes(rng, 16), nonce = random_bytes(rng, 15), pt = random_bytes(rng, 37), aad = random_bytes(rng, 9);
    crypto::aes_ocb a(key, 12);
    auto sealed = a.seal(nonce, pt, aad);
    bytes s(sealed.begin(), sealed.end());
    for (size_t i = 0; i < s.size() * 8; ++i) {
        bytes d = s;
        d[i / 8] ^= std::byte(1u << (i % 8));
        bytes out(pt.size(), std::byte(0x55));
        auto r = a.open_to(out, nonce, d, aad);
        ASSERT_FALSE(r.has_value()) << i;
        EXPECT_EQ(r.error().code(), crypto::errc::authentication);
        ASSERT_TRUE(all_zero(out.data(), out.size())) << i;
    }
    for (size_t i = 0; i < nonce.size(); ++i) {
        bytes n = nonce;
        n[i] ^= std::byte(0x80);
        EXPECT_FALSE(a.open(n, s, aad).has_value()) << i;
    }
    for (size_t i = 0; i < aad.size(); ++i) {
        bytes x = aad;
        x[i] ^= std::byte(1);
        EXPECT_FALSE(a.open(nonce, s, x).has_value()) << i;
    }
    // the same key under another tag length is another tag (TAGLEN is in the nonce block)
    crypto::aes_ocb b(key, 16);
    EXPECT_FALSE(b.open(nonce, s, aad).has_value());
    EXPECT_TRUE(a.open(nonce, s, aad).has_value());
}

TEST(CryptoOcb_Tests, Contract) {
    bytes key(16, std::byte(1));
    EXPECT_THROW(crypto::aes_ocb(bytes(15), 16), std::invalid_argument);
    EXPECT_THROW(crypto::aes_ocb(key, 14), std::invalid_argument);
    EXPECT_THROW(crypto::aes_ocb(key, 4), std::invalid_argument);
    EXPECT_FALSE(crypto::aes_ocb::from_key(bytes(17)).has_value());
    EXPECT_EQ(crypto::aes_ocb::from_key(bytes(17)).error().code(), crypto::errc::invalid_key);
    crypto::aes_ocb a(key);
    EXPECT_EQ(a.tag_size(), 16u);
    EXPECT_EQ(a.key_size(), 16u);
    EXPECT_THROW((void)a.seal(bytes(), bytes()), std::invalid_argument);
    EXPECT_THROW((void)a.seal(bytes(16), bytes()), std::invalid_argument);
    EXPECT_THROW((void)a.open(bytes(16), bytes(16)), std::invalid_argument);
    // empty plaintext and additional data: the tag alone, which opens to nothing
    auto t = a.seal(bytes(12), bytes());
    EXPECT_EQ(t.size(), 16u);
    auto e = a.open(bytes(12), t);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->size(), 0u);
    // shorter than the tag: authentication, nothing thrown
    EXPECT_EQ(a.open(bytes(12), bytes(15)).error().code(), crypto::errc::authentication);
    // too small an output; an overlap other than exact
    bytes small(10);
    EXPECT_THROW((void)a.seal_to(small, bytes(12), bytes(1)), std::length_error);
    bytes buf(64);
    EXPECT_THROW((void)a.seal_to(span<byte>(buf.data() + 1, 40), bytes(12), span<const byte>(buf.data(), 20)), std::invalid_argument);
    // moved from: unusable, the target works; a clone the same
    crypto::aes_ocb b = std::move(a);
    EXPECT_EQ(a.key_size(), 0u);
    EXPECT_THROW((void)a.seal(bytes(12), bytes(3)), std::logic_error);
    EXPECT_THROW((void)a.clone(), std::logic_error);
    crypto::aes_ocb c = b.clone();
    EXPECT_EQ(to_hex(c.seal(bytes(12), bytes(33))), to_hex(b.seal(bytes(12), bytes(33))));
    a = std::move(c);
    EXPECT_EQ(to_hex(a.seal(bytes(12), bytes(33))), to_hex(b.seal(bytes(12), bytes(33))));
}

// Additional data and plaintext over many blocks: open(seal(x)) == x on
// the paths' long runs (several groups of 8 and a tail), in place too
TEST(CryptoOcb_Tests, LongRoundTripInPlace) {
    std::mt19937_64 rng(77);
    for (size_t n : {size_t(1) << 16, (size_t(1) << 20) + 7}) {
        bytes key = random_bytes(rng, 32), nonce = random_bytes(rng, 12), pt = random_bytes(rng, n), aad = random_bytes(rng, n / 3 + 5);
        crypto::aes_ocb a(key);
        bytes buf = pt;
        buf.resize(n + 16);
        a.seal_to(buf, nonce, span<const byte>(buf.data(), n), aad);
        auto r = a.open_to(buf, nonce, buf, aad);
        ASSERT_TRUE(r.has_value());
        buf.resize(n);
        EXPECT_EQ(buf, pt);
    }
}

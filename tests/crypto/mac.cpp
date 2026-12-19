//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// HMAC, HKDF and PBKDF2: the vectors of RFC 4231 (HMAC-SHA-224…512), RFC
// 5869 (HKDF), RFC 6070 (PBKDF2-HMAC-SHA1) and RFC 7914 §11 (PBKDF2-HMAC-
// SHA256); OpenSSL on random keys of every length around the blocks, on
// random messages fed in pieces, on random salts, infos and output sizes;
// verify in constant time; the secrets: no copy, a move zeroes the source,
// the destructor zeroes the object (a probe reads the storage after it).
// Wycheproof's files are read when they lie in
// ~/Programming/oracles/wycheproof/testvectors_v1 and skipped otherwise.
#include <tests/common/text_bytes.h>
#include <tests/crypto/digest_common.h>
#include <tests/encoding/document_values.h>
#include <tests/crypto/stack_search.h>

#include <sgcl/encoding/json.h>

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <new>
#include <set>
#include <sstream>

using namespace crypto_test;

namespace {
    template<class H>
    std::string mac(const bytes_t& key, const bytes_t& msg) {
        return hex(crypto::hmac<H>::of(view(msg), view(key)));
    }

    template<class T>
    bool all_zero(const T& object) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(&object);
        for (size_t i = 0; i < sizeof(T); ++i) {
            if (p[i] != 0) {
                return false;
            }
        }
        return true;
    }

    template<class H>
    class Crypto_Hmac : public ::testing::Test {};

    TYPED_TEST_SUITE(Crypto_Hmac, Digests);
}

// RFC 4231 §4, all seven cases for the four SHA-2 digests (case 5's tag
// is cut to 128 bits by the RFC)
TEST(Crypto_Hmac, Rfc4231) {
    struct Case {
        bytes_t key, data;
        const char *h224, *h256, *h384, *h512;
    };
    const Case cases[] = {
        {repeat(0x0b, 20), text("Hi There"),
         "896fb1128abbdf196832107cd49df33f47b4b1169912ba4f53684b22",
         "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7",
         "afd03944d84895626b0825f4ab46907f15f9dadbe4101ec682aa034c7cebc59cfaea9ea9076ede7f4af152e8b2fa9cb6",
         "87aa7cdea5ef619d4ff0b4241a1d6cb02379f4e2ce4ec2787ad0b30545e17cdedaa833b7d6b8a702038b274eaea3f4e4be9d914eeb61f1702e696c203a126854"},
        {text("Jefe"), text("what do ya want for nothing?"),
         "a30e01098bc6dbbf45690f3a7e9e6d0f8bbea2a39e6148008fd05e44",
         "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843",
         "af45d2e376484031617f78d2b58a6b1b9c7ef464f5a01b47e42ec3736322445e8e2240ca5e69e2c78b3239ecfab21649",
         "164b7a7bfcf819e2e395fbe73b56e0a387bd64222e831fd610270cd7ea2505549758bf75c05a994a6d034f65f8f0e6fdcaeab1a34d4a6b4b636e070a38bce737"},
        {repeat(0xaa, 20), repeat(0xdd, 50),
         "7fb3cb3588c6c1f6ffa9694d7d6ad2649365b0c1f65d69d1ec8333ea",
         "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe",
         "88062608d3e6ad8a0aa2ace014c8a86f0aa635d947ac9febe83ef4e55966144b2a5ab39dc13814b94e3ab6e101a34f27",
         "fa73b0089d56a284efb0f0756c890be9b1b5dbdd8ee81a3655f83e33b2279d39bf3e848279a722c806b485a47e67c807b946a337bee8942674278859e13292fb"},
        {unhex("0102030405060708090a0b0c0d0e0f10111213141516171819"), repeat(0xcd, 50),
         "6c11506874013cac6a2abc1bb382627cec6a90d86efc012de7afec5a",
         "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b",
         "3e8a69b7783c25851933ab6290af6ca77a9981480850009cc5577c6e1f573b4e6801dd23c4a7d679ccf8a386c674cffb",
         "b0ba465637458c6990e5a8c5f61d4af7e576d97ff94b872de76f8050361ee3dba91ca5c11aa25eb4d679275cc5788063a5f19741120c4f2de2adebeb10a298dd"},
        {repeat(0x0c, 20), text("Test With Truncation"),
         "0e2aea68a90c8d37c988bcdb9fca6fa8", "a3b6167473100ee06e0c796c2955552b",
         "3abf34c3503b2a23a46efc619baef897", "415fad6271580a531d4179bc891d87a6"},
        {repeat(0xaa, 131), text("Test Using Larger Than Block-Size Key - Hash Key First"),
         "95e9a0db962095adaebe9b2d6f0dbce2d499f112f2d2b7273fa6870e",
         "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54",
         "4ece084485813e9088d2c63a041bc5b44f9ef1012a2b588f3cd11f05033ac4c60c2ef6ab4030fe8296248df163f44952",
         "80b24263c7c1a3ebb71493c1dd7be8b49b46d1f41b4aeec1121b013783f8f3526b56d037e05f2598bd0fd2215d6a1e5295e64f73f63f0aec8b915a985d786598"},
        {repeat(0xaa, 131),
         text("This is a test using a larger than block-size key and a larger than block-size data. The key needs to be hashed before being used by the HMAC algorithm."),
         "3a854166ac5d9f023f54d517d0b39dbd946770db9c2b95c9f6f565d1",
         "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2",
         "6617178e941f020d351e2f254e8fd32c602420feb0b8fb9adccebb82461e99c5a678cc31e799176d3860e6110c46523e",
         "e37b6a775dc87dbaa4dfa9f96e5e3ffddebd71f8867289865df5a32d20cdc944b6022cac3c4982b10d5eeb55c3e4de15134676fb6de0446065c97440fa8c6a58"},
    };
    int n = 0;
    for (const Case& c : cases) {
        SCOPED_TRACE("case " + std::to_string(++n));
        EXPECT_EQ(mac<crypto::sha224>(c.key, c.data).substr(0, std::strlen(c.h224)), c.h224);
        EXPECT_EQ(mac<crypto::sha256>(c.key, c.data).substr(0, std::strlen(c.h256)), c.h256);
        EXPECT_EQ(mac<crypto::sha384>(c.key, c.data).substr(0, std::strlen(c.h384)), c.h384);
        EXPECT_EQ(mac<crypto::sha512>(c.key, c.data).substr(0, std::strlen(c.h512)), c.h512);
        // and the aliases, in pieces of 3
        crypto::hmac_sha256 m(view(c.key));
        feed(m, c.data, 3);
        EXPECT_EQ(hex(m.value()).substr(0, std::strlen(c.h256)), c.h256);
    }
}

// Keys of every length 0…300 (under, at and past each digest's block, a
// long key hashed first), random messages, at once and in pieces
TYPED_TEST(Crypto_Hmac, AgainstOpenSsl) {
    using H = TypeParam;
    random_source r(11);
    for (size_t k = 0; k <= 300; ++k) {
        bytes_t key = r.bytes(k);
        bytes_t msg = r.bytes(r.below(700));
        std::string expected = hex(ossl_hmac<H>(key, msg));
        ASSERT_EQ(mac<H>(key, msg), expected) << "key " << k << " message " << msg.size();
        crypto::hmac<H> m(view(key));
        feed(m, msg, 1 + k % 7);
        ASSERT_EQ(hex(m.value()), expected) << "key " << k << " in pieces of " << (1 + k % 7);
    }
    for (int i = 0; i < 100; ++i) {
        bytes_t key = r.bytes(r.below(200));
        bytes_t msg = r.bytes(r.below(3000));
        crypto::hmac<H> m(view(key));
        feed_random(m, msg, r, 500);
        ASSERT_EQ(hex(m.value()), hex(ossl_hmac<H>(key, msg)));
    }
}

// value() ends nothing, reset() starts the message again under the same
// key, clone() branches, verify() compares in constant time
TYPED_TEST(Crypto_Hmac, ShapeAndVerify) {
    using H = TypeParam;
    static_assert(!std::is_copy_constructible_v<crypto::hmac<H>>);
    static_assert(!std::is_copy_assignable_v<crypto::hmac<H>>);
    static_assert(std::is_nothrow_move_constructible_v<crypto::hmac<H>>);
    static_assert(sgcl::req::declares<crypto::hmac<H>, sgcl::hash::family::hasher>);
    static_assert(crypto::hmac<H>::digest_size == H::digest_size);

    bytes_t key = text("key"), a = text("first part "), b = text("second part");
    bytes_t ab = a;
    ab.insert(ab.end(), b.begin(), b.end());
    crypto::hmac<H> m(text_bytes("key"));
    m.update(view(a));
    EXPECT_EQ(hex(m.value()), mac<H>(key, a));
    crypto::hmac<H> branch = m.clone();
    m.update(view(b));
    EXPECT_EQ(hex(m.value()), mac<H>(key, ab));
    EXPECT_EQ(hex(branch.value()), mac<H>(key, a));
    EXPECT_EQ(hex(m.digest()), hex(m.value()));

    auto tag = m.value();
    EXPECT_TRUE(m.verify(tag));
    for (size_t i = 0; i < tag.size(); ++i) {
        auto bad = tag;
        bad[i] ^= byte(0x01);
        EXPECT_FALSE(m.verify(bad)) << "bit flipped in byte " << i;
        bad = tag;
        bad[i] ^= byte(0x80);
        EXPECT_FALSE(m.verify(bad)) << "top bit flipped in byte " << i;
    }
    EXPECT_FALSE(m.verify(tag.as_span().first(tag.size() - 1)));   // cut
    bytes_t longer(tag.size() + 1);
    std::memcpy(longer.data(), tag.data(), tag.size());
    EXPECT_FALSE(m.verify(view(longer)));
    EXPECT_FALSE(m.verify(view(bytes_t())));

    m.reset();
    EXPECT_EQ(hex(m.value()), mac<H>(key, bytes_t()));
    m.update(view(ab));
    EXPECT_TRUE(m.verify(tag));
}

// The secret leaves nothing behind: the object moved from is zeroed, and so
// is the storage of one destroyed (read through the bytes it lay in)
TYPED_TEST(Crypto_Hmac, ZeroedWhenMovedAndDestroyed) {
    using H = TypeParam;
    using M = crypto::hmac<H>;
    M a(text_bytes("a key that must not stay in memory"));
    a.update("message");
    std::string tag = hex(a.value());
    EXPECT_FALSE(all_zero(a));
    M b(std::move(a));
    EXPECT_TRUE(all_zero(a));
    EXPECT_EQ(hex(b.value()), tag);
    M c(text_bytes("other"));
    c = std::move(b);
    EXPECT_TRUE(all_zero(b));
    EXPECT_EQ(hex(c.value()), tag);

    alignas(M) unsigned char storage[sizeof(M)];
    M* p = new (storage) M(text_bytes("key"));
    p->update("x");
    bool any = false;
    for (unsigned char x : storage) {
        any |= x != 0;
    }
    EXPECT_TRUE(any);
    p->~M();
    for (size_t i = 0; i < sizeof storage; ++i) {
        ASSERT_EQ(storage[i], 0) << "byte " << i << " of " << sizeof storage;
    }
}

// An hmac moved from verifies nothing: its zeroed states give a tag anyone
// computes from the message alone (value() on the object moved from is that
// tag), and verify() took it before the fix (audit crypto-sym 3)
TYPED_TEST(Crypto_Hmac, VerifyAfterAMoveIsFalse) {
    using H = TypeParam;
    using M = crypto::hmac<H>;
    M a(text_bytes("a key"));
    a.update("a message");
    M b(std::move(a));
    a.update("a forged message");
    const auto public_tag = a.value();   // no key in it
    EXPECT_FALSE(a.verify(public_tag));
    EXPECT_FALSE(a.verify(b.value()));
    EXPECT_FALSE(a.verify(sgcl::span<const std::byte>()));
    M c(text_bytes("other"));
    c = std::move(b);
    EXPECT_FALSE(b.verify(b.value()));
    EXPECT_TRUE(c.verify(c.value()));
    // assigned again, and a clone of a keyed one, verify as before
    a = M(text_bytes("a key"));
    a.update("a forged message");
    EXPECT_TRUE(a.verify(a.value()));
    EXPECT_FALSE(a.verify(public_tag));
    M d = c.clone();
    EXPECT_TRUE(d.verify(c.value()));
}

// RFC 5869 appendix A, all seven: cases 1–3 (SHA-256), 4–7 (SHA-1; 7
// with the salt left out, which is an empty one here)
TEST(Crypto_Hkdf, Rfc5869) {
    struct Case {
        bool sha1;
        bytes_t ikm, salt, info;
        size_t length;
        const char *prk, *okm;
    };
    auto range = [](int from, int to) {
        bytes_t v;
        for (int i = from; i < to; ++i) {
            v.push_back((unsigned char)i);
        }
        return v;
    };
    const Case cases[] = {
        {false, repeat(0x0b, 22), range(0, 13), range(0xf0, 0xfa), 42,
         "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5",
         "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865"},
        {false, range(0, 0x50), range(0x60, 0xb0), range(0xb0, 0x100), 82,
         "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244",
         "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c59045a99cac7827271cb41c65e590e09da3275600c2f09b8367793a9aca3db71cc30c58179ec3e87c14c01d5c1f3434f1d87"},
        {false, repeat(0x0b, 22), {}, {}, 42,
         "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04",
         "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"},
        {true, repeat(0x0b, 11), range(0, 13), range(0xf0, 0xfa), 42,
         "9b6c18c432a7bf8f0e71c8eb88f4b30baa2ba243",
         "085a01ea1b10f36933068b56efa5ad81a4f14b822f5b091568a9cdd4f155fda2c22e422478d305f3f896"},
        {true, range(0, 0x50), range(0x60, 0xb0), range(0xb0, 0x100), 82,
         "8adae09a2a307059478d309b26c4115a224cfaf6",
         "0bd770a74d1160f7c9f12cd5912a06ebff6adcae899d92191fe4305673ba2ffe8fa3f1a4e5ad79f3f334b3b202b2173c486ea37ce3d397ed034c7f9dfeb15c5e927336d0441f4c4300e2cff0d0900b52d3b4"},
        {true, repeat(0x0b, 22), {}, {}, 42,
         "da8c8a73c7fa77288ec6f5e7c297786aa0d32d01",
         "0ac1af7002b3d761d1e55298da9d0506b9ae52057220a306e07b6b87e8df21d0ea00033de03984d34918"},
        {true, repeat(0x0c, 22), {}, {}, 42,
         "2adccada18779e7c2077ad2eb19d3f3e731385dd",
         "2c91117204d745f3500d636a62f64f0ab3bae548aa53d423b0d1f27ebba6f5e5673a081d70cce7acfc48"},
    };
    int n = 0;
    for (const Case& c : cases) {
        SCOPED_TRACE("case " + std::to_string(++n));
        if (c.sha1) {
            using K = crypto::hkdf<crypto::sha1>;
            auto prk = K::extract(view(c.salt), view(c.ikm));
            EXPECT_EQ(hex(prk.bytes()), c.prk);
            EXPECT_EQ(hex(K::expand(prk, view(c.info), c.length)), c.okm);
            EXPECT_EQ(hex(K::derive(view(c.salt), view(c.ikm), view(c.info), c.length)), c.okm);
        } else {
            using K = crypto::hkdf_sha256;
            auto prk = K::extract(view(c.salt), view(c.ikm));
            EXPECT_EQ(hex(prk.bytes()), c.prk);
            EXPECT_EQ(hex(K::expand(prk, view(c.info), c.length)), c.okm);
            EXPECT_EQ(hex(K::expand(prk.bytes(), view(c.info), c.length)), c.okm);   // the PRK as bytes
            EXPECT_EQ(hex(K::derive(view(c.salt), view(c.ikm), view(c.info), c.length)), c.okm);
            bytes_t out(c.length);
            K::derive_to(out_view(out), view(c.salt), view(c.ikm), view(c.info));
            EXPECT_EQ(hex(out), c.okm);
        }
    }
}

template<class H>
void hkdf_against_openssl() {
    using K = crypto::hkdf<H>;
    random_source r(12);
    for (int i = 0; i < 300; ++i) {
        bytes_t salt = r.bytes(r.below(3) == 0 ? 0 : r.below(200));
        bytes_t ikm = r.bytes(r.below(300));
        bytes_t info = r.bytes(r.below(3) == 0 ? 0 : r.below(300));
        size_t n = i < 8 ? size_t(i) : 1 + r.below(K::max_size);
        ASSERT_EQ(hex(K::derive(view(salt), view(ikm), view(info), n)), hex(ossl_hkdf<H>(salt, ikm, info, n)))
            << "salt " << salt.size() << " ikm " << ikm.size() << " info " << info.size() << " n " << n;
    }
    // the most one PRK gives, and one byte past it
    bytes_t ikm = r.bytes(32);
    EXPECT_EQ(hex(K::derive(text_bytes(""), view(ikm), text_bytes("x"), K::max_size)), hex(ossl_hkdf<H>({}, ikm, text("x"), K::max_size)));
    EXPECT_THROW((void)K::derive(text_bytes(""), view(ikm), text_bytes("x"), K::max_size + 1), std::invalid_argument);
    auto prk = K::extract(text_bytes("salt"), view(ikm));
    bytes_t big(K::max_size + 1);
    EXPECT_THROW(K::expand_to(out_view(big), prk, text_bytes("x")), std::invalid_argument);
}

TEST(Crypto_Hkdf, AgainstOpenSsl) {
    hkdf_against_openssl<crypto::sha256>();
    hkdf_against_openssl<crypto::sha1>();
    hkdf_against_openssl<crypto::sha384>();
    hkdf_against_openssl<crypto::sha512>();
    hkdf_against_openssl<crypto::sha3_256>();
}

TEST(Crypto_Hkdf, ThePrkIsASecret) {
    using K = crypto::hkdf_sha256;
    using P = K::prk;
    static_assert(!std::is_copy_constructible_v<P>);
    static_assert(!std::is_copy_assignable_v<P>);
    P a = K::extract(text_bytes("salt"), text_bytes("input keying material"));
    std::string bytes = hex(a.bytes());
    P b(std::move(a));
    EXPECT_TRUE(all_zero(a));
    EXPECT_EQ(hex(b.bytes()), bytes);
    P c = b.clone();
    EXPECT_EQ(hex(c.bytes()), bytes);

    alignas(P) unsigned char storage[sizeof(P)];
    P* p = new (storage) P(K::extract(text_bytes("salt"), text_bytes("ikm")));
    EXPECT_FALSE(all_zero(*p));
    p->~P();
    for (unsigned char x : storage) {
        ASSERT_EQ(x, 0);
    }
}

// pbkdf2<H> takes the digests hmac and hkdf take, by the same requires
// clause: a type that is not one is no pbkdf2<H> at all (a constraint a
// requires-expression sees), not a class that fails inside its body
namespace {
    template<class H>
    concept pbkdf2_of = requires { typename crypto::pbkdf2<H>; };
}
static_assert(pbkdf2_of<crypto::sha1> && pbkdf2_of<crypto::sha256> && pbkdf2_of<crypto::sha3_512>);
static_assert(!pbkdf2_of<int> && !pbkdf2_of<crypto::hmac<crypto::sha256>> && !pbkdf2_of<crypto::shake256>);

// RFC 6070 (HMAC-SHA1; the case of 16 777 216 iterations is left to a
// Release build) and RFC 7914 §11 (HMAC-SHA256)
TEST(Crypto_Pbkdf2, Rfc6070AndRfc7914) {
    using P1 = crypto::pbkdf2<crypto::sha1>;
    EXPECT_EQ(hex(P1::derive(crypto::secret_text("password").as_span(), text_bytes("salt"), 1, 20)), "0c60c80f961f0e71f3a9b524af6012062fe037a6");
    EXPECT_EQ(hex(P1::derive(crypto::secret_text("password").as_span(), text_bytes("salt"), 2, 20)), "ea6c014dc72d6f8ccd1ed92ace1d41f0d8de8957");
    EXPECT_EQ(hex(P1::derive(crypto::secret_text("password").as_span(), text_bytes("salt"), 4096, 20)), "4b007901b765489abead49d926f721d065a429c1");
    EXPECT_EQ(hex(P1::derive(crypto::secret_text("passwordPASSWORDpassword").as_span(), text_bytes("saltSALTsaltSALTsaltSALTsaltSALTsalt"), 4096, 25)),
              "3d2eec4fe41c849b80c8d83662c0e44a8b291a964cf2f07038");
    EXPECT_EQ(hex(P1::derive(view(text(std::string("pass\0word", 9))), view(text(std::string("sa\0lt", 5))), 4096, 16)),
              "56fa6aa75548099dcc37d7f03425e0c3");
#if defined(NDEBUG)
    EXPECT_EQ(hex(P1::derive(crypto::secret_text("password").as_span(), text_bytes("salt"), 16777216, 20)), "eefe3d61cd4da4e4e9945b3d6ba2158c2634e984");
#endif
    using P256 = crypto::pbkdf2<crypto::sha256>;
    EXPECT_EQ(hex(P256::derive(crypto::secret_text("passwd").as_span(), text_bytes("salt"), 1, 64)),
              "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    EXPECT_EQ(hex(P256::derive(crypto::secret_text("Password").as_span(), text_bytes("NaCl"), 80000, 64)),
              "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56a1d425a1225833549adb841b51c9b3176a272bdebba1d078478f62b397f33c8d");
    bytes_t out(64);
    P256::derive_to(out_view(out), crypto::secret_text("passwd").as_span(), text_bytes("salt"), 1);
    EXPECT_EQ(hex(out), "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc49ca9cccf179b645991664b39d77ef317c71b845b1e30bd509112041d3a19783");
    EXPECT_THROW((void)P256::derive(crypto::secret_text("p").as_span(), text_bytes("s"), 0, 32), std::invalid_argument);
    EXPECT_EQ(P256::derive(crypto::secret_text("p").as_span(), text_bytes("s"), 1, 0).size(), 0u);
}

template<class H>
void pbkdf2_against_openssl() {
    random_source r(13);
    for (int i = 0; i < 60; ++i) {
        bytes_t password = r.bytes(r.below(200));
        bytes_t salt = r.bytes(r.below(100));
        uint32_t iterations = 1 + uint32_t(r.below(i < 50 ? 20 : 2000));
        size_t n = r.below(3 * H::digest_size + 5);
        ASSERT_EQ(hex(crypto::pbkdf2<H>::derive(view(password), view(salt), iterations, n)),
                  hex(ossl_pbkdf2<H>(password, salt, iterations, n)))
            << "password " << password.size() << " salt " << salt.size() << " iterations " << iterations << " n " << n;
    }
}

TEST(Crypto_Pbkdf2, AgainstOpenSsl) {
    pbkdf2_against_openssl<crypto::sha1>();
    pbkdf2_against_openssl<crypto::sha256>();
    pbkdf2_against_openssl<crypto::sha512>();
    pbkdf2_against_openssl<crypto::sha3_256>();
}

// --- Wycheproof ----------------------------------------------------------------

namespace {
    // A Wycheproof file of testvectors_v1, parsed, or null when absent
    optional<sgcl::encoding::json> wycheproof(const char* name) {
        const char* home = std::getenv("HOME");
        if (!home) {
            return nullopt;
        }
        std::ifstream in(std::string(home) + "/Programming/oracles/wycheproof/testvectors_v1/" + name);
        if (!in) {
            return nullopt;
        }
        std::stringstream s;
        s << in.rdbuf();
        auto doc = sgcl::encoding::json::parse(sgcl::string(s.str()));
        if (!doc) {
            ADD_FAILURE() << name << ": " << std::string(doc.error().message().data(), doc.error().message().size());
            return nullopt;
        }
        return *doc;
    }

    std::string field(const sgcl::encoding::json& v, const char* key) {
        auto s = exact_string(v[sgcl::string(key)]);
        return s ? std::string(s->data(), s->size()) : std::string();
    }
}

// HMAC, HKDF and PBKDF2 over Wycheproof's vectors, when they are on disk:
// the files are named by the digest; a "valid" case must give the tag, an
// "invalid" one must not (a tag cut to tagSize is compared by its prefix)
template<class H>
void wycheproof_hmac(const char* file) {
    auto doc = wycheproof(file);
    if (!doc) {
        GTEST_SKIP() << file << " not on disk";
    }
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        size_t tag_bits = size_t(exact_int(group["tagSize"]).value_or(0));
        for (auto& t : group["tests"].elements()) {
            bytes_t key = unhex(field(t, "key")), msg = unhex(field(t, "msg"));
            std::string tag = field(t, "tag");
            std::string mine = mac<H>(key, msg).substr(0, tag_bits / 4);
            bool valid = field(t, "result") == "valid";
            EXPECT_EQ(mine == tag, valid) << file << " tcId " << exact_int(t["tcId"]).value_or(0);
            ++cases;
        }
    }
    EXPECT_GT(cases, 0u);
}

TEST(Crypto_Wycheproof, Hmac) {
    wycheproof_hmac<crypto::sha256>("hmac_sha256_test.json");
    wycheproof_hmac<crypto::sha512>("hmac_sha512_test.json");
    wycheproof_hmac<crypto::sha3_256>("hmac_sha3_256_test.json");
}

template<class H>
void wycheproof_hkdf(const char* file) {
    auto doc = wycheproof(file);
    if (!doc) {
        GTEST_SKIP() << file << " not on disk";
    }
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        for (auto& t : group["tests"].elements()) {
            size_t n = size_t(exact_int(t["size"]).value_or(0));
            bool valid = field(t, "result") == "valid";
            int id = int(exact_int(t["tcId"]).value_or(0));
            if (n > crypto::hkdf<H>::max_size) {
                EXPECT_FALSE(valid) << file << " tcId " << id;
                EXPECT_THROW((void)crypto::hkdf<H>::derive(view(unhex(field(t, "salt"))), view(unhex(field(t, "ikm"))),
                                                           view(unhex(field(t, "info"))), n),
                             std::invalid_argument);
            } else {
                auto okm = crypto::hkdf<H>::derive(view(unhex(field(t, "salt"))), view(unhex(field(t, "ikm"))),
                                                   view(unhex(field(t, "info"))), n);
                EXPECT_EQ(hex(okm) == field(t, "okm"), valid) << file << " tcId " << id;
            }
            ++cases;
        }
    }
    EXPECT_GT(cases, 0u);
}

TEST(Crypto_Wycheproof, Hkdf) {
    wycheproof_hkdf<crypto::sha256>("hkdf_sha256_test.json");
    wycheproof_hkdf<crypto::sha512>("hkdf_sha512_test.json");
}

template<class H>
void wycheproof_pbkdf2(const char* file) {
    auto doc = wycheproof(file);
    if (!doc) {
        GTEST_SKIP() << file << " not on disk";
    }
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        for (auto& t : group["tests"].elements()) {
            uint32_t iterations = uint32_t(exact_int(t["iterationCount"]).value_or(0));
            size_t n = size_t(exact_int(t["dkLen"]).value_or(0));
            bool valid = field(t, "result") == "valid";
            if (iterations == 0) {
                EXPECT_FALSE(valid);
                continue;
            }
            auto dk = crypto::pbkdf2<H>::derive(view(unhex(field(t, "password"))), view(unhex(field(t, "salt"))), iterations, n);
            EXPECT_EQ(hex(dk) == field(t, "dk"), valid) << file << " tcId " << exact_int(t["tcId"]).value_or(0);
            ++cases;
        }
    }
    EXPECT_GT(cases, 0u);
}

TEST(Crypto_Wycheproof, Pbkdf2) {
    wycheproof_pbkdf2<crypto::sha256>("pbkdf2_hmacsha256_test.json");
    wycheproof_pbkdf2<crypto::sha512>("pbkdf2_hmacsha512_test.json");
}

// Keys, salts, passwords, messages and labels that a call only reads are
// parameters of span<const byte> (DESIGN 826): text comes as its bytes, by
// as_span() of a string or a text slice or by text_bytes of a view, and raw
// arrays through std::as_bytes, each giving what the same bytes give. A
// literal and a string are no bytes without that word
TEST(Crypto_TextAsBytes, EveryFormGivesTheSameBytes) {
    sgcl::string key = "key";
    std::string_view key_view = "key";
    const unsigned char key_raw[] = {'k', 'e', 'y'};
    std::array<uint8_t, 3> key_array = {'k', 'e', 'y'};
    sgcl::string message = "The quick brown fox";
    auto expected = hex(crypto::hmac<crypto::sha256>::of(view(std::string("The quick brown fox")), view(std::string("key"))));
    EXPECT_EQ(hex(crypto::hmac<crypto::sha256>::of(message.as_span(), key.as_span())), expected);
    EXPECT_EQ(hex(crypto::hmac<crypto::sha256>::of(text_bytes("The quick brown fox"), text_bytes("key"))), expected);
    EXPECT_EQ(hex(crypto::hmac<crypto::sha256>::of(message.as_slice().as_span(), text_bytes(key_view))), expected);
    EXPECT_EQ(hex(crypto::hmac<crypto::sha256>::of(message.as_span(), std::as_bytes(std::span(key_raw)))), expected);
    EXPECT_EQ(hex(crypto::hmac<crypto::sha256>::of(message.as_span(), std::as_bytes(std::span(key_array)))), expected);
    static_assert(!std::is_convertible_v<const sgcl::string&, sgcl::span<const sgcl::byte>>);
    static_assert(!std::is_convertible_v<const char (&)[4], sgcl::span<const sgcl::byte>>);
    crypto::hmac<crypto::sha256> mac(key.as_span());
    mac.update(message);
    EXPECT_EQ(hex(mac.value()), expected);
    using K = crypto::hkdf<crypto::sha256>;
    EXPECT_EQ(hex(K::derive(text_bytes("salt"), text_bytes("secret"), text_bytes("info"), 32)),
              hex(K::derive(sgcl::string("salt").as_span(), sgcl::string("secret").as_span(), sgcl::string("info").as_span(), 32)));
    using P = crypto::pbkdf2<crypto::sha256>;
    const crypto::secret_text password("passwd");
    EXPECT_EQ(hex(P::derive(password.as_span(), text_bytes("salt"), 1, 32)), hex(P::derive(crypto::secret_text("passwd").as_span(), text_bytes("salt"), 1, 32)));
    EXPECT_EQ(hex(crypto::digest(crypto::hash_id::sha256, message.as_span())), hex(crypto::sha256::of("The quick brown fox")));
    EXPECT_EQ(hex(crypto::shake128::of(message.as_span(), 16)), hex(crypto::shake128::of(text_bytes("The quick brown fox"), 16)));
    auto k = crypto::ed25519::private_key::generate();
    auto signature = k.sign(message.as_span());
    EXPECT_TRUE(k.public_key().verify(text_bytes("The quick brown fox"), signature));
    EXPECT_FALSE(k.public_key().verify(text_bytes("The quick brown fax"), signature));
}

#if defined(SGCL_TEST_STACK_WORDS) && defined(__aarch64__)
// The search's own error kept out (DESIGN 753, 754): a word the caller holds
// in a callee-saved register is not counted as left by the call. Every
// prologue saves the callee-saved registers its function uses in its frame,
// whatever they hold (AAPCS64: x19-x28 are preserved by the callee),
// so a test body that keeps a word of its expected set in one across the
// call has it copied below by the calls' prologues; Homebrew clang 23.1.2
// kept the last inserted word in x26 (HMAC) and x27 (AES), and the search
// counted it as the library's. Here a known word is planted in all ten of
// x19-x28 for one call: the planting, the call and the zeroing after it in
// one asm statement, so that no compiler moves the word out of them between
// the planting and the call. The callee below is saves_registers, whose asm
// statement clobbers x19-x28 and so makes its prologue save all ten (a stand-in
// for a library prologue). Called directly, its frame holds the word ten
// times, once per register: the planting works and the search finds it.
// Called through stack_search::call_below, nothing of it is found: with an
// empty lambda (call_below's own frame saves none of the caller's
// registers) and with a lambda that calls saves_registers (call_below runs
// it with x19-x28 zeroed, os::hidden_call, and keeps the caller's values
// only inverted). With the call_below of before DESIGN 754 (the lambda
// called in a plain frame) the last count is ten, under Homebrew clang
// 23.1.2.
namespace {
    constexpr uint64_t planted_word = 0x9e3779b97f4a7c15ull;   // its inverse is another word

    SGCL_NOINLINE void saves_registers() {
        __asm__ __volatile__("" : : : "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28");
    }

    // fn(arg) with x19-x28 = word for the call and zero after it
    SGCL_NOINLINE void call_planted(uintptr_t fn, const void* arg, uint64_t word) {
        register uintptr_t x0 __asm__("x0") = reinterpret_cast<uintptr_t>(arg);
        register uintptr_t x9 __asm__("x9") = fn;
        register uint64_t x10 __asm__("x10") = word;
        __asm__ __volatile__(
            "mov x19, x10\n" "mov x20, x10\n" "mov x21, x10\n" "mov x22, x10\n" "mov x23, x10\n"
            "mov x24, x10\n" "mov x25, x10\n" "mov x26, x10\n" "mov x27, x10\n" "mov x28, x10\n"
            "blr x9\n"
            "mov x19, xzr\n" "mov x20, xzr\n" "mov x21, xzr\n" "mov x22, xzr\n" "mov x23, xzr\n"
            "mov x24, xzr\n" "mov x25, xzr\n" "mov x26, xzr\n" "mov x27, xzr\n" "mov x28, xzr\n"
            : "+r"(x0), "+r"(x9), "+r"(x10)
            :
            : "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
              "x19", "x20", "x21", "x22", "x23", "x24", "x25", "x26", "x27", "x28", "x30",
              "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10", "v11", "v12", "v13", "v14", "v15",
              "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24", "v25", "v26", "v27", "v28", "v29", "v30", "v31",
              "cc", "memory");
    }

    template<class F>
    uintptr_t call_below_of(const F&) {
        return reinterpret_cast<uintptr_t>(&stack_search::call_below<F>);
    }

    // The copies of the planted word below the caller after fn(arg)
    SGCL_NOINLINE size_t planted_left(uintptr_t fn, const void* arg) {
        const std::set<uint64_t> words = {planted_word};
        stack_search::clear_below();
        call_planted(fn, arg, planted_word);
        return stack_search::found_below(words);
    }
}

TEST(Crypto_StackSearch, TheCallersRegistersAreNotLeftOnTheStack) {
    EXPECT_EQ(planted_left(reinterpret_cast<uintptr_t>(&saves_registers), nullptr), 10u) << "the control: saves_registers called directly";
    const auto empty = [] {};
    EXPECT_EQ(planted_left(call_below_of(empty), &empty), 0u) << "call_below of an empty lambda";
    const auto calls = [] { saves_registers(); };
    EXPECT_EQ(planted_left(call_below_of(calls), &calls), 0u) << "call_below of a lambda whose callee saves x19-x28";
}
#else
TEST(Crypto_StackSearch, TheCallersRegistersAreNotLeftOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer, on arm64 (the planting is arm64 assembly)";
}
#endif

#if defined(SGCL_TEST_STACK_WORDS)
// The key's blocks below the caller (crypto-wipes 1). An HMAC's first two
// blocks are the key XOR ipad and the key XOR opad (RFC 2104 §2), each
// compressed once, in the constructor. A compression that keeps its message
// schedule in memory (the portable roads' sixteen words, the wide x86
// roads' 64 or 80 words with their constants added, MD5's sixteen) leaves
// the last of it in its frame when it returns, and a schedule gives its
// block back: any sixteen consecutive words give the sixteen before them
// (FIPS 180-4 §6.1.2, §6.2.2, §6.4.2), so any window is the key XOR a pad.
// Searched below the caller: every word of the two pads' schedules, and of
// the key's own blocks where it is longer than a block (hashed first,
// RFC 2104 §2), alone and with the step's constant added, after hmac's
// constructor, hmac::of, hkdf's extract (the key as the salt) and expand,
// and pbkdf2 (the key as the password). The schedules are worked out here
// from FIPS 180-4 and RFC 1321, the long key's digest is OpenSSL's.
namespace {
    // Whether word t of a schedule depends on the key, in a block whose
    // bytes [begin, end) do: the block's own words (t < 16) only where they
    // hold one of those bytes (the rest is padding, 0x36 or 0x5c, the 0x80,
    // the length or a public label, words anyone knows, and a word of zeros
    // plus a constant is the constant), every expanded word (t >= 16), which
    // mixes the block's words in
    bool key_dependent(int t, size_t word_size, size_t begin, size_t end) {
        return t >= 16 || (size_t(t) * word_size < end && size_t(t + 1) * word_size > begin);
    }

    template<class H>
    struct KeySchedule;

    // §6.2.2 step 1: W0..W15 the block's words big-endian, then
    // σ1(Wt-2) + Wt-7 + σ0(Wt-15) + Wt-16
    template<>
    struct KeySchedule<crypto::sha256> {
        using Word = uint32_t;

        static void add(std::set<Word>& to, const unsigned char* b, size_t begin, size_t end) {
            uint32_t w[64];
            for (int t = 0; t < 16; ++t) {
                w[t] = crypto::detail::load_be32(b + 4 * t);
            }
            for (int t = 16; t < 64; ++t) {
                const uint32_t s0 = std::rotr(w[t - 15], 7) ^ std::rotr(w[t - 15], 18) ^ (w[t - 15] >> 3);
                const uint32_t s1 = std::rotr(w[t - 2], 17) ^ std::rotr(w[t - 2], 19) ^ (w[t - 2] >> 10);
                w[t] = s1 + w[t - 7] + s0 + w[t - 16];
            }
            for (int t = 0; t < 64; ++t) {
                if (key_dependent(t, 4, begin, end)) {
                    to.insert(w[t]);
                    to.insert(w[t] + crypto::detail::sha256_k[t]);
                }
            }
        }

        static void store_length(unsigned char* end, uint64_t bits) {
            crypto::detail::store_be64(end - 8, bits);
        }
    };

    // §6.4.2 step 1, eighty 64-bit words: σ0 = ROTR1 ^ ROTR8 ^ SHR7, σ1 =
    // ROTR19 ^ ROTR61 ^ SHR6
    template<>
    struct KeySchedule<crypto::sha512> {
        using Word = uint64_t;

        static void add(std::set<Word>& to, const unsigned char* b, size_t begin, size_t end) {
            uint64_t w[80];
            for (int t = 0; t < 16; ++t) {
                w[t] = crypto::detail::load_be64(b + 8 * t);
            }
            for (int t = 16; t < 80; ++t) {
                const uint64_t s0 = std::rotr(w[t - 15], 1) ^ std::rotr(w[t - 15], 8) ^ (w[t - 15] >> 7);
                const uint64_t s1 = std::rotr(w[t - 2], 19) ^ std::rotr(w[t - 2], 61) ^ (w[t - 2] >> 6);
                w[t] = s1 + w[t - 7] + s0 + w[t - 16];
            }
            for (int t = 0; t < 80; ++t) {
                if (key_dependent(t, 8, begin, end)) {
                    to.insert(w[t]);
                    to.insert(w[t] + crypto::detail::sha512_k[t]);
                }
            }
        }

        static void store_length(unsigned char* end, uint64_t bits) {
            crypto::detail::store_be64(end - 8, bits);   // the 128-bit field's upper half stays zero
        }
    };

    // §6.1.2 step 1: ROTL1(Wt-3 ^ Wt-8 ^ Wt-14 ^ Wt-16); the constants of
    // §4.2.1, one for each twenty steps
    template<>
    struct KeySchedule<crypto::sha1> {
        using Word = uint32_t;

        static void add(std::set<Word>& to, const unsigned char* b, size_t begin, size_t end) {
            static constexpr uint32_t k[4] = {0x5a827999u, 0x6ed9eba1u, 0x8f1bbcdcu, 0xca62c1d6u};
            uint32_t w[80];
            for (int t = 0; t < 16; ++t) {
                w[t] = crypto::detail::load_be32(b + 4 * t);
            }
            for (int t = 16; t < 80; ++t) {
                w[t] = std::rotl(w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16], 1);
            }
            for (int t = 0; t < 80; ++t) {
                if (key_dependent(t, 4, begin, end)) {
                    to.insert(w[t]);
                    to.insert(w[t] + k[t / 20]);
                }
            }
        }

        static void store_length(unsigned char* end, uint64_t bits) {
            crypto::detail::store_be64(end - 8, bits);
        }
    };

    // RFC 1321 §3.4: the block's sixteen words little-endian, the same
    // words in every round; the length little-endian (§3.2)
    template<>
    struct KeySchedule<crypto::md5> {
        using Word = uint32_t;

        static void add(std::set<Word>& to, const unsigned char* b, size_t begin, size_t end) {
            for (int i = 0; i < 16; ++i) {
                if (key_dependent(i, 4, begin, end)) {
                    to.insert(crypto::detail::load_le32(b + 4 * i));
                }
            }
        }

        static void store_length(unsigned char* end, uint64_t bits) {
            crypto::detail::store_le64(end - 8, bits);
        }
    };

    // The words of every block an hmac<H> under key compresses before its
    // message: the key's own blocks when it is longer than a block (here one
    // whole block and a tail that leaves room for the padding), then the two
    // pads of what the key gives
    template<class H>
    std::set<typename KeySchedule<H>::Word> key_schedule_words(const bytes_t& key) {
        constexpr size_t block = H::block_size;
        std::set<typename KeySchedule<H>::Word> words;
        bytes_t k(block, 0);
        size_t secret = key.size();
        if (key.size() > block) {
            const size_t tail = key.size() - block;
            KeySchedule<H>::add(words, key.data(), 0, block);
            bytes_t last(block, 0);
            std::memcpy(last.data(), key.data() + block, tail);
            last[tail] = 0x80;
            KeySchedule<H>::store_length(last.data() + block, uint64_t(key.size()) * 8);
            KeySchedule<H>::add(words, last.data(), 0, tail);
            const bytes_t d = ossl_digest<H>(key.data(), key.size());
            std::memcpy(k.data(), d.data(), d.size());
            secret = d.size();
        } else {
            std::memcpy(k.data(), key.data(), key.size());
        }
        for (unsigned char pad : {0x36, 0x5c}) {
            bytes_t b(block);
            for (size_t i = 0; i < block; ++i) {
                b[i] = k[i] ^ pad;
            }
            KeySchedule<H>::add(words, b.data(), 0, secret);
        }
        return words;
    }

    // DESIGN 588: the roads hmac leaves uncleared by design, which its page
    // documents: MD5's one road (measured: no word left on arm64, so held to
    // 0 there; the others unmeasured), and SHA-512 on x86-64, whose main road
    // (wide, wk[80]) has no instructions to keep it in registers. There the
    // search is printed, not asserted
    template<class H>
    bool residue_documented() {
        if constexpr (std::is_same_v<H, crypto::md5>) {
#if defined(SGCL_CPU_ARM64)
            return false;
#else
            return true;
#endif
        } else if constexpr (std::is_same_v<H, crypto::sha512>) {
#if defined(SGCL_CRYPTO_X86)
            return true;
#else
            return false;
#endif
        } else {
            return false;
        }
    }

    // What one call left: 0 asserted, or printed where the page documents it
    template<class H, class Word, class F>
    void expect_nothing_left(const std::set<Word>& words, const F& f) {
        const size_t found = stack_search::left_by(words, f);
        if (residue_documented<H>()) {
            std::printf("  (documented residue, DESIGN 588: %zu words)\n", found);
        } else {
            EXPECT_EQ(found, 0u);
        }
    }

    template<class H>
    class Crypto_HmacKeyBlocks : public ::testing::Test {};

    using KeyScheduleDigests = ::testing::Types<crypto::sha1, crypto::sha256, crypto::sha512, crypto::md5>;
    TYPED_TEST_SUITE(Crypto_HmacKeyBlocks, KeyScheduleDigests);
}

TYPED_TEST(Crypto_HmacKeyBlocks, NoScheduleWordOfTheKeyIsLeftOnTheStack) {
    using H = TypeParam;
    using Word = typename KeySchedule<H>::Word;
    random_source r(4231);
    for (size_t key_size : {size_t(32), H::block_size + 13}) {
        SCOPED_TRACE(key_size);
        const bytes_t key = r.bytes(key_size), message = r.bytes(3), salt = r.bytes(16), info = r.bytes(5);
        const std::set<Word> words = key_schedule_words<H>(key);
        // the search itself: words of the schedule left in a stack array on
        // purpose are found, but for the top of the region, where the search's
        // own frame saves its registers (up to 96 bytes)
        const size_t planted = std::min(words.size(), size_t(64));
        const size_t found = stack_search::left_by(words, [&] {
            Word copy[64] = {};
            auto it = words.begin();
            for (size_t i = 0; i < planted; ++i, ++it) {
                copy[i] = *it;
            }
            __asm__ __volatile__("" : : "r"(copy) : "memory");
        });
        EXPECT_GE(found + 96 / sizeof(Word), planted);
        const auto check = [&](const char* call, const auto& f) {
            SCOPED_TRACE(call);
            expect_nothing_left<H>(words, f);
        };
        check("hmac's constructor", [&] {
            crypto::hmac<H> mac(view(key));
        });
        check("hmac::of", [&] {
            auto tag = crypto::hmac<H>::of(view(message), view(key));
            __asm__ __volatile__("" : : "r"(tag.data()) : "memory");
        });
        check("hkdf extract", [&] {
            auto prk = crypto::hkdf<H>::extract(view(key), view(message));
        });
        check("hkdf expand", [&] {
            auto okm = crypto::hkdf<H>::expand(view(key), view(info), 2 * H::digest_size);
        });
        check("pbkdf2", [&] {
            auto dk = crypto::pbkdf2<H>::derive(view(key), view(salt), 3, H::digest_size + 1);
        });
    }
}

// The message's blocks below the caller (crypto-wipes 3). After the key's
// blocks an HMAC compresses the message's last block (its bytes, the
// padding) and the outer block, the inner digest d and the padding; the tag
// is H(key XOR opad || d). Where the key is public and the output a secret
// (HKDF's extract: the salt is public, the PRK the secret), the outer block's
// schedule left on the stack gives d and so the PRK; expand's inner blocks
// hold the block before, T(i - 1), and PBKDF2's the U before. Searched below
// the caller after each one-shot: the key-dependent schedule words of the
// last inner block and of the outer block of every HMAC the call makes, the
// blocks built from RFC 2104 and RFC 5869/8018 with OpenSSL's HMAC and
// digests (KeySchedule above gives the words)
namespace {
    // The words of the blocks an HMAC under key compresses after its key
    // blocks: the message's blocks with its padding, those that hold some of
    // its bytes [secret_begin, secret), then the outer block, d with its
    // padding (FIPS 180-4 §5.1; RFC 1321 §3.1-3.2)
    template<class H>
    void add_message_blocks(std::set<typename KeySchedule<H>::Word>& words, const bytes_t& key, const bytes_t& message, size_t secret,
                            size_t secret_begin = 0) {
        constexpr size_t block = H::block_size;
        bytes_t k(block, 0);
        if (key.size() > block) {
            const bytes_t d = ossl_digest<H>(key.data(), key.size());
            std::memcpy(k.data(), d.data(), d.size());
        } else if (!key.empty()) {
            std::memcpy(k.data(), key.data(), key.size());
        }
        bytes_t inner(block);
        for (size_t i = 0; i < block; ++i) {
            inner[i] = k[i] ^ 0x36;
        }
        inner.insert(inner.end(), message.begin(), message.end());
        const bytes_t d = ossl_digest<H>(inner.data(), inner.size());
        // the blocks after the first of a stream of block + head.size() bytes
        const auto add = [&](const bytes_t& head, size_t begin_head, size_t secret_head) {
            bytes_t padded = head;
            padded.push_back(0x80);
            while ((block + padded.size()) % block != block - 8) {
                padded.push_back(0);
            }
            padded.resize(padded.size() + 8);
            KeySchedule<H>::store_length(padded.data() + padded.size(), uint64_t(block + head.size()) * 8);
            for (size_t at = 0; at < padded.size(); at += block) {
                const size_t begin = std::max(begin_head, at), end = std::min(secret_head, at + block);
                if (begin < end) {
                    KeySchedule<H>::add(words, padded.data() + at, begin - at, end - at);
                }
            }
        };
        add(message, secret_begin, secret);
        add(d, 0, d.size());
    }
    template<class H>
    class Crypto_HmacMessageBlocks : public ::testing::Test {};

    TYPED_TEST_SUITE(Crypto_HmacMessageBlocks, KeyScheduleDigests);
}

TYPED_TEST(Crypto_HmacMessageBlocks, NoScheduleWordOfAOneShotsSecretIsLeftOnTheStack) {
    using H = TypeParam;
    using Word = typename KeySchedule<H>::Word;
    constexpr size_t size = H::digest_size;
    random_source r(5869);
    const bytes_t salt = r.bytes(32), key = r.bytes(32), password = r.bytes(16), pbkdf2_salt = r.bytes(16);
    constexpr uint32_t iterations = 3;
    const auto check = [&](const char* call, const std::set<Word>& words, const auto& f) {
        SCOPED_TRACE(call);
        expect_nothing_left<H>(words, f);
    };
    // short and long inputs: within the block's room, and past a block
    // (compressed by update before the tag)
    for (size_t length : {size_t(32), H::block_size + 36}) {
        SCOPED_TRACE(length);
        const bytes_t ikm = r.bytes(length), info = r.bytes(length - 27), message = r.bytes(length);
        // HKDF-Extract(salt, IKM) = HMAC(salt, IKM): the IKM secret
        std::set<Word> extract_words;
        add_message_blocks<H>(extract_words, salt, ikm, ikm.size());
        check("hkdf extract", extract_words, [&] {
            auto prk = crypto::hkdf<H>::extract(view(salt), view(ikm));
        });
        // HKDF-Expand(PRK, info, 2 blocks): T(i) = HMAC(PRK, T(i - 1) || info || i),
        // T(i - 1) secret, info and i not
        const bytes_t prk = ossl_hmac<H>(salt, ikm);
        std::set<Word> expand_words;
        bytes_t t;
        for (unsigned char i = 1; i <= 2; ++i) {
            bytes_t m = t;
            m.insert(m.end(), info.begin(), info.end());
            m.push_back(i);
            add_message_blocks<H>(expand_words, prk, m, t.size());
            t = ossl_hmac<H>(prk, m);
        }
        check("hkdf expand", expand_words, [&] {
            auto okm = crypto::hkdf<H>::expand(view(prk), view(info), 2 * size);
        });
        std::set<Word> derive_words = extract_words;
        derive_words.insert(expand_words.begin(), expand_words.end());
        check("hkdf derive", derive_words, [&] {
            auto okm = crypto::hkdf<H>::derive(view(salt), view(ikm), view(info), 2 * size);
        });
        // hmac::of: the message secret (the key may be public, as a salt is)
        std::set<Word> of_words;
        add_message_blocks<H>(of_words, key, message, message.size());
        check("hmac::of", of_words, [&] {
            auto tag = crypto::hmac<H>::of(view(message), view(key));
            __asm__ __volatile__("" : : "r"(tag.data()) : "memory");
        });
        // HPKE's LabeledExtract (RFC 9180 §4): HMAC(salt, "HPKE-v1" ||
        // suite_id || label || IKM), the salt empty as eae_prk and dkp_prk
        // have it (§4.1, §7.1.3), the IKM (a DH secret) secret
        if constexpr (std::is_same_v<H, crypto::sha256> || std::is_same_v<H, crypto::sha512>) {
            const unsigned char suite[5] = {'K', 'E', 'M', 0x00, 0x20};
            const std::string label = "eae_prk";
            bytes_t labeled = text("HPKE-v1");
            labeled.insert(labeled.end(), suite, suite + 5);
            labeled.insert(labeled.end(), label.begin(), label.end());
            const size_t ikm_at = labeled.size();
            labeled.insert(labeled.end(), ikm.begin(), ikm.end());
            std::set<Word> hpke_words;
            add_message_blocks<H>(hpke_words, bytes_t(), labeled, labeled.size(), ikm_at);
            const auto kdf = std::is_same_v<H, crypto::sha256> ? crypto::detail::HpkeKdfId::hkdf_sha256 : crypto::detail::HpkeKdfId::hkdf_sha512;
            check("hpke extract", hpke_words, [&] {
                unsigned char prk[H::digest_size];
                crypto::detail::hpke_extract(kdf, prk, sgcl::slice<const byte>(), view(suite, 5), label, view(ikm));
                crypto::detail::secure_zero(prk, sizeof prk);
            });
        }
    }
    // PBKDF2's first block (RFC 8018 §5.2): U1 = HMAC(P, S || INT(1)) (S
    // public), Uj = HMAC(P, Uj-1)
    std::set<Word> pbkdf2_words;
    bytes_t u = pbkdf2_salt;
    u.insert(u.end(), {0, 0, 0, 1});
    for (uint32_t j = 0; j < iterations; ++j) {
        add_message_blocks<H>(pbkdf2_words, password, u, j == 0 ? 0 : u.size());
        u = ossl_hmac<H>(password, u);
    }
    check("pbkdf2", pbkdf2_words, [&] {
        auto dk = crypto::pbkdf2<H>::derive(view(password), view(pbkdf2_salt), iterations, size);
    });
}
#else
TEST(Crypto_HmacKeyBlocks, NoScheduleWordOfTheKeyIsLeftOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer";
}

TEST(Crypto_HmacMessageBlocks, NoScheduleWordOfAOneShotsSecretIsLeftOnTheStack) {
    GTEST_SKIP() << "searched only in an optimized build without a sanitizer";
}
#endif

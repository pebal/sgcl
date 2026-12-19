//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Ed448 and X448 (sgcl/crypto/ed448.h, x448.h): Wycheproof's ed448, x448,
// x448_asn and x448_pem files (every vector; "acceptable" X448 cases either
// give the listed secret or are refused as the all-zero one), OpenSSL 3 as
// the oracle (EVP_PKEY_ED448 and EVP_PKEY_X448: public keys, signatures with
// and without a context, Ed448ph, shared secrets, the DER forms), RFC 7748
// §5.2's iterated X448 computed by OpenSSL's derive, the strict decoding
// (non-canonical y, the last byte's unused bits, S >= L), every bit of a
// signature, the contract (lengths, contexts, moves).
#include <tests/crypto/curve25519_common.h>
#include <tests/encoding/document_values.h>

#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/pem.h>

#include <openssl/core_names.h>
#include <openssl/params.h>

using namespace curve_test;
namespace ed448 = sgcl::crypto::ed448;
namespace x448 = sgcl::crypto::x448;

namespace {
    struct key_ptr {
        EVP_PKEY* p;
        explicit key_ptr(EVP_PKEY* k) : p(k) {}
        ~key_ptr() { EVP_PKEY_free(p); }
        key_ptr(const key_ptr&) = delete;
        key_ptr& operator=(const key_ptr&) = delete;
    };

    bytes_t raw_public(EVP_PKEY* k, size_t size) {
        bytes_t out(size);
        size_t n = size;
        if (EVP_PKEY_get_raw_public_key(k, out.data(), &n) != 1 || n != size) {
            throw std::runtime_error("EVP_PKEY_get_raw_public_key");
        }
        return out;
    }

    bytes_t ossl_ed448_public(const bytes_t& seed) {
        key_ptr a(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED448, nullptr, seed.data(), 57));
        return raw_public(a.p, 57);
    }

    bytes_t ossl_x448_public(const bytes_t& priv) {
        key_ptr a(EVP_PKEY_new_raw_private_key(EVP_PKEY_X448, nullptr, priv.data(), 56));
        return raw_public(a.p, 56);
    }

    // X448 by OpenSSL, or empty when it refuses (the all-zero result)
    bytes_t ossl_x448(const bytes_t& priv, const bytes_t& pub) {
        key_ptr a(EVP_PKEY_new_raw_private_key(EVP_PKEY_X448, nullptr, priv.data(), 56));
        key_ptr b(EVP_PKEY_new_raw_public_key(EVP_PKEY_X448, nullptr, pub.data(), 56));
        EVP_PKEY_CTX* c = EVP_PKEY_CTX_new(a.p, nullptr);
        bytes_t out(56);
        size_t n = 56;
        bool ok = EVP_PKEY_derive_init(c) == 1 && EVP_PKEY_derive_set_peer(c, b.p) == 1 && EVP_PKEY_derive(c, out.data(), &n) == 1 && n == 56;
        EVP_PKEY_CTX_free(c);
        return ok ? out : bytes_t();
    }

    // The instance ("Ed448" or "Ed448ph") and the context through the
    // signature's parameters
    std::vector<OSSL_PARAM> ed_params(const bytes_t& context, bool ph) {
        std::vector<OSSL_PARAM> p;
        p.push_back(OSSL_PARAM_construct_utf8_string(OSSL_SIGNATURE_PARAM_INSTANCE, const_cast<char*>(ph ? "Ed448ph" : "Ed448"), 0));
        if (!context.empty()) {
            p.push_back(OSSL_PARAM_construct_octet_string(OSSL_SIGNATURE_PARAM_CONTEXT_STRING, const_cast<unsigned char*>(context.data()), context.size()));
        }
        p.push_back(OSSL_PARAM_construct_end());
        return p;
    }

    bytes_t ossl_ed448_sign(const bytes_t& seed, const bytes_t& msg, const bytes_t& context = {}, bool ph = false) {
        key_ptr a(EVP_PKEY_new_raw_private_key(EVP_PKEY_ED448, nullptr, seed.data(), 57));
        EVP_MD_CTX* c = EVP_MD_CTX_new();
        bytes_t sig(114);
        size_t n = 114;
        static const unsigned char none = 0;
        auto params = ed_params(context, ph);
        bool ok = EVP_DigestSignInit_ex(c, nullptr, nullptr, nullptr, nullptr, a.p, params.data()) == 1
               && EVP_DigestSign(c, sig.data(), &n, msg.empty() ? &none : msg.data(), msg.size()) == 1;
        EVP_MD_CTX_free(c);
        if (!ok) {
            throw std::runtime_error("EVP_DigestSign");
        }
        return sig;
    }

    bool ossl_ed448_verify(const bytes_t& pub, const bytes_t& msg, const bytes_t& sig, const bytes_t& context = {}, bool ph = false) {
        key_ptr a(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED448, nullptr, pub.data(), pub.size()));
        if (!a.p) {
            return false;
        }
        EVP_MD_CTX* c = EVP_MD_CTX_new();
        static const unsigned char none = 0;
        auto params = ed_params(context, ph);
        bool ok = EVP_DigestVerifyInit_ex(c, nullptr, nullptr, nullptr, nullptr, a.p, params.data()) == 1
               && EVP_DigestVerify(c, sig.data(), sig.size(), msg.empty() ? &none : msg.data(), msg.size()) == 1;
        EVP_MD_CTX_free(c);
        return ok;
    }

    bytes_t ossl_pkix_der(int type, const bytes_t& pub) {
        key_ptr a(EVP_PKEY_new_raw_public_key(type, nullptr, pub.data(), pub.size()));
        unsigned char* p = nullptr;
        int n = i2d_PUBKEY(a.p, &p);
        bytes_t out(p, p + n);
        OPENSSL_free(p);
        return out;
    }

    bytes_t ossl_pkcs8_der(int type, const bytes_t& priv) {
        key_ptr a(EVP_PKEY_new_raw_private_key(type, nullptr, priv.data(), priv.size()));
        PKCS8_PRIV_KEY_INFO* info = EVP_PKEY2PKCS8(a.p);
        unsigned char* p = nullptr;
        int n = i2d_PKCS8_PRIV_KEY_INFO(info, &p);
        bytes_t out(p, p + n);
        OPENSSL_free(p);
        PKCS8_PRIV_KEY_INFO_free(info);
        return out;
    }

    ed448::private_key ed_key(const bytes_t& seed) {
        return std::move(*ed448::private_key::from_seed(view(seed)));
    }

    x448::private_key x_key(const bytes_t& priv) {
        return std::move(*x448::private_key::from_bytes(view(priv)));
    }

    bool ed_verify(const bytes_t& pub, const bytes_t& msg, const bytes_t& sig) {
        auto k = ed448::public_key::from_bytes(view(pub));
        return k && k->verify(view(msg), view(sig));
    }

    std::string field(const sgcl::encoding::json& v, const char* key) {
        auto s = exact_string(v[sgcl::string(key)]);
        return s ? std::string(s->data(), s->size()) : std::string();
    }

    // The X448 cases of Wycheproof on a pair already read: a valid case gives
    // the listed secret; an acceptable one the listed secret or a refusal
    // where that secret is all zeros; an invalid one never the secret
    void x448_case(const optional<x448::private_key>& k, const optional<x448::public_key>& pub, const std::string& shared,
                   const std::string& result, const std::string& id) {
        if (!k || !pub) {
            EXPECT_EQ(result, "invalid") << id;
            return;
        }
        auto s = k->shared_secret(*pub);
        const bool zero = shared == std::string(112, '0');
        if (result == "valid") {
            ASSERT_TRUE(s.has_value()) << id;
            EXPECT_EQ(hex(*s), shared) << id;
        } else if (result == "acceptable") {
            if (zero) {
                EXPECT_FALSE(s.has_value()) << id;
            } else {
                ASSERT_TRUE(s.has_value()) << id;
                EXPECT_EQ(hex(*s), shared) << id;
            }
        } else {
            EXPECT_TRUE(!s.has_value() || hex(*s) != shared) << id;
        }
    }
}

// --- Wycheproof ---------------------------------------------------------------

TEST(Crypto_Ed448, Wycheproof) {
    auto text = oracle_file("wycheproof/testvectors_v1/ed448_test.json");
    if (!text) {
        GTEST_SKIP() << "ed448_test.json not on disk";
    }
    auto doc = sgcl::encoding::json::parse(sgcl::string(*text));
    ASSERT_TRUE(doc.has_value());
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        bytes_t pub = unhex(field(group["publicKey"], "pk"));
        // the group's key as DER reads to the same key
        bytes_t der = unhex(field(group, "publicKeyDer"));
        auto k = ed448::public_key::from_pkix_der(view(der));
        ASSERT_TRUE(k.has_value());
        EXPECT_EQ(hex(k->bytes()), hex(pub));
        EXPECT_EQ(hex(k->to_pkix_der()), hex(der));
        for (auto& t : group["tests"].elements()) {
            bytes_t msg = unhex(field(t, "msg")), sig = unhex(field(t, "sig"));
            std::string result = field(t, "result");
            EXPECT_EQ(ed_verify(pub, msg, sig), result == "valid") << field(t, "tcId") << " " << field(t, "comment");
            ++cases;
        }
    }
    EXPECT_EQ(cases, 87u);
}

TEST(Crypto_X448, Wycheproof) {
    auto text = oracle_file("wycheproof/testvectors_v1/x448_test.json");
    if (!text) {
        GTEST_SKIP() << "x448_test.json not on disk";
    }
    auto doc = sgcl::encoding::json::parse(sgcl::string(*text));
    ASSERT_TRUE(doc.has_value());
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        for (auto& t : group["tests"].elements()) {
            bytes_t priv = unhex(field(t, "private")), pub = unhex(field(t, "public"));
            optional<x448::private_key> k;
            if (auto r = x448::private_key::from_bytes(view(priv))) {
                k.emplace(std::move(*r));
            }
            optional<x448::public_key> p;
            if (auto r = x448::public_key::from_bytes(view(pub))) {
                p.emplace(*r);
            }
            x448_case(k, p, field(t, "shared"), field(t, "result"), field(t, "tcId"));
            ++cases;
        }
    }
    EXPECT_EQ(cases, 510u);   // the files' test counts
}

TEST(Crypto_X448, WycheproofAsn) {
    auto text = oracle_file("wycheproof/testvectors_v1/x448_asn_test.json");
    if (!text) {
        GTEST_SKIP() << "x448_asn_test.json not on disk";
    }
    auto doc = sgcl::encoding::json::parse(sgcl::string(*text));
    ASSERT_TRUE(doc.has_value());
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        for (auto& t : group["tests"].elements()) {
            bytes_t priv = unhex(field(t, "private")), pub = unhex(field(t, "public"));
            optional<x448::private_key> k;
            if (auto r = x448::private_key::from_pkcs8_der(view(priv))) {
                k.emplace(std::move(*r));
                // what is read writes itself back (version 0, no attributes)
                EXPECT_EQ(hex(k->to_pkcs8_der()), hex(priv)) << field(t, "tcId");
            }
            optional<x448::public_key> p;
            if (auto r = x448::public_key::from_pkix_der(view(pub))) {
                p.emplace(*r);
                EXPECT_EQ(hex(p->to_pkix_der()), hex(pub)) << field(t, "tcId");
            }
            x448_case(k, p, field(t, "shared"), field(t, "result"), field(t, "tcId"));
            ++cases;
        }
    }
    EXPECT_GT(cases, 500u);
}

TEST(Crypto_X448, WycheproofPem) {
    auto text = oracle_file("wycheproof/testvectors_v1/x448_pem_test.json");
    if (!text) {
        GTEST_SKIP() << "x448_pem_test.json not on disk";
    }
    auto doc = sgcl::encoding::json::parse(sgcl::string(*text));
    ASSERT_TRUE(doc.has_value());
    size_t cases = 0;
    for (auto& group : (*doc)["testGroups"].elements()) {
        for (auto& t : group["tests"].elements()) {
            std::string priv = field(t, "private"), pub = field(t, "public");
            optional<x448::private_key> k;
            if (auto r = x448::private_key::from_pem(view(reinterpret_cast<const unsigned char*>(priv.data()), priv.size()))) {
                k.emplace(std::move(*r));
            }
            optional<x448::public_key> p;
            // a public key's block through encoding's PEM reader (the key
            // reader takes private keys' labels only)
            auto block = sgcl::encoding::pem::parse(sgcl::string(pub));
            if (block && block->type() == "PUBLIC KEY") {
                if (auto r = x448::public_key::from_pkix_der(block->bytes())) {
                    p.emplace(*r);
                }
            }
            x448_case(k, p, field(t, "shared"), field(t, "result"), field(t, "tcId"));
            ++cases;
        }
    }
    EXPECT_EQ(cases, 510u);   // the files' test counts
}

// --- OpenSSL ------------------------------------------------------------------

TEST(Crypto_Ed448, AgainstOpenSsl) {
    random_source r(448);
    for (int i = 0; i < 64; ++i) {
        bytes_t seed = r.bytes(57), msg = r.bytes(size_t(r.g() % 300));
        auto k = ed_key(seed);
        bytes_t pub = to_bytes(k.public_key().bytes());
        ASSERT_EQ(hex(pub), hex(ossl_ed448_public(seed)));
        // pure, with a context of 0, 1, random and 255 bytes, and prehashed
        for (size_t clen : {size_t(0), size_t(1), size_t(r.g() % 256), size_t(255)}) {
            bytes_t context = r.bytes(clen);
            bytes_t sig = to_bytes(k.sign(view(msg), view(context)));
            ASSERT_EQ(hex(sig), hex(ossl_ed448_sign(seed, msg, context))) << clen;
            EXPECT_TRUE(k.public_key().verify(view(msg), view(sig), view(context)));
            EXPECT_TRUE(ossl_ed448_verify(pub, msg, sig, context));
            bytes_t ph = to_bytes(k.sign_prehashed(view(msg), view(context)));
            ASSERT_EQ(hex(ph), hex(ossl_ed448_sign(seed, msg, context, true))) << clen;
            EXPECT_TRUE(k.public_key().verify_prehashed(view(msg), view(ph), view(context)));
            EXPECT_TRUE(ossl_ed448_verify(pub, msg, ph, context, true));
            // a signature of one form is not one of the other (dom4's flag), nor under another context
            EXPECT_FALSE(k.public_key().verify(view(msg), view(ph), view(context)));
            EXPECT_FALSE(k.public_key().verify_prehashed(view(msg), view(sig), view(context)));
            bytes_t other = context;
            other.push_back(0);
            EXPECT_FALSE(k.public_key().verify(view(msg), view(sig), view(other)));
        }
    }
}

TEST(Crypto_X448, AgainstOpenSsl) {
    random_source r(4480);
    for (int i = 0; i < 64; ++i) {
        bytes_t a = r.bytes(56), b = r.bytes(56);
        auto ka = x_key(a), kb = x_key(b);
        ASSERT_EQ(hex(ka.public_key().bytes()), hex(ossl_x448_public(a)));
        ASSERT_EQ(hex(kb.public_key().bytes()), hex(ossl_x448_public(b)));
        auto s1 = ka.shared_secret(kb.public_key()), s2 = kb.shared_secret(ka.public_key());
        ASSERT_TRUE(s1.has_value() && s2.has_value());
        EXPECT_EQ(hex(*s1), hex(*s2));
        EXPECT_EQ(hex(*s1), hex(ossl_x448(a, to_bytes(kb.public_key().bytes()))));
        // a peer's key of any 56 bytes
        bytes_t u = r.bytes(56);
        auto s3 = ka.shared_secret(*x448::public_key::from_bytes(view(u)));
        bytes_t want = ossl_x448(a, u);
        ASSERT_EQ(s3.has_value(), !want.empty());
        if (s3) {
            EXPECT_EQ(hex(*s3), hex(want));
        }
    }
}

// The public key by Ed448's base multiplication and the map u = (y/x)^2 is
// the ladder's X448(k, 5) (RFC 7748's base point), on scalars at the edges
// of the reduction mod L too
TEST(Crypto_X448, PublicKeyIsTheLaddersBasePoint) {
    random_source r(4481);
    unsigned char five[56] = {5};
    std::vector<bytes_t> keys;
    for (int i = 0; i < 40; ++i) {
        keys.push_back(r.bytes(56));
    }
    keys.push_back(bytes_t(56, 0));
    keys.push_back(bytes_t(56, 0xff));
    for (auto& k : keys) {
        unsigned char want[56];
        x448::detail::scalarmult(want, k.data(), five);
        EXPECT_EQ(hex(x_key(k).public_key().bytes()), hex(want, 56));
    }
}

// RFC 7748 §5.2's iteration: k = X448(k, u), u = the old k, from k = u = 5;
// the result after 1 and 1000 rounds computed by OpenSSL's derive the same
// way (each round's k and u written as raw keys)
TEST(Crypto_X448, IteratedAgainstOpenSsl) {
    bytes_t k(56, 0), u(56, 0), ko(56, 0), uo(56, 0);
    k[0] = u[0] = ko[0] = uo[0] = 5;
    for (int round = 1; round <= 1000; ++round) {
        bytes_t next(56);
        x448::detail::scalarmult(next.data(), k.data(), u.data());
        u = k;
        k = next;
        bytes_t theirs = ossl_x448(ko, uo);
        ASSERT_EQ(theirs.size(), 56u) << round;
        uo = ko;
        ko = theirs;
        if (round == 1 || round == 1000) {
            EXPECT_EQ(hex(k), hex(ko)) << round;
        }
    }
}

TEST(Crypto_Ed448, DerAndPemAgainstOpenSsl) {
    random_source r(4482);
    for (int i = 0; i < 20; ++i) {
        bytes_t seed = r.bytes(57), priv = r.bytes(56);
        auto k = ed_key(seed);
        bytes_t pkcs8 = to_bytes(k.to_pkcs8_der());
        ASSERT_EQ(hex(pkcs8), hex(ossl_pkcs8_der(EVP_PKEY_ED448, seed)));
        ASSERT_EQ(hex(k.public_key().to_pkix_der()), hex(ossl_pkix_der(EVP_PKEY_ED448, ossl_ed448_public(seed))));
        auto back = ed448::private_key::from_pkcs8_der(view(pkcs8));
        ASSERT_TRUE(back.has_value());
        EXPECT_TRUE(*back == k);
        auto pem = k.to_pem();
        auto from_pem = ed448::private_key::from_pem(pem.as_span());
        ASSERT_TRUE(from_pem.has_value());
        EXPECT_TRUE(*from_pem == k);
        auto x = x_key(priv);
        bytes_t xp = to_bytes(x.to_pkcs8_der());
        ASSERT_EQ(hex(xp), hex(ossl_pkcs8_der(EVP_PKEY_X448, priv)));
        ASSERT_EQ(hex(x.public_key().to_pkix_der()), hex(ossl_pkix_der(EVP_PKEY_X448, ossl_x448_public(priv))));
        auto xb = x448::private_key::from_pkcs8_der(view(xp));
        ASSERT_TRUE(xb.has_value());
        EXPECT_TRUE(*xb == x);
        auto xpem = x448::private_key::from_pem(x.to_pem().as_span());
        ASSERT_TRUE(xpem.has_value());
        EXPECT_TRUE(*xpem == x);
    }
    // the other curve's key is unsupported; every cut is an error
    bytes_t xder = ossl_pkcs8_der(EVP_PKEY_X448, bytes_t(56, 3));
    auto wrong = ed448::private_key::from_pkcs8_der(view(xder));
    ASSERT_FALSE(wrong.has_value());
    EXPECT_EQ(wrong.error().code(), sgcl::crypto::errc::unsupported);
    bytes_t edder = ossl_pkcs8_der(EVP_PKEY_ED448, bytes_t(57, 3));
    EXPECT_EQ(x448::private_key::from_pkcs8_der(view(edder)).error().code(), sgcl::crypto::errc::unsupported);
    for (size_t n = 0; n < edder.size(); ++n) {
        EXPECT_FALSE(ed448::private_key::from_pkcs8_der(view(bytes_t(edder.begin(), edder.begin() + n))).has_value());
    }
    bytes_t pkix = to_bytes(ed_key(bytes_t(57, 1)).public_key().to_pkix_der());
    for (size_t n = 0; n < pkix.size(); ++n) {
        EXPECT_FALSE(ed448::public_key::from_pkix_der(view(bytes_t(pkix.begin(), pkix.begin() + n))).has_value());
    }
}

// --- the strict decoding and the signature's bits --------------------------------

TEST(Crypto_Ed448, StrictDecoding) {
    auto k = ed_key(bytes_t(57, 7));
    bytes_t pub = to_bytes(k.public_key().bytes());
    bytes_t msg = {1, 2, 3};
    bytes_t sig = to_bytes(k.sign(view(msg)));
    ASSERT_TRUE(ed_verify(pub, msg, sig));
    // the unused bits of the last byte, in the key and in R
    for (int bit = 0; bit < 7; ++bit) {
        bytes_t p = pub;
        p[56] ^= (unsigned char)(1 << bit);
        EXPECT_FALSE(ed448::public_key::from_bytes(view(p)).has_value()) << bit;
        bytes_t s = sig;
        s[56] ^= (unsigned char)(1 << bit);
        EXPECT_FALSE(ed_verify(pub, msg, s)) << bit;
    }
    // y = p (the field's prime, as bytes: 2^448 - 2^224 - 1) and y = p + 1:
    // not canonical, refused; y = 1 (x = 0) with the sign bit set: refused
    bytes_t prime(57, 0xff);
    prime[28] = 0xfe;
    prime[56] = 0;
    EXPECT_FALSE(ed448::public_key::from_bytes(view(prime)).has_value());
    bytes_t prime1(57, 0);   // p + 1 = 2^448 - 2^224
    for (int i = 28; i < 56; ++i) {
        prime1[i] = 0xff;
    }
    EXPECT_FALSE(ed448::public_key::from_bytes(view(prime1)).has_value());
    bytes_t one(57, 0);
    one[0] = 1;
    EXPECT_TRUE(ed448::public_key::from_bytes(view(one)).has_value());   // the identity decodes
    one[56] = 0x80;
    EXPECT_FALSE(ed448::public_key::from_bytes(view(one)).has_value());
    // S + L and S with the top byte set: S >= L, refused (malleability)
    static const unsigned char ell[57] = {0xf3, 0x44, 0x58, 0xab, 0x92, 0xc2, 0x78, 0x23, 0x55, 0x8f, 0xc5, 0x8d, 0x72, 0xc2, 0x6c, 0x21,
                                          0x90, 0x36, 0xd6, 0xae, 0x49, 0xdb, 0x4e, 0xc4, 0xe9, 0x23, 0xca, 0x7c, 0xff, 0xff, 0xff, 0xff,
                                          0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
                                          0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f, 0x00};
    bytes_t plus = sig;
    unsigned carry = 0;
    for (int i = 0; i < 57; ++i) {
        carry += unsigned(plus[57 + i]) + ell[i];
        plus[57 + i] = (unsigned char)carry;
        carry >>= 8;
    }
    EXPECT_FALSE(ed_verify(pub, msg, plus));
    EXPECT_FALSE(ossl_ed448_verify(pub, msg, plus));
    // every bit of the signature
    for (size_t i = 0; i < sig.size() * 8; ++i) {
        bytes_t s = sig;
        s[i / 8] ^= (unsigned char)(1u << (i % 8));
        EXPECT_FALSE(ed_verify(pub, msg, s)) << i;
    }
    // other lengths
    EXPECT_FALSE(ed_verify(pub, msg, bytes_t(sig.begin(), sig.end() - 1)));
    bytes_t longer = sig;
    longer.push_back(0);
    EXPECT_FALSE(ed_verify(pub, msg, longer));
}

TEST(Crypto_Ed448, Contract) {
    EXPECT_EQ(ed448::private_key::from_seed(view(bytes_t(56))).error().code(), sgcl::crypto::errc::invalid_key);
    EXPECT_EQ(ed448::public_key::from_bytes(view(bytes_t(56))).error().code(), sgcl::crypto::errc::invalid_key);
    EXPECT_EQ(x448::private_key::from_bytes(view(bytes_t(57))).error().code(), sgcl::crypto::errc::invalid_key);
    EXPECT_EQ(x448::public_key::from_bytes(view(bytes_t(55))).error().code(), sgcl::crypto::errc::invalid_key);
    auto k = ed448::private_key::generate();
    bytes_t msg = {9};
    // contexts of 255 bytes sign and verify; 256 is a broken contract at
    // signing and false at verifying
    bytes_t c255(255, 1), c256(256, 1);
    bytes_t sig = to_bytes(k.sign(view(msg), view(c255)));
    EXPECT_TRUE(k.public_key().verify(view(msg), view(sig), view(c255)));
    EXPECT_THROW((void)k.sign(view(msg), view(c256)), std::invalid_argument);
    EXPECT_THROW((void)k.sign_prehashed(view(msg), view(c256)), std::invalid_argument);
    EXPECT_FALSE(k.public_key().verify(view(msg), view(sig), view(c256)));
    // the seed gives the key back; a clone signs the same
    auto again = ed448::private_key::from_seed(k.seed().bytes());
    ASSERT_TRUE(again.has_value());
    EXPECT_TRUE(*again == k);
    auto c = k.clone();
    EXPECT_EQ(hex(c.sign(view(msg))), hex(k.sign(view(msg))));
    // moved from: unusable, zeroed
    auto moved = std::move(k);
    EXPECT_THROW((void)k.sign(view(msg)), std::logic_error);
    EXPECT_THROW((void)k.public_key(), std::logic_error);
    EXPECT_THROW((void)k.seed(), std::logic_error);
    EXPECT_THROW((void)k.clone(), std::logic_error);
    EXPECT_TRUE(moved.public_key().verify(view(msg), view(to_bytes(moved.sign(view(msg))))));
    auto x = x448::private_key::generate();
    auto xm = std::move(x);
    EXPECT_THROW((void)x.public_key(), std::logic_error);
    EXPECT_THROW((void)x.shared_secret(xm.public_key()), std::logic_error);
    EXPECT_TRUE(xm.shared_secret(x448::private_key::generate().public_key()).has_value());
    // the all-zero result (u = 0, u = 1: small order) refused
    EXPECT_EQ(xm.shared_secret(*x448::public_key::from_bytes(view(bytes_t(56, 0)))).error().code(), sgcl::crypto::errc::invalid_key);
    bytes_t one(56, 0);
    one[0] = 1;
    EXPECT_EQ(xm.shared_secret(*x448::public_key::from_bytes(view(one))).error().code(), sgcl::crypto::errc::invalid_key);
}

// RFC 8032 §7.4 and §7.5 as printed: Ed448 (with and without a context) and
// Ed448ph, the public key from the secret, the signature, its verification
// and the verification of the signature with one bit changed
TEST(Crypto_Ed448, Rfc8032Vectors) {
    struct Vector {
        const char* name;
        bool prehashed;
        const char *secret, *public_key, *message, *context, *signature;
    };
    static const Vector vectors[] = {
        {"Blank",
         false,
         "6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6e348a3528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b",
         "5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180",
         "",
         "",
         "533a37f6bbe457251f023c0d88f976ae2dfb504a843e34d2074fd823d41a591f2b233f034f628281f2fd7a22ddd47d7828c59bd0a21bfd39"
             "80ff0d2028d4b18a9df63e006c5d1c2d345b925d8dc00b4104852db99ac5c7cdda8530a113a0f4dbb61149f05a7363268c71d95808ff2e65"
             "2600"},
        {"1 octet",
         false,
         "c4eab05d357007c632f3dbb48489924d552b08fe0c353a0d4a1f00acda2c463afbea67c5e8d2877c5e3bc397a659949ef8021e954e0a12274e",
         "43ba28f430cdff456ae531545f7ecd0ac834a55d9358c0372bfa0c6c6798c0866aea01eb00742802b8438ea4cb82169c235160627b4c3a9480",
         "03",
         "",
         "26b8f91727bd62897af15e41eb43c377efb9c610d48f2335cb0bd0087810f4352541b143c4b981b7e18f62de8ccdf633fc1bf037ab7cd779"
             "805e0dbcc0aae1cbcee1afb2e027df36bc04dcecbf154336c19f0af7e0a6472905e799f1953d2a0ff3348ab21aa4adafd1d234441cf807c0"
             "3a00"},
        {"1 octet (with context)",
         false,
         "c4eab05d357007c632f3dbb48489924d552b08fe0c353a0d4a1f00acda2c463afbea67c5e8d2877c5e3bc397a659949ef8021e954e0a12274e",
         "43ba28f430cdff456ae531545f7ecd0ac834a55d9358c0372bfa0c6c6798c0866aea01eb00742802b8438ea4cb82169c235160627b4c3a9480",
         "03",
         "666f6f",
         "d4f8f6131770dd46f40867d6fd5d5055de43541f8c5e35abbcd001b32a89f7d2151f7647f11d8ca2ae279fb842d607217fce6e042f6815ea"
             "000c85741de5c8da1144a6a1aba7f96de42505d7a7298524fda538fccbbb754f578c1cad10d54d0d5428407e85dcbc98a49155c13764e66c"
             "3c00"},
        {"11 octets",
         false,
         "cd23d24f714274e744343237b93290f511f6425f98e64459ff203e8985083ffdf60500553abc0e05cd02184bdb89c4ccd67e187951267eb328",
         "dcea9e78f35a1bf3499a831b10b86c90aac01cd84b67a0109b55a36e9328b1e365fce161d71ce7131a543ea4cb5f7e9f1d8b00696447001400",
         "0c3e544074ec63b0265e0c",
         "",
         "1f0a8888ce25e8d458a21130879b840a9089d999aaba039eaf3e3afa090a09d389dba82c4ff2ae8ac5cdfb7c55e94d5d961a29fe0109941e"
             "00b8dbdeea6d3b051068df7254c0cdc129cbe62db2dc957dbb47b51fd3f213fb8698f064774250a5028961c9bf8ffd973fe5d5c206492b14"
             "0e00"},
        {"12 octets",
         false,
         "258cdd4ada32ed9c9ff54e63756ae582fb8fab2ac721f2c8e676a72768513d939f63dddb55609133f29adf86ec9929dccb52c1c5fd2ff7e21b",
         "3ba16da0c6f2cc1f30187740756f5e798d6bc5fc015d7c63cc9510ee3fd44adc24d8e968b6e46e6f94d19b945361726bd75e149ef09817f580",
         "64a65f3cdedcdd66811e2915",
         "",
         "7eeeab7c4e50fb799b418ee5e3197ff6bf15d43a14c34389b59dd1a7b1b85b4ae90438aca634bea45e3a2695f1270f07fdcdf7c62b8efeaf"
             "00b45c2c96ba457eb1a8bf075a3db28e5c24f6b923ed4ad747c3c9e03c7079efb87cb110d3a99861e72003cbae6d6b8b827e4e6c143064ff"
             "3c00"},
        {"13 octets",
         false,
         "7ef4e84544236752fbb56b8f31a23a10e42814f5f55ca037cdcc11c64c9a3b2949c1bb60700314611732a6c2fea98eebc0266a11a93970100e",
         "b3da079b0aa493a5772029f0467baebee5a8112d9d3a22532361da294f7bb3815c5dc59e176b4d9f381ca0938e13c6c07b174be65dfa578e80",
         "64a65f3cdedcdd66811e2915e7",
         "",
         "6a12066f55331b6c22acd5d5bfc5d71228fbda80ae8dec26bdd306743c5027cb4890810c162c027468675ecf645a83176c0d7323a2ccde2d"
             "80efe5a1268e8aca1d6fbc194d3f77c44986eb4ab4177919ad8bec33eb47bbb5fc6e28196fd1caf56b4e7e0ba5519234d047155ac727a105"
             "3100"},
        {"64 octets",
         false,
         "d65df341ad13e008567688baedda8e9dcdc17dc024974ea5b4227b6530e339bff21f99e68ca6968f3cca6dfe0fb9f4fab4fa135d5542ea3f01",
         "df9705f58edbab802c7f8363cfe5560ab1c6132c20a9f1dd163483a26f8ac53a39d6808bf4a1dfbd261b099bb03b3fb50906cb28bd8a081f00",
         "bd0f6a3747cd561bdddf4640a332461a4a30a12a434cd0bf40d766d9c6d458e5512204a30c17d1f50b5079631f64eb3112182da300583546"
             "1113718d1a5ef944",
         "",
         "554bc2480860b49eab8532d2a533b7d578ef473eeb58c98bb2d0e1ce488a98b18dfde9b9b90775e67f47d4a1c3482058efc9f40d2ca033a0"
             "801b63d45b3b722ef552bad3b4ccb667da350192b61c508cf7b6b5adadc2c8d9a446ef003fb05cba5f30e88e36ec2703b349ca229c267083"
             "3900"},
        {"256 octets",
         false,
         "2ec5fe3c17045abdb136a5e6a913e32ab75ae68b53d2fc149b77e504132d37569b7e766ba74a19bd6162343a21c8590aa9cebca9014c636df5",
         "79756f014dcfe2079f5dd9e718be4171e2ef2486a08f25186f6bff43a9936b9bfe12402b08ae65798a3d81e22e9ec80e7690862ef3d4ed3a00",
         "15777532b0bdd0d1389f636c5f6b9ba734c90af572877e2d272dd078aa1e567cfa80e12928bb542330e8409f3174504107ecd5efac61ae75"
             "04dabe2a602ede89e5cca6257a7c77e27a702b3ae39fc769fc54f2395ae6a1178cab4738e543072fc1c177fe71e92e25bf03e4ecb72f47b6"
             "4d0465aaea4c7fad372536c8ba516a6039c3c2a39f0e4d832be432dfa9a706a6e5c7e19f397964ca4258002f7c0541b590316dbc5622b6b2"
             "a6fe7a4abffd96105eca76ea7b98816af0748c10df048ce012d901015a51f189f3888145c03650aa23ce894c3bd889e030d565071c59f409"
             "a9981b51878fd6fc110624dcbcde0bf7a69ccce38fabdf86f3bef6044819de11",
         "",
         "c650ddbb0601c19ca11439e1640dd931f43c518ea5bea70d3dcde5f4191fe53f00cf966546b72bcc7d58be2b9badef28743954e3a44a23f8"
             "80e8d4f1cfce2d7a61452d26da05896f0a50da66a239a8a188b6d825b3305ad77b73fbac0836ecc60987fd08527c1a8e80d5823e65cafe2a"
             "3d00"},
        {"1023 octets",
         false,
         "872d093780f5d3730df7c212664b37b8a0f24f56810daa8382cd4fa3f77634ec44dc54f1c2ed9bea86fafb7632d8be199ea165f5ad55dd9ce8",
         "a81b2e8a70a5ac94ffdbcc9badfc3feb0801f258578bb114ad44ece1ec0e799da08effb81c5d685c0c56f64eecaef8cdf11cc38737838cf400",
         "6ddf802e1aae4986935f7f981ba3f0351d6273c0a0c22c9c0e8339168e675412a3debfaf435ed651558007db4384b650fcc07e3b586a27a4"
             "f7a00ac8a6fec2cd86ae4bf1570c41e6a40c931db27b2faa15a8cedd52cff7362c4e6e23daec0fbc3a79b6806e316efcc7b68119bf46bc76"
             "a26067a53f296dafdbdc11c77f7777e972660cf4b6a9b369a6665f02e0cc9b6edfad136b4fabe723d2813db3136cfde9b6d044322fee2947"
             "952e031b73ab5c603349b307bdc27bc6cb8b8bbd7bd323219b8033a581b59eadebb09b3c4f3d2277d4f0343624acc817804728b25ab79717"
             "2b4c5c21a22f9c7839d64300232eb66e53f31c723fa37fe387c7d3e50bdf9813a30e5bb12cf4cd930c40cfb4e1fc622592a49588794494d5"
             "6d24ea4b40c89fc0596cc9ebb961c8cb10adde976a5d602b1c3f85b9b9a001ed3c6a4d3b1437f52096cd1956d042a597d561a596ecd3d173"
             "5a8d570ea0ec27225a2c4aaff26306d1526c1af3ca6d9cf5a2c98f47e1c46db9a33234cfd4d81f2c98538a09ebe76998d0d8fd25997c7d25"
             "5c6d66ece6fa56f11144950f027795e653008f4bd7ca2dee85d8e90f3dc315130ce2a00375a318c7c3d97be2c8ce5b6db41a6254ff264fa6"
             "155baee3b0773c0f497c573f19bb4f4240281f0b1f4f7be857a4e59d416c06b4c50fa09e1810ddc6b1467baeac5a3668d11b6ecaa9014400"
             "16f389f80acc4db977025e7f5924388c7e340a732e554440e76570f8dd71b7d640b3450d1fd5f0410a18f9a3494f707c717b79b4bf75c984"
             "00b096b21653b5d217cf3565c9597456f70703497a078763829bc01bb1cbc8fa04eadc9a6e3f6699587a9e75c94e5bab0036e0b2e711392c"
             "ff0047d0d6b05bd2a588bc109718954259f1d86678a579a3120f19cfb2963f177aeb70f2d4844826262e51b80271272068ef5b3856fa8535"
             "aa2a88b2d41f2a0e2fda7624c2850272ac4a2f561f8f2f7a318bfd5caf9696149e4ac824ad3460538fdc25421beec2cc6818162d06bbed0c"
             "40a387192349db67a118bada6cd5ab0140ee273204f628aad1c135f770279a651e24d8c14d75a6059d76b96a6fd857def5e0b354b27ab937"
             "a5815d16b5fae407ff18222c6d1ed263be68c95f32d908bd895cd76207ae726487567f9a67dad79abec316f683b17f2d02bf07e0ac8b5bc6"
             "162cf94697b3c27cd1fea49b27f23ba2901871962506520c392da8b6ad0d99f7013fbc06c2c17a569500c8a7696481c1cd33e9b14e40b82e"
             "79a5f5db82571ba97bae3ad3e0479515bb0e2b0f3bfcd1fd33034efc6245eddd7ee2086ddae2600d8ca73e214e8c2b0bdb2b047c6a464a56"
             "2ed77b73d2d841c4b34973551257713b753632efba348169abc90a68f42611a40126d7cb21b58695568186f7e569d2ff0f9e745d0487dd2e"
             "b997cafc5abf9dd102e62ff66cba87",
         "",
         "e301345a41a39a4d72fff8df69c98075a0cc082b802fc9b2b6bc503f926b65bddf7f4c8f1cb49f6396afc8a70abe6d8aef0db478d4c6b297"
             "0076c6a0484fe76d76b3a97625d79f1ce240e7c576750d295528286f719b413de9ada3e8eb78ed573603ce30d8bb761785dc30dbc320869e"
             "1a00"},
        {"TEST abc",
         true,
         "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42ef7822e0d5104127dc05d6dbefde69e3ab2cec7c867c6e2c49",
         "259b71c19f83ef77a7abd26524cbdb3161b590a48f7d17de3ee0ba9c52beb743c09428a131d6b1b57303d90d8132c276d5ed3d5d01c0f53880",
         "616263",
         "",
         "822f6901f7480f3d5f562c592994d9693602875614483256505600bbc281ae381f54d6bce2ea911574932f52a4e6cadd78769375ec3ffd1b"
             "801a0d9b3f4030cd433964b6457ea39476511214f97469b57dd32dbc560a9a94d00bff07620464a3ad203df7dc7ce360c3cd3696d9d9fab9"
             "0f00"},
        {"TEST abc (with context)",
         true,
         "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96dca3d42ef7822e0d5104127dc05d6dbefde69e3ab2cec7c867c6e2c49",
         "259b71c19f83ef77a7abd26524cbdb3161b590a48f7d17de3ee0ba9c52beb743c09428a131d6b1b57303d90d8132c276d5ed3d5d01c0f53880",
         "616263",
         "666f6f",
         "c32299d46ec8ff02b54540982814dce9a05812f81962b649d528095916a2aa481065b1580423ef927ecf0af5888f90da0f6a9a85ad5dc3f2"
             "80d91224ba9911a3653d00e484e2ce232521481c8658df304bb7745a73514cdb9bf3e15784ab71284f8d0704a608c54a6b62d97beb511d13"
             "2100"},
    };
    for (const auto& v : vectors) {
        SCOPED_TRACE(v.name);
        auto key = ed448::private_key::from_seed(view(unhex(v.secret)));
        ASSERT_TRUE(key);
        EXPECT_EQ(hex(key->public_key().bytes()), v.public_key);
        const bytes_t message = unhex(v.message), context = unhex(v.context);
        const auto sig = v.prehashed ? key->sign_prehashed(view(message), view(context)) : key->sign(view(message), view(context));
        EXPECT_EQ(hex(sig), v.signature);
        auto pub = ed448::public_key::from_bytes(view(unhex(v.public_key)));
        ASSERT_TRUE(pub);
        bytes_t s = unhex(v.signature);
        EXPECT_TRUE(v.prehashed ? pub->verify_prehashed(view(message), view(s), view(context)) : pub->verify(view(message), view(s), view(context)));
        s[10] ^= 1;
        EXPECT_FALSE(v.prehashed ? pub->verify_prehashed(view(message), view(s), view(context)) : pub->verify(view(message), view(s), view(context)));
    }
}

// RFC 7748 §5.2's two X448 vectors, its iterations after 1 and 1 000
// rounds, and §6.2's exchange between Alice and Bob
TEST(Crypto_X448, Rfc7748Vectors) {
    auto x = [](const std::string& k, const std::string& u) {
        unsigned char out[56];
        x448::detail::scalarmult(out, unhex(k).data(), unhex(u).data());
        return hex(out, 56);
    };
    EXPECT_EQ(x("3d262fddf9ec8e88495266fea19a34d28882acef045104d0d1aae121700a779c984c24f8cdd78fbff44943eba368f54b29259a4f1c600ad3",
                "06fce640fa3487bfda5f6cf2d5263f8aad88334cbd07437f020f08f9814dc031ddbdc38c19c6da2583fa5429db94ada18aa7a7fb4ef8a086"),
              "ce3e4ff95a60dc6697da1db1d85e6afbdf79b50a2412d7546d5f239fe14fbaadeb445fc66a01b0779d98223961111e21766282f73dd96b6f");
    EXPECT_EQ(x("203d494428b8399352665ddca42f9de8fef600908e0d461cb021f8c538345dd77c3e4806e25f46d3315c44e0a5b4371282dd2c8d5be3095f",
                "0fbcc2f993cd56d3305b0b7d9e55d4c1a8fb5dbb52f8e9a1e9b6201b165d015894e56c4d3570bee52fe205e28a78b91cdfbde71ce8d157db"),
              "884a02576239ff7a2f2f63b2db6a9ff37047ac13568e1e30fe63c4a7ad1b3ee3a5700df34321d62077e63633c575c1c954514e99da7c179d");
    bytes_t k(56, 0), u(56, 0);
    k[0] = u[0] = 5;
    for (int round = 1; round <= 1000; ++round) {
        bytes_t next(56);
        x448::detail::scalarmult(next.data(), k.data(), u.data());
        u = k;
        k = next;
        if (round == 1) {
            EXPECT_EQ(hex(k), "3f482c8a9f19b01e6c46ee9711d9dc14fd4bf67af30765c2ae2b846a4d23a8cd0db897086239492caf350b51f833868b9bc2b3bca9cf4113");
        }
    }
    EXPECT_EQ(hex(k), "aa3b4749d55b9daf1e5b00288826c467274ce3ebbdd5c17b975e09d4af6c67cf10d087202db88286e2b79fceea3ec353ef54faa26e219f38");
    // §6.2
    auto alice = x448::private_key::from_bytes(view(unhex("9a8f4925d1519f5775cf46b04b5800d4ee9ee8bae8bc5565d498c28dd9c9baf574a9419744897391006382a6f127ab1d9ac2d8c0a598726b")));
    auto bob = x448::private_key::from_bytes(view(unhex("1c306a7ac2a0e2e0990b294470cba339e6453772b075811d8fad0d1d6927c120bb5ee8972b0d3e21374c9c921b09d1b0366f10b65173992d")));
    ASSERT_TRUE(alice && bob);
    EXPECT_EQ(hex(alice->public_key().bytes()), "9b08f7cc31b7e3e67d22d5aea121074a273bd2b83de09c63faa73d2c22c5d9bbc836647241d953d40c5b12da88120d53177f80e532c41fa0");
    EXPECT_EQ(hex(bob->public_key().bytes()), "3eb7a829b0cd20f5bcfc0b599b6feccf6da4627107bdb0d4f345b43027d8b972fc3e34fb4232a13ca706dcb57aec3dae07bdc1c67bf33609");
    const std::string k_ab = "07fff4181ac6cc95ec1c16a94a0f74d12da232ce40a77552281d282bb60c0b56fd2464c335543936521c24403085d59a449a5037514a879d";
    EXPECT_EQ(hex(*alice->shared_secret(bob->public_key())), k_ab);
    EXPECT_EQ(hex(*bob->shared_secret(alice->public_key())), k_ab);
}

// RFC 7748 §5.2 after 1 000 000 rounds (about two minutes: by hand)
TEST(Crypto_X448, DISABLED_Rfc7748MillionIterations) {
    bytes_t k(56, 0), u(56, 0);
    k[0] = u[0] = 5;
    for (int round = 1; round <= 1000000; ++round) {
        bytes_t next(56);
        x448::detail::scalarmult(next.data(), k.data(), u.data());
        u = k;
        k = next;
    }
    EXPECT_EQ(hex(k), "077f453681caca3693198420bbe515cae0002472519b3e67661a7e89cab94695c8f4bcd66e61b9b9c946da8d524de3d69bd9d9d66b997e37");
}

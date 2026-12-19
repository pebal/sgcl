//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::cose and crypto::webauthn. COSE: RFC 9052's key of Appendix C.7.1
// (its point checked against its private scalar), the Sig_structure and the
// COSE_Sign1 layout spelled out byte by byte, every algorithm both ways,
// damage refused. WebAuthn: no relying-party library on this machine, so an
// authenticator is emulated here with OpenSSL as the other side — its keys
// (P-256, Ed25519, RSA), its signatures (ECDSA in DER as authenticators give
// them) and its attestation certificates (the subject OU, basicConstraints,
// the AAGUID extension, Apple's nonce extension), none of them made by the
// module — answering registrations in the formats none, packed (self and
// with x5c), fido-u2f and apple, and logins; then every check of §7.1 and
// §7.2 failed one at a time.
#include <tests/types.h>
#include <tests/encoding/document_values.h>
#include <sgcl/crypto/crypto.h>
#include <src/crypto/detail/webauthn.h>   // the parsing of webauthn read (the library's, DESIGN 571)

#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <string>
#include <vector>

namespace {
    namespace crypto = sgcl::crypto;
    namespace cose = sgcl::crypto::cose;
    namespace wa = sgcl::crypto::webauthn;
    using sgcl::byte;
    using sgcl::slice;
    using sgcl::string;
    using sgcl::vector;
    using sgcl::encoding::cbor;
    using bytes = std::vector<unsigned char>;

    bytes unhex(const std::string& h) {
        bytes v;
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            v.push_back((unsigned char)std::stoul(h.substr(i, 2), nullptr, 16));
        }
        return v;
    }

    std::string hex(const unsigned char* p, size_t n) {
        static const char d[] = "0123456789abcdef";
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += d[p[i] >> 4];
            s += d[p[i] & 15];
        }
        return s;
    }

    template<class V>
    std::string hex(const V& v) {
        return hex(reinterpret_cast<const unsigned char*>(v.data()), v.size());
    }

    span<const byte> view(const bytes& b) {
        return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
    }

    span<const byte> view(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    bytes of(const vector<byte>& v) {
        return bytes(reinterpret_cast<const unsigned char*>(v.data()), reinterpret_cast<const unsigned char*>(v.data()) + v.size());
    }

    std::string b64url(const bytes& b) {
        return std::string(sgcl::encoding::base64::raw_url.encode(view(b)).as_string_view());
    }

    // --- OpenSSL: the authenticator's keys, signatures and certificates ------------------------

    struct Key {
        EVP_PKEY* k = nullptr;
        std::string type;   // "ec", "ed25519", "rsa"

        explicit Key(const std::string& t) : type(t) {
            if (t == "ec") {
                k = EVP_EC_gen("P-256");
            } else if (t == "ed25519") {
                k = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
            } else {
                k = EVP_RSA_gen(2048);
            }
        }

        Key(const Key&) = delete;

        ~Key() {
            EVP_PKEY_free(k);
        }

        // ECDSA in DER over SHA-256, Ed25519 raw, RSA PKCS #1 v1.5 SHA-256
        bytes sign(const bytes& m) const {
            EVP_MD_CTX* c = EVP_MD_CTX_new();
            EVP_DigestSignInit(c, nullptr, type == "ed25519" ? nullptr : EVP_sha256(), nullptr, k);
            size_t n = 0;
            EVP_DigestSign(c, nullptr, &n, m.data(), m.size());
            bytes sig(n);
            EVP_DigestSign(c, sig.data(), &n, m.data(), m.size());
            sig.resize(n);
            EVP_MD_CTX_free(c);
            return sig;
        }

        bytes bn(const char* name) const {
            BIGNUM* b = nullptr;
            EVP_PKEY_get_bn_param(k, name, &b);
            bytes out(BN_num_bytes(b));
            BN_bn2bin(b, out.data());
            BN_free(b);
            return out;
        }

        bytes point() const {   // 04 || x || y
            unsigned char buf[133];
            size_t n = 0;
            EVP_PKEY_get_octet_string_param(k, OSSL_PKEY_PARAM_PUB_KEY, buf, sizeof buf, &n);
            return bytes(buf, buf + n);
        }

        // The COSE_Key, written here from RFC 9053 (not the module's to_bytes)
        bytes cose_key() const {
            if (type == "ec") {
                const bytes p = point();
                return of(cbor::map({{cbor(1), cbor(2)}, {cbor(3), cbor(-7)}, {cbor(-1), cbor(1)},
                                     {cbor(-2), cbor::bytes(span<const byte>(reinterpret_cast<const byte*>(p.data() + 1), 32))},
                                     {cbor(-3), cbor::bytes(span<const byte>(reinterpret_cast<const byte*>(p.data() + 33), 32))}})
                              .to_bytes());
            }
            if (type == "ed25519") {
                unsigned char raw[32];
                size_t n = 32;
                EVP_PKEY_get_raw_public_key(k, raw, &n);
                return of(cbor::map({{cbor(1), cbor(1)}, {cbor(3), cbor(-8)}, {cbor(-1), cbor(6)},
                                     {cbor(-2), cbor::bytes(span<const byte>(reinterpret_cast<const byte*>(raw), 32))}})
                              .to_bytes());
            }
            const bytes n = bn(OSSL_PKEY_PARAM_RSA_N), e = bn(OSSL_PKEY_PARAM_RSA_E);
            return of(cbor::map({{cbor(1), cbor(3)}, {cbor(3), cbor(-257)}, {cbor(-1), cbor::bytes(view(n))}, {cbor(-2), cbor::bytes(view(e))}}).to_bytes());
        }
    };

    // A certificate of key, issued by issuer (itself when null): the
    // subject's attributes, CA:FALSE, extensions of (OID, DER value)
    bytes certificate(const Key& key, const Key* issuer, const std::string& ou, const std::vector<std::pair<std::string, bytes>>& extensions) {
        X509* x = X509_new();
        X509_set_version(x, 2);
        ASN1_INTEGER_set(X509_get_serialNumber(x), 7);
        X509_gmtime_adj(X509_getm_notBefore(x), -3600);
        X509_gmtime_adj(X509_getm_notAfter(x), 3600 * 24 * 365);
        X509_NAME* n = X509_NAME_new();
        X509_NAME_add_entry_by_txt(n, "C", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("US"), -1, -1, 0);
        X509_NAME_add_entry_by_txt(n, "O", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Test Vendor"), -1, -1, 0);
        if (!ou.empty()) {
            X509_NAME_add_entry_by_txt(n, "OU", MBSTRING_ASC, reinterpret_cast<const unsigned char*>(ou.c_str()), -1, -1, 0);
        }
        X509_NAME_add_entry_by_txt(n, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("Test Attestation"), -1, -1, 0);
        X509_set_subject_name(x, n);
        X509_set_issuer_name(x, n);
        X509_set_pubkey(x, key.k);
        X509_EXTENSION* bc = X509V3_EXT_conf_nid(nullptr, nullptr, NID_basic_constraints, "CA:FALSE");
        X509_add_ext(x, bc, -1);
        X509_EXTENSION_free(bc);
        for (const auto& [oid, der] : extensions) {
            ASN1_OBJECT* o = OBJ_txt2obj(oid.c_str(), 1);
            ASN1_OCTET_STRING* v = ASN1_OCTET_STRING_new();
            ASN1_OCTET_STRING_set(v, der.data(), int(der.size()));
            X509_EXTENSION* e = X509_EXTENSION_create_by_OBJ(nullptr, o, 0, v);
            X509_add_ext(x, e, -1);
            X509_EXTENSION_free(e);
            ASN1_OCTET_STRING_free(v);
            ASN1_OBJECT_free(o);
        }
        X509_sign(x, (issuer ? issuer : &key)->k, (issuer ? issuer : &key)->type == "ed25519" ? nullptr : EVP_sha256());
        unsigned char* der = nullptr;
        const int len = i2d_X509(x, &der);
        bytes out(der, der + len);
        OPENSSL_free(der);
        X509_NAME_free(n);
        X509_free(x);
        return out;
    }

    // --- the authenticator --------------------------------------------------------------------

    const std::string origin = "https://example.com";

    wa::relying_party rp() {
        return wa::relying_party{"example.com", "Example", vector<string>{"https://example.com", "https://login.example.com"}};
    }

    bytes sha256(const bytes& b) {
        auto d = crypto::sha256::of(view(b));
        return bytes(reinterpret_cast<const unsigned char*>(d.data()), reinterpret_cast<const unsigned char*>(d.data()) + 32);
    }

    struct Ceremony {
        std::string type = "webauthn.create";
        bytes challenge = bytes(32, 0x42);
        std::string origin = "https://example.com";
        std::string rp_id = "example.com";
        uint8_t flags = 0x45;   // UP, UV, AT
        uint32_t counter = 0;
        bytes aaguid = bytes(16, 0xaa);
        bytes credential_id = bytes(20, 0x11);
        std::string extra_client_data;   // ,"crossOrigin":true and the like
        bytes cert_aaguid;               // the attestation certificate's AAGUID when it is not the data's
        bool extensions = false;

        std::string client_data() const {
            return "{\"type\":\"" + type + "\",\"challenge\":\"" + b64url(challenge) + "\",\"origin\":\"" + origin + "\"" + extra_client_data + "}";
        }

        bytes auth_data(const bytes& cose_key) const {
            bytes a = sha256(bytes(rp_id.begin(), rp_id.end()));
            a.push_back(extensions ? (flags | 0x80) : flags);
            for (int i = 3; i >= 0; --i) {
                a.push_back((unsigned char)(counter >> (8 * i)));
            }
            if (flags & 0x40) {
                a.insert(a.end(), aaguid.begin(), aaguid.end());
                a.push_back((unsigned char)(credential_id.size() >> 8));
                a.push_back((unsigned char)credential_id.size());
                a.insert(a.end(), credential_id.begin(), credential_id.end());
                a.insert(a.end(), cose_key.begin(), cose_key.end());
            }
            if (extensions) {
                auto ext = cbor::map({{cbor("credProtect"), cbor(2)}}).to_bytes();
                a.insert(a.end(), reinterpret_cast<const unsigned char*>(ext.data()), reinterpret_cast<const unsigned char*>(ext.data()) + ext.size());
            }
            return a;
        }
    };

    std::string registration_json(const Ceremony& c, const std::string& fmt, const cbor& stmt, const bytes& auth, const bytes& raw_id) {
        const std::string cd = c.client_data();
        const auto att = cbor::map({{cbor("fmt"), cbor(string(fmt))}, {cbor("attStmt"), stmt}, {cbor("authData"), cbor::bytes(view(auth))}}).to_bytes();
        return "{\"id\":\"" + b64url(raw_id) + "\",\"rawId\":\"" + b64url(raw_id) + "\",\"type\":\"public-key\",\"response\":{\"clientDataJSON\":\"" +
               b64url(bytes(cd.begin(), cd.end())) + "\",\"attestationObject\":\"" + b64url(of(att)) +
               "\",\"transports\":[\"internal\",\"hybrid\"]},\"clientExtensionResults\":{}}";
    }

    // An authenticator's registration: the credential key, the format, the answer
    std::string register_with(const Key& cred, const Ceremony& c, const std::string& fmt, const Key* attester = nullptr,
                              const std::string& ou = "Authenticator Attestation") {
        const bytes ck = cred.cose_key();
        const bytes auth = c.auth_data(ck);
        const std::string cd = c.client_data();
        bytes signed_data = auth;
        const bytes h = sha256(bytes(cd.begin(), cd.end()));
        signed_data.insert(signed_data.end(), h.begin(), h.end());
        cbor stmt = cbor::map(vector<cbor::member>());
        if (fmt == "packed-self") {
            stmt = cbor::map({{cbor("alg"), cbor(cred.type == "ec" ? -7 : cred.type == "ed25519" ? -8 : -257)}, {cbor("sig"), cbor::bytes(view(cred.sign(signed_data)))}});
            return registration_json(c, "packed", stmt, auth, c.credential_id);
        }
        if (fmt == "packed") {
            bytes aaguid_ext = {0x04, 16};
            const bytes& ext_aaguid = c.cert_aaguid.empty() ? c.aaguid : c.cert_aaguid;
            aaguid_ext.insert(aaguid_ext.end(), ext_aaguid.begin(), ext_aaguid.end());
            const bytes leaf = certificate(*attester, nullptr, ou, {{"1.3.6.1.4.1.45724.1.1.4", aaguid_ext}});
            stmt = cbor::map({{cbor("alg"), cbor(-7)}, {cbor("sig"), cbor::bytes(view(attester->sign(signed_data)))},
                              {cbor("x5c"), cbor::array({cbor::bytes(view(leaf))})}});
            return registration_json(c, "packed", stmt, auth, c.credential_id);
        }
        if (fmt == "fido-u2f") {
            bytes v = {0x00};
            const bytes rp_hash = sha256(bytes(c.rp_id.begin(), c.rp_id.end()));
            v.insert(v.end(), rp_hash.begin(), rp_hash.end());
            v.insert(v.end(), h.begin(), h.end());
            v.insert(v.end(), c.credential_id.begin(), c.credential_id.end());
            const bytes p = cred.point();
            v.insert(v.end(), p.begin(), p.end());
            const bytes leaf = certificate(*attester, nullptr, "", {});
            stmt = cbor::map({{cbor("sig"), cbor::bytes(view(attester->sign(v)))}, {cbor("x5c"), cbor::array({cbor::bytes(view(leaf))})}});
            return registration_json(c, "fido-u2f", stmt, auth, c.credential_id);
        }
        if (fmt == "apple") {
            const bytes nonce = sha256(signed_data);
            bytes ext = {0x30, 36, 0xa1, 34, 0x04, 32};
            ext.insert(ext.end(), nonce.begin(), nonce.end());
            Key ca("ec");
            const bytes leaf = certificate(cred, &ca, "", {{"1.2.840.113635.100.8.2", ext}});
            stmt = cbor::map({{cbor("x5c"), cbor::array({cbor::bytes(view(leaf))})}});
            return registration_json(c, "apple", stmt, auth, c.credential_id);
        }
        return registration_json(c, "none", stmt, auth, c.credential_id);
    }

    std::string assertion_json(const Key& cred, const Ceremony& c, const bytes& user_handle = {}) {
        const bytes auth = c.auth_data({});
        const std::string cd = c.client_data();
        bytes signed_data = auth;
        const bytes h = sha256(bytes(cd.begin(), cd.end()));
        signed_data.insert(signed_data.end(), h.begin(), h.end());
        const bytes sig = cred.sign(signed_data);
        return "{\"id\":\"" + b64url(c.credential_id) + "\",\"rawId\":\"" + b64url(c.credential_id) + "\",\"type\":\"public-key\",\"response\":{\"clientDataJSON\":\"" +
               b64url(bytes(cd.begin(), cd.end())) + "\",\"authenticatorData\":\"" + b64url(auth) + "\",\"signature\":\"" + b64url(sig) + "\"" +
               (user_handle.empty() ? std::string(",\"userHandle\":null") : ",\"userHandle\":\"" + b64url(user_handle) + "\"") + "}}";
    }

    Ceremony login() {
        Ceremony c;
        c.type = "webauthn.get";
        c.flags = 0x05;   // UP, UV
        c.counter = 5;
        c.challenge = bytes(32, 0x24);
        return c;
    }

    std::string message(const sgcl::expected<wa::credential, crypto::error>& r) {
        return r ? std::string("ok") : std::string(r.error().message().as_string_view());
    }
}

// --- COSE ----------------------------------------------------------------------------------------

TEST(Crypto_Cose, TheKeyOfRfc9052) {
    // Appendix C.7.1's key "11": its private scalar gives its point
    const bytes d = unhex("57c92077664146e876760c9520d054aa93c3afb04e306705db6090308507b4d3");
    auto priv = crypto::p256::private_key::from_bytes(view(d)).value();
    const std::string x = "bac5b11cad8f99f9c72b05cf4b9e26d244dc189f745228255a219a86d6a09eff";
    const std::string y = "20138bf82dc1b6d562be0fa54ab7804a3a64b6d72ccfed6b6fb6ed28bbfc117e";
    EXPECT_EQ(hex(priv.public_key().bytes()), "04" + x + y);
    const bytes key_cbor = unhex("a5010203262001215820" + x + "225820" + y);
    auto key = cose::key::parse(view(key_cbor));
    ASSERT_TRUE(key.has_value()) << std::string(key.error().message().as_string_view());
    EXPECT_EQ(key->alg(), cose::algorithm::es256);
    EXPECT_EQ(hex(key->to_bytes()), hex(key_cbor));   // deterministic: the same bytes
    EXPECT_TRUE(*key->p256() == priv.public_key());
}

TEST(Crypto_Cose, Sign1Layout) {
    auto k = crypto::p256::private_key::generate();
    const std::string payload = "This is the content.";
    const auto msg = cose::sign1(view(payload), k);
    // 18([h'a10126', {}, payload, signature])
    const std::string h = hex(msg);
    EXPECT_EQ(h.substr(0, 16), "d28443a10126a054");
    EXPECT_EQ(h.substr(16, 40), hex(payload));
    EXPECT_EQ(h.substr(56, 4), "5840");   // 64 bytes of r || s
    // the signature over the Sig_structure as RFC 9052 §4.4 spells it
    const std::string tbs = "846a5369676e61747572653143a101264054" + hex(payload);
    const bytes sig = unhex(h.substr(60));
    EXPECT_TRUE(cose::key(k.public_key()).verify(view(unhex(tbs)), view(sig)));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(cose::verify_sign1(msg, cose::key(k.public_key())).value().data()), payload.size()), payload);
}

TEST(Crypto_Cose, EveryAlgorithmBothWays) {
    const std::string payload = "payload";
    const bytes aad = {1, 2, 3};
    auto check = [&](const vector<byte>& msg, const cose::key& key) {
        EXPECT_TRUE(cose::verify_sign1(msg, key, view(aad)).has_value());
        EXPECT_FALSE(cose::verify_sign1(msg, key).has_value());   // without the external aad
        auto bad = msg;
        bad[bad.size() - 1] ^= byte(1);
        EXPECT_EQ(cose::verify_sign1(bad, key, view(aad)).error().code(), crypto::errc::verification);
        // the key through its bytes
        auto again = cose::key::parse(key.to_bytes());
        ASSERT_TRUE(again.has_value());
        EXPECT_TRUE(*again == key);
    };
    auto p256 = crypto::p256::private_key::generate();
    check(cose::sign1(view(payload), p256, view(aad)), cose::key(p256.public_key()));
    auto p384 = crypto::p384::private_key::generate();
    check(cose::sign1(view(payload), p384, view(aad)), cose::key(p384.public_key()));
    auto p521 = crypto::p521::private_key::generate();
    check(cose::sign1(view(payload), p521, view(aad)), cose::key(p521.public_key()));
    auto ed = crypto::ed25519::private_key::generate();
    check(cose::sign1(view(payload), ed, view(aad)), cose::key(ed.public_key()));
    auto ed448 = crypto::ed448::private_key::generate();
    check(cose::sign1(view(payload), ed448, view(aad)), cose::key(ed448.public_key()));
    // Ed448's COSE_Key (RFC 9053 §7.2, by hand): {1: 1 (OKP), 3: -8 (EdDSA), -1: 7 (Ed448), -2: x of 57 bytes}
    const auto ek = cose::key(ed448.public_key()).to_bytes();
    const auto x448 = ed448.public_key().bytes();   // owned: public_key() returns by value and bytes() a reference into it (pitfall 1; the probe of 2026-10-25 read freed memory here)
    std::vector<unsigned char> want = {0xa4, 0x01, 0x01, 0x03, 0x27, 0x20, 0x07, 0x21, 0x58, 0x39};
    for (auto c : x448) {
        want.push_back((unsigned char)c);
    }
    EXPECT_EQ(std::vector<unsigned char>(reinterpret_cast<const unsigned char*>(ek.data()), reinterpret_cast<const unsigned char*>(ek.data()) + ek.size()), want);
    ASSERT_TRUE(cose::key::parse(ek)->ed448() != nullptr);
    // an Ed448 x of 32 bytes, an Ed25519 x of 57: refused
    want[9] = 0x20;
    want.resize(10 + 32);
    EXPECT_EQ(cose::key::parse(view(want)).error().code(), crypto::errc::unsupported);
    // a signature of one curve under the other's key: refused
    EXPECT_FALSE(cose::verify_sign1(cose::sign1(view(payload), ed448), cose::key(ed.public_key())).has_value());
    EXPECT_FALSE(cose::verify_sign1(cose::sign1(view(payload), ed), cose::key(ed448.public_key())).has_value());
    auto rsa = crypto::rsa::private_key::generate(2048);
    check(cose::sign1(view(payload), rsa, cose::algorithm::rs256, view(aad)), cose::key(rsa.public_key()));
    check(cose::sign1(view(payload), rsa, cose::algorithm::ps256, view(aad)), cose::key(rsa.public_key(), cose::algorithm::ps256));
    // a key of another algorithm: refused before the signature
    EXPECT_EQ(cose::verify_sign1(cose::sign1(view(payload), rsa, cose::algorithm::rs256), cose::key(rsa.public_key(), cose::algorithm::ps256)).error().code(),
              crypto::errc::verification);
    EXPECT_THROW((void)cose::key(rsa.public_key(), cose::algorithm::es256), std::invalid_argument);
    EXPECT_THROW((void)cose::sign1(view(payload), rsa, cose::algorithm::eddsa), std::invalid_argument);
}

TEST(Crypto_Cose, MalformedKeysAndMessages) {
    auto code = [](const std::string& h) {
        auto k = cose::key::parse(view(unhex(h)));
        return k ? crypto::errc{} : k.error().code();
    };
    EXPECT_EQ(code(""), crypto::errc::malformed);
    EXPECT_EQ(code("80"), crypto::errc::malformed);                   // an array
    EXPECT_EQ(code("a10104"), crypto::errc::unsupported);             // kty 4 (symmetric)
    EXPECT_EQ(code("a0"), crypto::errc::malformed);                   // no kty
    EXPECT_EQ(code("a301022001215820" + std::string(64, '0')), crypto::errc::malformed);   // no y
    EXPECT_EQ(code("a40102200421582000"), crypto::errc::malformed);
    EXPECT_EQ(code("a4010220012158200000000000000000000000000000000000000000000000000000000000000000225820"
                   "0000000000000000000000000000000000000000000000000000000000000000"),
              crypto::errc::invalid_key);                              // (0, 0) is no point
    EXPECT_EQ(code("a3010120062140"), crypto::errc::unsupported);     // an Ed25519 x of 0 bytes
    EXPECT_EQ(code("a301022008"), crypto::errc::malformed);
    auto key = cose::key(crypto::p256::private_key::generate().public_key());
    for (const char* m : {"", "d2", "d283", "d1844043a10126a0", "84404040", "d28443a10126a0f640"}) {
        EXPECT_FALSE(cose::verify_sign1(view(unhex(m)), key).has_value()) << m;
    }
}

// RFC 9052 §3.1: crit (label 2) lists the header parameters a recipient
// must understand to process the message, and none beyond alg is processed
// here: a message with one is refused, not verified with its parameters
// ignored (the audit's crypto-pki 10). In the unprotected bucket, where it
// must not stand, malformed
TEST(Crypto_Cose, ACritParameterIsRefused) {
    auto k = crypto::ed25519::private_key::generate();
    const cose::key key(k.public_key());
    const std::string payload = "payload";
    // a COSE_Sign1 of the protected header and the unprotected one given, signed over its Sig_structure
    auto sign1 = [&](const cbor& protected_map, const cbor& unprotected) {
        const auto ph = protected_map.to_bytes(cbor::deterministic);
        const vector<byte> protected_bytes(ph.begin(), ph.end());
        // Sig_structure (RFC 9052 §4.4) made here with cbor, the oracle of the library's own writer
        const auto tbs = cbor::array({cbor("Signature1"), cbor::bytes(protected_bytes), cbor::bytes(span<const byte>()), cbor::bytes(view(payload))})
                             .to_bytes(cbor::deterministic);
        const auto sig = k.sign(tbs);
        return cbor::tagged(18, cbor::array({cbor::bytes(protected_bytes), unprotected, cbor::bytes(view(payload)),
                                             cbor::bytes(span<const byte>(reinterpret_cast<const byte*>(sig.data()), sig.size()))}))
            .to_bytes(cbor::deterministic);
    };
    const cbor empty = cbor::map(vector<cbor::member>());
    // the helper's own message, {1: -8}, verifies
    EXPECT_TRUE(cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}}), empty), key).has_value());
    // {1: -8, 2: [99], 99: 0}: crit of a parameter not understood
    auto crit = cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}, {cbor(2), cbor::array({cbor(99)})}, {cbor(99), cbor(0)}}), empty), key);
    ASSERT_FALSE(crit.has_value());
    EXPECT_EQ(crit.error().code(), crypto::errc::unsupported);
    // crit of alg alone: still a crit, still refused
    auto alg_only = cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}, {cbor(2), cbor::array({cbor(1)})}}), empty), key);
    ASSERT_FALSE(alg_only.has_value());
    EXPECT_EQ(alg_only.error().code(), crypto::errc::unsupported);
    // in the unprotected bucket, where it must not stand: malformed
    auto unprotected = cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}}), cbor::map({{cbor(2), cbor::array({cbor(99)})}})), key);
    ASSERT_FALSE(unprotected.has_value());
    EXPECT_EQ(unprotected.error().code(), crypto::errc::malformed);
    // another unprotected parameter (a kid) is no crit
    EXPECT_TRUE(cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}}), cbor::map({{cbor(4), cbor::bytes(view(std::string("kid")))}})), key).has_value());
}

// RFC 9052 section 7, RFC 9053 section 7.2: kty, crv and alg are ints (or
// text strings): a CBOR float, even of a whole value (1.0, 6.0, -8.0), is
// none of them — refused as a label value missing or unknown
TEST(Crypto_Cose, AFloatIsNoIntegerLabelValue) {
    auto k = crypto::ed25519::private_key::generate();
    const cbor good = cose::key(k.public_key()).to_cbor();
    ASSERT_TRUE(cose::key::from_cbor(good).has_value());
    auto kty = cose::key::from_cbor(good.set(cbor(1), cbor(1.0)));
    ASSERT_FALSE(kty.has_value());
    EXPECT_EQ(kty.error().code(), crypto::errc::malformed);   // "a COSE_Key without kty"
    auto crv = cose::key::from_cbor(good.set(cbor(-1), cbor(6.0)));
    ASSERT_FALSE(crv.has_value());
    EXPECT_EQ(crv.error().code(), crypto::errc::unsupported);   // no OKP curve of the module
    // the protected header's alg of a COSE_Sign1: the float -8.0 is no alg
    const std::string payload = "payload";
    auto sign1 = [&](const cbor& protected_map) {
        const auto ph = protected_map.to_bytes(cbor::deterministic);
        const vector<byte> protected_bytes(ph.begin(), ph.end());
        const auto tbs = cbor::array({cbor("Signature1"), cbor::bytes(protected_bytes), cbor::bytes(span<const byte>()), cbor::bytes(view(payload))})
                             .to_bytes(cbor::deterministic);
        const auto sig = k.sign(tbs);
        return cbor::tagged(18, cbor::array({cbor::bytes(protected_bytes), cbor::map(vector<cbor::member>()), cbor::bytes(view(payload)),
                                             cbor::bytes(span<const byte>(reinterpret_cast<const byte*>(sig.data()), sig.size()))}))
            .to_bytes(cbor::deterministic);
    };
    const cose::key key(k.public_key());
    EXPECT_TRUE(cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8)}})), key).has_value());
    EXPECT_FALSE(cose::verify_sign1(sign1(cbor::map({{cbor(1), cbor(-8.0)}})), key).has_value());
}

// --- WebAuthn: registration ----------------------------------------------------------------------

TEST(Crypto_WebAuthn, RegistrationFormats) {
    const auto r = rp();
    for (const char* t : {"ec", "ed25519", "rsa"}) {
        Key cred(t);
        Ceremony c;
        auto none = wa::verify_registration(r, string(register_with(cred, c, "none")), view(c.challenge));
        ASSERT_TRUE(none.has_value()) << t << ": " << message(none);
        EXPECT_EQ(none->attestation, wa::attestation_type::none);
        EXPECT_EQ(hex(none->id), hex(c.credential_id));
        EXPECT_EQ(hex(none->public_key.to_bytes()), hex(cred.cose_key()));
        EXPECT_TRUE(none->user_verified);
        EXPECT_FALSE(none->backup_eligible);
        EXPECT_EQ(hex(none->aaguid), hex(c.aaguid));
        ASSERT_EQ(none->transports.size(), 2u);
        EXPECT_EQ(std::string(none->transports[1].as_string_view()), "hybrid");
        auto self = wa::verify_registration(r, string(register_with(cred, c, "packed-self")), view(c.challenge));
        ASSERT_TRUE(self.has_value()) << t << ": " << message(self);
        EXPECT_EQ(self->attestation, wa::attestation_type::self);
        EXPECT_EQ(std::string(self->attestation_format.as_string_view()), "packed");
    }
    Key cred("ec"), attester("ec");
    Ceremony c;
    auto packed = wa::verify_registration(r, string(register_with(cred, c, "packed", &attester)), view(c.challenge));
    ASSERT_TRUE(packed.has_value()) << message(packed);
    EXPECT_EQ(packed->attestation, wa::attestation_type::basic);
    ASSERT_EQ(packed->certificates.size(), 1u);
    auto u2f = wa::verify_registration(r, string(register_with(cred, c, "fido-u2f", &attester)), view(c.challenge));
    ASSERT_TRUE(u2f.has_value()) << message(u2f);
    EXPECT_EQ(std::string(u2f->attestation_format.as_string_view()), "fido-u2f");
    auto apple = wa::verify_registration(r, string(register_with(cred, c, "apple")), view(c.challenge));
    ASSERT_TRUE(apple.has_value()) << message(apple);
    EXPECT_EQ(apple->attestation, wa::attestation_type::basic);
    // extensions in the authenticator data are read past
    Ceremony e;
    e.extensions = true;
    EXPECT_TRUE(wa::verify_registration(r, string(register_with(cred, e, "none")), view(e.challenge)).has_value());
}

TEST(Crypto_WebAuthn, RegistrationChecksFail) {
    const auto r = rp();
    Key cred("ec"), attester("ec");
    auto fails = [&](const Ceremony& c, const std::string& fmt, const std::string& expect, const wa::registration_options& o = {},
                     const bytes* challenge = nullptr, const std::string& ou = "Authenticator Attestation") {
        auto res = wa::verify_registration(r, string(register_with(cred, c, fmt, &attester, ou)), view(challenge ? *challenge : c.challenge), o);
        ASSERT_FALSE(res.has_value()) << expect;
        EXPECT_NE(message(res).find(expect), std::string::npos) << message(res);
    };
    Ceremony c;
    {
        Ceremony x = c;
        x.type = "webauthn.get";
        fails(x, "none", "type");
    }
    {
        const bytes other(32, 0x43);
        fails(c, "none", "challenge", {}, &other);
    }
    {
        Ceremony x = c;
        x.origin = "https://evil.example";
        fails(x, "none", "origin");
    }
    {
        Ceremony x = c;
        x.rp_id = "evil.example";
        fails(x, "none", "RP ID");
    }
    {
        Ceremony x = c;
        x.flags = 0x44;   // no UP
        fails(x, "none", "present");
    }
    {
        Ceremony x = c;
        x.flags = 0x41;   // no UV
        fails(x, "none", "verified", {.require_user_verification = true});
    }
    {
        Ceremony x = c;
        x.flags = 0x55;   // BS without BE
        fails(x, "none", "BS");
    }
    {
        Ceremony x = c;
        x.flags = 0x05;   // no AT
        fails(x, "none", "attested credential data");
    }
    {
        Ceremony x = c;
        x.extra_client_data = ",\"crossOrigin\":true";
        fails(x, "none", "cross-origin");
    }
    fails(c, "none", "algorithm", {.algorithms = vector<cose::algorithm>{cose::algorithm::eddsa}});
    fails(c, "packed", "certificate", {}, nullptr, "Not An Attestation");   // OU wrong
    {
        // the AAGUID of the certificate's extension is another than the authenticator data's
        Ceremony x = c;
        x.cert_aaguid = bytes(16, 0xbb);
        fails(x, "packed", "certificate");
    }
    // an attestation statement of none that is not empty, a format of the module's none
    {
        const bytes ck = cred.cose_key();
        const std::string json = registration_json(c, "none", cbor::map({{cbor("x"), cbor(1)}}), c.auth_data(ck), c.credential_id);
        EXPECT_EQ(wa::verify_registration(r, string(json), view(c.challenge)).error().code(), crypto::errc::malformed);
        const std::string tpm = registration_json(c, "tpm", cbor::map(vector<cbor::member>()), c.auth_data(ck), c.credential_id);
        EXPECT_EQ(wa::verify_registration(r, string(tpm), view(c.challenge)).error().code(), crypto::errc::unsupported);
        const std::string other_id = registration_json(c, "none", cbor::map(vector<cbor::member>()), c.auth_data(ck), bytes(20, 0x22));
        EXPECT_EQ(wa::verify_registration(r, string(other_id), view(c.challenge)).error().code(), crypto::errc::verification);
    }
    // a self attestation signed by another key than the credential's
    {
        Ceremony x = c;
        const bytes ck = cred.cose_key();
        const std::string cd = x.client_data();
        bytes sd = x.auth_data(ck);
        const bytes h = sha256(bytes(cd.begin(), cd.end()));
        sd.insert(sd.end(), h.begin(), h.end());
        const cbor stmt = cbor::map({{cbor("alg"), cbor(-7)}, {cbor("sig"), cbor::bytes(view(Key("ec").sign(sd)))}});
        const std::string forged = registration_json(x, "packed", stmt, x.auth_data(ck), x.credential_id);
        EXPECT_EQ(wa::verify_registration(r, string(forged), view(x.challenge)).error().code(), crypto::errc::verification);
    }
    // a packed self attestation whose alg is the float -7.0: no COSE
    // algorithm identifier (an int, RFC 9052 section 7) — malformed, as
    // with no alg; the integer -7 of the same statement verifies
    {
        Ceremony x = c;
        const bytes ck = cred.cose_key();
        const std::string cd = x.client_data();
        bytes sd = x.auth_data(ck);
        const bytes h = sha256(bytes(cd.begin(), cd.end()));
        sd.insert(sd.end(), h.begin(), h.end());
        auto with_alg = [&](const cbor& alg) {
            const cbor stmt = cbor::map({{cbor("alg"), alg}, {cbor("sig"), cbor::bytes(view(cred.sign(sd)))}});
            return wa::verify_registration(r, string(registration_json(x, "packed", stmt, x.auth_data(ck), x.credential_id)), view(x.challenge));
        };
        EXPECT_TRUE(with_alg(cbor(-7)).has_value());
        auto f = with_alg(cbor(-7.0));
        ASSERT_FALSE(f.has_value());
        EXPECT_EQ(f.error().code(), crypto::errc::malformed);
    }
    // what is not an answer
    for (const char* j : {"", "{}", "[]", "{\"type\":\"public-key\",\"id\":\"AA\",\"rawId\":\"AQ\"}", "{\"type\":\"other\",\"id\":\"AA\",\"rawId\":\"AA\"}"}) {
        EXPECT_FALSE(wa::verify_registration(r, j, view(c.challenge)).has_value()) << j;
    }
}

// --- WebAuthn: authentication --------------------------------------------------------------------

TEST(Crypto_WebAuthn, Authentication) {
    const auto r = rp();
    for (const char* t : {"ec", "ed25519", "rsa"}) {
        Key cred(t);
        Ceremony c;
        auto stored = wa::verify_registration(r, string(register_with(cred, c, "none")), view(c.challenge));
        ASSERT_TRUE(stored.has_value()) << message(stored);
        Ceremony l = login();
        const bytes handle = {7, 7, 7};
        const std::string answer = assertion_json(cred, l, handle);
        EXPECT_EQ(hex(wa::credential_id(string(answer)).value()), hex(c.credential_id));
        auto a = wa::verify_authentication(r, string(answer), view(l.challenge), *stored);
        ASSERT_TRUE(a.has_value()) << t << ": " << std::string(a.error().message().as_string_view());
        EXPECT_EQ(a->sign_count, 5u);
        EXPECT_TRUE(a->user_verified);
        EXPECT_EQ(hex(a->user_handle), "070707");
        // the counter stored, the next login must count higher
        stored->sign_count = a->sign_count;
        auto again = wa::verify_authentication(r, string(answer), view(l.challenge), *stored);
        ASSERT_FALSE(again.has_value());
        EXPECT_NE(std::string(again.error().message().as_string_view()).find("counter"), std::string::npos);
        EXPECT_TRUE(wa::verify_authentication(r, string(answer), view(l.challenge), *stored, {.allow_counter_regression = true}).has_value());
    }
}

TEST(Crypto_WebAuthn, AuthenticationChecksFail) {
    const auto r = rp();
    Key cred("ec");
    Ceremony c;
    auto stored = wa::verify_registration(r, string(register_with(cred, c, "none")), view(c.challenge)).value();
    auto fails = [&](const Ceremony& l, const std::string& expect, const wa::authentication_options& o = {}, const Key* signer = nullptr,
                     const bytes* challenge = nullptr) {
        auto a = wa::verify_authentication(r, string(assertion_json(signer ? *signer : cred, l)), view(challenge ? *challenge : l.challenge), stored, o);
        ASSERT_FALSE(a.has_value()) << expect;
        EXPECT_NE(std::string(a.error().message().as_string_view()).find(expect), std::string::npos) << std::string(a.error().message().as_string_view());
    };
    Ceremony l = login();
    {
        Ceremony x = l;
        x.type = "webauthn.create";
        fails(x, "type");
    }
    {
        const bytes other(32, 1);
        fails(l, "challenge", {}, nullptr, &other);
    }
    {
        Ceremony x = l;
        x.origin = "https://example.com.evil.example";
        fails(x, "origin");
    }
    {
        Ceremony x = l;
        x.rp_id = "login.example.com";
        fails(x, "RP ID");
    }
    {
        Ceremony x = l;
        x.flags = 0x04;
        fails(x, "present");
    }
    {
        Ceremony x = l;
        x.flags = 0x01;
        fails(x, "verified", {.require_user_verification = true});
    }
    {
        Ceremony x = l;
        x.flags = 0x0d;   // BE now, not at the registration
        fails(x, "backup eligibility");
    }
    {
        Key other("ec");
        fails(l, "signature", {}, &other);
    }
    {
        Ceremony x = l;
        x.credential_id = bytes(20, 0x99);
        fails(x, "another credential");
    }
    // a login answer from a second origin of the site passes
    Ceremony second = l;
    second.origin = "https://login.example.com";
    EXPECT_TRUE(wa::verify_authentication(r, string(assertion_json(cred, second)), view(second.challenge), stored).has_value());
    // counters of 0 on both sides (a synced passkey) pass
    Ceremony zero = l;
    zero.counter = 0;
    EXPECT_TRUE(wa::verify_authentication(r, string(assertion_json(cred, zero)), view(zero.challenge), stored).has_value());
}

TEST(Crypto_WebAuthn, Options) {
    const auto r = rp();
    wa::user u{vector<byte>{byte(1), byte(2)}, "alice", "Alice \"A\""};
    const bytes ch = {0xde, 0xad};
    const std::string j(wa::creation_options(r, u, view(ch)).as_string_view());
    auto parsed = sgcl::encoding::json::parse(string(j));
    ASSERT_TRUE(parsed.has_value()) << j;
    EXPECT_EQ(std::string((*parsed)["rp"]["id"].as_string().as_string_view()), "example.com");
    EXPECT_EQ(std::string((*parsed)["user"]["id"].as_string().as_string_view()), "AQI");
    EXPECT_EQ(std::string((*parsed)["user"]["displayName"].as_string().as_string_view()), "Alice \"A\"");
    EXPECT_EQ(std::string((*parsed)["challenge"].as_string().as_string_view()), "3q0");
    EXPECT_EQ((*parsed)["pubKeyCredParams"].size(), 3u);
    EXPECT_EQ(exact_int((*parsed)["pubKeyCredParams"][0]["alg"]).value_or(0), -7);
    EXPECT_EQ(std::string((*parsed)["authenticatorSelection"]["residentKey"].as_string().as_string_view()), "required");
    const std::string q(wa::request_options(r, view(ch), vector<vector<byte>>{vector<byte>{byte(9)}}).as_string_view());
    auto rq = sgcl::encoding::json::parse(string(q));
    ASSERT_TRUE(rq.has_value()) << q;
    EXPECT_EQ(std::string((*rq)["allowCredentials"][0]["id"].as_string().as_string_view()), "CQ");
    EXPECT_EQ(std::string((*rq)["rpId"].as_string().as_string_view()), "example.com");
    EXPECT_EQ(wa::challenge().size(), 32u);
    EXPECT_NE(hex(wa::challenge()), hex(wa::challenge()));
}

// The CBOR item lengths authenticator data is cut by
TEST(Crypto_WebAuthn, CborItemSize) {
    using sgcl::crypto::webauthn::detail::cbor_size;
    auto size = [](const std::string& h) {
        const bytes b = unhex(h);
        return cbor_size(b.data(), b.size());
    };
    EXPECT_EQ(size("00"), 1u);
    EXPECT_EQ(size("1903e8"), 3u);
    EXPECT_EQ(size("4401020304ff"), 5u);
    EXPECT_EQ(size("a26161016162820203"), 9u);
    EXPECT_EQ(size("9f0102ff"), 4u);                      // indefinite
    EXPECT_EQ(size("5f42010243030405ff"), 9u);
    EXPECT_EQ(size("c11a514b67b0"), 6u);                  // a tag
    EXPECT_EQ(size("44010203"), 0u);                      // cut
    EXPECT_EQ(size("1c"), 0u);                            // reserved
    EXPECT_EQ(size("9b00000000ffffffff"), 0u);            // more items than bytes
    EXPECT_EQ(size(std::string(40, '8') + "1"), 0u);      // nested too deep
}

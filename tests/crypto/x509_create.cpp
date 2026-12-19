//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Certificates and certificate requests made (x509::create_certificate,
// create_certificate_request) and requests read (certificate_request), held
// to OpenSSL's libcrypto: what is made parses there, its signature verifies
// there under the issuer's key (every kind: P-256, P-384, P-521, Ed25519, Ed448, RSA), its
// extensions read there as written, a chain of it verifies with
// X509_verify_cert; a request OpenSSL makes reads here and its signature
// verifies; the templates that cannot be written refused, requests that are
// not ones refused, a signature altered refused.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/encoding.h>

#include <openssl/bio.h>
#include <openssl/cms.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/x509.h>
#include <openssl/x509_vfy.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.data(), s.size());
    }

    struct X509Free {
        void operator()(X509* x) const {
            X509_free(x);
        }
    };
    struct ReqFree {
        void operator()(X509_REQ* x) const {
            X509_REQ_free(x);
        }
    };
    struct KeyFree {
        void operator()(EVP_PKEY* k) const {
            EVP_PKEY_free(k);
        }
    };
    using X509Ptr = std::unique_ptr<X509, X509Free>;
    using ReqPtr = std::unique_ptr<X509_REQ, ReqFree>;
    using KeyPtr = std::unique_ptr<EVP_PKEY, KeyFree>;

    X509Ptr openssl_cert(const slice<const byte>& der) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(der.data());
        return X509Ptr(d2i_X509(nullptr, &p, long(der.size())));
    }

    ReqPtr openssl_req(span<const byte> der) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(der.data());
        return ReqPtr(d2i_X509_REQ(nullptr, &p, long(der.size())));
    }

    // The six kinds of key, each with its PKCS #8 for OpenSSL
    struct Keys {
        crypto::p256::private_key p256 = crypto::p256::private_key::generate();
        crypto::p384::private_key p384 = crypto::p384::private_key::generate();
        crypto::p521::private_key p521 = crypto::p521::private_key::generate();
        crypto::ed25519::private_key ed25519 = crypto::ed25519::private_key::generate();
        crypto::ed448::private_key ed448 = crypto::ed448::private_key::generate();
        crypto::rsa::private_key rsa = crypto::rsa::private_key::generate(2048);
    };

    template<class K>
    KeyPtr openssl_public(const K& k) {
        auto der = k.public_key().to_pkix_der();
        const unsigned char* p = reinterpret_cast<const unsigned char*>(der.data());
        return KeyPtr(d2i_PUBKEY(nullptr, &p, long(der.size())));
    }

    std::string openssl_ext(X509* x, int nid) {
        int i = X509_get_ext_by_NID(x, nid, -1);
        if (i < 0) {
            return "";
        }
        X509_EXTENSION* e = X509_get_ext(x, i);
        BIO* b = BIO_new(BIO_s_mem());
        X509V3_EXT_print(b, e, 0, 0);
        char* data = nullptr;
        long n = BIO_get_mem_data(b, &data);
        std::string out(data, size_t(n));
        BIO_free(b);
        return out;
    }

    x509::ip_address v4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
        x509::ip_address ip;
        ip.size = 4;
        ip.bytes[0] = byte(a);
        ip.bytes[1] = byte(b);
        ip.bytes[2] = byte(c);
        ip.bytes[3] = byte(d);
        return ip;
    }

    // A CA and a leaf it issued for one kind of issuer key, checked by OpenSSL
    template<class K>
    void chain_of(const K& ca_key, const x509::signing_key& leaf_signer, const vector<byte>& leaf_spki) {
        x509::certificate_template ct;
        ct.common_name = "sgcl test CA";
        ct.organization = {"SGCL", "Tests & Co"};
        ct.is_ca = true;
        ct.max_path_length = 1;
        auto ca = value_of(x509::create_certificate(ct, ca_key));
        EXPECT_TRUE(ca.is_ca());
        EXPECT_EQ(ca.max_path_length(), 1);
        EXPECT_EQ(text(ca.subject().common_name()), "sgcl test CA");
        EXPECT_EQ(ca.subject().organization().size(), 2u);
        EXPECT_TRUE(ca.allows(x509::key_usage::cert_sign));
        EXPECT_FALSE(ca.subject_key_id().empty());
        EXPECT_TRUE(ca.check_signature_from(ca).has_value());
        x509::certificate_template lt;
        lt.common_name = "example.test";
        lt.dns_names = {"example.test", "*.example.test"};
        lt.ip_addresses = {v4(192, 0, 2, 1)};
        lt.email_addresses = {"admin@example.test"};
        lt.uris = {"https://example.test/"};
        lt.ext_key_usages = {x509::ext_key_usage::server_auth, x509::ext_key_usage::client_auth};
        auto leaf = value_of(x509::create_certificate(lt, leaf_spki.as_slice(), ca, ca_key));
        EXPECT_TRUE(leaf.check_signature_from(ca).has_value());
        EXPECT_EQ(leaf.authority_key_id(), ca.subject_key_id());
        EXPECT_EQ(leaf.dns_names().size(), 2u);
        EXPECT_EQ(leaf.ip_addresses().size(), 1u);
        EXPECT_EQ(leaf.email_addresses().size(), 1u);
        EXPECT_EQ(leaf.uris().size(), 1u);
        EXPECT_FALSE(leaf.is_ca());
        EXPECT_TRUE(leaf.has_basic_constraints());
        // OpenSSL: both parse, the leaf verifies under the CA's key, the chain verifies
        auto oca = openssl_cert(ca.raw());
        auto oleaf = openssl_cert(leaf.raw());
        ASSERT_TRUE(oca && oleaf);
        KeyPtr pub = openssl_public(ca_key);
        ASSERT_TRUE(pub);
        EXPECT_EQ(X509_verify(oleaf.get(), pub.get()), 1);
        EXPECT_EQ(X509_verify(oca.get(), pub.get()), 1);
        EXPECT_EQ(X509_check_host(oleaf.get(), "a.example.test", 0, 0, nullptr), 1);
        EXPECT_EQ(X509_check_ip_asc(oleaf.get(), "192.0.2.1", 0), 1);
        EXPECT_EQ(X509_check_ca(oca.get()), 1);
        EXPECT_NE(openssl_ext(oleaf.get(), NID_ext_key_usage).find("TLS Web Server Authentication"), std::string::npos);
        EXPECT_NE(openssl_ext(oca.get(), NID_basic_constraints).find("CA:TRUE"), std::string::npos);
        EXPECT_NE(openssl_ext(oca.get(), NID_basic_constraints).find("pathlen:1"), std::string::npos);
        X509_STORE* store = X509_STORE_new();
        X509_STORE_add_cert(store, oca.get());
        X509_STORE_CTX* ctx = X509_STORE_CTX_new();
        X509_STORE_CTX_init(ctx, store, oleaf.get(), nullptr);
        EXPECT_EQ(X509_verify_cert(ctx), 1) << X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx));
        X509_STORE_CTX_free(ctx);
        X509_STORE_free(store);
        // and the module's own verification
        x509::certificate_pool pool;
        pool.add(ca);
        x509::verify_options vo;
        vo.roots = pool;
        vo.dns_name = "www.example.test";
        auto v = leaf.verify(vo);
        EXPECT_TRUE(v.has_value()) << (v ? "" : text(v.error().message()));
        (void)leaf_signer;
    }
}

TEST(X509Create, ChainsOfEveryKindOfIssuerKey) {
    Keys k;
    auto leaf_spki = k.p256.public_key().to_pkix_der();
    chain_of(k.p256, k.p256, leaf_spki);
    chain_of(k.p384, k.p256, leaf_spki);
    chain_of(k.p521, k.p256, leaf_spki);
    chain_of(k.ed25519, k.p256, leaf_spki);
    chain_of(k.ed448, k.p256, leaf_spki);
    chain_of(k.rsa, k.p256, leaf_spki);
    // a leaf of each kind of subject key
    for (auto spki : {k.p384.public_key().to_pkix_der(), k.p521.public_key().to_pkix_der(), k.ed25519.public_key().to_pkix_der(),
                      k.ed448.public_key().to_pkix_der(), k.rsa.public_key().to_pkix_der()}) {
        chain_of(k.p256, k.p256, spki);
    }
}

TEST(X509Create, TheFieldsAsWritten) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.serial_number = {byte(0x01), byte(0x02), byte(0x03)};
    t.not_before = time::datetime::from_unix(1800000000, time::zone::utc());
    t.not_after = time::datetime::from_unix(4102444800 + 86400, time::zone::utc());   // 2100-01-02: GeneralizedTime
    t.key_usage = x509::key_usage::digital_signature | x509::key_usage::key_agreement;
    t.ext_key_usages = {x509::ext_key_usage::any, x509::ext_key_usage::server_auth, x509::ext_key_usage::client_auth, x509::ext_key_usage::code_signing,
                        x509::ext_key_usage::email_protection, x509::ext_key_usage::ipsec_end_system, x509::ext_key_usage::ipsec_tunnel,
                        x509::ext_key_usage::ipsec_user, x509::ext_key_usage::time_stamping, x509::ext_key_usage::ocsp_signing,
                        x509::ext_key_usage::microsoft_server_gated_crypto, x509::ext_key_usage::netscape_server_gated_crypto,
                        x509::ext_key_usage::microsoft_commercial_code_signing, x509::ext_key_usage::microsoft_kernel_code_signing};
    x509::extension custom;
    custom.oid = "1.3.6.1.4.1.99999.1";
    custom.critical = false;
    custom.value = {byte(0x05), byte(0x00)};
    t.extensions = {custom};
    auto c = value_of(x509::create_certificate(t, key));
    EXPECT_EQ(c.version(), 3);
    ASSERT_EQ(c.serial_number().size(), 3u);
    EXPECT_EQ(c.serial_number()[2], byte(0x03));
    EXPECT_EQ(c.not_before().unix_seconds(), 1800000000);
    EXPECT_EQ(c.not_after().unix_seconds(), 4102444800 + 86400);
    EXPECT_TRUE(c.allows(x509::key_usage::key_agreement));
    EXPECT_FALSE(c.allows(x509::key_usage::cert_sign));
    EXPECT_EQ(c.ext_key_usages().size(), t.ext_key_usages.size());
    for (size_t i = 0; i < t.ext_key_usages.size(); ++i) {
        EXPECT_EQ(c.ext_key_usages()[i], t.ext_key_usages[i]);
    }
    bool found = false;
    for (auto& e : c.extensions()) {
        if (text(e.oid) == "1.3.6.1.4.1.99999.1") {
            found = true;
            EXPECT_EQ(e.value.size(), 2u);
        }
    }
    EXPECT_TRUE(found);
    EXPECT_TRUE(c.subject().empty());
    auto o = openssl_cert(c.raw());
    ASSERT_TRUE(o);
    ASN1_TIME* na = X509_get_notAfter(o.get());
    EXPECT_EQ(ASN1_STRING_type(na), V_ASN1_GENERALIZEDTIME);
    ASN1_TIME* nb = X509_get_notBefore(o.get());
    EXPECT_EQ(ASN1_STRING_type(nb), V_ASN1_UTCTIME);
    // the defaults: a random positive serial of 16 bytes, a year from now
    auto d = value_of(x509::create_certificate(x509::certificate_template{}, key));
    EXPECT_EQ(d.serial_number().size(), 16u);
    EXPECT_EQ((d.serial_number()[0] & byte(0x80)), byte(0));
    EXPECT_NEAR(double(d.not_after().unix_seconds() - d.not_before().unix_seconds()), 365.0 * 86400, 2);
    EXPECT_TRUE(d.allows(x509::key_usage::digital_signature));
    // an RSA leaf gets keyEncipherment too
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto r = value_of(x509::create_certificate(x509::certificate_template{}, rsa));
    EXPECT_TRUE(r.allows(x509::key_usage::key_encipherment));
    // an extension of the template replaces the module's own of its OID
    x509::certificate_template san;
    san.dns_names = {"ours.test"};
    x509::extension theirs;
    theirs.oid = "2.5.29.17";
    theirs.value = {byte(0x30), byte(0x0b), byte(0x82), byte(0x09), byte('t'), byte('h'), byte('e'), byte('i'), byte('r'), byte('s'), byte('.'), byte('t'), byte('t')};
    san.extensions = {theirs};
    auto s = value_of(x509::create_certificate(san, key));
    ASSERT_EQ(s.dns_names().size(), 1u);
    EXPECT_EQ(text(s.dns_names()[0]), "theirs.tt");
}

TEST(X509Create, TemplatesThatCannotBeWritten) {
    auto key = crypto::p256::private_key::generate();
    auto throws = [&](const x509::certificate_template& t) {
        EXPECT_THROW((void)value_of(x509::create_certificate(t, key)), std::invalid_argument);
    };
    x509::certificate_template backwards;
    backwards.not_before = time::now();
    backwards.not_after = time::now() - std::chrono::hours(1);
    throws(backwards);
    x509::certificate_template long_serial;
    long_serial.serial_number = vector<byte>(21, byte(1));
    throws(long_serial);
    x509::certificate_template negative;
    negative.serial_number = {byte(0x80)};
    throws(negative);
    x509::certificate_template idn;
    idn.dns_names = {"żółw.test"};
    throws(idn);
    x509::certificate_template empty_name;
    empty_name.dns_names = {""};
    throws(empty_name);
    x509::certificate_template bad_ip;
    bad_ip.ip_addresses = {x509::ip_address{}};
    throws(bad_ip);
    x509::certificate_template bad_oid;
    bad_oid.extensions = {x509::extension{"1", false, {}}};
    throws(bad_oid);
    x509::certificate_template bad_oid2;
    bad_oid2.extensions = {x509::extension{"3.1.2", false, {}}};
    throws(bad_oid2);
    x509::certificate_template twice;
    twice.extensions = {x509::extension{"1.2.3", false, {byte(5), byte(0)}}, x509::extension{"1.2.3", false, {byte(5), byte(0)}}};
    throws(twice);
    x509::certificate_template path;
    path.is_ca = true;
    path.max_path_length = -1;
    throws(path);
    x509::certificate_template bad_eku;
    bad_eku.ext_key_usages = {x509::ext_key_usage(0)};
    throws(bad_eku);
    x509::certificate_request_template rq;
    rq.email_addresses = {"ünicode@example.test"};
    EXPECT_THROW((void)value_of(x509::create_certificate_request(rq, key)), std::invalid_argument);
}

// The names of certificates go into the messages of verification errors,
// which programs log (net::tls does): their controls, C1 and bidirectional
// controls written as \xHH there, so that a CN of "x\nERROR ..." forges no
// line of a log (the audit's crypto-pki 15); the name itself, Go's text,
// kept as it is
TEST(X509Create, TheControlsOfANameEscapedInErrors) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_template t;
    t.common_name = "x\nERROR forged line\x1b[2J\xe2\x80\xae";
    auto parent = value_of(x509::create_certificate(t, key));   // self-signed, not a CA
    x509::certificate_template ct;
    ct.common_name = "child";
    auto child = value_of(x509::create_certificate(ct, crypto::p256::private_key::generate()));
    auto r = child.check_signature_from(parent);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().reason(), x509::reason::not_a_ca);
    const std::string m(r.error().message().as_string_view());
    EXPECT_EQ(m.find('\n'), std::string::npos) << m;
    EXPECT_EQ(m.find('\x1b'), std::string::npos) << m;
    EXPECT_EQ(m.find("\xe2\x80\xae"), std::string::npos) << m;
    EXPECT_NE(m.find("x\\x0AERROR forged line\\x1B[2J\\xE2\\x80\\xAE"), std::string::npos) << m;
    EXPECT_NE(text(parent.subject().to_string()).find('\n'), std::string::npos);
    // a name of UTF-8 text is kept
    x509::certificate_template u;
    u.common_name = "zażółć";
    auto named = value_of(x509::create_certificate(u, crypto::p256::private_key::generate()));
    const std::string mu(child.check_signature_from(named).error().message().as_string_view());
    EXPECT_NE(mu.find("CN=zażółć"), std::string::npos) << mu;
}

TEST(X509Create, RequestsOfEveryKindHeldToOpenSsl) {
    Keys k;
    x509::certificate_request_template t;
    t.common_name = "example.test";
    t.organization = {"SGCL"};
    t.dns_names = {"example.test", "www.example.test"};
    t.ip_addresses = {v4(127, 0, 0, 1)};
    t.email_addresses = {"admin@example.test"};
    t.uris = {"urn:example"};
    auto check = [&](const x509::certificate_request& r) {
        EXPECT_TRUE(r.check_signature().has_value());
        EXPECT_EQ(text(r.subject().common_name()), "example.test");
        EXPECT_EQ(r.dns_names().size(), 2u);
        EXPECT_EQ(r.ip_addresses().size(), 1u);
        EXPECT_EQ(r.email_addresses().size(), 1u);
        EXPECT_EQ(r.uris().size(), 1u);
        auto o = openssl_req(r.raw());
        ASSERT_TRUE(o);
        KeyPtr pub(X509_REQ_get_pubkey(o.get()));
        EXPECT_EQ(X509_REQ_verify(o.get(), pub.get()), 1);
        STACK_OF(X509_EXTENSION)* exts = X509_REQ_get_extensions(o.get());
        ASSERT_NE(exts, nullptr);
        EXPECT_EQ(sk_X509_EXTENSION_num(exts), 1);
        sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
        // the same request again from its own bytes, and from PEM
        auto back = x509::certificate_request::parse(r.raw());
        ASSERT_TRUE(back.has_value());
        EXPECT_TRUE(*back == r);
        auto pem = encoding::pem("CERTIFICATE REQUEST", vector<byte>(r.raw().begin(), r.raw().end())).to_string();
        auto from_pem = x509::certificate_request::from_pem(string::concat("junk\n", pem));
        ASSERT_TRUE(from_pem.has_value());
        EXPECT_TRUE(*from_pem == r);
        auto old_label = encoding::pem("NEW CERTIFICATE REQUEST", vector<byte>(r.raw().begin(), r.raw().end())).to_string();
        EXPECT_TRUE(x509::certificate_request::from_pem(old_label).has_value());
    };
    check(value_of(x509::create_certificate_request(t, k.p256)));
    check(value_of(x509::create_certificate_request(t, k.p384)));
    check(value_of(x509::create_certificate_request(t, k.p521)));
    check(value_of(x509::create_certificate_request(t, k.ed25519)));
    check(value_of(x509::create_certificate_request(t, k.ed448)));
    check(value_of(x509::create_certificate_request(t, k.rsa)));
    // a request with nothing but a key: no attribute
    auto bare = value_of(x509::create_certificate_request(x509::certificate_request_template{}, k.p256));
    EXPECT_TRUE(bare.check_signature().has_value());
    EXPECT_TRUE(bare.subject().empty());
    EXPECT_TRUE(bare.extensions().empty());
    auto ob = openssl_req(bare.raw());
    ASSERT_TRUE(ob);
    KeyPtr pub(X509_REQ_get_pubkey(ob.get()));
    EXPECT_EQ(X509_REQ_verify(ob.get(), pub.get()), 1);
}

TEST(X509Create, ARequestOpenSslMadeReadsHere) {
    EVP_PKEY* key = EVP_EC_gen("P-256");
    ASSERT_NE(key, nullptr);
    X509_REQ* req = X509_REQ_new();
    X509_REQ_set_version(req, 0);
    X509_NAME* name = X509_REQ_get_subject_name(req);
    X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("openssl.test"), -1, -1, 0);
    X509_REQ_set_pubkey(req, key);
    STACK_OF(X509_EXTENSION)* exts = sk_X509_EXTENSION_new_null();
    sk_X509_EXTENSION_push(exts, X509V3_EXT_conf_nid(nullptr, nullptr, NID_subject_alt_name, "DNS:openssl.test, IP:10.0.0.1"));
    X509_REQ_add_extensions(req, exts);
    sk_X509_EXTENSION_pop_free(exts, X509_EXTENSION_free);
    ASSERT_GT(X509_REQ_sign(req, key, EVP_sha256()), 0);
    unsigned char* der = nullptr;
    int n = i2d_X509_REQ(req, &der);
    ASSERT_GT(n, 0);
    auto r = x509::certificate_request::parse(span<const byte>(reinterpret_cast<const byte*>(der), size_t(n)));
    ASSERT_TRUE(r.has_value()) << text(r.error().message());
    EXPECT_TRUE(r->check_signature().has_value());
    EXPECT_EQ(text(r->subject().common_name()), "openssl.test");
    ASSERT_EQ(r->dns_names().size(), 1u);
    EXPECT_EQ(text(r->dns_names()[0]), "openssl.test");
    ASSERT_EQ(r->ip_addresses().size(), 1u);
    EXPECT_EQ(r->ip_addresses()[0].bytes[0], byte(10));
    EXPECT_EQ(r->public_key().kind(), x509::key_kind::p256);
    EXPECT_EQ(r->signature_algorithm(), x509::signature_algorithm::ecdsa_with_sha256);
    OPENSSL_free(der);
    X509_REQ_free(req);
    EVP_PKEY_free(key);
}

TEST(X509Create, RequestsThatAreNotOnes) {
    auto key = crypto::p256::private_key::generate();
    x509::certificate_request_template t;
    t.dns_names = {"example.test"};
    auto r = value_of(x509::create_certificate_request(t, key));
    std::vector<uint8_t> der(reinterpret_cast<const uint8_t*>(r.raw().data()), reinterpret_cast<const uint8_t*>(r.raw().data()) + r.raw().size());
    auto parse = [](const std::vector<uint8_t>& v) {
        return x509::certificate_request::parse(span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()));
    };
    // empty, cut short, with a byte after it
    EXPECT_FALSE(parse({}).has_value());
    for (size_t cut : {size_t(1), size_t(10), der.size() / 2, der.size() - 1}) {
        auto shorter = std::vector<uint8_t>(der.begin(), der.begin() + long(cut));
        auto p = parse(shorter);
        ASSERT_FALSE(p.has_value());
        EXPECT_EQ(p.error().code(), crypto::errc::malformed);
    }
    auto longer = der;
    longer.push_back(0);
    EXPECT_FALSE(parse(longer).has_value());
    // a signature altered: parses, does not verify
    auto altered = der;
    altered[der.size() - 3] ^= 1;
    auto a = parse(altered);
    ASSERT_TRUE(a.has_value());
    auto chk = a->check_signature();
    ASSERT_FALSE(chk.has_value());
    EXPECT_EQ(chk.error().reason(), x509::reason::invalid_signature);
    // a certificate is not a request; a PEM text without one
    auto cert = value_of(x509::create_certificate(x509::certificate_template{}, key));
    EXPECT_FALSE(x509::certificate_request::parse(cert.raw()).has_value());
    EXPECT_FALSE(x509::certificate_request::from_pem("no PEM here").has_value());
    // past the size of a certificate
    std::vector<uint8_t> huge(200 * 1024, 0x30);
    EXPECT_FALSE(parse(huge).has_value());
}

namespace {
    // A DER element of the tag around the content, its length in the
    // shortest form
    std::vector<uint8_t> der_tlv(uint8_t tag, const std::vector<uint8_t>& content) {
        std::vector<uint8_t> out{tag};
        const size_t n = content.size();
        if (n < 0x80) {
            out.push_back(uint8_t(n));
        } else if (n < 0x100) {
            out.insert(out.end(), {0x81, uint8_t(n)});
        } else {
            out.insert(out.end(), {0x82, uint8_t(n >> 8), uint8_t(n)});
        }
        out.insert(out.end(), content.begin(), content.end());
        return out;
    }

    std::vector<uint8_t> der_cat(std::initializer_list<std::vector<uint8_t>> parts) {
        std::vector<uint8_t> out;
        for (auto& p : parts) {
            out.insert(out.end(), p.begin(), p.end());
        }
        return out;
    }

    std::vector<uint8_t> raw_bytes_of(const slice<const byte>& s) {
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), reinterpret_cast<const uint8_t*>(s.data()) + s.size());
    }

    // An AttributeTypeAndValue of the type (2.5.4.x) and a UTF8String
    std::vector<uint8_t> der_atav(uint8_t type, std::string_view value) {
        return der_tlv(0x30, der_cat({{0x06, 0x03, 0x55, 0x04, type}, der_tlv(0x0c, std::vector<uint8_t>(value.begin(), value.end()))}));
    }

    // The header of the DER element at p (n bytes): its size and the
    // content's length; false past the end
    bool der_header(const uint8_t* p, size_t n, size_t& header, size_t& length) {
        if (n < 2) {
            return false;
        }
        if (p[1] < 0x80) {
            header = 2;
            length = p[1];
        } else {
            const size_t k = p[1] & 0x7f;
            if (k == 0 || k > 4 || n < 2 + k) {
                return false;
            }
            header = 2 + k;
            length = 0;
            for (size_t i = 0; i < k; ++i) {
                length = length << 8 | p[2 + i];
            }
        }
        return length <= n - header;
    }

    // The content of a whole element
    std::vector<uint8_t> der_content(const std::vector<uint8_t>& element) {
        size_t header = 0, length = 0;
        EXPECT_TRUE(der_header(element.data(), element.size(), header, length));
        return std::vector<uint8_t>(element.begin() + long(header), element.begin() + long(header + length));
    }

    // X.690 §11.6: x before y, the encodings compared as octet strings, the
    // shorter padded with zeros
    bool der_less(const uint8_t* x, size_t xn, const uint8_t* y, size_t yn) {
        const size_t m = std::min(xn, yn);
        const int c = m ? std::memcmp(x, y, m) : 0;
        if (c != 0) {
            return c < 0;
        }
        for (size_t i = m; i < yn; ++i) {
            if (y[i]) {
                return true;
            }
        }
        return false;
    }

    // Whether every SET in the DER elements [p, p + n), at any depth of
    // constructed elements, holds its elements in DER's order; false for
    // what does not read
    bool sets_in_der_order(const uint8_t* p, size_t n) {
        size_t at = 0;
        while (at < n) {
            size_t header = 0, length = 0;
            if (!der_header(p + at, n - at, header, length)) {
                return false;
            }
            const uint8_t* c = p + at + header;
            if (p[at] == 0x31) {
                const uint8_t* prev = nullptr;
                size_t prev_n = 0;
                for (size_t i = 0; i < length;) {
                    size_t h = 0, l = 0;
                    if (!der_header(c + i, length - i, h, l)) {
                        return false;
                    }
                    if (prev && der_less(c + i, h + l, prev, prev_n)) {
                        return false;
                    }
                    prev = c + i;
                    prev_n = h + l;
                    i += h + l;
                }
            }
            if ((p[at] & 0x20) && !sets_in_der_order(c, length)) {
                return false;
            }
            at += header + length;
        }
        return true;
    }
}

// Reading is lenient, writing strict (the owner, 2026-10-10): a SET OF out
// of DER's order (X.690 §11.6) is read, as Go and OpenSSL read it — a
// multi-valued RDN of a certificate's and of a request's subject, a
// request's attributes and an attribute's values — its members kept in the
// order of the encoding (the name compares and is written again as read)
TEST(X509Create, AnUnorderedSetIsRead) {
    auto key = crypto::p256::private_key::generate();
    const auto cn = der_atav(0x03, "a");   // 30 08 06 03 55 04 03 ...
    const auto o = der_atav(0x0a, "a");    // 30 08 06 03 55 04 0a ...: after cn in DER
    const auto unordered = der_tlv(0x30, der_tlv(0x31, der_cat({o, cn})));
    // a request: its subject, its attributes (challengePassword, 9.7, after
    // unstructuredAddress, 9.8) and the values of one (b before a)
    auto real = value_of(x509::create_certificate_request(x509::certificate_request_template{}, key));
    const auto raw = raw_bytes_of(real.raw());
    const auto tbs = raw_bytes_of(real.raw_tbs());
    const size_t header = raw.size() - der_content(raw).size();
    const std::vector<uint8_t> request_tail(raw.begin() + long(header + tbs.size()), raw.end());   // the signature's algorithm and the signature
    const auto spki = raw_bytes_of(real.raw_subject_public_key_info());
    auto attribute = [](uint8_t last, std::initializer_list<std::vector<uint8_t>> values) {
        return der_tlv(0x30, der_cat({{0x06, 0x09, 0x2a, 0x86, 0x48, 0x86, 0xf7, 0x0d, 0x01, 0x09, last}, der_tlv(0x31, der_cat(values))}));
    };
    const auto a = der_tlv(0x0c, {'a'});
    const auto b = der_tlv(0x0c, {'b'});
    const auto attributes = der_cat({attribute(8, {b, a}), attribute(7, {a})});
    const auto info = der_tlv(0x30, der_cat({{0x02, 0x01, 0x00}, unordered, spki, der_tlv(0xa0, attributes)}));
    const auto request = der_tlv(0x30, der_cat({info, request_tail}));
    auto r = x509::certificate_request::parse(span<const byte>(reinterpret_cast<const byte*>(request.data()), request.size()));
    ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
    ASSERT_EQ(r->subject().attributes().size(), 2u);
    EXPECT_EQ(text(r->subject().attributes()[0].oid), "2.5.4.10");   // as read
    EXPECT_EQ(text(r->subject().attributes()[1].oid), "2.5.4.3");
    EXPECT_EQ(raw_bytes_of(r->raw_subject()), unordered);
    // a certificate whose subject is that name: its TBSCertificate with the
    // subject replaced (the signature is not checked by parse)
    x509::certificate_template t;
    t.common_name = "x";
    auto cert = value_of(x509::create_certificate(t, key));
    const auto craw = raw_bytes_of(cert.raw());
    const auto ctbs = raw_bytes_of(cert.raw_tbs());
    const auto subject = raw_bytes_of(cert.raw_subject());
    auto tbs_content = der_content(ctbs);
    auto at = std::find_end(tbs_content.begin(), tbs_content.end(), subject.begin(), subject.end());   // the subject, after the issuer of the same bytes
    ASSERT_NE(at, tbs_content.end());
    at = tbs_content.erase(at, at + long(subject.size()));
    tbs_content.insert(at, unordered.begin(), unordered.end());
    const size_t cheader = craw.size() - der_content(craw).size();
    const std::vector<uint8_t> cert_tail(craw.begin() + long(cheader + ctbs.size()), craw.end());
    const auto edited = der_tlv(0x30, der_cat({der_tlv(0x30, tbs_content), cert_tail}));
    auto c = x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(edited.data()), edited.size()));
    ASSERT_TRUE(c.has_value()) << c.error().message().as_string_view();
    ASSERT_EQ(c->subject().attributes().size(), 2u);
    EXPECT_EQ(text(c->subject().attributes()[0].oid), "2.5.4.10");
    EXPECT_EQ(text(c->subject().common_name()), "a");
    EXPECT_EQ(raw_bytes_of(c->raw_subject()), unordered);
}

// What sgcl writes is DER: every SET OF of a certificate and of a request
// it creates in DER's order (X.690 §11.6), the names of several RDNs, the
// extensions and the attributes among them. A guard against regressions:
// the writers put one attribute in each SET, so it passes on the code
// before too
TEST(X509Create, WhatIsCreatedHasItsSetsInDerOrder) {
    auto ca_key = crypto::p256::private_key::generate();
    x509::certificate_template ca;
    ca.common_name = "ca";
    ca.organization = {"zeta", "alpha", "mu"};
    ca.is_ca = true;
    auto root = value_of(x509::create_certificate(ca, ca_key));
    auto leaf_key = crypto::p256::private_key::generate();
    x509::certificate_template lt;
    lt.common_name = "leaf";
    lt.organization = {"b", "a"};
    lt.dns_names = {"b.example", "a.example"};
    const auto leaf_spki = x509::signing_key(leaf_key).public_key_der();
    auto leaf = value_of(x509::create_certificate(lt, leaf_spki.as_slice(), root, ca_key));
    x509::certificate_request_template rt;
    rt.common_name = "request";
    rt.organization = {"y", "x"};
    rt.dns_names = {"b.example", "a.example"};
    auto request = value_of(x509::create_certificate_request(rt, leaf_key));
    for (const auto& der : {raw_bytes_of(root.raw()), raw_bytes_of(leaf.raw()), raw_bytes_of(request.raw())}) {
        EXPECT_TRUE(sets_in_der_order(der.data(), der.size()));
    }
    // the check itself: a SET of two RDN attributes out of order fails it
    const auto out_of_order = der_tlv(0x30, der_tlv(0x31, der_cat({der_atav(0x0a, "a"), der_atav(0x03, "a")})));
    EXPECT_FALSE(sets_in_der_order(out_of_order.data(), out_of_order.size()));
}

// An Ed448 signing_key (c1-g3b) reaching the signers of CMS, S/MIME, a TSA,
// CAdES, JAdES and XAdES (c1-g13) is refused with std::invalid_argument
// before anything is written: CMS's Ed448 digests are SHAKE256 of 512 bits
// (RFC 8419 §3), which the module does not write, and JAdES and XAdES wrote
// no Ed448 algorithm (alg "" and the rsa-sha256 SignatureMethod before the
// merge of the two). The same certificate with an Ed25519 key signs all six
TEST(X509Create, AnEd448KeyIsRefusedWhereNoEd448SignatureIsWritten) {
    Keys k;
    x509::certificate_template t;
    t.common_name = "Ed448 signer";
    t.ext_key_usages = {x509::ext_key_usage::time_stamping};
    t.critical_ext_key_usage = true;
    const auto ed448 = value_of(x509::create_certificate(t, k.ed448));
    const auto ed25519 = value_of(x509::create_certificate(t, k.ed25519));
    const std::string data = "data";
    const span<const byte> d(reinterpret_cast<const byte*>(data.data()), data.size());
    const std::string doc = "<a>x</a>";
    const auto req = crypto::tsp::request(d).to_der();
    crypto::tsp::respond_options ro;
    ro.policy = "1.2.3.4";
    EXPECT_THROW((void)value_of(crypto::cms::sign(d, ed448, k.ed448)), std::invalid_argument);
    EXPECT_THROW((void)value_of(crypto::smime::sign(d, ed448, k.ed448)), std::invalid_argument);
    EXPECT_THROW((void)value_of(crypto::tsp::respond(span<const byte>(req.data(), req.size()), ed448, k.ed448, ro)), std::invalid_argument);
    EXPECT_THROW((void)crypto::cades::sign(d, ed448, k.ed448), std::invalid_argument);
    EXPECT_THROW((void)crypto::jades::sign(d, ed448, k.ed448), std::invalid_argument);
    EXPECT_THROW((void)crypto::xades::sign_enveloped(string(doc), ed448, k.ed448), std::invalid_argument);
    EXPECT_FALSE(value_of(crypto::cms::sign(d, ed25519, k.ed25519)).empty());
    EXPECT_FALSE(value_of(crypto::smime::sign(d, ed25519, k.ed25519)).empty());
    EXPECT_FALSE(value_of(crypto::tsp::respond(span<const byte>(req.data(), req.size()), ed25519, k.ed25519, ro)).empty());
    EXPECT_TRUE(crypto::cades::sign(d, ed25519, k.ed25519));
    EXPECT_TRUE(crypto::jades::sign(d, ed25519, k.ed25519));
    EXPECT_TRUE(crypto::xades::sign_enveloped(string(doc), ed25519, k.ed25519));
}

namespace {
    // OpenSSL's SignedData of an Ed448 signer (RFC 8419: id-Ed448 over the
    // signed attributes, the digest `md`), attached content of `type`;
    // `cades`: with signing-certificate-v2 (RFC 5035: one ESSCertIDv2 of the
    // default hash SHA-256, the certificate's hash alone; OpenSSL's own
    // CMS_CADES takes the signer's digest, which SHAKE256 is not); its DER
    std::vector<unsigned char> openssl_ed448_signed_data(X509* cert, EVP_PKEY* key, const std::string& content, const EVP_MD* md, int type, bool cades) {
        std::vector<unsigned char> out;
        CMS_ContentInfo* cms = CMS_sign(nullptr, nullptr, nullptr, nullptr, CMS_PARTIAL | CMS_BINARY);
        BIO* in = BIO_new_mem_buf(content.data(), int(content.size()));
        bool ok = cms && in && (type == NID_pkcs7_data || CMS_set1_eContentType(cms, OBJ_nid2obj(type)) == 1);
        CMS_SignerInfo* si = ok ? CMS_add1_signer(cms, cert, key, md, CMS_BINARY | CMS_NOSMIMECAP) : nullptr;
        ok = si != nullptr;
        if (ok && cades) {
            unsigned char hash[32];
            unsigned int n = 0;
            // SEQUENCE { SEQUENCE OF { ESSCertIDv2 SEQUENCE { OCTET STRING hash } } }
            std::vector<unsigned char> v{0x30, 0x26, 0x30, 0x24, 0x30, 0x22, 0x04, 0x20};
            ok = X509_digest(cert, EVP_sha256(), hash, &n) == 1 && n == 32;
            v.insert(v.end(), hash, hash + 32);
            ok = ok && CMS_signed_add1_attr_by_NID(si, NID_id_smime_aa_signingCertificateV2, V_ASN1_SEQUENCE, v.data(), int(v.size())) == 1;
        }
        ok = ok && CMS_final(cms, in, nullptr, CMS_BINARY) == 1;
        if (ok) {
            unsigned char* der = nullptr;
            const int n = i2d_CMS_ContentInfo(cms, &der);
            if (n > 0) {
                out.assign(der, der + n);
            }
            OPENSSL_free(der);
        }
        BIO_free(in);
        CMS_ContentInfo_free(cms);
        return out;
    }

    // The eContent (the TSTInfo) of a time-stamp token, read by OpenSSL
    std::string openssl_econtent(span<const byte> token) {
        const unsigned char* p = reinterpret_cast<const unsigned char*>(token.data());
        CMS_ContentInfo* cms = d2i_CMS_ContentInfo(nullptr, &p, long(token.size()));
        std::string out;
        if (cms) {
            ASN1_OCTET_STRING** c = CMS_get0_content(cms);
            if (c && *c) {
                out.assign(reinterpret_cast<const char*>(ASN1_STRING_get0_data(*c)), size_t(ASN1_STRING_length(*c)));
            }
            CMS_ContentInfo_free(cms);
        }
        return out;
    }
}

// An Ed448 signature reaching the verifiers of CMS, CAdES, a time-stamp
// token, JAdES and XAdES is errc::unsupported (the module verifies no Ed448
// signature there, as it writes none): CMS, CAdES and the token made by
// OpenSSL (RFC 8419: id-Ed448, the digest SHAKE256 as the RFC says, and
// SHA-512 to reach the signature algorithm past the digest); JAdES's alg
// EdDSA (RFC 8037) of an Ed448 certificate, signed with the key (before the
// fix errc::verification, "an alg of another key than the signer's"); XAdES's
// SignatureMethod eddsa-ed448 (RFC 9231 §2.3.2), put into a document an
// Ed25519 key signed (what the verifier reads of it is the URI)
TEST(X509Create, AnEd448SignatureIsUnsupportedWhereNoEd448SignatureIsVerified) {
    Keys k;
    x509::certificate_template t;
    t.common_name = "Ed448 signer";
    t.ext_key_usages = {x509::ext_key_usage::time_stamping};
    t.critical_ext_key_usage = true;
    const auto cert = value_of(x509::create_certificate(t, k.ed448));
    X509Ptr ocert = openssl_cert(cert.raw());
    ASSERT_TRUE(ocert);
    const auto pkcs8 = k.ed448.to_pkcs8_der();
    const unsigned char* kp = reinterpret_cast<const unsigned char*>(pkcs8.as_span().data());
    KeyPtr okey(d2i_AutoPrivateKey(nullptr, &kp, long(pkcs8.size())));
    ASSERT_TRUE(okey);
    const std::string data = "data";
    const span<const byte> d(reinterpret_cast<const byte*>(data.data()), data.size());
    auto code = [](const auto& r) { return r ? crypto::errc{} : r.error().code(); };
    auto why = [](const auto& r) { return r ? std::string() : text(r.error().message()); };
    auto as_slice = [](const std::vector<unsigned char>& v) { return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()); };
    // the TSTInfo of a token over "data" (an Ed25519 TSA's, its eContent)
    const auto ed25519 = value_of(x509::create_certificate(t, k.ed25519));
    const auto req = crypto::tsp::request(d).to_der();
    crypto::tsp::respond_options ro;
    ro.policy = "1.2.3.4";
    const auto resp = value_of(crypto::tsp::respond(span<const byte>(req.data(), req.size()), ed25519, k.ed25519, ro));
    auto parsed = crypto::tsp::response::parse(span<const byte>(resp.data(), resp.size()));
    ASSERT_TRUE(parsed && parsed->token());
    const std::string tst_info = openssl_econtent(parsed->token()->raw());
    ASSERT_FALSE(tst_info.empty());
    for (const EVP_MD* md : {EVP_shake256(), EVP_sha512()}) {
        SCOPED_TRACE(EVP_MD_get0_name(md));
        const auto plain = openssl_ed448_signed_data(ocert.get(), okey.get(), data, md, NID_pkcs7_data, false);
        ASSERT_FALSE(plain.empty());
        // SHAKE256 refused as the digest, SHA-512's then as id-Ed448
        const std::string refused = md == EVP_shake256() ? "a digest algorithm the module does not have" : "a signature algorithm the module does not verify";
        auto c = crypto::cms::verify(as_slice(plain));
        EXPECT_EQ(code(c), crypto::errc::unsupported);
        EXPECT_NE(why(c).find(refused), std::string::npos) << why(c);
        const auto cades = openssl_ed448_signed_data(ocert.get(), okey.get(), data, md, NID_pkcs7_data, true);
        ASSERT_FALSE(cades.empty());
        auto e = crypto::cades::verify(as_slice(cades));
        EXPECT_EQ(code(e), crypto::errc::unsupported);
        EXPECT_NE(why(e).find(refused), std::string::npos) << why(e);
        const auto stamp = openssl_ed448_signed_data(ocert.get(), okey.get(), tst_info, md, NID_id_smime_ct_TSTInfo, true);
        ASSERT_FALSE(stamp.empty());
        auto token = crypto::tsp::token::parse(as_slice(stamp));
        ASSERT_TRUE(token) << why(token);
        auto s = token->verify(d);
        EXPECT_EQ(code(s), crypto::errc::unsupported);
        EXPECT_NE(why(s).find(refused), std::string::npos) << why(s);
    }
    // JAdES: {"alg":"EdDSA","x5c":[the certificate]} . payload, signed by the Ed448 key
    const std::string header = R"({"alg":"EdDSA","x5c":[")" + std::string(encoding::base64::standard.encode(cert.raw()).as_string_view()) + R"("]})";
    const std::string input = std::string(encoding::base64::raw_url.encode(span<const byte>(reinterpret_cast<const byte*>(header.data()), header.size())).as_string_view()) + "." +
                              std::string(encoding::base64::raw_url.encode(d).as_string_view());
    const auto sig = k.ed448.sign(span<const byte>(reinterpret_cast<const byte*>(input.data()), input.size()));
    ASSERT_TRUE(k.ed448.public_key().verify(span<const byte>(reinterpret_cast<const byte*>(input.data()), input.size()), span<const byte>(sig.data(), sig.size())));
    const std::string jws = input + "." + std::string(encoding::base64::raw_url.encode(span<const byte>(sig.data(), sig.size())).as_string_view());
    auto j = crypto::jades::verify(string(jws));
    EXPECT_EQ(code(j), crypto::errc::unsupported) << why(j);
    // XAdES: the SignatureMethod eddsa-ed448
    auto x = crypto::xades::sign_enveloped(string("<a>x</a>"), ed25519, k.ed25519);
    ASSERT_TRUE(x);
    std::string doc = text(*x);
    const std::string from = "xmldsig-more#eddsa-ed25519", to = "xmldsig-more#eddsa-ed448";
    const size_t at = doc.find(from);
    ASSERT_NE(at, std::string::npos);
    ASSERT_EQ(doc.find(from, at + 1), std::string::npos) << "the URI once, in SignatureMethod";
    doc.replace(at, from.size(), to);
    auto v = crypto::xades::verify(string(doc));
    EXPECT_EQ(code(v), crypto::errc::unsupported);
    EXPECT_NE(why(v).find("a SignatureMethod the module does not verify"), std::string::npos) << why(v);
}

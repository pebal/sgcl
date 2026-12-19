//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// CAdES baseline signatures (cades.h) at every level: the CMS signature of
// each verified by `openssl cms -verify`, its signature time-stamp by
// `openssl ts -verify`, the attributes read back field by field against the
// ASN.1 of EN 319 122-1 annex D; the revocation data of B-LT CRLs that
// `openssl ca -gencrl` writes; and the time travel the levels exist for: a
// signer's certificate expired today but valid at the time-stamp (B-T), one
// revoked after the time-stamp and one before (B-LT), an archive time-stamp
// whose TSA's certificate expired under a later archive time-stamp (B-LTA).
// Then the tampering a verifier must catch and the contract at its
// boundaries.
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/helper_path.h>

#include <sgcl/crypto.h>
#include <sgcl/encoding/asn1.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace x509 = sgcl::crypto::x509;
namespace esig = sgcl::crypto::esig;
namespace cades = sgcl::crypto::cades;
namespace tsp = sgcl::crypto::tsp;
using sgcl::encoding::asn1;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_cades_" + std::to_string(::getpid()));

        Dir() {
            std::filesystem::create_directories(path);
        }

        ~Dir() {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }

        std::string operator/(const std::string& name) const {
            return (path / name).string();
        }
    };

    // stdin from /dev/null: OpenSSL opens its console for a passphrase even
    // with -passin, and fails when the program's stdin is a socket
    int sh(const std::string& cmd) {
        return std::system((cmd + " < /dev/null > /dev/null 2>&1").c_str());
    }

    std::string read(const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        std::ostringstream s;
        s << in.rdbuf();
        return s.str();
    }

    void write(const std::string& file, const std::string& data) {
        std::ofstream out(file, std::ios::binary);
        out << data;
    }

    void write(const std::string& file, span<const byte> data) {
        write(file, std::string(reinterpret_cast<const char*>(data.data()), data.size()));
    }

    span<const byte> bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    template<class R>
    crypto::errc code(const R& r) {
        return r ? crypto::errc{} : r.error().code();
    }

    template<class R>
    std::string message(const R& r) {
        return r ? std::string() : std::string(r.error().message().as_string_view());
    }

    time::datetime ago(int hours) {
        return time::now() - duration(std::chrono::hours(hours));
    }

    std::string pem_of(const x509::certificate& c) {
        return "-----BEGIN CERTIFICATE-----\n" + std::string(encoding::base64::standard.encode(c.raw()).as_string_view()) + "\n-----END CERTIFICATE-----\n";
    }

    // A PKI of the module's: a CA, a signer and a TSA it issued
    struct Pki {
        crypto::p256::private_key ca_key = crypto::p256::private_key::generate();
        x509::certificate ca = value_of(x509::create_certificate({.common_name = "Test CA", .not_before = ago(24 * 90), .not_after = time::now() + duration(std::chrono::hours(24 * 365)), .is_ca = true}, ca_key));
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        x509::certificate signer = value_of(x509::create_certificate({.common_name = "Jan Kowalski", .not_before = ago(24 * 10)}, key.public_key().to_pkix_der(), ca, ca_key));
        crypto::p256::private_key tsa_key = crypto::p256::private_key::generate();
        x509::certificate tsa = value_of(x509::create_certificate(
            {.common_name = "Test TSA", .not_before = ago(24 * 10), .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
            tsa_key.public_key().to_pkix_der(), ca, ca_key));

        tsp::stamper stamper(optional<time::datetime> when = nullopt) const {
            return tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = when});
        }

        esig::verify_options trust(esig::level require = esig::level::b_b) const {
            esig::verify_options o;
            o.chain.roots = x509::certificate_pool();
            o.chain.roots->add(ca);
            o.require = require;
            return o;
        }
    };

    // A CRL of the CA by `openssl ca -gencrl`: the certificates revoked at the times given
    x509::revocation_list crl_of(const Dir& d, const Pki& p, const vector<pair<x509::certificate, time::datetime>>& revoked) {
        write(d / "ca.pem", pem_of(p.ca));
        write(d / "ca.key", std::string(reinterpret_cast<const char*>(p.ca_key.to_pem().as_span().data()), p.ca_key.to_pem().size()));
        std::string index;
        for (const auto& [c, when] : revoked) {
            std::string serial;
            static const char* hex = "0123456789ABCDEF";
            for (byte b : c.serial_number()) {
                serial += hex[uint8_t(b) >> 4];
                serial += hex[uint8_t(b) & 15];
            }
            auto u = asn1::utc_time(when);
            const std::string rev(reinterpret_cast<const char*>(u.content().data()), u.content().size());
            index += "R\t351231235959Z\t" + rev + "\t" + serial + "\tunknown\t/CN=" + std::string(c.subject().common_name().as_string_view()) + "\n";
        }
        write(d / "index.txt", index);
        write(d / "crlnumber", std::string("01\n"));
        write(d / "ca.cnf", "[ca]\ndefault_ca = CA\n[CA]\ndatabase = " + d / "index.txt" + "\ncrlnumber = " + d / "crlnumber" + "\ncertificate = " + d / "ca.pem" +
                                "\nprivate_key = " + d / "ca.key" + "\ndefault_md = sha256\ndefault_crl_days = 30\n");
        EXPECT_EQ(sh(openssl() + " ca -gencrl -config " + d / "ca.cnf" + " -out " + d / "crl.pem"), 0);
        EXPECT_EQ(sh(openssl() + " crl -in " + d / "crl.pem" + " -outform DER -out " + d / "crl.der"), 0);
        auto crl = x509::revocation_list::parse(bytes(read(d / "crl.der")));
        EXPECT_TRUE(crl) << message(crl);
        return *crl;
    }

    // The unsigned attributes of the first SignerInfo of a CAdES signature
    vector<asn1> unsigned_attributes(const vector<byte>& sig) {
        auto ci = asn1::parse(sig);
        const asn1 sd = (*ci)[1][0];
        const asn1 sis = sd[sd.size() - 1];
        vector<asn1> out;
        for (const asn1 f : sis[0]) {
            if (f.is_context(1)) {
                for (const asn1 a : f) {
                    out.push_back(a);
                }
            }
        }
        return out;
    }

    vector<asn1> signed_attributes(const vector<byte>& sig) {
        auto ci = asn1::parse(sig);
        const asn1 sd = (*ci)[1][0];
        const asn1 si = sd[sd.size() - 1][0];
        vector<asn1> out;
        for (const asn1 a : si[3]) {
            out.push_back(a);
        }
        return out;
    }

    optional<asn1> attribute(const vector<asn1>& attrs, const char* type) {
        for (const auto& a : attrs) {
            if (a[0].as_oid() == optional<asn1::oid>(asn1::oid(type))) {
                return a[1][0];
            }
        }
        return nullopt;
    }
}

// Every level, verified here and by OpenSSL's cms (and ts for the time-stamp)
TEST(Cades, EveryLevel) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    const std::string content = "Umowa nr 7/2026";
    write(d / "content", content);
    for (auto lv : {esig::level::b_b, esig::level::b_t, esig::level::b_lt, esig::level::b_lta}) {
        esig::sign_options o{.level = lv, .timestamps = p.stamper(), .certificates = {p.ca}, .commitment = esig::commitment::proof_of_approval};
        o.validation.crls.push_back(crl);
        auto sig = cades::sign(bytes(content), p.signer, p.key, o);
        ASSERT_TRUE(sig) << int(lv) << ": " << message(sig);
        auto v = cades::verify(*sig, p.trust(lv));
        ASSERT_TRUE(v) << int(lv) << ": " << message(v);
        ASSERT_EQ(v->signatures.size(), 1u);
        EXPECT_EQ(v->signatures[0].level, lv) << int(lv);
        EXPECT_EQ(v->signatures[0].signer[0], p.signer);
        EXPECT_EQ(v->signatures[0].commitment, esig::commitment::proof_of_approval);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(v->content.data()), v->content.size()), content);
        // OpenSSL: the CMS signature
        write(d / "sig.der", span<const byte>(sig->data(), sig->size()));
        EXPECT_EQ(sh(openssl() + " cms -verify -binary -inform DER -in " + d / "sig.der" + " -CAfile " + d / "ca.pem" + " -purpose any -out " + d / "out"), 0)
            << int(lv);
        EXPECT_EQ(read(d / "out"), content) << int(lv);
        // OpenSSL: the signature time-stamp, over the signature value
        if (lv != esig::level::b_b) {
            auto tst = attribute(unsigned_attributes(*sig), "1.2.840.113549.1.9.16.2.14");
            ASSERT_TRUE(tst) << int(lv);
            write(d / "tst.der", tst->bytes());
            auto ci = asn1::parse(slice<const byte>(*sig));
            const asn1 si = (*ci)[1][0][(*ci)[1][0].size() - 1][0];
            auto sigval = *si[5].as_bytes();
            auto dg = crypto::sha256::of(sigval);
            std::string hexd(encoding::hex::encode(span<const byte>(dg)).as_string_view());
            write(d / "tsa.pem", pem_of(p.tsa));
            EXPECT_EQ(sh(openssl() + " ts -verify -token_in -in " + d / "tst.der" + " -digest " + hexd + " -CAfile " + d / "ca.pem" + " -untrusted " + d / "tsa.pem"), 0)
                << int(lv);
        }
    }
}

// The signed attributes as EN 319 122-1 annex D has them
TEST(Cades, SignedAttributes) {
    Pki p;
    esig::sign_options o{.signing_time = ago(1), .commitment = esig::commitment::proof_of_origin, .roles = {"CEO"},
                         .place = esig::place{.street = "Długa 1", .city = "Kraków", .postal_code = "31-000", .country = "PL"},
                         .policy = esig::policy{.id = "1.2.3.4", .digest = vector<byte>(32, byte{7}), .uri = "https://example.test/policy"},
                         .content_type = "application/pdf"};
    auto sig = cades::sign(bytes("x"), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    const auto attrs = signed_attributes(*sig);
    // content-type id-data, message-digest, signing-time
    EXPECT_EQ(attribute(attrs, "1.2.840.113549.1.9.3")->as_oid(), optional<asn1::oid>(asn1::oid("1.2.840.113549.1.7.1")));
    auto md = attribute(attrs, "1.2.840.113549.1.9.4")->as_bytes();
    auto want = crypto::sha256::of("x");
    EXPECT_TRUE(md && md->size() == 32 && std::memcmp(md->data(), want.data(), 32) == 0);
    EXPECT_EQ(attribute(attrs, "1.2.840.113549.1.9.5")->as_time()->unix_seconds(), o.signing_time->unix_seconds());
    // signing-certificate-v2: SHA-256 (the hashAlgorithm left out, its DEFAULT), no issuerSerial (EN 319 122-1 table 1, g)
    auto scv2 = attribute(attrs, "1.2.840.113549.1.9.16.2.47");
    ASSERT_TRUE(scv2);
    const asn1 id = (*scv2)[0][0];
    EXPECT_EQ(id.size(), 1u);
    auto ch = crypto::sha256::of(p.signer.raw());
    EXPECT_TRUE(std::memcmp(id[0].as_bytes()->data(), ch.data(), 32) == 0);
    // mime-type, commitment-type-indication, signer-location, signer-attributes-v2, signature-policy-identifier
    EXPECT_EQ(attribute(attrs, "0.4.0.1733.2.1")->as_string(), optional<string>(string("application/pdf")));
    EXPECT_EQ((*attribute(attrs, "1.2.840.113549.1.9.16.2.16"))[0].as_oid(), optional<asn1::oid>(asn1::oid("1.2.840.113549.1.9.16.6.1")));
    auto loc = attribute(attrs, "1.2.840.113549.1.9.16.2.17");
    ASSERT_TRUE(loc);
    EXPECT_TRUE((*loc)[0].is_context(0));
    EXPECT_EQ((*loc)[0][0].as_string(), optional<string>(string("PL")));
    EXPECT_EQ((*loc)[1][0].as_string(), optional<string>(string("Kraków")));
    auto sav2 = attribute(attrs, "0.4.0.19122.1.1");
    ASSERT_TRUE(sav2);
    EXPECT_EQ((*sav2)[0][0][0][0].as_oid(), optional<asn1::oid>(asn1::oid("2.5.4.72")));
    auto pol = attribute(attrs, "1.2.840.113549.1.9.16.2.15");
    ASSERT_TRUE(pol);
    EXPECT_EQ((*pol)[0].as_oid(), optional<asn1::oid>(asn1::oid("1.2.3.4")));
    // read back into the report
    auto v = cades::verify(*sig, p.trust());
    ASSERT_TRUE(v) << message(v);
    const auto& r = v->signatures[0];
    EXPECT_EQ(r.commitment, esig::commitment::proof_of_origin);
    ASSERT_EQ(r.roles.size(), 1u);
    EXPECT_EQ(r.roles[0], "CEO");
    ASSERT_TRUE(r.place);
    EXPECT_EQ(r.place->city, "Kraków");
    EXPECT_EQ(r.place->street, "Długa 1");
    EXPECT_EQ(r.place->country, "PL");
    ASSERT_TRUE(r.policy);
    EXPECT_EQ(r.policy->id, "1.2.3.4");
    EXPECT_EQ(r.policy->uri, "https://example.test/policy");
    EXPECT_EQ(r.signing_time->unix_seconds(), o.signing_time->unix_seconds());
}

// B-T: a signer's certificate expired today, valid at the time-stamp
TEST(Cades, TimeTravelBT) {
    Pki p;
    auto old_key = crypto::p256::private_key::generate();
    auto old = value_of(x509::create_certificate({.common_name = "Expired", .not_before = ago(24 * 5), .not_after = ago(24)}, old_key.public_key().to_pkix_der(), p.ca,
                                        p.ca_key));
    const auto then = ago(48);   // one instant: two calls of ago() may fall in two seconds
    auto sig = cades::sign(bytes("then"), old, old_key, {.level = esig::level::b_t, .timestamps = p.stamper(then), .signing_time = then});
    ASSERT_TRUE(sig) << message(sig);
    auto v = cades::verify(*sig, p.trust(esig::level::b_t));
    ASSERT_TRUE(v) << message(v);
    EXPECT_EQ(v->signatures[0].proven_time->unix_seconds(), then.unix_seconds());
    // B-B alone: the chain checked now, expired
    auto bb = cades::sign(bytes("then"), old, old_key, {.signing_time = ago(48)});
    EXPECT_EQ(code(cades::verify(*bb, p.trust())), crypto::errc::verification);
}

// B-LT: revoked after the time-stamp verifies, revoked before does not
TEST(Cades, TimeTravelBLT) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto signed_at = ago(3);
    {
        auto crl = crl_of(d, p, {{p.signer, ago(2)}});
        esig::sign_options o{.level = esig::level::b_lt, .timestamps = p.stamper(signed_at), .certificates = {p.ca}};
        o.validation.crls.push_back(crl);
        auto sig = cades::sign(bytes("x"), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = cades::verify(*sig, p.trust(esig::level::b_lt));
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].level, esig::level::b_lt);
    }
    {
        auto crl = crl_of(d, p, {{p.signer, ago(4)}});
        esig::sign_options o{.level = esig::level::b_lt, .timestamps = p.stamper(signed_at), .certificates = {p.ca}};
        o.validation.crls.push_back(crl);
        auto sig = cades::sign(bytes("x"), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = cades::verify(*sig, p.trust(esig::level::b_lt));
        EXPECT_EQ(code(v), crypto::errc::verification);
        EXPECT_NE(message(v).find("revoked before"), std::string::npos) << message(v);
        // asked for B-T alone: it verifies, its level B-T
        auto t = cades::verify(*sig, p.trust(esig::level::b_t));
        ASSERT_TRUE(t) << message(t);
        EXPECT_EQ(t->signatures[0].level, esig::level::b_t);
    }
    // no revocation data at all: B-T
    auto sig = cades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_lt, .timestamps = p.stamper(), .certificates = {p.ca}});
    ASSERT_TRUE(sig);
    auto v = cades::verify(*sig, p.trust());
    ASSERT_TRUE(v);
    EXPECT_EQ(v->signatures[0].level, esig::level::b_t);
}

// B-LTA: archive time-stamps, renewed; the first's TSA expired under the second
TEST(Cades, ArchiveTimeStamps) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = cades::sign(bytes("archived"), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    auto v = cades::verify(*sig, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v) << message(v);
    // renewed: a second archive time-stamp
    auto again = cades::extend(*sig, o);
    ASSERT_TRUE(again) << message(again);
    size_t n = 0;
    for (const auto& a : unsigned_attributes(*again)) {
        n += a[0].as_oid() == optional<asn1::oid>(asn1::oid("0.4.0.1733.2.4")) ? 1 : 0;
    }
    EXPECT_EQ(n, 2u);
    auto v2 = cades::verify(*again, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v2) << message(v2);
    EXPECT_EQ(v2->signatures[0].level, esig::level::b_lta);
    // an archive TSA whose certificate expired, covered by a later archive time-stamp
    auto old_tsa_key = crypto::p256::private_key::generate();
    auto old_tsa = value_of(x509::create_certificate({.common_name = "Old TSA", .not_before = ago(24 * 5), .not_after = ago(24),
                                             .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
                                            old_tsa_key.public_key().to_pkix_der(), p.ca, p.ca_key));
    esig::sign_options first = o;
    first.timestamps = tsp::local_stamper(old_tsa, old_tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = ago(72)});
    first.signing_time = ago(72);
    auto s1 = cades::sign(bytes("archived"), p.signer, p.key, first);
    ASSERT_TRUE(s1) << message(s1);
    EXPECT_FALSE(cades::verify(*s1, p.trust(esig::level::b_lta))) << "the old TSA expired, nothing covers it";
    esig::sign_options renew = o;
    renew.timestamps = p.stamper(ago(36));
    auto s2 = cades::extend(*s1, renew);
    ASSERT_TRUE(s2) << message(s2);
    auto v3 = cades::verify(*s2, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v3) << message(v3);
    EXPECT_EQ(v3->signatures[0].level, esig::level::b_lta);
}

// Raised level by level, as made at once
TEST(Cades, Extend) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto b = cades::sign(bytes("doc"), p.signer, p.key, o);
    ASSERT_TRUE(b);
    // a level below the signature's: unchanged
    auto same = cades::extend(*b, o);
    ASSERT_TRUE(same);
    EXPECT_EQ(*same, *b);
    o.level = esig::level::b_t;
    auto t = cades::extend(*b, o);
    ASSERT_TRUE(t) << message(t);
    EXPECT_EQ(cades::verify(*t, p.trust())->signatures[0].level, esig::level::b_t);
    o.level = esig::level::b_lt;
    auto lt = cades::extend(*t, o);
    ASSERT_TRUE(lt) << message(lt);
    EXPECT_EQ(cades::verify(*lt, p.trust())->signatures[0].level, esig::level::b_lt);
    o.level = esig::level::b_lta;
    auto lta = cades::extend(*lt, o);
    ASSERT_TRUE(lta) << message(lta);
    EXPECT_EQ(cades::verify(*lta, p.trust())->signatures[0].level, esig::level::b_lta);
    // detached: B-LTA needs the content
    o.level = esig::level::b_b;
    auto det = cades::sign_detached(bytes("doc"), p.signer, p.key, o);
    ASSERT_TRUE(det);
    o.level = esig::level::b_lta;
    EXPECT_EQ(code(cades::extend(*det, o)), crypto::errc::malformed);
    auto dlta = cades::extend_detached(*det, bytes("doc"), o);
    ASSERT_TRUE(dlta) << message(dlta);
    auto dv = cades::verify_detached(*dlta, bytes("doc"), p.trust(esig::level::b_lta));
    ASSERT_TRUE(dv) << message(dv);
    EXPECT_TRUE(dv->content.empty());
    EXPECT_EQ(code(cades::verify_detached(*dlta, bytes("other"), p.trust())), crypto::errc::verification);
    EXPECT_EQ(code(cades::verify(*dlta, p.trust())), crypto::errc::malformed) << "no content given";
}

// What a verifier must catch
TEST(Cades, Tampering) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = cades::sign(bytes("content"), p.signer, p.key, o);
    ASSERT_TRUE(sig);
    // a signed attribute changed: the signing time's last digit
    auto changed = *sig;
    const std::string text(reinterpret_cast<const char*>(changed.data()), changed.size());
    const size_t z = text.find("Z", text.find(std::string("\x06\x09\x2a\x86\x48\x86\xf7\x0d\x01\x09\x05", 11)));
    ASSERT_NE(z, std::string::npos);
    changed[z - 1] = byte(uint8_t(changed[z - 1]) == '0' ? '1' : '0');
    EXPECT_EQ(code(cades::verify(changed, p.trust())), crypto::errc::verification);
    // the signing certificate swapped for another of the same key, issuer and serial
    auto impostor = value_of(x509::create_certificate({.serial_number = p.signer.serial_number(), .common_name = "Impostor"}, p.key.public_key().to_pkix_der(), p.ca, p.ca_key));
    auto bb = cades::sign(bytes("content"), p.signer, p.key, {.certificates = {}});
    ASSERT_TRUE(bb);
    auto ci = asn1::parse(slice<const byte>(*bb));
    const asn1 sdo = (*ci)[1][0];
    vector<asn1> parts;
    for (const asn1 f : sdo) {
        parts.push_back(f.is_context(0) ? asn1::implicit_tag(0, asn1::set_of({*asn1::parse(impostor.raw())})) : f);
    }
    auto swapped = asn1::sequence({(*ci)[0], asn1::explicit_tag(0, asn1::sequence(parts))}).bytes();
    auto sv = cades::verify(swapped, p.trust());
    EXPECT_EQ(code(sv), crypto::errc::verification);
    EXPECT_NE(message(sv).find("signing certificate"), std::string::npos) << message(sv);
    // a CRL removed after the archive time-stamp: the hash index names it, B-LTA lost
    auto ci2 = asn1::parse(slice<const byte>(*sig));
    const asn1 sd2 = (*ci2)[1][0];
    vector<asn1> no_crls;
    for (const asn1 f : sd2) {
        if (!f.is_context(1)) {
            no_crls.push_back(f);
        }
    }
    auto stripped = asn1::sequence({(*ci2)[0], asn1::explicit_tag(0, asn1::sequence(no_crls))}).bytes();
    auto lost = cades::verify(stripped, p.trust(esig::level::b_lta));
    EXPECT_EQ(code(lost), crypto::errc::verification);
    auto bt = cades::verify(stripped, p.trust());
    ASSERT_TRUE(bt) << message(bt);
    EXPECT_EQ(bt->signatures[0].level, esig::level::b_t);
}

// The contract at its boundaries
TEST(Cades, Boundaries) {
    Pki p;
    // B-T without a stamper
    EXPECT_THROW((void)cades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_t}), std::invalid_argument);
    // a certificate of another key
    auto other = crypto::p256::private_key::generate();
    EXPECT_THROW((void)cades::sign(bytes("x"), p.signer, other), std::invalid_argument);
    // a stamper that fails: its error
    tsp::stamper failing = [](tsp::request) -> async::task<expected<tsp::token, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("the TSA is down")));
    };
    auto r = cades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_t, .timestamps = failing});
    EXPECT_EQ(code(r), crypto::errc::unavailable);
    // a revocation source that fails: its error
    esig::revocation_source down = [](x509::chain) -> async::task<expected<esig::validation_data, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("no OCSP")));
    };
    auto lt = cades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_lt, .timestamps = p.stamper(), .revocation = down});
    EXPECT_EQ(code(lt), crypto::errc::unavailable);
    // empty content
    auto e = cades::sign(slice<const byte>(), p.signer, p.key);
    ASSERT_TRUE(e);
    auto ev = cades::verify(*e, p.trust());
    ASSERT_TRUE(ev) << message(ev);
    EXPECT_TRUE(ev->content.empty());
    // B-B required B-T: not reached
    EXPECT_EQ(code(cades::verify(*e, p.trust(esig::level::b_t))), crypto::errc::verification);
    // bytes that do not read
    EXPECT_EQ(code(cades::verify(bytes("junk"), p.trust())), crypto::errc::malformed);
    // a plain CMS signature (no signing-certificate-v2): not CAdES
    auto plain = value_of(crypto::cms::sign(bytes("x"), p.signer, p.key));
    EXPECT_EQ(code(cades::verify(plain, p.trust())), crypto::errc::verification);
    // an Ed25519 signer: SHA-512 digests (RFC 8419)
    auto ed = crypto::ed25519::private_key::generate();
    auto edc = value_of(x509::create_certificate({.common_name = "Ed"}, ed.public_key().to_pkix_der(), p.ca, p.ca_key));
    auto es = cades::sign(bytes("x"), edc, ed, {.level = esig::level::b_t, .timestamps = p.stamper()});
    ASSERT_TRUE(es) << message(es);
    EXPECT_TRUE(cades::verify(*es, p.trust(esig::level::b_t)));
    // an RSA signer, SHA-384 digests
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto rc = value_of(x509::create_certificate({.common_name = "RSA"}, rsa.public_key().to_pkix_der(), p.ca, p.ca_key));
    auto rs = cades::sign(bytes("x"), rc, rsa, {.hash = crypto::hash_id::sha384});
    ASSERT_TRUE(rs);
    EXPECT_TRUE(cades::verify(*rs, p.trust()));
    // the async form
    auto task = cades::async_sign(vector<byte>(from_range, bytes("async")), p.signer, x509::signing_key(p.key), {.level = esig::level::b_t, .timestamps = p.stamper()});
    auto as = task.wait();
    ASSERT_TRUE(as) << message(as);
    EXPECT_EQ(cades::verify(*as, p.trust())->signatures[0].level, esig::level::b_t);
}

// A key of a PKCS #12 file and a key on a PKCS #11 token sign CAdES
TEST(Cades, KeysOfFilesAndTokens) {
    Pki p;
    x509::chain chain{p.signer};
    auto file = crypto::pkcs12::encode(p.key, chain, crypto::secret_text("pw").as_span());
    auto read = crypto::pkcs12::parse(file, crypto::secret_text("pw").as_span());
    ASSERT_TRUE(read);
    auto sig = cades::sign(bytes("x"), read->certificates()[0], read->signing_key(), {.level = esig::level::b_t, .timestamps = p.stamper()});
    ASSERT_TRUE(sig) << message(sig);
    EXPECT_TRUE(cades::verify(*sig, p.trust(esig::level::b_t)));
#if defined(SGCL_TEST_PKCS11_TOKEN)
    auto m = crypto::pkcs11::module::load(helper_path(SGCL_TEST_PKCS11_TOKEN));
    ASSERT_TRUE(m);
    auto s = m->open("signing", true);
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->login(crypto::secret_text("1234").as_span()));
    auto k = s->generate(x509::key_kind::p256, {.label = "cades", .token = false});
    ASSERT_TRUE(k);
    auto tc = value_of(x509::create_certificate({.common_name = "Token signer"}, x509::signing_key(*k).public_key_der(), p.ca, p.ca_key));
    auto ts = cades::sign(bytes("x"), tc, *k, {.level = esig::level::b_t, .timestamps = p.stamper()});
    ASSERT_TRUE(ts) << message(ts);
    EXPECT_TRUE(cades::verify(*ts, p.trust(esig::level::b_t)));
    (void)s->close();   // the token's login ends with its last session (a collection would close it later)
#endif
}

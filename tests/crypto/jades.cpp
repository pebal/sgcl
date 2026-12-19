//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JAdES baseline signatures (jades.h) at every level: the JWS signature of
// each verified by `openssl dgst`/`openssl pkeyutl` over the JWS Signing
// Input (RFC 7515 §5.2), its signature time-stamp by `openssl ts -verify`
// over the base64url signature value (TS 119 182-1 §5.3.4), the header
// parameters read back member by member against TS 119 182-1 §5.1/§5.2; the
// revocation data of B-LT CRLs that `openssl ca -gencrl` writes; the time
// travel of the levels (an expired signer under a time-stamp, revoked after
// and before it, an archive TSA expired under a later arcTst). Then the
// tampering a verifier must catch and the contract at its boundaries.
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <tests/expected_access.h>
#include <tests/common/text_bytes.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/encoding/document_values.h>
#include <tests/helper_path.h>

#include <sgcl/crypto.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/json.h>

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
namespace jades = sgcl::crypto::jades;
namespace tsp = sgcl::crypto::tsp;
using sgcl::encoding::asn1;
using sgcl::encoding::json;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_jades_" + std::to_string(::getpid()));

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

    std::string b64url(const std::string& s) {
        return std::string(encoding::base64::raw_url.encode(bytes(s)).as_string_view());
    }

    std::string unb64url(const std::string& s) {
        auto d = encoding::base64::raw_url.decode(string(s));
        EXPECT_TRUE(d) << s;
        return d ? std::string(reinterpret_cast<const char*>(d->data()), d->size()) : std::string();
    }

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    // The three parts of a JWS of one signature, compact or flattened, and
    // its etsiU elements decoded
    struct Parts {
        std::string protected_b64, payload_b64, signature_b64;
        json header;
        std::vector<std::string> etsiu;   // base64url
        bool compact = false;
    };

    Parts parts_of(const string& sig) {
        Parts p;
        const std::string s = text(sig);
        if (s.find('{') == std::string::npos) {
            p.compact = true;
            const size_t a = s.find('.'), b = s.find('.', a + 1);
            p.protected_b64 = s.substr(0, a);
            p.payload_b64 = s.substr(a + 1, b - a - 1);
            p.signature_b64 = s.substr(b + 1);
        } else {
            auto j = json::parse(sig);
            EXPECT_TRUE(j);
            p.protected_b64 = text((*j)["protected"].as_string());
            p.payload_b64 = text((*j)["payload"].as_string());
            p.signature_b64 = text((*j)["signature"].as_string());
            const json& e = (*j)["header"]["etsiU"];
            for (size_t i = 0; i < e.size(); ++i) {
                p.etsiu.push_back(text(e[i].as_string()));
            }
        }
        p.header = *json::parse(string(unb64url(p.protected_b64)));
        return p;
    }

    // The etsiU element of the name, decoded (null when there is none)
    json element(const Parts& p, const char* name, size_t nth = 0) {
        for (const auto& e : p.etsiu) {
            auto j = json::parse(string(unb64url(e)));
            if (j && j->contains(name) && nth-- == 0) {
                return (*j)[string(name)];
            }
        }
        return json();
    }

    string flattened(const Parts& p, const std::vector<std::string>& etsiu) {
        json e = json::array({});
        for (const auto& x : etsiu) {
            e = e.push_back(json(string(x)));
        }
        json o = json::object({{"payload", json(string(p.payload_b64))},
                               {"protected", json(string(p.protected_b64))},
                               {"header", json::object({{"etsiU", e}})},
                               {"signature", json(string(p.signature_b64))}});
        return o.to_string();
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

    // An ECDSA r || s as the ECDSA-Sig-Value OpenSSL reads
    std::string der_of_raw(const std::string& raw) {
        const size_t n = raw.size() / 2;
        auto integer = [&](size_t at) {
            std::string v = raw.substr(at, n);
            while (v.size() > 1 && v[0] == 0) {
                v.erase(0, 1);
            }
            if (uint8_t(v[0]) & 0x80) {
                v.insert(v.begin(), char(0));
            }
            return asn1::raw(asn1::tag_class::universal, 2, false, kept_bytes(bytes(v)));
        };
        auto s = asn1::sequence({integer(0), integer(n)});
        return std::string(reinterpret_cast<const char*>(s.bytes().data()), s.bytes().size());
    }

    // OpenSSL verifies the JWS signature over its Signing Input with the certificate's key
    int openssl_verifies(const Dir& d, const x509::certificate& cert, const Parts& p, const std::string& alg) {
        write(d / "cert.pem", pem_of(cert));
        if (sh(openssl() + " x509 -in " + d / "cert.pem" + " -pubkey -noout -out " + d / "pub.pem") != 0) {
            return -1;
        }
        write(d / "input", p.protected_b64 + "." + p.payload_b64);
        const std::string sig = unb64url(p.signature_b64);
        if (alg == "EdDSA") {
            write(d / "sig", sig);
            return sh(openssl() + " pkeyutl -verify -pubin -inkey " + d / "pub.pem" + " -rawin -in " + d / "input" + " -sigfile " + d / "sig");
        }
        const std::string md = alg.substr(2);
        write(d / "sig", alg[0] == 'E' ? der_of_raw(sig) : sig);
        return sh(openssl() + " dgst -sha" + md + " -verify " + d / "pub.pem" + " -signature " + d / "sig" + " " + d / "input");
    }
}

// Every level, verified here and by OpenSSL (dgst over the signing input, ts for sigTst)
TEST(Jades, EveryLevel) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    const std::string payload = "{\"invoice\":\"7/2026\"}";
    for (auto lv : {esig::level::b_b, esig::level::b_t, esig::level::b_lt, esig::level::b_lta}) {
        esig::sign_options o{.level = lv, .timestamps = p.stamper(), .certificates = {p.ca}, .commitment = esig::commitment::proof_of_approval};
        o.validation.crls.push_back(crl);
        auto sig = jades::sign(bytes(payload), p.signer, p.key, o);
        ASSERT_TRUE(sig) << int(lv) << ": " << message(sig);
        auto v = jades::verify(*sig, p.trust(lv));
        ASSERT_TRUE(v) << int(lv) << ": " << message(v);
        ASSERT_EQ(v->signatures.size(), 1u);
        EXPECT_EQ(v->signatures[0].level, lv) << int(lv);
        EXPECT_EQ(v->signatures[0].signer[0], p.signer);
        EXPECT_EQ(v->signatures[0].commitment, esig::commitment::proof_of_approval);
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(v->payload.data()), v->payload.size()), payload);
        EXPECT_EQ(exact_string(v->header["alg"]), optional<string>(string("ES256")));
        const Parts parts = parts_of(*sig);
        EXPECT_EQ(parts.compact, lv == esig::level::b_b) << int(lv);
        EXPECT_EQ(unb64url(parts.payload_b64), payload);
        EXPECT_EQ(openssl_verifies(d, p.signer, parts, "ES256"), 0) << int(lv);
        if (lv != esig::level::b_b) {
            // sigTst: its token over SHA-256 of the ASCII base64url signature value
            json tst = element(parts, "sigTst");
            ASSERT_TRUE(tst.is_object()) << int(lv);
            auto der = encoding::base64::standard.decode(tst["tstTokens"][0]["val"].as_string());
            ASSERT_TRUE(der);
            write(d / "tst.der", span<const byte>(der->data(), der->size()));
            auto dg = crypto::sha256::of(parts.signature_b64);
            std::string hexd(encoding::hex::encode(span<const byte>(dg.data(), dg.size())).as_string_view());
            write(d / "tsa.pem", pem_of(p.tsa));
            EXPECT_EQ(sh(openssl() + " ts -verify -token_in -in " + d / "tst.der" + " -digest " + hexd + " -CAfile " + d / "ca.pem" + " -untrusted " + d / "tsa.pem"), 0)
                << int(lv);
        }
        if (int(lv) >= int(esig::level::b_lt)) {
            json any = element(parts, "anyValData");
            ASSERT_TRUE(any.is_object()) << int(lv);
            EXPECT_GE(any["xVals"].size(), 1u) << "the CA and the TSA beyond x5c";
            EXPECT_EQ(any["rVals"]["crlVals"].size(), 1u);
        }
        if (lv == esig::level::b_lta) {
            EXPECT_TRUE(element(parts, "arcTst").is_object());
        }
    }
}

// The protected header as TS 119 182-1 §5.1 and §5.2 have it
TEST(Jades, Header) {
    Pki p;
    esig::sign_options o{.certificates = {p.ca}, .signing_time = ago(1), .commitment = esig::commitment::proof_of_origin, .roles = {"CEO"},
                         .place = esig::place{.street = "Długa 1", .city = "Kraków", .postal_code = "31-000", .country = "PL"},
                         .policy = esig::policy{.id = "1.2.3.4", .digest = vector<byte>(32, byte{7}), .uri = "https://example.test/policy"},
                         .content_type = "application/json"};
    auto sig = jades::sign(bytes("x"), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    const Parts parts = parts_of(*sig);
    const json& h = parts.header;
    EXPECT_EQ(exact_string(h["alg"]), optional<string>(string("ES256")));
    EXPECT_EQ(exact_string(h["cty"]), optional<string>(string("application/json")));
    EXPECT_EQ(exact_int(h["iat"]), optional<int64_t>(o.signing_time->unix_seconds()));
    EXPECT_TRUE(h["sigT"].is_null()) << "sigT is not written since 2025-07-15";
    auto thumb = crypto::sha256::of(p.signer.raw());
    EXPECT_EQ(text(h["x5t#S256"].as_string()), std::string(encoding::base64::raw_url.encode(span<const byte>(thumb.data(), thumb.size())).as_string_view()));
    ASSERT_EQ(h["x5c"].size(), 2u);
    EXPECT_EQ(text(h["x5c"][0].as_string()), std::string(encoding::base64::standard.encode(p.signer.raw()).as_string_view()));
    EXPECT_EQ(text(h["x5c"][1].as_string()), std::string(encoding::base64::standard.encode(p.ca.raw()).as_string_view()));
    EXPECT_EQ(exact_string(h["srCms"][0]["commId"]["id"]), optional<string>(string("urn:oid:1.2.840.113549.1.9.16.6.1")));
    EXPECT_EQ(exact_string(h["sigPl"]["addressCountry"]), optional<string>(string("PL")));
    EXPECT_EQ(exact_string(h["sigPl"]["addressLocality"]), optional<string>(string("Kraków")));
    EXPECT_EQ(exact_string(h["sigPl"]["streetAddress"]), optional<string>(string("Długa 1")));
    EXPECT_EQ(exact_string(h["sigPl"]["postalCode"]), optional<string>(string("31-000")));
    EXPECT_EQ(exact_string(h["srAts"]["claimed"][0]["qVals"][0]), optional<string>(string("CEO")));
    EXPECT_EQ(exact_string(h["sigPId"]["id"]["id"]), optional<string>(string("urn:oid:1.2.3.4")));
    EXPECT_EQ(exact_string(h["sigPId"]["digAlg"]), optional<string>(string("sha-256")));
    EXPECT_EQ(exact_string(h["sigPId"]["sigPQuals"][0]["spURI"]), optional<string>(string("https://example.test/policy")));
    // read back into the report
    auto v = jades::verify(*sig, p.trust());
    ASSERT_TRUE(v) << message(v);
    const auto& r = v->signatures[0];
    EXPECT_EQ(r.commitment, esig::commitment::proof_of_origin);
    ASSERT_EQ(r.roles.size(), 1u);
    EXPECT_EQ(r.roles[0], "CEO");
    ASSERT_TRUE(r.place);
    EXPECT_EQ(r.place->city, "Kraków");
    EXPECT_EQ(r.place->postal_code, "31-000");
    ASSERT_TRUE(r.policy);
    EXPECT_EQ(r.policy->id, "1.2.3.4");
    EXPECT_EQ(r.policy->digest.size(), 32u);
    EXPECT_EQ(r.policy->uri, "https://example.test/policy");
    EXPECT_EQ(r.signing_time->unix_seconds(), o.signing_time->unix_seconds());
}

// ES384, ES512, EdDSA and RS256, each verified by OpenSSL
TEST(Jades, Algorithms) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line is the oracle of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto check = [&](const x509::certificate& c, const x509::signing_key& k, const char* alg) {
        auto sig = jades::sign(bytes("payload"), c, k);
        ASSERT_TRUE(sig) << alg << ": " << message(sig);
        const Parts parts = parts_of(*sig);
        EXPECT_EQ(exact_string(parts.header["alg"]), optional<string>(string(alg)));
        EXPECT_EQ(openssl_verifies(d, c, parts, alg), 0) << alg;
        auto v = jades::verify(*sig, p.trust());
        EXPECT_TRUE(v) << alg << ": " << message(v);
    };
    auto k384 = crypto::p384::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "P-384"}, k384.public_key().to_pkix_der(), p.ca, p.ca_key)), k384, "ES384");
    auto k521 = crypto::p521::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "P-521"}, k521.public_key().to_pkix_der(), p.ca, p.ca_key)), k521, "ES512");
    auto ed = crypto::ed25519::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "Ed"}, ed.public_key().to_pkix_der(), p.ca, p.ca_key)), ed, "EdDSA");
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto rc = value_of(x509::create_certificate({.common_name = "RSA"}, rsa.public_key().to_pkix_der(), p.ca, p.ca_key));
    check(rc, rsa, "RS256");
    // PS256 signed by OpenSSL (RFC 7518 §3.5: MGF1 of the same hash, a salt of its size), verified here
    const json h = json::object({{"alg", json("PS256")}, {"x5c", json::array({json(encoding::base64::standard.encode(rc.raw()))})}});
    const std::string input = b64url(text(h.to_string())) + "." + b64url("payload");
    write(d / "rsa.key", std::string(reinterpret_cast<const char*>(rsa.to_pem().as_span().data()), rsa.to_pem().size()));
    write(d / "input", input);
    ASSERT_EQ(sh(openssl() + " dgst -sha256 -sigopt rsa_padding_mode:pss -sigopt rsa_pss_saltlen:32 -sign " + d / "rsa.key" + " -out " + d / "sig " + d / "input"), 0);
    const std::string ps = std::string(encoding::base64::raw_url.encode(bytes(read(d / "sig"))).as_string_view());
    auto v = jades::verify(string(input + "." + ps), p.trust());
    EXPECT_TRUE(v) << message(v);
    std::string bad = ps;
    bad[0] = bad[0] == 'A' ? 'B' : 'A';
    EXPECT_EQ(code(jades::verify(string(input + "." + bad), p.trust())), crypto::errc::verification);
}

// B-T: a signer's certificate expired today, valid at the time-stamp
TEST(Jades, TimeTravelBT) {
    Pki p;
    auto old_key = crypto::p256::private_key::generate();
    auto old = value_of(x509::create_certificate({.common_name = "Expired", .not_before = ago(24 * 5), .not_after = ago(24)}, old_key.public_key().to_pkix_der(), p.ca,
                                        p.ca_key));
    const auto then = ago(48);   // one instant: two calls of ago() may fall in two seconds
    auto sig = jades::sign(bytes("then"), old, old_key, {.level = esig::level::b_t, .timestamps = p.stamper(then), .signing_time = then});
    ASSERT_TRUE(sig) << message(sig);
    auto v = jades::verify(*sig, p.trust(esig::level::b_t));
    ASSERT_TRUE(v) << message(v);
    EXPECT_EQ(v->signatures[0].proven_time->unix_seconds(), then.unix_seconds());
    auto bb = jades::sign(bytes("then"), old, old_key, {.signing_time = ago(48)});
    EXPECT_EQ(code(jades::verify(*bb, p.trust())), crypto::errc::verification);
}

// B-LT: revoked after the time-stamp verifies, revoked before does not
TEST(Jades, TimeTravelBLT) {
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
        auto sig = jades::sign(bytes("x"), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = jades::verify(*sig, p.trust(esig::level::b_lt));
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].level, esig::level::b_lt);
    }
    {
        auto crl = crl_of(d, p, {{p.signer, ago(4)}});
        esig::sign_options o{.level = esig::level::b_lt, .timestamps = p.stamper(signed_at), .certificates = {p.ca}};
        o.validation.crls.push_back(crl);
        auto sig = jades::sign(bytes("x"), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = jades::verify(*sig, p.trust(esig::level::b_lt));
        EXPECT_EQ(code(v), crypto::errc::verification);
        EXPECT_NE(message(v).find("revoked before"), std::string::npos) << message(v);
        auto t = jades::verify(*sig, p.trust(esig::level::b_t));
        ASSERT_TRUE(t) << message(t);
        EXPECT_EQ(t->signatures[0].level, esig::level::b_t);
    }
}

// B-LTA: archive time-stamps, renewed; the first's TSA expired under the second
TEST(Jades, ArchiveTimeStamps) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = jades::sign(bytes("archived"), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    ASSERT_TRUE(jades::verify(*sig, p.trust(esig::level::b_lta))) << message(jades::verify(*sig, p.trust()));
    // the arcTst over payload "." protected "." signature "." and the elements before it, verified by OpenSSL
    {
        const Parts parts = parts_of(*sig);
        std::string input = parts.payload_b64 + "." + parts.protected_b64 + "." + parts.signature_b64 + ".";
        for (size_t i = 0; i + 1 < parts.etsiu.size(); ++i) {
            input += parts.etsiu[i];
        }
        auto der = encoding::base64::standard.decode(element(parts, "arcTst")["tstTokens"][0]["val"].as_string());
        ASSERT_TRUE(der);
        write(d / "arc.der", span<const byte>(der->data(), der->size()));
        write(d / "arc.in", input);
        write(d / "tsa.pem", pem_of(p.tsa));
        EXPECT_EQ(sh(openssl() + " ts -verify -token_in -in " + d / "arc.der" + " -data " + d / "arc.in" + " -CAfile " + d / "ca.pem" + " -untrusted " + d / "tsa.pem"), 0);
    }
    auto again = jades::extend(*sig, o);
    ASSERT_TRUE(again) << message(again);
    EXPECT_TRUE(element(parts_of(*again), "arcTst", 1).is_object()) << "a second arcTst";
    auto v2 = jades::verify(*again, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v2) << message(v2);
    EXPECT_EQ(v2->signatures[0].level, esig::level::b_lta);
    // an archive TSA whose certificate expired, covered by a later arcTst
    auto old_tsa_key = crypto::p256::private_key::generate();
    auto old_tsa = value_of(x509::create_certificate({.common_name = "Old TSA", .not_before = ago(24 * 5), .not_after = ago(24),
                                             .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
                                            old_tsa_key.public_key().to_pkix_der(), p.ca, p.ca_key));
    esig::sign_options first = o;
    first.timestamps = tsp::local_stamper(old_tsa, old_tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = ago(72)});
    first.signing_time = ago(72);
    auto s1 = jades::sign(bytes("archived"), p.signer, p.key, first);
    ASSERT_TRUE(s1) << message(s1);
    EXPECT_FALSE(jades::verify(*s1, p.trust(esig::level::b_lta))) << "the old TSA expired, nothing covers it";
    esig::sign_options renew = o;
    renew.timestamps = p.stamper(ago(36));
    auto s2 = jades::extend(*s1, renew);
    ASSERT_TRUE(s2) << message(s2);
    auto v3 = jades::verify(*s2, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v3) << message(v3);
    EXPECT_EQ(v3->signatures[0].level, esig::level::b_lta);
}

// Raised level by level; detached (RFC 7515 Appendix F)
TEST(Jades, Extend) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto b = jades::sign(bytes("doc"), p.signer, p.key, o);
    ASSERT_TRUE(b);
    auto same = jades::extend(*b, o);
    ASSERT_TRUE(same);
    EXPECT_EQ(*same, *b) << "B-B raised to B-B: unchanged";
    o.level = esig::level::b_t;
    auto t = jades::extend(*b, o);
    ASSERT_TRUE(t) << message(t);
    EXPECT_EQ(jades::verify(*t, p.trust())->signatures[0].level, esig::level::b_t);
    o.level = esig::level::b_lt;
    auto lt = jades::extend(*t, o);
    ASSERT_TRUE(lt) << message(lt);
    EXPECT_EQ(jades::verify(*lt, p.trust())->signatures[0].level, esig::level::b_lt);
    EXPECT_EQ(parts_of(*lt).etsiu.size(), 2u) << "sigTst kept, anyValData added";
    o.level = esig::level::b_lta;
    auto lta = jades::extend(*lt, o);
    ASSERT_TRUE(lta) << message(lta);
    EXPECT_EQ(jades::verify(*lta, p.trust())->signatures[0].level, esig::level::b_lta);
    // detached: the payload left out, B-LTA needs it
    o.level = esig::level::b_b;
    auto det = jades::sign_detached(bytes("doc"), p.signer, p.key, o);
    ASSERT_TRUE(det);
    EXPECT_NE(text(*det).find(".."), std::string::npos) << text(*det);
    o.level = esig::level::b_lta;
    EXPECT_EQ(code(jades::extend(*det, o)), crypto::errc::malformed);
    auto dlta = jades::extend_detached(*det, bytes("doc"), o);
    ASSERT_TRUE(dlta) << message(dlta);
    EXPECT_FALSE(json::parse(*dlta)->contains("payload"));
    auto dv = jades::verify_detached(*dlta, bytes("doc"), p.trust(esig::level::b_lta));
    ASSERT_TRUE(dv) << message(dv);
    EXPECT_EQ(dv->payload.size(), 3u);
    EXPECT_EQ(code(jades::verify_detached(*dlta, bytes("other"), p.trust())), crypto::errc::verification);
    EXPECT_EQ(code(jades::verify(*dlta, p.trust())), crypto::errc::malformed) << "no payload given";
    EXPECT_EQ(code(jades::verify_detached(*lta, bytes("doc"), p.trust())), crypto::errc::malformed) << "a payload given twice";
}

// What a verifier must catch
TEST(Jades, Tampering) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = jades::sign(bytes("content"), p.signer, p.key, o);
    ASSERT_TRUE(sig);
    const Parts parts = parts_of(*sig);
    // the payload changed
    {
        Parts q = parts;
        q.payload_b64 = b64url("CONTENT");
        EXPECT_EQ(code(jades::verify(flattened(q, q.etsiu), p.trust())), crypto::errc::verification);
    }
    // the protected header changed (iat)
    {
        Parts q = parts;
        q.protected_b64 = b64url(text(q.header.set("iat", json(int64_t(1))).to_string()));
        EXPECT_EQ(code(jades::verify(flattened(q, q.etsiu), p.trust())), crypto::errc::verification);
    }
    // the signer's certificate swapped for another of the same key: x5t#S256 names the first
    {
        auto impostor = value_of(x509::create_certificate({.serial_number = p.signer.serial_number(), .common_name = "Impostor"}, p.key.public_key().to_pkix_der(), p.ca, p.ca_key));
        auto bb = jades::sign(bytes("content"), p.signer, p.key);
        Parts q = parts_of(*bb);
        const json x5c = json::array({json(encoding::base64::standard.encode(impostor.raw()))});
        q.protected_b64 = b64url(text(q.header.set("x5c", x5c).to_string()));
        auto v = jades::verify(string(q.protected_b64 + "." + q.payload_b64 + "." + q.signature_b64), p.trust());
        EXPECT_EQ(code(v), crypto::errc::verification);
    }
    // a sigTst of another signature: its imprint does not match
    {
        auto other = jades::sign(bytes("other"), p.signer, p.key, {.level = esig::level::b_t, .timestamps = p.stamper()});
        Parts q = parts_of(*other);
        Parts r = parts;
        auto v = jades::verify(flattened(r, {q.etsiu[0]}), p.trust());
        EXPECT_EQ(code(v), crypto::errc::verification);
    }
    // anyValData removed under the arcTst: B-LTA lost, B-T stays
    {
        std::vector<std::string> e{parts.etsiu[0], parts.etsiu[2]};
        EXPECT_EQ(code(jades::verify(flattened(parts, e), p.trust(esig::level::b_lta))), crypto::errc::verification);
        auto bt = jades::verify(flattened(parts, e), p.trust());
        ASSERT_TRUE(bt) << message(bt);
        EXPECT_EQ(bt->signatures[0].level, esig::level::b_t);
    }
    // an etsiU element of base64url and one in clear: refused (§5.3.1)
    {
        json e = json::array({json(string(parts.etsiu[0])), json::object({{"x", json(1)}})});
        json root = json::object({{"payload", json(string(parts.payload_b64))}, {"protected", json(string(parts.protected_b64))},
                                  {"header", json::object({{"etsiU", e}})}, {"signature", json(string(parts.signature_b64))}});
        EXPECT_EQ(code(jades::verify(root.to_string(), p.trust())), crypto::errc::malformed);
    }
}

// Headers the module reads and refuses: sigT (before 2025-07-15), crit, b64,
// a general serialization of two signatures
TEST(Jades, ForeignHeaders) {
    Pki p;
    auto signed_with = [&](json h, const std::string& payload) {
        const std::string input = b64url(text(h.to_string())) + "." + b64url(payload);
        auto dg = crypto::sha256::of(input);
        auto raw = p.key.sign_digest_raw(span<const byte>(dg.data(), dg.size()));
        return std::pair<std::string, std::string>(input, std::string(encoding::base64::raw_url.encode(span<const byte>(raw.data(), raw.size())).as_string_view()));
    };
    auto thumb = crypto::sha256::of(p.signer.raw());
    const json base = json::object({{"alg", json("ES256")},
                                    {"x5t#S256", json(encoding::base64::raw_url.encode(span<const byte>(thumb.data(), thumb.size())))},
                                    {"x5c", json::array({json(encoding::base64::standard.encode(p.signer.raw()))})}});
    // sigT and a crit naming it: read
    {
        auto [in, s] = signed_with(base.set("sigT", json("2025-01-02T03:04:05Z")).set("crit", json::array({json("sigT")})), "x");
        auto v = jades::verify(string(in + "." + s), p.trust());
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].signing_time->year(), 2025);
    }
    // a crit naming what the module does not take
    {
        auto [in, s] = signed_with(base.set("exp", json(1)).set("crit", json::array({json("exp")})), "x");
        EXPECT_EQ(code(jades::verify(string(in + "." + s), p.trust())), crypto::errc::unsupported);
    }
    // b64 (RFC 7797)
    {
        auto [in, s] = signed_with(base.set("b64", json(false)), "x");
        EXPECT_EQ(code(jades::verify(string(in + "." + s), p.trust())), crypto::errc::unsupported);
    }
    // no x5t#S256, no x5c
    {
        auto [in, s] = signed_with(json::object({{"alg", json("ES256")}}), "x");
        EXPECT_EQ(code(jades::verify(string(in + "." + s), p.trust())), crypto::errc::verification);
    }
    // the x5t#S256 alone, its certificate given among the intermediates
    {
        auto [in, s] = signed_with(base.erase("x5c"), "x");
        EXPECT_EQ(code(jades::verify(string(in + "." + s), p.trust())), crypto::errc::verification);
        auto o = p.trust();
        o.chain.intermediates.add(p.signer);
        EXPECT_TRUE(jades::verify(string(in + "." + s), o));
    }
    // an alg of another key, an alg not taken
    {
        auto [in, s] = signed_with(base.set("alg", json("RS256")), "x");
        EXPECT_EQ(code(jades::verify(string(in + "." + s), p.trust())), crypto::errc::verification);
        auto [in2, s2] = signed_with(base.set("alg", json("none")), "x");
        EXPECT_EQ(code(jades::verify(string(in2 + "."), p.trust())), crypto::errc::unsupported);
    }
    // the general serialization: two signatures
    {
        auto a = parts_of(*jades::sign(bytes("both"), p.signer, p.key));
        auto other_key = crypto::p256::private_key::generate();
        auto other = value_of(x509::create_certificate({.common_name = "Second"}, other_key.public_key().to_pkix_der(), p.ca, p.ca_key));
        auto b = parts_of(*jades::sign(bytes("both"), other, other_key));
        json g = json::object({{"payload", json(string(a.payload_b64))},
                               {"signatures", json::array({json::object({{"protected", json(string(a.protected_b64))}, {"signature", json(string(a.signature_b64))}}),
                                                           json::object({{"protected", json(string(b.protected_b64))}, {"signature", json(string(b.signature_b64))}})})}});
        auto v = jades::verify(g.to_string(), p.trust());
        ASSERT_TRUE(v) << message(v);
        ASSERT_EQ(v->signatures.size(), 2u);
        EXPECT_EQ(v->signatures[1].signer[0], other);
        EXPECT_EQ(code(jades::extend(g.to_string(), {.level = esig::level::b_t, .timestamps = p.stamper()})), crypto::errc::unsupported);
    }
}

// The contract at its boundaries
TEST(Jades, Boundaries) {
    Pki p;
    EXPECT_THROW((void)jades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_t}), std::invalid_argument);
    auto other = crypto::p256::private_key::generate();
    EXPECT_THROW((void)jades::sign(bytes("x"), p.signer, other), std::invalid_argument);
    tsp::stamper failing = [](tsp::request) -> async::task<expected<tsp::token, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("the TSA is down")));
    };
    EXPECT_EQ(code(jades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_t, .timestamps = failing})), crypto::errc::unavailable);
    esig::revocation_source down = [](x509::chain) -> async::task<expected<esig::validation_data, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("no OCSP")));
    };
    EXPECT_EQ(code(jades::sign(bytes("x"), p.signer, p.key, {.level = esig::level::b_lt, .timestamps = p.stamper(), .revocation = down})),
              crypto::errc::unavailable);
    // an empty payload: "h..s" read as detached, so it verifies only as detached
    auto e = jades::sign(slice<const byte>(), p.signer, p.key);
    ASSERT_TRUE(e);
    auto ev = jades::verify_detached(*e, slice<const byte>(), p.trust());
    ASSERT_TRUE(ev) << message(ev);
    EXPECT_TRUE(ev->payload.empty());
    EXPECT_EQ(code(jades::verify(*e, p.trust(esig::level::b_t))), crypto::errc::malformed);
    EXPECT_EQ(code(jades::verify_detached(*e, slice<const byte>(), p.trust(esig::level::b_t))), crypto::errc::verification);
    // text that does not read
    for (const char* junk : {"", "a.b", "a.b.c.d", "!!.e30.x", "{", "{\"signatures\":[]}", "{\"protected\":1,\"signature\":\"x\"}", "[1]"}) {
        EXPECT_EQ(code(jades::verify(string(junk), p.trust())), crypto::errc::malformed) << junk;
    }
    // the async forms
    auto as = jades::async_sign(vector<byte>(from_range, bytes("async")), p.signer, x509::signing_key(p.key), {.level = esig::level::b_t, .timestamps = p.stamper()}).wait();
    ASSERT_TRUE(as) << message(as);
    EXPECT_EQ(jades::verify(*as, p.trust())->signatures[0].level, esig::level::b_t);
    auto ad = jades::async_sign_detached(vector<byte>(from_range, bytes("async")), p.signer, x509::signing_key(p.key), {}).wait();
    ASSERT_TRUE(ad);
    EXPECT_TRUE(jades::verify_detached(*ad, bytes("async"), p.trust()));
    auto ae = jades::async_extend(*ad, {.level = esig::level::b_t, .timestamps = p.stamper()}).wait();
    ASSERT_TRUE(ae) << message(ae);
    EXPECT_EQ(jades::verify_detached(*ae, bytes("async"), p.trust())->signatures[0].level, esig::level::b_t);
}

// A key on a PKCS #11 token signs JAdES
TEST(Jades, TokenKey) {
#if defined(SGCL_TEST_PKCS11_TOKEN)
    Pki p;
    auto m = crypto::pkcs11::module::load(helper_path(SGCL_TEST_PKCS11_TOKEN));
    ASSERT_TRUE(m);
    auto s = m->open("signing", true);
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->login(crypto::secret_text("1234").as_span()));
    auto k = s->generate(x509::key_kind::p256, {.label = "jades", .token = false});
    ASSERT_TRUE(k);
    auto tc = value_of(x509::create_certificate({.common_name = "Token signer"}, x509::signing_key(*k).public_key_der(), p.ca, p.ca_key));
    auto ts = jades::sign(bytes("x"), tc, *k, {.level = esig::level::b_t, .timestamps = p.stamper()});
    ASSERT_TRUE(ts) << message(ts);
    EXPECT_TRUE(jades::verify(*ts, p.trust(esig::level::b_t)));
    (void)s->close();   // the token's login ends with its last session (a collection would close it later)
#else
    GTEST_SKIP() << "the test token is built with the tests (SGCL_TEST_PKCS11_TOKEN)";
#endif
}

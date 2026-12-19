//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XAdES baseline signatures (xades.h) at every level: the XML Signature of
// each verified by the JDK's javax.xml.crypto.dsig (a verifier compiled here,
// the Id attributes registered: SignedInfo's value and every Reference, the
// SignedProperties one among them), its SignatureTimeStamp by `openssl ts
// -verify` over the canonical ds:SignatureValue (EN 319 132-1 §5.3), the
// qualifying properties read back element by element against §5.2; the
// three forms (enveloped, detached, enveloping) and every key kind; the
// revocation data of B-LT CRLs that `openssl ca -gencrl` writes; the time
// travel of the levels; the tampering and wrapping a verifier must catch;
// an AuthTokenRequest of KSeF's shape signed with a key of a PKCS #12 file.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/helper_path.h>

#include <sgcl/crypto.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>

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
namespace xades = sgcl::crypto::xades;
namespace tsp = sgcl::crypto::tsp;
using sgcl::encoding::asn1;
using sgcl::encoding::xml;

namespace {
    std::string openssl() {
        if (const char* e = std::getenv("SGCL_OPENSSL")) {
            return e;
        }
        const char* p = "/opt/homebrew/opt/openssl@3/bin/openssl";
        return ::access(p, X_OK) == 0 ? p : "";
    }

    // The JDK's bin directory: SGCL_JAVA_HOME's, else Homebrew's openjdk
    std::string jdk() {
        std::string home = std::getenv("SGCL_JAVA_HOME") ? std::getenv("SGCL_JAVA_HOME") : "/opt/homebrew/opt/openjdk";
        return ::access((home + "/bin/java").c_str(), X_OK) == 0 ? home + "/bin/" : "";
    }

    struct Dir {
        std::filesystem::path path = sgcl_test::temp_root() / ("sgcl_xades_" + std::to_string(::getpid()));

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

    std::string run(const std::string& cmd) {
        std::string out;
        if (FILE* f = ::popen((cmd + " < /dev/null 2>&1").c_str(), "r")) {
            char buf[4096];
            size_t n;
            while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
                out.append(buf, n);
            }
            ::pclose(f);
        }
        return out;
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

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    time::datetime ago(int hours) {
        return time::now() - duration(std::chrono::hours(hours));
    }

    std::string pem_of(const x509::certificate& c) {
        return "-----BEGIN CERTIFICATE-----\n" + std::string(encoding::base64::standard.encode(c.raw()).as_string_view()) + "\n-----END CERTIFICATE-----\n";
    }

    // The JDK's XML Signature: the first ds:Signature of the file validated
    // under the certificate's key, the Id attributes registered, a detached
    // Reference's data from a file
    constexpr const char* JavaCheck = R"(import javax.xml.crypto.*;
import javax.xml.crypto.dsig.*;
import javax.xml.crypto.dsig.dom.DOMValidateContext;
import javax.xml.parsers.DocumentBuilderFactory;
import org.w3c.dom.*;
import java.io.*;
import java.nio.file.*;
import java.security.cert.*;

public class XadesCheck {
    public static void main(String[] a) throws Exception {
        DocumentBuilderFactory f = DocumentBuilderFactory.newInstance();
        f.setNamespaceAware(true);
        Document d = f.newDocumentBuilder().parse(new File(a[0]));
        NodeList all = d.getElementsByTagNameNS("*", "*");
        for (int i = 0; i < all.getLength(); i++) {
            Element e = (Element) all.item(i);
            if (e.hasAttribute("Id")) e.setIdAttribute("Id", true);
        }
        X509Certificate cert = (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new FileInputStream(a[1]));
        Node sig = d.getElementsByTagNameNS(XMLSignature.XMLNS, "Signature").item(0);
        DOMValidateContext ctx = new DOMValidateContext(cert.getPublicKey(), sig);
        XMLSignatureFactory fac = XMLSignatureFactory.getInstance("DOM");
        if (a.length > 2) {
            byte[] data = Files.readAllBytes(Path.of(a[2]));
            URIDereferencer def = fac.getURIDereferencer();
            ctx.setURIDereferencer((ref, c) -> {
                String u = ref.getURI();
                if (u != null && !u.isEmpty() && !u.startsWith("#")) return new OctetStreamData(new ByteArrayInputStream(data));
                return def.dereference(ref, c);
            });
        }
        XMLSignature s = fac.unmarshalXMLSignature(ctx);
        boolean ok = s.validate(ctx);
        int refs = 0;
        for (Object r : s.getSignedInfo().getReferences()) {
            Reference ref = (Reference) r;
            if (ref.validate(ctx)) refs++;
            else System.out.println("reference " + ref.getURI() + " invalid");
        }
        System.out.println((ok ? "valid " : "invalid ") + refs + " " + s.getSignedInfo().getSignatureMethod().getAlgorithm());
    }
}
)";

    // The JDK's verdict: "valid <references> <method>"
    std::string java_check(const Dir& d, const string& signed_text, const x509::certificate& signer, const std::string& detached = std::string(), bool has_detached = false) {
        if (!std::filesystem::exists(d / "XadesCheck.class")) {
            write(d / "XadesCheck.java", std::string(JavaCheck));
            EXPECT_EQ(sh(jdk() + "javac -d " + d.path.string() + " " + d / "XadesCheck.java"), 0);
        }
        write(d / "signed.xml", text(signed_text));
        write(d / "signer.pem", pem_of(signer));
        std::string cmd = jdk() + "java -cp " + d.path.string() + " XadesCheck " + d / "signed.xml" + " " + d / "signer.pem";
        if (has_detached) {
            write(d / "detached.bin", detached);
            cmd += " " + d / "detached.bin";
        }
        auto out = run(cmd);
        while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
            out.pop_back();
        }
        return out;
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

    constexpr const char* Ds = "http://www.w3.org/2000/09/xmldsig#";
    constexpr const char* Xa = "http://uri.etsi.org/01903/v1.3.2#";
    constexpr const char* Xa141 = "http://uri.etsi.org/01903/v1.4.1#";

    // The elements of the namespace and name anywhere in the tree, in document order
    vector<xml> all(const xml& n, const char* ns, const char* local) {
        vector<xml> out;
        if (n.is_element() && n.namespace_uri() == ns && n.local_name() == local) {
            out.push_back(n);
        }
        for (const auto& c : n.children()) {
            for (auto& e : all(c, ns, local)) {
                out.push_back(e);
            }
        }
        return out;
    }

    xml one(const string& doc, const char* ns, const char* local) {
        auto t = xml::parse(doc, {.keep_whitespace = true});
        EXPECT_TRUE(t);
        auto v = all(*t, ns, local);
        return v.empty() ? xml() : v[0];
    }

    // An invoice of the shape KSeF's AuthTokenRequest has
    const std::string Request = R"(<?xml version="1.0" encoding="utf-8"?>
<AuthTokenRequest xmlns="http://ksef.mf.gov.pl/auth/token/2.0">
  <Challenge>20250514-CR-226FB7B000-3ACF9BE4C0-10</Challenge>
  <ContextIdentifier>
    <Nip>5265877635</Nip>
  </ContextIdentifier>
  <SubjectIdentifierType>certificateSubject</SubjectIdentifierType>
</AuthTokenRequest>
)";
}

// Every level, verified here and by the JDK (SignedInfo and every Reference);
// the SignatureTimeStamp by OpenSSL over the canonical SignatureValue
TEST(Xades, EveryLevel) {
    if (openssl().empty() || jdk().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line and a JDK are the oracles of this test (SGCL_OPENSSL, SGCL_JAVA_HOME)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    for (auto lv : {esig::level::b_b, esig::level::b_t, esig::level::b_lt, esig::level::b_lta}) {
        esig::sign_options o{.level = lv, .timestamps = p.stamper(), .certificates = {p.ca}, .commitment = esig::commitment::proof_of_approval};
        o.validation.crls.push_back(crl);
        auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
        ASSERT_TRUE(sig) << int(lv) << ": " << message(sig);
        auto v = xades::verify(*sig, p.trust(lv));
        ASSERT_TRUE(v) << int(lv) << ": " << message(v);
        ASSERT_EQ(v->signatures.size(), 1u);
        EXPECT_EQ(v->signatures[0].level, lv) << int(lv);
        EXPECT_EQ(v->signatures[0].signer[0], p.signer);
        EXPECT_EQ(v->signatures[0].commitment, esig::commitment::proof_of_approval);
        ASSERT_EQ(v->references.size(), 1u);
        EXPECT_EQ(v->references[0].local_name(), "AuthTokenRequest");
        EXPECT_EQ(java_check(d, *sig, p.signer), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256") << int(lv);
        if (lv != esig::level::b_b) {
            // the time-stamp over the exclusive canonical form of ds:SignatureValue
            const xml sv = one(*sig, Ds, "SignatureValue");
            const std::string canonical = "<ds:SignatureValue xmlns:ds=\"" + std::string(Ds) + "\" Id=\"" + text(*sv.attribute("Id")) + "\">" + text(sv.text()) +
                                          "</ds:SignatureValue>";
            write(d / "sv.c14n", canonical);
            const xml tst = one(*sig, Xa, "SignatureTimeStamp");
            ASSERT_TRUE(tst.exists());
            auto der = encoding::base64::standard.decode(all(tst, Xa, "EncapsulatedTimeStamp")[0].text());
            ASSERT_TRUE(der);
            write(d / "tst.der", span<const byte>(der->data(), der->size()));
            write(d / "tsa.pem", pem_of(p.tsa));
            EXPECT_EQ(sh(openssl() + " ts -verify -token_in -in " + d / "tst.der" + " -data " + d / "sv.c14n" + " -CAfile " + d / "ca.pem" + " -untrusted " + d / "tsa.pem"), 0)
                << int(lv);
        }
        if (int(lv) >= int(esig::level::b_lt)) {
            EXPECT_TRUE(one(*sig, Xa, "RevocationValues").exists());
            EXPECT_EQ(all(*xml::parse(*sig), Xa, "EncapsulatedCRLValue").size(), 1u);
        }
        EXPECT_EQ(one(*sig, Xa141, "ArchiveTimeStamp").exists(), lv == esig::level::b_lta);
    }
}

// The signed qualifying properties as EN 319 132-1 §5.2 has them
TEST(Xades, SignedProperties) {
    Pki p;
    esig::sign_options o{.certificates = {p.ca}, .signing_time = ago(1), .hash = crypto::hash_id::sha384, .commitment = esig::commitment::proof_of_origin,
                         .roles = {"Prezes Zarządu"},
                         .place = esig::place{.street = "Długa 1", .city = "Kraków", .postal_code = "31-000", .region = "małopolskie", .country = "PL"},
                         .policy = esig::policy{.id = "1.2.3.4", .digest = vector<byte>(32, byte{7}), .uri = "https://example.test/policy"},
                         .content_type = "application/xml"};
    auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    const xml s = one(*sig, Ds, "Signature");
    // the SignedProperties Reference: its Type, its URI the SignedProperties' Id
    const auto refs = all(s, Ds, "Reference");
    ASSERT_EQ(refs.size(), 2u);
    EXPECT_EQ(refs[1].attribute("Type", ""), "http://uri.etsi.org/01903#SignedProperties");
    const xml sp = one(*sig, Xa, "SignedProperties");
    EXPECT_EQ(text(refs[1].attribute("URI", "")), "#" + text(sp.attribute("Id", "")));
    EXPECT_EQ(all(refs[0], Ds, "DigestMethod")[0].attribute("Algorithm", ""), "http://www.w3.org/2001/04/xmldsig-more#sha384");
    // QualifyingProperties' Target
    EXPECT_EQ(text(one(*sig, Xa, "QualifyingProperties").attribute("Target", "")), "#" + text(s.attribute("Id", "")));
    // SigningTime, SigningCertificateV2 (no IssuerSerialV2)
    auto t = time::datetime::parse(one(*sig, Xa, "SigningTime").text(), time::rfc3339);
    ASSERT_TRUE(t);
    EXPECT_EQ(t->unix_seconds(), o.signing_time->unix_seconds());
    const xml cert = one(*sig, Xa, "Cert");
    EXPECT_FALSE(all(cert, Xa, "IssuerSerialV2").size());
    auto cd = encoding::base64::standard.decode(all(cert, Ds, "DigestValue")[0].text());
    auto want = crypto::sha384::of(p.signer.raw());
    ASSERT_TRUE(cd && cd->size() == 48);
    EXPECT_EQ(std::memcmp(cd->data(), want.data(), 48), 0);
    // the policy, the place, the role, the format, the commitment
    EXPECT_EQ(text(one(*sig, Xa, "Identifier").text()), "urn:oid:1.2.3.4");
    EXPECT_EQ(one(*sig, Xa, "Identifier").attribute("Qualifier", ""), "OIDAsURN");
    EXPECT_EQ(one(*sig, Xa, "SPURI").text(), "https://example.test/policy");
    EXPECT_EQ(one(*sig, Xa, "City").text(), "Kraków");
    EXPECT_EQ(one(*sig, Xa, "StateOrProvince").text(), "małopolskie");
    EXPECT_EQ(one(*sig, Xa, "CountryName").text(), "PL");
    EXPECT_EQ(one(*sig, Xa, "ClaimedRole").text(), "Prezes Zarządu");
    const xml dof = one(*sig, Xa, "DataObjectFormat");
    EXPECT_EQ(text(dof.attribute("ObjectReference", "")), "#" + text(refs[0].attribute("Id", "")));
    EXPECT_EQ(all(dof, Xa, "MimeType")[0].text(), "application/xml");
    EXPECT_EQ(all(one(*sig, Xa, "CommitmentTypeIndication"), Xa, "Identifier")[0].text(), "http://uri.etsi.org/01903/v1.2.2#ProofOfOrigin");
    EXPECT_EQ(all(one(*sig, Xa, "CommitmentTypeIndication"), Xa, "AllSignedDataObjects").size(), 1u);
    // the KeyInfo: the signer and o.certificates
    EXPECT_EQ(all(s, Ds, "X509Certificate").size(), 2u);
    // read back into the report
    auto v = xades::verify(*sig, p.trust());
    ASSERT_TRUE(v) << message(v);
    const auto& r = v->signatures[0];
    EXPECT_EQ(r.commitment, esig::commitment::proof_of_origin);
    ASSERT_EQ(r.roles.size(), 1u);
    EXPECT_EQ(r.roles[0], "Prezes Zarządu");
    ASSERT_TRUE(r.place);
    EXPECT_EQ(r.place->street, "Długa 1");
    EXPECT_EQ(r.place->region, "małopolskie");
    ASSERT_TRUE(r.policy);
    EXPECT_EQ(r.policy->id, "1.2.3.4");
    EXPECT_EQ(r.policy->digest.size(), 32u);
    EXPECT_EQ(r.policy->uri, "https://example.test/policy");
    EXPECT_EQ(r.signing_time->unix_seconds(), o.signing_time->unix_seconds());
}

// Each key kind and each form, verified by the JDK
TEST(Xades, KeysAndForms) {
    if (jdk().empty()) {
        GTEST_SKIP() << "a JDK is the oracle of this test (SGCL_JAVA_HOME)";
    }
    Dir d;
    Pki p;
    auto check = [&](const x509::certificate& c, const x509::signing_key& k, const char* method) {
        auto sig = xades::sign_enveloped(string(Request), c, k, {.id = ""});
        ASSERT_TRUE(sig) << method << ": " << message(sig);
        EXPECT_EQ(java_check(d, *sig, c), std::string("valid 2 ") + method);
        EXPECT_TRUE(xades::verify(*sig, p.trust())) << method;
    };
    auto k384 = crypto::p384::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "P-384"}, k384.public_key().to_pkix_der(), p.ca, p.ca_key)), k384, "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha384");
    auto k521 = crypto::p521::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "P-521"}, k521.public_key().to_pkix_der(), p.ca, p.ca_key)), k521, "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha512");
    auto ed = crypto::ed25519::private_key::generate();
    check(value_of(x509::create_certificate({.common_name = "Ed"}, ed.public_key().to_pkix_der(), p.ca, p.ca_key)), ed, "http://www.w3.org/2021/04/xmldsig-more#eddsa-ed25519");
    auto rsa = crypto::rsa::private_key::generate(2048);
    check(value_of(x509::create_certificate({.common_name = "RSA"}, rsa.public_key().to_pkix_der(), p.ca, p.ca_key)), rsa, "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256");
    // over the document element by its ID, after a named child
    const std::string withid = R"(<Faktura Id="f1"><Naglowek>x</Naglowek><Pozycje>y</Pozycje></Faktura>)";
    auto byid = xades::sign_enveloped(string(withid), p.signer, p.key, {.id = "f1", .insert_after = "Naglowek"});
    ASSERT_TRUE(byid) << message(byid);
    EXPECT_EQ(text(*byid).find("<ds:Signature"), text(*byid).find("</Naglowek>") + 11);
    EXPECT_EQ(java_check(d, *byid, p.signer), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256");
    auto vid = xades::verify(*byid, p.trust());
    ASSERT_TRUE(vid) << message(vid);
    EXPECT_EQ(vid->references[0].attribute("Id", ""), "f1");
    // detached: the data outside, its Reference without transforms
    const std::string data = "%PDF-1.7 umowa";
    auto det = xades::sign_detached(bytes(data), "umowa.pdf", p.signer, p.key);
    ASSERT_TRUE(det) << message(det);
    EXPECT_EQ(java_check(d, *det, p.signer, data, true), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256");
    auto dv = xades::verify_detached(*det, bytes(data), p.trust());
    ASSERT_TRUE(dv) << message(dv);
    EXPECT_TRUE(dv->references.empty());
    EXPECT_EQ(code(xades::verify_detached(*det, bytes("%PDF-1.7 umowa!"), p.trust())), crypto::errc::verification);
    EXPECT_EQ(code(xades::verify(*det, p.trust())), crypto::errc::malformed) << "no data given";
    EXPECT_EQ(one(*det, Xa, "MimeType").text(), "application/octet-stream");
    // enveloping: the data base64 in a ds:Object, the base64 transform
    auto env = xades::sign_enveloping(bytes(data), p.signer, p.key, {.content_type = "application/pdf"});
    ASSERT_TRUE(env) << message(env);
    EXPECT_EQ(java_check(d, *env, p.signer), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256");
    auto ev = xades::verify(*env, p.trust());
    ASSERT_TRUE(ev) << message(ev);
    ASSERT_EQ(ev->references.size(), 1u);
    auto inside = encoding::base64::standard.decode(ev->references[0].text());
    ASSERT_TRUE(inside);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(inside->data()), inside->size()), data);
}

// An AuthTokenRequest signed enveloped at B-B with the key of a PKCS #12
// file, as KSeF's XAdES authentication takes it
TEST(Xades, AuthTokenRequestFromPkcs12) {
    if (jdk().empty()) {
        GTEST_SKIP() << "a JDK is the oracle of this test (SGCL_JAVA_HOME)";
    }
    Dir d;
    Pki p;
    x509::chain chain{p.signer, p.ca};
    auto file = crypto::pkcs12::encode(p.key, chain, crypto::secret_text("haslo").as_span());
    auto store = crypto::pkcs12::parse(file, crypto::secret_text("haslo").as_span());
    ASSERT_TRUE(store) << message(store);
    auto sig = xades::sign_enveloped(string(Request), store->certificates()[0], store->signing_key());
    ASSERT_TRUE(sig) << message(sig);
    EXPECT_NE(text(*sig).find("<?xml version=\"1.0\" encoding=\"utf-8\"?>"), std::string::npos) << "the declaration kept";
    EXPECT_EQ(java_check(d, *sig, p.signer), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256");
    auto v = xades::verify(*sig, p.trust());
    ASSERT_TRUE(v) << message(v);
    EXPECT_EQ(text(all(v->references[0], "http://ksef.mf.gov.pl/auth/token/2.0", "Challenge")[0].text()), "20250514-CR-226FB7B000-3ACF9BE4C0-10");
}

// B-T: a signer's certificate expired today, valid at the time-stamp
TEST(Xades, TimeTravelBT) {
    Pki p;
    auto old_key = crypto::p256::private_key::generate();
    auto old = value_of(x509::create_certificate({.common_name = "Expired", .not_before = ago(24 * 5), .not_after = ago(24)}, old_key.public_key().to_pkix_der(), p.ca,
                                        p.ca_key));
    const auto then = ago(48);   // one instant: two calls of ago() may fall in two seconds
    auto sig = xades::sign_enveloped(string(Request), old, old_key, {.level = esig::level::b_t, .timestamps = p.stamper(then), .signing_time = then});
    ASSERT_TRUE(sig) << message(sig);
    auto v = xades::verify(*sig, p.trust(esig::level::b_t));
    ASSERT_TRUE(v) << message(v);
    EXPECT_EQ(v->signatures[0].proven_time->unix_seconds(), then.unix_seconds());
    auto bb = xades::sign_enveloped(string(Request), old, old_key, {.signing_time = ago(48)});
    EXPECT_EQ(code(xades::verify(*bb, p.trust())), crypto::errc::verification);
}

// B-LT: revoked after the time-stamp verifies, revoked before does not
TEST(Xades, TimeTravelBLT) {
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
        auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = xades::verify(*sig, p.trust(esig::level::b_lt));
        ASSERT_TRUE(v) << message(v);
        EXPECT_EQ(v->signatures[0].level, esig::level::b_lt);
    }
    {
        auto crl = crl_of(d, p, {{p.signer, ago(4)}});
        esig::sign_options o{.level = esig::level::b_lt, .timestamps = p.stamper(signed_at), .certificates = {p.ca}};
        o.validation.crls.push_back(crl);
        auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
        ASSERT_TRUE(sig) << message(sig);
        auto v = xades::verify(*sig, p.trust(esig::level::b_lt));
        EXPECT_EQ(code(v), crypto::errc::verification);
        EXPECT_NE(message(v).find("revoked before"), std::string::npos) << message(v);
        auto t = xades::verify(*sig, p.trust(esig::level::b_t));
        ASSERT_TRUE(t) << message(t);
        EXPECT_EQ(t->signatures[0].level, esig::level::b_t);
    }
}

// B-LTA: archive time-stamps, renewed; the first's TSA expired under the second
TEST(Xades, ArchiveTimeStamps) {
    if (openssl().empty() || jdk().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line and a JDK are the oracles of this test (SGCL_OPENSSL, SGCL_JAVA_HOME)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    ASSERT_TRUE(xades::verify(*sig, p.trust(esig::level::b_lta))) << message(xades::verify(*sig, p.trust()));
    auto again = xades::extend(*sig, o);
    ASSERT_TRUE(again) << message(again);
    EXPECT_EQ(all(*xml::parse(*again), Xa141, "ArchiveTimeStamp").size(), 2u);
    auto v2 = xades::verify(*again, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v2) << message(v2);
    EXPECT_EQ(v2->signatures[0].level, esig::level::b_lta);
    EXPECT_EQ(java_check(d, *again, p.signer), "valid 2 http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256") << "the unsigned properties are not signed";
    // an archive TSA whose certificate expired, covered by a later ArchiveTimeStamp
    auto old_tsa_key = crypto::p256::private_key::generate();
    auto old_tsa = value_of(x509::create_certificate({.common_name = "Old TSA", .not_before = ago(24 * 5), .not_after = ago(24),
                                             .ext_key_usages = {x509::ext_key_usage::time_stamping}, .critical_ext_key_usage = true},
                                            old_tsa_key.public_key().to_pkix_der(), p.ca, p.ca_key));
    esig::sign_options first = o;
    first.timestamps = tsp::local_stamper(old_tsa, old_tsa_key, {.policy = "1.3.6.1.4.1.99999.1", .time = ago(72)});
    first.signing_time = ago(72);
    auto s1 = xades::sign_enveloped(string(Request), p.signer, p.key, first);
    ASSERT_TRUE(s1) << message(s1);
    EXPECT_FALSE(xades::verify(*s1, p.trust(esig::level::b_lta))) << "the old TSA expired, nothing covers it";
    esig::sign_options renew = o;
    renew.timestamps = p.stamper(ago(36));
    auto s2 = xades::extend(*s1, renew);
    ASSERT_TRUE(s2) << message(s2);
    auto v3 = xades::verify(*s2, p.trust(esig::level::b_lta));
    ASSERT_TRUE(v3) << message(v3);
    EXPECT_EQ(v3->signatures[0].level, esig::level::b_lta);
}

// Raised level by level; detached and enveloping
TEST(Xades, Extend) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto b = xades::sign_enveloped(string(Request), p.signer, p.key, o);
    ASSERT_TRUE(b);
    auto same = xades::extend(*b, o);
    ASSERT_TRUE(same);
    EXPECT_EQ(*same, *b) << "B-B raised to B-B: unchanged";
    o.level = esig::level::b_t;
    auto t = xades::extend(*b, o);
    ASSERT_TRUE(t) << message(t);
    EXPECT_EQ(xades::verify(*t, p.trust())->signatures[0].level, esig::level::b_t);
    o.level = esig::level::b_lt;
    auto lt = xades::extend(*t, o);
    ASSERT_TRUE(lt) << message(lt);
    EXPECT_EQ(xades::verify(*lt, p.trust())->signatures[0].level, esig::level::b_lt);
    EXPECT_EQ(all(*xml::parse(*lt), Xa, "SignatureTimeStamp").size(), 1u) << "the time-stamp kept";
    o.level = esig::level::b_lta;
    auto lta = xades::extend(*lt, o);
    ASSERT_TRUE(lta) << message(lta);
    EXPECT_EQ(xades::verify(*lta, p.trust())->signatures[0].level, esig::level::b_lta);
    // detached: B-LTA needs the data
    o.level = esig::level::b_b;
    auto det = xades::sign_detached(bytes("doc"), "doc.txt", p.signer, p.key, o);
    ASSERT_TRUE(det);
    o.level = esig::level::b_lta;
    EXPECT_EQ(code(xades::extend(*det, o)), crypto::errc::malformed);
    auto dlta = xades::extend_detached(*det, bytes("doc"), o);
    ASSERT_TRUE(dlta) << message(dlta);
    auto dv = xades::verify_detached(*dlta, bytes("doc"), p.trust(esig::level::b_lta));
    ASSERT_TRUE(dv) << message(dv);
    EXPECT_EQ(code(xades::verify_detached(*dlta, bytes("other"), p.trust())), crypto::errc::verification);
    // enveloping, at once
    auto env = xades::sign_enveloping(bytes("doc"), p.signer, p.key, o);
    ASSERT_TRUE(env) << message(env);
    EXPECT_EQ(xades::verify(*env, p.trust())->signatures[0].level, esig::level::b_lta);
}

// What a verifier must catch, the wrapping attacks among it
TEST(Xades, Tampering) {
    if (openssl().empty()) {
        GTEST_SKIP() << "the OpenSSL 3 command line writes the CRLs of this test (SGCL_OPENSSL)";
    }
    Dir d;
    Pki p;
    auto crl = crl_of(d, p, {});
    esig::sign_options o{.level = esig::level::b_lta, .timestamps = p.stamper(), .certificates = {p.ca}};
    o.validation.crls.push_back(crl);
    auto sig = xades::sign_enveloped(string(Request), p.signer, p.key, o);
    ASSERT_TRUE(sig) << message(sig);
    const std::string s = text(*sig);
    auto replaced = [&](const std::string& from, const std::string& to) {
        std::string t = s;
        const size_t at = t.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        return string(at == std::string::npos ? t : t.replace(at, from.size(), to));
    };
    // the document changed
    EXPECT_EQ(code(xades::verify(replaced("5265877635", "5265877636"), p.trust())), crypto::errc::verification);
    // a signed property changed: the signing time
    const size_t st = s.find("<xades:SigningTime>") + 19;
    std::string later = s;
    later[st + 3] = later[st + 3] == '0' ? '1' : '0';
    EXPECT_EQ(code(xades::verify(string(later), p.trust())), crypto::errc::verification);
    // the SignedProperties Reference without its Type: no XAdES properties signed
    EXPECT_EQ(code(xades::verify(replaced(" Type=\"http://uri.etsi.org/01903#SignedProperties\"", ""), p.trust())), crypto::errc::verification);
    // wrapping: a second element of the SignedProperties' Id
    const std::string sp_id = text(one(*sig, Xa, "SignedProperties").attribute("Id", ""));
    auto wrapped = replaced("<Challenge>", "<Decoy Id=\"" + sp_id + "\"/><Challenge>");
    auto w = xades::verify(wrapped, p.trust());
    EXPECT_EQ(code(w), crypto::errc::verification);
    EXPECT_NE(message(w).find("SignedProperties"), std::string::npos) << message(w);
    // a QualifyingProperties of another Target
    EXPECT_EQ(code(xades::verify(replaced("Target=\"#", "Target=\"#x"), p.trust())), crypto::errc::verification);
    // the RevocationValues removed under the ArchiveTimeStamp: B-LTA lost, B-T stays
    const size_t rv = s.find("<xades:RevocationValues");
    const size_t rv_end = s.find("</xades:RevocationValues>") + 25;
    ASSERT_NE(rv, std::string::npos);
    const string stripped(s.substr(0, rv) + s.substr(rv_end));
    EXPECT_EQ(code(xades::verify(stripped, p.trust(esig::level::b_lta))), crypto::errc::verification);
    auto bt = xades::verify(stripped, p.trust());
    ASSERT_TRUE(bt) << message(bt);
    EXPECT_EQ(bt->signatures[0].level, esig::level::b_t);
    // a SignatureTimeStamp of another signature: its imprint does not match
    auto other = xades::sign_enveloped(string(Request), p.signer, p.key, {.level = esig::level::b_t, .timestamps = p.stamper()});
    const std::string os = text(*other);
    const size_t a = os.find("<xades:EncapsulatedTimeStamp>"), b = os.find("</xades:EncapsulatedTimeStamp>");
    const size_t c = s.find("<xades:EncapsulatedTimeStamp>"), e = s.find("</xades:EncapsulatedTimeStamp>");
    std::string swapped = s;
    swapped.replace(c, e - c, os.substr(a, b - a));
    EXPECT_EQ(code(xades::verify(string(swapped), p.trust())), crypto::errc::verification);
    // the signing certificate swapped in KeyInfo for another of the same key
    auto impostor = value_of(x509::create_certificate({.serial_number = p.signer.serial_number(), .common_name = "Impostor"}, p.key.public_key().to_pkix_der(), p.ca, p.ca_key));
    auto bb = xades::sign_enveloped(string(Request), p.signer, p.key);
    const std::string bs = text(*bb);
    const std::string mine = std::string(encoding::base64::standard.encode(p.signer.raw()).as_string_view());
    std::string swapped_cert = bs;
    swapped_cert.replace(bs.find(mine), mine.size(), std::string(encoding::base64::standard.encode(impostor.raw()).as_string_view()));
    auto sc = xades::verify(string(swapped_cert), p.trust());
    EXPECT_EQ(code(sc), crypto::errc::verification);
    EXPECT_NE(message(sc).find("signing certificate"), std::string::npos) << message(sc);
}

// The contract at its boundaries
TEST(Xades, Boundaries) {
    Pki p;
    EXPECT_THROW((void)xades::sign_enveloped(string(Request), p.signer, p.key, {.level = esig::level::b_t}), std::invalid_argument);
    auto other = crypto::p256::private_key::generate();
    EXPECT_THROW((void)xades::sign_enveloped(string(Request), p.signer, other), std::invalid_argument);
    EXPECT_THROW((void)xades::sign_detached(bytes("x"), "#local", p.signer, p.key), std::invalid_argument);
    tsp::stamper failing = [](tsp::request) -> async::task<expected<tsp::token, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("the TSA is down")));
    };
    EXPECT_EQ(code(xades::sign_enveloped(string(Request), p.signer, p.key, {.level = esig::level::b_t, .timestamps = failing})), crypto::errc::unavailable);
    esig::revocation_source down = [](x509::chain) -> async::task<expected<esig::validation_data, crypto::error>> {
        co_return unexpected(crypto::error(crypto::errc::unavailable, string("no OCSP")));
    };
    EXPECT_EQ(code(xades::sign_enveloped(string(Request), p.signer, p.key, {.level = esig::level::b_lt, .timestamps = p.stamper(), .revocation = down})),
              crypto::errc::unavailable);
    // a document signed already, text that is not XML, an ID the document element does not carry, a child that is not there
    auto once = xades::sign_enveloped(string(Request), p.signer, p.key);
    ASSERT_TRUE(once);
    EXPECT_EQ(code(xades::sign_enveloped(*once, p.signer, p.key)), crypto::errc::malformed);
    EXPECT_EQ(code(xades::sign_enveloped(string("<a>"), p.signer, p.key)), crypto::errc::malformed);
    auto enveloping = xades::sign_enveloping(bytes("x"), p.signer, p.key);
    ASSERT_TRUE(enveloping);
    EXPECT_EQ(code(xades::sign_enveloped(*enveloping, p.signer, p.key)), crypto::errc::malformed) << "a Signature as the document element";
    EXPECT_EQ(code(xades::sign_enveloped(string(Request), p.signer, p.key, {.id = "nope"})), crypto::errc::malformed);
    EXPECT_EQ(code(xades::sign_enveloped(string(Request), p.signer, p.key, {.insert_after = "Nope"})), crypto::errc::malformed);
    // B-B required B-T: not reached
    EXPECT_EQ(code(xades::verify(*once, p.trust(esig::level::b_t))), crypto::errc::verification);
    // a plain XML signature (no QualifyingProperties): not XAdES
    auto plain = crypto::xmldsig::sign_enveloped(string(Request), p.key);
    ASSERT_TRUE(plain);
    EXPECT_EQ(code(xades::verify(*plain, p.trust())), crypto::errc::verification);
    // text that does not read; no Signature
    for (const char* junk : {"", "<", "<a/>", "<a><b/></a>", "<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"/>"}) {
        EXPECT_NE(code(xades::verify(string(junk), p.trust())), crypto::errc{}) << junk;
    }
    // empty data, detached and enveloping
    auto e = xades::sign_enveloping(slice<const byte>(), p.signer, p.key);
    ASSERT_TRUE(e) << message(e);
    auto ev = xades::verify(*e, p.trust());
    EXPECT_TRUE(ev) << message(ev) << text(*e);
    // the async forms
    auto as = xades::async_sign_enveloped(string(Request), p.signer, x509::signing_key(p.key), {.level = esig::level::b_t, .timestamps = p.stamper()}).wait();
    ASSERT_TRUE(as) << message(as);
    EXPECT_EQ(xades::verify(*as, p.trust())->signatures[0].level, esig::level::b_t);
    auto ad = xades::async_sign_detached(vector<byte>(from_range, bytes("async")), string("a.bin"), p.signer, x509::signing_key(p.key), {}).wait();
    ASSERT_TRUE(ad) << message(ad);
    EXPECT_TRUE(xades::verify_detached(*ad, bytes("async"), p.trust()));
    auto ae = xades::async_sign_enveloping(vector<byte>(from_range, bytes("async")), p.signer, x509::signing_key(p.key), {}).wait();
    ASSERT_TRUE(ae) << message(ae);
    auto ax = xades::async_extend(*ae, {.level = esig::level::b_t, .timestamps = p.stamper()}).wait();
    ASSERT_TRUE(ax) << message(ax);
    EXPECT_EQ(xades::verify(*ax, p.trust())->signatures[0].level, esig::level::b_t);
}

// A key on a PKCS #11 token signs XAdES
TEST(Xades, TokenKey) {
#if defined(SGCL_TEST_PKCS11_TOKEN)
    Pki p;
    auto m = crypto::pkcs11::module::load(helper_path(SGCL_TEST_PKCS11_TOKEN));
    ASSERT_TRUE(m);
    auto s = m->open("signing", true);
    ASSERT_TRUE(s);
    ASSERT_TRUE(s->login(crypto::secret_text("1234").as_span()));
    auto k = s->generate(x509::key_kind::p256, {.label = "xades", .token = false});
    ASSERT_TRUE(k);
    auto tc = value_of(x509::create_certificate({.common_name = "Token signer"}, x509::signing_key(*k).public_key_der(), p.ca, p.ca_key));
    auto ts = xades::sign_enveloped(string(Request), tc, *k, {.level = esig::level::b_t, .timestamps = p.stamper()});
    ASSERT_TRUE(ts) << message(ts);
    auto tv = xades::verify(*ts, p.trust(esig::level::b_t));
    EXPECT_TRUE(tv) << message(tv);
    (void)s->close();   // the token's login ends with its last session (a collection would close it later)
#else
    GTEST_SKIP() << "the test token is built with the tests (SGCL_TEST_PKCS11_TOKEN)";
#endif
}

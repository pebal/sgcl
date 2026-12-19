//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The SAML messages net::saml signs, and its SP metadata, read by the JDK's
// XML Signature API (javax.xml.crypto.dsig, JSR 105), an independent
// implementation run, never read: a verifier of the test's own compiled
// here in the form tests/crypto/xades.cpp compiles for XAdES (the document
// parsed namespace-aware, SAML's ID attributes registered as ids, the
// signature validated under the certificate's key, SignedInfo and every
// Reference), its secure validation on (the JDK's default). Each signature
// form the library writes: the HTTP-POST AuthnRequest (login_post) under an
// RSA and a P-256 key, and the LogoutResponse posted back to an IdP that
// takes only HTTP-POST (accept_logout's form_html), and the LogoutRequest
// of logout() to such an IdP, posted by the form logout gives (its
// SingleLogoutService of HTTP-POST alone takes no message of the Redirect
// binding, SAML Bindings §3.4, §3.5); each one tampered with after the
// signing refused by the JDK and by crypto::xmldsig::verify. The
// metadata (Metadata §2.4.4) read by the JDK's parser and its KeyInfo by
// the API's KeyInfoFactory: the entity, the endpoints and the certificate
// the SP signs with. The JDK runs under the time cap of
// tests/common/capped_run.h; skipped where there is no JDK.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http.h>
#include <sgcl/net/saml.h>
#include <sgcl/net/sigv4.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

using namespace sgcl;
namespace saml = sgcl::net::saml;
namespace http = sgcl::net::http;

namespace {
    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string text_of(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string enc(std::string_view v) {
        return net::sigv4::detail::uri_encoded(v, false);
    }

    std::string b64(const std::string& s) {
        return str(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
    }

    std::string pem_of(const crypto::x509::certificate& c) {
        std::string b(str(encoding::base64::standard.encode(c.raw())));
        std::string out = "-----BEGIN CERTIFICATE-----\n";
        for (size_t at = 0; at < b.size(); at += 64) {
            out += b.substr(at, 64) + "\n";
        }
        return out + "-----END CERTIFICATE-----\n";
    }

    template<class Key>
    net::tls::identity identity_of(const crypto::x509::certificate& cert, const Key& key) {
        auto pem = key.to_pem();
        return net::tls::identity::from_pem(sgcl::string(pem_of(cert)), pem.as_span()).value();
    }

    std::string when(int64_t seconds_from_now) {
        return str(time::datetime::from_unix(time::now().unix_seconds() + seconds_from_now, time::zone::utc()).to_string());
    }

    crypto::x509::certificate_template named(const char* cn) {
        crypto::x509::certificate_template t;
        t.common_name = cn;
        return t;
    }

    // The keys of a test: the IdP's (P-256), the SP's (RSA and P-256)
    struct Keys {
        crypto::p256::private_key idp = crypto::p256::private_key::generate();
        crypto::x509::certificate idp_cert = value_of(crypto::x509::create_certificate(named("idp.example.com"), idp));
        crypto::rsa::private_key sp_rsa = crypto::rsa::private_key::generate(2048);
        crypto::x509::certificate sp_rsa_cert = value_of(crypto::x509::create_certificate(named("app.example.com"), sp_rsa));
        crypto::p256::private_key sp_ec = crypto::p256::private_key::generate();
        crypto::x509::certificate sp_ec_cert = value_of(crypto::x509::create_certificate(named("app.example.com"), sp_ec));
    };

    saml::config make_config(const Keys& k) {
        saml::config c;
        c.entity_id = "https://app.example.com/saml";
        c.acs_url = "https://app.example.com/saml/acs";
        c.slo_url = "https://app.example.com/saml/slo";
        c.idp.entity_id = "https://idp.example.com";
        c.idp.sso_post_url = "https://idp.example.com/sso-post";
        c.idp.slo_post_url = "https://idp.example.com/slo-post";
        c.idp.signing.push_back(k.idp_cert);
        return c;
    }

    // A form's field, base64 decoded
    std::string field_of(const std::string& html, const std::string& name) {
        const std::string field = "name=\"" + name + "\" value=\"";
        const size_t at = html.find(field);
        EXPECT_NE(at, std::string::npos) << name << " in " << html;
        if (at == std::string::npos) {
            return {};
        }
        const size_t from = at + field.size();
        auto decoded = encoding::base64::standard.decode(sgcl::string(html.substr(from, html.find('"', from) - from)));
        EXPECT_TRUE(decoded);
        return decoded ? text_of(*decoded) : std::string();
    }

    // The verifier: "valid REFS METHOD ROOT" (every Reference counted that
    // validates, the root element's name) or "invalid ..."; "metadata ..."
    // for an EntityDescriptor
    constexpr const char* JavaCheck = R"(import javax.xml.crypto.*;
import javax.xml.crypto.dom.DOMStructure;
import javax.xml.crypto.dsig.*;
import javax.xml.crypto.dsig.dom.DOMValidateContext;
import javax.xml.crypto.dsig.keyinfo.*;
import javax.xml.parsers.DocumentBuilderFactory;
import org.w3c.dom.*;
import java.io.*;
import java.security.cert.*;
import java.util.Arrays;

public class SamlCheck {
    public static void main(String[] a) throws Exception {
        DocumentBuilderFactory f = DocumentBuilderFactory.newInstance();
        f.setNamespaceAware(true);
        Document d = f.newDocumentBuilder().parse(new File(a[1]));
        X509Certificate cert = (X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new FileInputStream(a[2]));
        if (a[0].equals("metadata")) {
            Element root = d.getDocumentElement();
            String md = "urn:oasis:names:tc:SAML:2.0:metadata";
            Element sp = (Element) root.getElementsByTagNameNS(md, "SPSSODescriptor").item(0);
            Element acs = (Element) sp.getElementsByTagNameNS(md, "AssertionConsumerService").item(0);
            Element slo = (Element) sp.getElementsByTagNameNS(md, "SingleLogoutService").item(0);
            Node ki = sp.getElementsByTagNameNS(XMLSignature.XMLNS, "KeyInfo").item(0);
            KeyInfo info = KeyInfoFactory.getInstance("DOM").unmarshalKeyInfo(new DOMStructure(ki));
            boolean same = false;
            for (Object o : info.getContent()) {
                if (o instanceof X509Data) {
                    for (Object c : ((X509Data) o).getContent()) {
                        if (c instanceof X509Certificate) same = Arrays.equals(((X509Certificate) c).getEncoded(), cert.getEncoded());
                    }
                }
            }
            System.out.println("metadata " + root.getLocalName() + " " + root.getAttribute("entityID") + " signed=" + sp.getAttribute("AuthnRequestsSigned") + " acs="
                               + acs.getAttribute("Binding") + " " + acs.getAttribute("Location") + " slo=" + slo.getAttribute("Binding") + " " + slo.getAttribute("Location")
                               + " certificate=" + same);
            return;
        }
        NodeList all = d.getElementsByTagNameNS("*", "*");
        for (int i = 0; i < all.getLength(); i++) {
            Element e = (Element) all.item(i);
            if (e.hasAttribute("ID")) e.setIdAttribute("ID", true);
        }
        Node sig = d.getElementsByTagNameNS(XMLSignature.XMLNS, "Signature").item(0);
        DOMValidateContext ctx = new DOMValidateContext(cert.getPublicKey(), sig);
        XMLSignature s = XMLSignatureFactory.getInstance("DOM").unmarshalXMLSignature(ctx);
        boolean ok = s.validate(ctx);
        int refs = 0;
        for (Object r : s.getSignedInfo().getReferences()) {
            if (((Reference) r).validate(ctx)) refs++;
        }
        System.out.println((ok ? "valid " : "invalid ") + refs + " " + s.getSignedInfo().getSignatureMethod().getAlgorithm() + " " + d.getDocumentElement().getLocalName());
    }
}
)";

    std::string jdk() {
        for (std::string home : {std::getenv("SGCL_JAVA_HOME") ? std::string(std::getenv("SGCL_JAVA_HOME")) : std::string(), std::string("/opt/homebrew/opt/openjdk")}) {
            if (!home.empty() && ::access((home + "/bin/java").c_str(), X_OK) == 0 && ::access((home + "/bin/javac").c_str(), X_OK) == 0) {
                return home + "/bin/";
            }
        }
        return {};
    }

    struct Java {
        std::filesystem::path dir = sgcl_test::scratch_dir("saml_jdk");
        int dropped = 0;
        int files = 0;

        bool compile() {
            std::ofstream(dir / "SamlCheck.java") << JavaCheck;
            auto r = sgcl_test::run_capped("'" + jdk() + "javac' -d '" + dir.string() + "' '" + (dir / "SamlCheck.java").string() + "'", 120, {.merge_err = true});
            dropped += r.capped ? 1 : 0;
            EXPECT_EQ(r.status, 0) << r.out;
            return r.status == 0;
        }

        // The verifier's line for the document under the certificate
        std::string check(const std::string& mode, const std::string& xml, const crypto::x509::certificate& cert) {
            const auto doc = dir / ("doc" + std::to_string(files) + ".xml");
            const auto pem = dir / ("cert" + std::to_string(files++) + ".pem");
            std::ofstream(doc, std::ios::binary) << xml;
            std::ofstream(pem, std::ios::binary) << pem_of(cert);
            auto r = sgcl_test::run_capped("'" + jdk() + "java' -cp '" + dir.string() + "' SamlCheck " + mode + " '" + doc.string() + "' '" + pem.string() + "'", 120, {.merge_err = true});
            if (r.capped) {
                ++dropped;
                return "dropped";
            }
            while (!r.out.empty() && (r.out.back() == '\n' || r.out.back() == '\r')) {
                r.out.pop_back();
            }
            return r.out;
        }
    };

    // The document with its first `from` replaced by `to`
    std::string tampered(std::string s, const std::string& from, const std::string& to) {
        const size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        if (at != std::string::npos) {
            s.replace(at, from.size(), to);
        }
        return s;
    }
}

// The HTTP-POST AuthnRequest of login_post under each key kind, and each
// one changed after its signing
TEST(SamlJdk, PostRequestsVerifiedByTheJdk) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (SGCL_JAVA_HOME, Homebrew's openjdk): the oracle of this test";
    }
    Java j;
    ASSERT_TRUE(j.compile());
    Keys k;
    struct Kind {
        const char* method;
        net::tls::identity id;
        crypto::x509::certificate cert;
    };
    const Kind kinds[] = {{"http://www.w3.org/2001/04/xmldsig-more#rsa-sha256", identity_of(k.sp_rsa_cert, k.sp_rsa), k.sp_rsa_cert},
                          {"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256", identity_of(k.sp_ec_cert, k.sp_ec), k.sp_ec_cert}};
    for (const Kind& kind : kinds) {
        auto c = make_config(k);
        c.identity = kind.id;
        saml::service_provider sp(c);
        auto out = sp.login_post("state");
        const std::string request = field_of(str(out.form_html), "SAMLRequest");
        ASSERT_FALSE(request.empty());
        EXPECT_EQ(j.check("verify", request, kind.cert), std::string("valid 1 ") + kind.method + " AuthnRequest") << request;
        // under another key: not valid (invalid, or the JDK's refusal of a key of another kind)
        const std::string other = j.check("verify", request, k.idp_cert);
        EXPECT_NE(other.rfind("valid ", 0), 0u) << other;
        // changed after the signing: refused by both
        for (auto [from, to] : {std::pair<std::string, std::string>{"https://app.example.com/saml/acs", "https://evil.example.com/saml/acs"},
                                std::pair<std::string, std::string>{"https://app.example.com/saml</saml:Issuer>", "https://evil.example.com/saml</saml:Issuer>"}}) {
            const std::string bad = tampered(request, from, to);
            EXPECT_EQ(j.check("verify", bad, kind.cert).rfind("invalid", 0), 0u) << from;
            EXPECT_FALSE(crypto::xmldsig::verify(sgcl::string(bad), kind.cert)) << from;
        }
        EXPECT_TRUE(crypto::xmldsig::verify(sgcl::string(request), kind.cert));
    }
    std::printf("[ saml jdk ] dropped queries: %d\n", j.dropped);
    EXPECT_EQ(j.dropped, 0) << "a dropped query: the JDK past its cap of 120 s";
}

// The LogoutResponse posted to an IdP that takes only HTTP-POST, under
// each key kind, and changed after its signing
TEST(SamlJdk, PostLogoutResponseVerifiedByTheJdk) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (SGCL_JAVA_HOME, Homebrew's openjdk): the oracle of this test";
    }
    Java j;
    ASSERT_TRUE(j.compile());
    Keys k;
    int n = 0;
    for (bool rsa : {true, false}) {
        auto c = make_config(k);
        c.identity = rsa ? identity_of(k.sp_rsa_cert, k.sp_rsa) : identity_of(k.sp_ec_cert, k.sp_ec);
        const crypto::x509::certificate& cert = rsa ? k.sp_rsa_cert : k.sp_ec_cert;
        saml::service_provider sp(c);
        // the IdP's LogoutRequest by HTTP-POST, enveloped-signed with its key
        const std::string id = "_lr" + std::to_string(++n);
        const std::string lr = "<samlp:LogoutRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"" + id +
                               "\" Version=\"2.0\" IssueInstant=\"" + when(0) +
                               "\" Destination=\"https://app.example.com/saml/slo\"><saml:Issuer>https://idp.example.com</saml:Issuer>"
                               "<saml:NameID>alice@example.com</saml:NameID><samlp:SessionIndex>_s1</samlp:SessionIndex></samlp:LogoutRequest>";
        crypto::xmldsig::sign_options o;
        o.id = sgcl::string(id);
        o.insert_after = "Issuer";
        auto signed_lr = crypto::xmldsig::sign_enveloped(sgcl::string(lr), k.idp, o);
        ASSERT_TRUE(signed_lr) << str(signed_lr.error().message());
        auto req = http::test_request("POST", "/saml/slo", sgcl::string("SAMLRequest=" + enc(b64(str(*signed_lr)))));
        req.set_header("Content-Type", "application/x-www-form-urlencoded");
        auto got = sp.accept_logout(req);
        ASSERT_TRUE(got) << str(got.error().message());
        ASSERT_FALSE(got->form_html.empty());
        const std::string response = field_of(str(got->form_html), "SAMLResponse");
        ASSERT_FALSE(response.empty());
        const std::string method = rsa ? "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256" : "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256";
        EXPECT_EQ(j.check("verify", response, cert), "valid 1 " + method + " LogoutResponse") << response;
        const std::string bad = tampered(response, "urn:oasis:names:tc:SAML:2.0:status:Success", "urn:oasis:names:tc:SAML:2.0:status:Requester");
        EXPECT_EQ(j.check("verify", bad, cert).rfind("invalid", 0), 0u);
        EXPECT_FALSE(crypto::xmldsig::verify(sgcl::string(bad), cert));
        EXPECT_TRUE(crypto::xmldsig::verify(sgcl::string(response), cert));
    }
    std::printf("[ saml jdk ] dropped queries: %d\n", j.dropped);
    EXPECT_EQ(j.dropped, 0) << "a dropped query: the JDK past its cap of 120 s";
}

// logout() to an IdP whose SingleLogoutService is of HTTP-POST alone: the
// LogoutRequest goes by the form (form_html, url its action, no message in
// the URL), enveloped-signed, read by the JDK under each key kind and
// refused changed; with a Redirect endpoint too, the redirect as before
TEST(SamlJdk, PostLogoutRequestToAPostOnlyIdp) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (SGCL_JAVA_HOME, Homebrew's openjdk): the oracle of this test";
    }
    Java j;
    ASSERT_TRUE(j.compile());
    Keys k;
    for (bool rsa : {true, false}) {
        auto c = make_config(k);   // slo_post_url alone
        c.identity = rsa ? identity_of(k.sp_rsa_cert, k.sp_rsa) : identity_of(k.sp_ec_cert, k.sp_ec);
        const crypto::x509::certificate& cert = rsa ? k.sp_rsa_cert : k.sp_ec_cert;
        saml::service_provider sp(c);
        auto out = sp.logout("alice@example.com", "_s1", "back here");
        EXPECT_EQ(str(out.url), "https://idp.example.com/slo-post");
        EXPECT_EQ(str(out.url).find("SAMLRequest"), std::string::npos) << str(out.url);
        ASSERT_FALSE(out.form_html.empty()) << "a Redirect message to an endpoint of HTTP-POST: " << str(out.url);
        const std::string html = str(out.form_html);
        EXPECT_NE(html.find("https://idp.example.com/slo-post"), std::string::npos) << html;
        EXPECT_NE(html.find("name=\"RelayState\" value=\"back here\""), std::string::npos) << html;
        const std::string request = field_of(html, "SAMLRequest");
        ASSERT_FALSE(request.empty());
        EXPECT_NE(request.find("ID=\"" + str(out.request_id) + "\""), std::string::npos) << request;
        EXPECT_NE(request.find("Destination=\"https://idp.example.com/slo-post\""), std::string::npos) << request;
        EXPECT_NE(request.find(">alice@example.com</saml:NameID>"), std::string::npos) << request;
        EXPECT_NE(request.find(">_s1</samlp:SessionIndex>"), std::string::npos) << request;
        const std::string method = rsa ? "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256" : "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256";
        EXPECT_EQ(j.check("verify", request, cert), "valid 1 " + method + " LogoutRequest") << request;
        const std::string bad = tampered(request, ">alice@example.com<", ">mallory@example.com<");
        EXPECT_EQ(j.check("verify", bad, cert).rfind("invalid", 0), 0u);
        EXPECT_FALSE(crypto::xmldsig::verify(sgcl::string(bad), cert));
        EXPECT_TRUE(crypto::xmldsig::verify(sgcl::string(request), cert));
        // with a Redirect endpoint too: the redirect, no form
        c.idp.slo_redirect_url = "https://idp.example.com/slo";
        saml::service_provider both(c);
        auto r = both.logout("alice@example.com", "_s1", "back here");
        EXPECT_EQ(str(r.url).rfind("https://idp.example.com/slo?SAMLRequest=", 0), 0u) << str(r.url);
        EXPECT_TRUE(r.form_html.empty());
    }
    std::printf("[ saml jdk ] dropped queries: %d\n", j.dropped);
    EXPECT_EQ(j.dropped, 0) << "a dropped query: the JDK past its cap of 120 s";
}

// The SP's metadata read by the JDK: its entity, endpoints, and the
// certificate through the XML Signature API's KeyInfo
TEST(SamlJdk, MetadataReadByTheJdk) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (SGCL_JAVA_HOME, Homebrew's openjdk): the oracle of this test";
    }
    Java j;
    ASSERT_TRUE(j.compile());
    Keys k;
    for (bool rsa : {true, false}) {
        auto c = make_config(k);
        c.entity_id = "https://app.example.com/?a=1&b=\"2\"";   // escaped in an attribute
        c.identity = rsa ? identity_of(k.sp_rsa_cert, k.sp_rsa) : identity_of(k.sp_ec_cert, k.sp_ec);
        saml::service_provider sp(c);
        EXPECT_EQ(j.check("metadata", str(sp.metadata()), rsa ? k.sp_rsa_cert : k.sp_ec_cert),
                  "metadata EntityDescriptor https://app.example.com/?a=1&b=\"2\" signed=true acs=urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST "
                  "https://app.example.com/saml/acs slo=urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect https://app.example.com/saml/slo certificate=true")
            << str(sp.metadata());
    }
    std::printf("[ saml jdk ] dropped queries: %d\n", j.dropped);
    EXPECT_EQ(j.dropped, 0) << "a dropped query: the JDK past its cap of 120 s";
}

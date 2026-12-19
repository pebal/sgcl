//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::saml: a Service Provider against an IdP written in the test (its
// assertions signed by crypto::xmldsig with P-256 and RSA keys): the sign-in
// whole; every check of a Response failing alone; the signature wrapping
// attacks XSW1-XSW8 (Somorovsky et al., 2012) never giving the attacker's
// subject; replay; the HTTP-Redirect binding's encoding and signature as
// Python (zlib) and OpenSSL read them; HTTP-POST's signed request; the IdP's
// metadata read and fetched; Single Logout both ways.
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <sgcl/compress/flate.h>
#include <src/net/saml_state.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/crypto/xmldsig.h>
#include <tests/source_root.h>
#include <sgcl/net/http.h>
#include <sgcl/net/saml.h>
#include <src/crypto/detail/xmldsig.h>   // the canonical forms of xmldsig read (the library's, DESIGN 571)

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>
#include <utility>

using namespace sgcl;
namespace saml = sgcl::net::saml;
namespace http = sgcl::net::http;

namespace {
    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // a query parameter's value encoded (RFC 3986 unreserved kept)
    std::string enc(std::string_view v) {
        return net::sigv4::detail::uri_encoded(v, false);
    }

    std::string text_of(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    std::string replace(std::string s, const std::string& from, const std::string& to) {
        size_t at = s.find(from);
        EXPECT_NE(at, std::string::npos) << from;
        if (at != std::string::npos) {
            s.replace(at, from.size(), to);
        }
        return s;
    }

    std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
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

    crypto::x509::certificate_template idp_name() {
        crypto::x509::certificate_template t;
        t.common_name = "idp.example.com";
        return t;
    }

    // The IdP of a test: its keys and certificates. On the test's stack
    // (handles are never kept in a static), made by each test
    struct Idp {
        crypto::p256::private_key key = crypto::p256::private_key::generate();
        crypto::x509::certificate cert = value_of(crypto::x509::create_certificate(idp_name(), key));
        crypto::rsa::private_key rsa = crypto::rsa::private_key::generate(2048);
        crypto::x509::certificate rsa_cert = value_of(crypto::x509::create_certificate(idp_name(), rsa));
    };

    saml::config make_config(const Idp& idp) {
        saml::config c;
        c.entity_id = "https://app.example.com/saml";
        c.acs_url = "https://app.example.com/saml/acs";
        c.slo_url = "https://app.example.com/saml/slo";
        c.idp.entity_id = "https://idp.example.com";
        c.idp.sso_redirect_url = "https://idp.example.com/sso";
        c.idp.slo_redirect_url = "https://idp.example.com/slo";
        c.idp.signing.push_back(idp.cert);
        c.idp.signing.push_back(idp.rsa_cert);
        return c;
    }

    // What an assertion says, each part a test may change
    struct Says {
        std::string id = "_a1";
        std::string issuer = "https://idp.example.com";
        std::string name_id = "alice@example.com";
        std::string recipient = "https://app.example.com/saml/acs";
        std::string audience = "https://app.example.com/saml";
        std::string in_response_to;
        int64_t not_before = -60;
        int64_t not_on_or_after = 300;
        int64_t confirmation_until = 300;
        std::string method = "urn:oasis:names:tc:SAML:2.0:cm:bearer";
        std::string session_until;   // SessionNotOnOrAfter; "" none
        std::string version = "2.0";
    };

    std::string assertion_xml(const Says& s) {
        std::string irt = s.in_response_to.empty() ? "" : " InResponseTo=\"" + s.in_response_to + "\"";
        std::string session = s.session_until.empty() ? "" : " SessionNotOnOrAfter=\"" + s.session_until + "\"";
        return "<saml:Assertion xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"" + s.id + "\" Version=\"" + s.version + "\" IssueInstant=\"" + when(0) +
               "\"><saml:Issuer>" + s.issuer + "</saml:Issuer><saml:Subject><saml:NameID Format=\"urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress\">" + s.name_id +
               "</saml:NameID><saml:SubjectConfirmation Method=\"" + s.method + "\"><saml:SubjectConfirmationData Recipient=\"" + s.recipient + "\" NotOnOrAfter=\"" +
               when(s.confirmation_until) + "\"" + irt + "/></saml:SubjectConfirmation></saml:Subject><saml:Conditions NotBefore=\"" + when(s.not_before) +
               "\" NotOnOrAfter=\"" + when(s.not_on_or_after) + "\"><saml:AudienceRestriction><saml:Audience>" + s.audience +
               "</saml:Audience></saml:AudienceRestriction></saml:Conditions><saml:AuthnStatement AuthnInstant=\"" + when(-10) + "\" SessionIndex=\"_s1\"" + session +
               "><saml:AuthnContext><saml:AuthnContextClassRef>urn:oasis:names:tc:SAML:2.0:ac:classes:PasswordProtectedTransport</saml:AuthnContextClassRef>"
               "</saml:AuthnContext></saml:AuthnStatement><saml:AttributeStatement><saml:Attribute Name=\"urn:oid:0.9.2342.19200300.100.1.3\" FriendlyName=\"mail\">"
               "<saml:AttributeValue>alice@example.com</saml:AttributeValue></saml:Attribute><saml:Attribute Name=\"groups\"><saml:AttributeValue>admins</saml:AttributeValue>"
               "<saml:AttributeValue>staff</saml:AttributeValue></saml:Attribute></saml:AttributeStatement></saml:Assertion>";
    }

    std::string signed_assertion(const Idp& idp, const Says& s, bool rsa = false) {
        crypto::xmldsig::sign_options o;
        o.id = sgcl::string(s.id);
        o.insert_after = "Issuer";
        auto r = rsa ? crypto::xmldsig::sign_enveloped(sgcl::string(assertion_xml(s)), idp.rsa, o) : crypto::xmldsig::sign_enveloped(sgcl::string(assertion_xml(s)), idp.key, o);
        EXPECT_TRUE(r) << (r ? "" : str(r.error().message()));
        return r ? str(*r) : std::string();
    }

    std::string response_xml(const std::string& inner, const std::string& in_response_to, const std::string& status = "urn:oasis:names:tc:SAML:2.0:status:Success",
                             const std::string& destination = "https://app.example.com/saml/acs") {
        std::string irt = in_response_to.empty() ? "" : " InResponseTo=\"" + in_response_to + "\"";
        return "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"_r1\" Version=\"2.0\" IssueInstant=\"" +
               when(0) + "\" Destination=\"" + destination + "\"" + irt + "><saml:Issuer>https://idp.example.com</saml:Issuer><samlp:Status><samlp:StatusCode Value=\"" + status +
               "\"/></samlp:Status>" + inner + "</samlp:Response>";
    }

    std::string signed_response(const Idp& idp, const std::string& xml) {
        crypto::xmldsig::sign_options o;
        o.id = "_r1";
        o.insert_after = "Issuer";
        auto r = crypto::xmldsig::sign_enveloped(sgcl::string(xml), idp.key, o);
        EXPECT_TRUE(r);
        return r ? str(*r) : std::string();
    }

    // A sign-in's request and the answer to it
    struct Exchange {
        const Idp& idp;
        saml::service_provider sp{make_config(idp)};
        saml::outgoing request = sp.login();
        Says says;

        explicit Exchange(const Idp& i)
        : idp(i) {
            says.in_response_to = str(request.request_id);
        }

        std::string signed_by_idp(bool rsa = false) const {
            return signed_assertion(idp, says, rsa);
        }

        std::string response(const std::string& assertion) const {
            return response_xml(assertion, str(request.request_id));
        }

        expected<saml::assertion, io::error> accept(const std::string& xml) const {
            return sp.accept(sgcl::string(b64(xml)), "", {request.request_id});
        }
    };

    std::string reason(const expected<saml::assertion, io::error>& r) {
        EXPECT_FALSE(r);
        return r ? std::string("accepted") : str(r.error().message());
    }
}

TEST(Saml, SignInWhole) {
    Idp idp;
    Exchange x(idp);
    const auto before = time::now().unix_seconds();
    auto a = x.accept(x.response(x.signed_by_idp()));
    const auto after = time::now().unix_seconds();
    ASSERT_TRUE(a) << str(a.error().message());
    EXPECT_EQ(str(a->id), "_a1");
    EXPECT_EQ(str(a->issuer), "https://idp.example.com");
    EXPECT_EQ(str(a->name_id), "alice@example.com");
    EXPECT_EQ(str(a->name_id_format), "urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress");
    EXPECT_EQ(str(a->session_index), "_s1");
    EXPECT_FALSE(a->session_not_on_or_after);
    EXPECT_EQ(str(a->authn_context), "urn:oasis:names:tc:SAML:2.0:ac:classes:PasswordProtectedTransport");
    EXPECT_EQ(str(a->in_response_to), str(x.request.request_id));
    // the instant the assertion was made with, 10 s back: between the
    // clock's readings around the making and the taking, however long they
    // took (RULES, tests under load; it was within 5 s of now)
    EXPECT_GE(a->authn_instant.unix_seconds(), before - 10);
    EXPECT_LE(a->authn_instant.unix_seconds(), after - 10);
    ASSERT_EQ(a->attribute("groups").size(), 2u);
    EXPECT_EQ(str(a->attribute("groups")[1]), "staff");
    EXPECT_EQ(str(a->attribute("mail")[0]), "alice@example.com");
    EXPECT_EQ(str(a->attribute("urn:oid:0.9.2342.19200300.100.1.3")[0]), "alice@example.com");
    EXPECT_TRUE(a->attribute("none").empty());
    EXPECT_EQ(str(a->signed_node.local_name()), "Assertion");
    // the same assertion again: a replay
    EXPECT_NE(reason(x.accept(x.response(x.signed_by_idp()))).find("replay"), std::string::npos);
    // an RSA signature, the Response signed too
    Exchange r(idp);
    r.says.id = "_a2";
    r.says.session_until = when(3600);
    auto both = r.accept(signed_response(idp, r.response(r.signed_by_idp(true))));
    ASSERT_TRUE(both) << str(both.error().message());
    ASSERT_TRUE(both->session_not_on_or_after);
}

TEST(Saml, EveryCheckAlone) {
    Idp idp;
    struct Case {
        const char* name;
        void (*change)(Says&);
        const char* why;
    } cases[] = {
        {"issuer", [](Says& s) { s.issuer = "https://evil.example.com"; }, "Issuer"},
        {"audience", [](Says& s) { s.audience = "https://other.example.com"; }, "Audience"},
        {"expired", [](Says& s) { s.not_on_or_after = -600; }, "expired"},
        {"not yet", [](Says& s) { s.not_before = 600; }, "not yet valid"},
        {"recipient", [](Says& s) { s.recipient = "https://app.example.com/other"; }, "Recipient"},
        {"confirmation expired", [](Says& s) { s.confirmation_until = -600; }, "expired"},
        {"not bearer", [](Says& s) { s.method = "urn:oasis:names:tc:SAML:2.0:cm:holder-of-key"; }, "bearer"},
        {"another request", [](Says& s) { s.in_response_to = "_other"; }, "another request"},
        {"session over", [](Says& s) { s.session_until = when(-600); }, "session"},
        {"version", [](Says& s) { s.version = "1.1"; }, "Version"},
    };
    for (auto& c : cases) {
        Exchange x(idp);
        c.change(x.says);
        std::string why = reason(x.accept(x.response(x.signed_by_idp())));
        EXPECT_NE(why.find(c.why), std::string::npos) << c.name << ": " << why;
    }
    // within the clock skew (3 minutes): a minute past is still taken
    {
        Exchange x(idp);
        x.says.not_on_or_after = -60;
        x.says.confirmation_until = -60;
        EXPECT_TRUE(x.accept(x.response(x.signed_by_idp())));
    }
    // the Response: its status, its destination
    {
        Exchange x(idp);
        auto r = x.accept(response_xml(x.signed_by_idp(), str(x.request.request_id), "urn:oasis:names:tc:SAML:2.0:status:Requester"));
        EXPECT_NE(reason(r).find("status:Requester"), std::string::npos);
    }
    {
        Exchange x(idp);
        auto r = x.accept(response_xml(x.signed_by_idp(), str(x.request.request_id), "urn:oasis:names:tc:SAML:2.0:status:Success", "https://evil.example.com/acs"));
        EXPECT_NE(reason(r).find("Destination"), std::string::npos);
    }
    // InResponseTo of another request; an IdP-initiated one taken only when no request was sent
    {
        Exchange x(idp);
        EXPECT_NE(reason(x.accept(response_xml(x.signed_by_idp(), "_forged"))).find("InResponseTo"), std::string::npos);
        x.says.in_response_to.clear();
        x.says.id = "_unsolicited";
        std::string unsolicited = b64(response_xml(x.signed_by_idp(), ""));
        EXPECT_NE(reason(x.sp.accept(sgcl::string(unsolicited), "", {x.request.request_id})).find("unsolicited"), std::string::npos);
        EXPECT_TRUE(x.sp.accept(sgcl::string(unsolicited)));
    }
    // signatures: none; of a key not the IdP's; of the Response alone
    {
        Exchange x(idp);
        EXPECT_NE(reason(x.accept(x.response(assertion_xml(x.says)))).find("neither"), std::string::npos);
        auto other = crypto::p256::private_key::generate();
        crypto::xmldsig::sign_options o;
        o.id = "_a1";
        o.insert_after = "Issuer";
        auto forged = crypto::xmldsig::sign_enveloped(sgcl::string(assertion_xml(x.says)), other, o).value();
        EXPECT_NE(reason(x.accept(x.response(str(forged)))).find("does not verify"), std::string::npos);
        std::string response_only = signed_response(idp, x.response(assertion_xml(x.says)));
        EXPECT_NE(reason(x.accept(response_only)).find("not signed"), std::string::npos);
        auto c = make_config(idp);
        c.want_assertions_signed = false;
        saml::service_provider lenient(c);
        auto req = lenient.login();
        x.says.in_response_to = str(req.request_id);
        auto ok = lenient.accept(sgcl::string(b64(signed_response(idp, response_xml(assertion_xml(x.says), str(req.request_id))))), "", {req.request_id});
        EXPECT_TRUE(ok) << (ok ? "" : str(ok.error().message()));
    }
    // a value changed after the signing
    {
        Exchange x(idp);
        std::string tampered = replace(x.response(x.signed_by_idp()), "alice@example.com</saml:NameID>", "mallory@example.com</saml:NameID>");
        EXPECT_NE(reason(x.accept(tampered)).find("does not verify"), std::string::npos);
    }
    // malformed; encrypted; two assertions; none
    {
        Exchange x(idp);
        EXPECT_EQ(x.sp.accept("not base64 !!").error().code(), net::errc::malformed_saml);
        EXPECT_EQ(x.sp.accept(sgcl::string(b64("<x/>"))).error().code(), net::errc::malformed_saml);
        EXPECT_EQ(x.sp.accept(sgcl::string(b64("not xml"))).error().code(), net::errc::malformed_saml);
        EXPECT_EQ(x.sp.accept("").error().code(), net::errc::malformed_saml);
        std::string enc_a = x.response("<saml:EncryptedAssertion><x/></saml:EncryptedAssertion>");
        EXPECT_NE(reason(x.accept(enc_a)).find("EncryptedAssertion"), std::string::npos);
        Says second = x.says;
        second.id = "_a9";
        EXPECT_NE(reason(x.accept(x.response(x.signed_by_idp() + signed_assertion(idp, second)))).find("more than one"), std::string::npos);
        auto none = x.accept(x.response(""));
        EXPECT_NE(reason(none).find("without an Assertion"), std::string::npos);
        EXPECT_EQ(none.error().code(), net::errc::saml_rejected);
    }
}

// The signature wrapping attacks: the signed assertion of alice moved where
// a reader does not look and mallory's put where it does. Each is refused,
// or what is read is the signed node: never mallory
TEST(Saml, SignatureWrapping) {
    Idp idp;
    auto attack = [&](const char* name, auto build) {
        Exchange x(idp);
        std::string good = x.signed_by_idp();
        Says evil = x.says;
        evil.name_id = "mallory@example.com";
        evil.id = "_evil";
        auto r = x.accept(build(x, good, assertion_xml(evil)));
        if (r) {
            EXPECT_EQ(str(r->name_id), "alice@example.com") << name;
        }
    };
    auto signature_of = [](const std::string& good) {
        size_t s = good.find("<ds:Signature");
        return good.substr(s, good.find("</ds:Signature>") + 15 - s);
    };
    // XSW1: a forged Response around, the signed Response in an Object
    attack("XSW1", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        std::string signed_resp = signed_response(idp, x.response(good));
        return response_xml(evil + "<ds:Object xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">" + signed_resp + "</ds:Object>", str(x.request.request_id));
    });
    // XSW2: the forged assertion slipped into the signed Response
    attack("XSW2", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        return replace(signed_response(idp, x.response(good)), "<samlp:Status>", "<samlp:Status>" + evil);
    });
    // XSW3: the forged assertion before the signed one
    attack("XSW3", [&](const Exchange& x, const std::string& good, const std::string& evil) { return x.response(evil + good); });
    // XSW4: the forged assertion around the signed one
    attack("XSW4", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        return x.response(replace(evil, "</saml:Assertion>", good + "</saml:Assertion>"));
    });
    // XSW5: the forged assertion under the signed one's ID with its signature, the signed one after
    attack("XSW5", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        std::string forged = replace(replace(evil, "ID=\"_evil\"", "ID=\"_a1\""), "</saml:Issuer>", "</saml:Issuer>" + signature_of(good));
        return x.response(forged + good);
    });
    // XSW6: as XSW5, the signed one inside the signature
    attack("XSW6", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        std::string sig = signature_of(good);
        sig = replace(sig, "</ds:Signature>", "<ds:Object>" + good + "</ds:Object></ds:Signature>");
        return x.response(replace(replace(evil, "ID=\"_evil\"", "ID=\"_a1\""), "</saml:Issuer>", "</saml:Issuer>" + sig));
    });
    // XSW7: the signed assertion in an Extensions element, the forged one in its place
    attack("XSW7", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        return x.response("<samlp:Extensions>" + good + "</samlp:Extensions>" + evil);
    });
    // XSW8: the signed assertion (its signature taken out) in an Object of the forged one's signature
    attack("XSW8", [&](const Exchange& x, const std::string& good, const std::string& evil) {
        std::string sig = signature_of(good);
        std::string bare = replace(good, sig, "");
        return x.response(replace(evil, "</saml:Issuer>", "</saml:Issuer>" + replace(sig, "</ds:Signature>", "<ds:Object>" + bare + "</ds:Object></ds:Signature>")));
    });
    // a comment inside the NameID (CVE-2017-11427): the text read is the whole signed one
    {
        Exchange x(idp);
        x.says.name_id = "alice@example.com<!---->.evil.com";
        auto r = x.accept(x.response(x.signed_by_idp()));
        ASSERT_TRUE(r) << str(r.error().message());
        EXPECT_EQ(str(r->name_id), "alice@example.com.evil.com");
    }
}

TEST(Saml, RedirectBinding) {
    Idp idp;
    auto c = make_config(idp);
    c.identity = identity_of(idp.rsa_cert, idp.rsa);   // the SP's key: for the test, the IdP's RSA key
    c.force_authn = true;
    c.name_id_format = "urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress";
    saml::service_provider sp(c);
    auto out = sp.login("/dash board");
    std::string url = str(out.url);
    ASSERT_EQ(url.rfind("https://idp.example.com/sso?SAMLRequest=", 0), 0u);
    EXPECT_NE(url.find("&RelayState=%2Fdash%20board"), std::string::npos);
    EXPECT_NE(url.find("&SigAlg=http%3A%2F%2Fwww.w3.org%2F2001%2F04%2Fxmldsig-more%23rsa-sha256"), std::string::npos);
    EXPECT_NE(url.find("&Signature="), std::string::npos);
    EXPECT_TRUE(out.form_html.empty());
    EXPECT_EQ(str(out.request_id).size(), 41u);
    // without a key: no SigAlg, no Signature
    std::string plain = str(saml::service_provider(make_config(idp)).login().url);
    EXPECT_EQ(plain.find("SigAlg"), std::string::npos);
    EXPECT_EQ(plain.find("RelayState"), std::string::npos);
    // Python inflates the request (raw DEFLATE); OpenSSL verifies the query's signature
    const char* openssl = "/opt/homebrew/opt/openssl@3/bin/openssl";
    if (!test_helpers::have_tool("python3") || !std::filesystem::exists(openssl)) {
        GTEST_SKIP() << "no python3 or OpenSSL 3";
    }
    auto dir = sgcl_test::temp_root() / ("sgcl-saml-" + std::to_string(::getpid()));
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "url.txt") << url;
    std::string py = "import sys,zlib,base64,urllib.parse as u;q=open(sys.argv[1]).read().split('?',1)[1];"
                     "p=dict(x.split('=',1) for x in q.split('&'));"
                     "print(zlib.decompress(base64.b64decode(u.unquote(p['SAMLRequest'])),-15).decode());"
                     "open(sys.argv[2],'w').write(q[:q.index('&Signature=')]);"
                     "open(sys.argv[3],'wb').write(base64.b64decode(u.unquote(p['Signature'])))";
    std::string xml = run("python3 -I -c \"" + py + "\" " + (dir / "url.txt").string() + " " + (dir / "signed.txt").string() + " " + (dir / "sig.bin").string());
    EXPECT_NE(xml.find("<samlp:AuthnRequest"), std::string::npos) << xml;
    EXPECT_NE(xml.find("ID=\"" + str(out.request_id) + "\""), std::string::npos);
    EXPECT_NE(xml.find("AssertionConsumerServiceURL=\"https://app.example.com/saml/acs\""), std::string::npos);
    EXPECT_NE(xml.find("Destination=\"https://idp.example.com/sso\""), std::string::npos);
    EXPECT_NE(xml.find("ForceAuthn=\"true\""), std::string::npos);
    EXPECT_NE(xml.find("<saml:Issuer>https://app.example.com/saml</saml:Issuer>"), std::string::npos);
    EXPECT_NE(xml.find("NameIDPolicy Format=\"urn:oasis:names:tc:SAML:1.1:nameid-format:emailAddress\""), std::string::npos);
    std::ofstream(dir / "cert.pem") << pem_of(idp.rsa_cert);
    std::string verified = run(std::string(openssl) + " x509 -in " + (dir / "cert.pem").string() + " -pubkey -noout > " + (dir / "pub.pem").string() + " && " + openssl +
                               " dgst -sha256 -verify " + (dir / "pub.pem").string() + " -signature " + (dir / "sig.bin").string() + " " + (dir / "signed.txt").string());
    EXPECT_EQ(verified, "Verified OK\n");
    std::filesystem::remove_all(dir);
}

TEST(Saml, PostBindingAndMetadata) {
    Idp idp;
    auto c = make_config(idp);
    c.identity = identity_of(idp.rsa_cert, idp.rsa);
    c.idp.sso_post_url = "https://idp.example.com/sso-post";
    saml::service_provider sp(c);
    auto out = sp.login_post("state");
    EXPECT_EQ(str(out.url), "https://idp.example.com/sso-post");
    std::string html = str(out.form_html);
    EXPECT_NE(html.find("action=\"https://idp.example.com/sso-post\""), std::string::npos);
    EXPECT_NE(html.find("name=\"RelayState\" value=\"state\""), std::string::npos);
    const std::string field = "name=\"SAMLRequest\" value=\"";
    size_t at = html.find(field) + field.size();
    auto decoded = encoding::base64::standard.decode(sgcl::string(html.substr(at, html.find('"', at) - at)));
    ASSERT_TRUE(decoded);
    std::string request = text_of(*decoded);
    // the request's enveloped signature verifies under the SP's certificate
    auto v = crypto::xmldsig::verify(sgcl::string(request), idp.rsa_cert);
    ASSERT_TRUE(v) << str(v.error().message());
    EXPECT_EQ(str(v->references[0].local_name()), "AuthnRequest");
    // without a redirect binding, login posts
    auto onlypost = make_config(idp);
    onlypost.idp.sso_redirect_url = "";
    onlypost.idp.sso_post_url = "https://idp.example.com/sso-post";
    EXPECT_FALSE(saml::service_provider(onlypost).login().form_html.empty());
    // the SP's metadata
    std::string md = str(sp.metadata());
    auto doc = encoding::xml::parse(sgcl::string(md));
    ASSERT_TRUE(doc);
    EXPECT_EQ(str(*doc->attribute("entityID")), "https://app.example.com/saml");
    EXPECT_NE(md.find("AuthnRequestsSigned=\"true\""), std::string::npos);
    EXPECT_NE(md.find("<md:AssertionConsumerService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST\" Location=\"https://app.example.com/saml/acs\""),
              std::string::npos);
    EXPECT_NE(md.find("<md:SingleLogoutService"), std::string::npos);
    EXPECT_NE(md.find("<ds:X509Certificate>" + str(encoding::base64::standard.encode(idp.rsa_cert.raw())) + "</ds:X509Certificate>"), std::string::npos);
    EXPECT_EQ(md.find("NameIDFormat"), std::string::npos);
    EXPECT_NE(str(saml::service_provider(make_config(idp)).metadata()).find("AuthnRequestsSigned=\"false\""), std::string::npos);
    // escaped
    auto odd = make_config(idp);
    odd.entity_id = "https://app.example.com/?a=1&b=\"2\"";
    EXPECT_TRUE(encoding::xml::parse(saml::service_provider(odd).metadata()));
}

TEST(Saml, IdentityProviderMetadata) {
    Idp idp;
    std::string cert = str(encoding::base64::standard.encode(idp.cert.raw()));
    std::string md = "<md:EntitiesDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">"
                     "<md:EntityDescriptor entityID=\"https://sp.other\"><md:SPSSODescriptor protocolSupportEnumeration=\"x\"/></md:EntityDescriptor>"
                     "<md:EntityDescriptor entityID=\"https://idp.example.com\"><md:IDPSSODescriptor WantAuthnRequestsSigned=\"true\" protocolSupportEnumeration=\"x\">"
                     "<md:KeyDescriptor use=\"encryption\"><ds:KeyInfo><ds:X509Data><ds:X509Certificate>AAAA</ds:X509Certificate></ds:X509Data></ds:KeyInfo>"
                     "</md:KeyDescriptor><md:KeyDescriptor><ds:KeyInfo><ds:X509Data><ds:X509Certificate>\n" +
                     cert +
                     "\n</ds:X509Certificate></ds:X509Data></ds:KeyInfo></md:KeyDescriptor>"
                     "<md:SingleLogoutService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect\" Location=\"https://idp.example.com/slo\"/>"
                     "<md:SingleSignOnService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST\" Location=\"https://idp.example.com/post\"/>"
                     "<md:SingleSignOnService Binding=\"urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect\" Location=\"https://idp.example.com/redirect\"/>"
                     "</md:IDPSSODescriptor></md:EntityDescriptor></md:EntitiesDescriptor>";
    auto p = saml::identity_provider::parse(sgcl::string(md));
    ASSERT_TRUE(p) << str(p.error().message());
    EXPECT_EQ(str(p->entity_id), "https://idp.example.com");
    EXPECT_EQ(str(p->sso_redirect_url), "https://idp.example.com/redirect");
    EXPECT_EQ(str(p->sso_post_url), "https://idp.example.com/post");
    EXPECT_EQ(str(p->slo_redirect_url), "https://idp.example.com/slo");
    EXPECT_TRUE(str(p->slo_post_url).empty());
    EXPECT_TRUE(p->want_requests_signed);
    ASSERT_EQ(p->signing.size(), 1u);
    for (const char* bad : {"", "<x/>", "<md:EntityDescriptor xmlns:md=\"urn:oasis:names:tc:SAML:2.0:metadata\" entityID=\"e\"/>"}) {
        auto e = saml::identity_provider::parse(sgcl::string(bad));
        ASSERT_FALSE(e) << bad;
        EXPECT_EQ(e.error().code(), net::errc::malformed_saml);
    }
    EXPECT_FALSE(saml::identity_provider::parse(sgcl::string(replace(md, cert, "AAAA"))));
    // fetched over HTTPS
    http::test_server::options so;
    so.tls = true;
    sgcl::string body(md);
    http::test_server srv(
        [body](http::request r, http::response_writer w) {
            if (r.url().path().as_string_view() == "/metadata") {
                w.set_header("Content-Type", "application/samlmetadata+xml");
                w.write(body);
            } else {
                w.error(404);
            }
        },
        so);
    auto f = saml::identity_provider::fetch(sgcl::string::concat(srv.url(), "/metadata"), srv.client());
    ASSERT_TRUE(f) << str(f.error().message());
    EXPECT_EQ(str(f->entity_id), "https://idp.example.com");
    auto missing = saml::identity_provider::async_fetch(sgcl::string::concat(srv.url(), "/missing"), srv.client()).wait();
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), net::errc::http_status);
}

TEST(Saml, AcceptFromTheAcsRoute) {
    Idp idp;
    Exchange x(idp);
    std::string form = "SAMLResponse=" + enc(b64(x.response(x.signed_by_idp()))) + "&RelayState=%2Fhome";
    auto req = http::test_request("POST", "/saml/acs", sgcl::string(form));
    req.set_header("Content-Type", "application/x-www-form-urlencoded");
    auto a = x.sp.async_accept(req, {x.request.request_id}).wait();
    ASSERT_TRUE(a) << str(a.error().message());
    EXPECT_EQ(str(a->relay_state), "/home");
    EXPECT_EQ(str(a->name_id), "alice@example.com");
    auto empty = http::test_request("POST", "/saml/acs", "a=b");
    empty.set_header("Content-Type", "application/x-www-form-urlencoded");
    auto e = x.sp.async_accept(empty).wait();
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), net::errc::malformed_saml);
}

// The synchronous sibling of async_accept, of the same shape (RULES 4
// "Waiting"; DESIGN 1003): the request the ACS route got and the ids. At
// its boundaries: an empty request, one without SAMLResponse, a response
// that fails after its signature verified (InResponseTo of another
// request), a replay of one taken (the replay cache keeps what the first
// took)
TEST(Saml, AcceptOfTheRequestIsTheSynchronousSibling) {
    Idp idp;
    Exchange x(idp);
    auto form_of = [](const std::string& body) {
        auto req = http::test_request("POST", "/saml/acs", sgcl::string(body));
        req.set_header("Content-Type", "application/x-www-form-urlencoded");
        return req;
    };
    const std::string good = "SAMLResponse=" + enc(b64(x.response(x.signed_by_idp()))) + "&RelayState=%2Fhome";
    const http::request req = form_of(good);
    auto a = x.sp.accept(req, {x.request.request_id});
    ASSERT_TRUE(a) << str(a.error().message());
    EXPECT_EQ(str(a->relay_state), "/home");
    EXPECT_EQ(str(a->name_id), "alice@example.com");
    // the same response again: taken before
    auto again = x.sp.accept(form_of(good), {x.request.request_id});
    EXPECT_NE(reason(again).find("replay"), std::string::npos);
    // an empty request: no form, no SAMLResponse
    auto empty = x.sp.accept(http::test_request("POST", "/saml/acs"));
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), net::errc::malformed_saml);
    auto without = x.sp.accept(form_of("RelayState=%2Fhome"), {x.request.request_id});
    ASSERT_FALSE(without);
    EXPECT_EQ(without.error().code(), net::errc::malformed_saml);
    // verified, then refused: the response answers another request
    Exchange y(idp);
    const std::string other = "SAMLResponse=" + enc(b64(y.response(y.signed_by_idp())));
    auto half = y.sp.accept(form_of(other), {x.request.request_id});
    ASSERT_FALSE(half);
    EXPECT_EQ(half.error().code(), net::errc::saml_rejected);
    EXPECT_NE(reason(half).find("InResponseTo"), std::string::npos);
    // not base64
    auto garbage = x.sp.accept(form_of("SAMLResponse=not%20base64%20!!"));
    ASSERT_FALSE(garbage);
    EXPECT_EQ(garbage.error().code(), net::errc::malformed_saml);
}

TEST(Saml, SingleLogout) {
    Idp idp;
    auto c = make_config(idp);
    c.identity = identity_of(idp.rsa_cert, idp.rsa);
    saml::service_provider sp(c);
    // the SP's logout: a signed LogoutRequest by HTTP-Redirect
    auto out = sp.logout("alice@example.com", "_s1", "bye");
    EXPECT_EQ(str(out.url).rfind("https://idp.example.com/slo?SAMLRequest=", 0), 0u);
    EXPECT_NE(str(out.url).find("&RelayState=bye&SigAlg="), std::string::npos);
    EXPECT_NE(str(out.url).find("&Signature="), std::string::npos);
    // the IdP's LogoutRequest by HTTP-Redirect, signed with its RSA key
    std::string lr = "<samlp:LogoutRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\""
                     " ID=\"_lr1\" Version=\"2.0\" IssueInstant=\"" +
                     when(0) +
                     "\" Destination=\"https://app.example.com/saml/slo\"><saml:Issuer>https://idp.example.com</saml:Issuer>"
                     "<saml:NameID>alice@example.com</saml:NameID><samlp:SessionIndex>_s1</samlp:SessionIndex>"
                     "<samlp:SessionIndex>_s2</samlp:SessionIndex></samlp:LogoutRequest>";
    auto z = compress::flate::compress(span<const byte>(reinterpret_cast<const byte*>(lr.data()), lr.size()));
    std::string q = "SAMLRequest=" + enc(encoding::base64::standard.encode(slice<const byte>(z)).as_string_view()) + "&RelayState=r1&SigAlg=" +
                    enc("http://www.w3.org/2001/04/xmldsig-more#rsa-sha256");
    auto sig = idp.rsa.sign(crypto::hash_id::sha256, span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size()));
    std::string signed_q = q + "&Signature=" + enc(encoding::base64::standard.encode(slice<const byte>(sig)).as_string_view());
    auto got = sp.accept_logout(http::test_request("GET", sgcl::string("/saml/slo?" + signed_q)));
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(str(got->id), "_lr1");
    EXPECT_EQ(str(got->name_id), "alice@example.com");
    ASSERT_EQ(got->session_indexes.size(), 2u);
    EXPECT_EQ(str(got->session_indexes[1]), "_s2");
    EXPECT_EQ(str(got->response_url).rfind("https://idp.example.com/slo?SAMLResponse=", 0), 0u);
    EXPECT_NE(str(got->response_url).find("&RelayState=r1"), std::string::npos);
    EXPECT_TRUE(got->form_html.empty());
    // unsigned; a parameter changed after the signing
    EXPECT_EQ(sp.accept_logout(http::test_request("GET", sgcl::string("/saml/slo?" + q))).error().code(), net::errc::saml_rejected);
    EXPECT_FALSE(sp.accept_logout(http::test_request("GET", sgcl::string("/saml/slo?" + replace(signed_q, "RelayState=r1", "RelayState=r2")))));
    // the IdP's LogoutResponse by HTTP-POST, enveloped-signed
    std::string resp = "<samlp:LogoutResponse xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\""
                       " ID=\"_lo1\" Version=\"2.0\" IssueInstant=\"" +
                       when(0) + "\" Destination=\"https://app.example.com/saml/slo\" InResponseTo=\"" + str(out.request_id) +
                       "\"><saml:Issuer>https://idp.example.com</saml:Issuer>"
                       "<samlp:Status><samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/></samlp:Status></samlp:LogoutResponse>";
    crypto::xmldsig::sign_options so;
    so.id = "_lo1";
    so.insert_after = "Issuer";
    std::string signed_resp = str(crypto::xmldsig::sign_enveloped(sgcl::string(resp), idp.key, so).value());
    auto post = [](const std::string& xml) {
        auto req = http::test_request("POST", "/saml/slo", sgcl::string("SAMLResponse=" + enc(b64(xml))));
        req.set_header("Content-Type", "application/x-www-form-urlencoded");
        return req;
    };
    auto ok = sp.accept_logout_response(post(signed_resp), {out.request_id});
    EXPECT_TRUE(ok) << (ok ? "" : str(ok.error().message()));
    EXPECT_FALSE(sp.accept_logout_response(post(signed_resp), {"_other"}));
    EXPECT_FALSE(sp.accept_logout_response(post(resp), {out.request_id}));   // unsigned
}

TEST(Saml, ReplayCacheBoundaries) {
    Idp idp;
    saml::replay_cache shared(2);
    EXPECT_EQ(shared.size(), 0u);
    saml::service_provider a(make_config(idp), shared), b(make_config(idp), shared);
    // an assertion taken by one SP is a replay at the other
    Exchange x(idp);
    x.says.in_response_to.clear();
    std::string unsolicited = b64(response_xml(x.signed_by_idp(), ""));
    EXPECT_TRUE(a.accept(sgcl::string(unsolicited)));
    EXPECT_FALSE(b.accept(sgcl::string(unsolicited)));
    EXPECT_EQ(shared.size(), 1u);
    shared.clear();
    EXPECT_EQ(shared.size(), 0u);
    EXPECT_TRUE(b.accept(sgcl::string(unsolicited)));
    // a full cache refuses a new assertion with an error of its own and
    // drops no id it holds (DESIGN 1248): the cache never past its capacity
    x.says.id = "_cap0";
    EXPECT_TRUE(a.accept(sgcl::string(b64(response_xml(x.signed_by_idp(), "")))));
    EXPECT_EQ(shared.size(), 2u);
    for (int i = 1; i < 4; ++i) {
        x.says.id = "_cap" + std::to_string(i);
        auto r = a.accept(sgcl::string(b64(response_xml(x.signed_by_idp(), ""))));
        ASSERT_FALSE(r) << i;
        EXPECT_EQ(r.error().code(), net::errc::saml_replay_cache_full) << i;
        EXPECT_EQ(shared.size(), 2u);
    }
    EXPECT_TRUE(a == a);
    EXPECT_FALSE(a == b);
    EXPECT_EQ(str(a.settings().entity_id), "https://app.example.com/saml");
}

TEST(Saml, IdentityKinds) {
    Idp idp;
    // a P-256 identity: ecdsa-sha256 over the query, r || s, as the module verifies it
    auto c = make_config(idp);
    c.identity = identity_of(idp.cert, idp.key);
    saml::service_provider sp(c);
    std::string url = str(sp.logout("alice@example.com", "_s1").url);
    EXPECT_NE(url.find("&SigAlg=http%3A%2F%2Fwww.w3.org%2F2001%2F04%2Fxmldsig-more%23ecdsa-sha256"), std::string::npos);
    saml::identity_provider as_idp;
    as_idp.signing.push_back(idp.cert);
    EXPECT_TRUE(saml::detail::check_redirect_signature(url.substr(url.find('?') + 1), as_idp, true));
    as_idp.signing.clear();
    as_idp.signing.push_back(idp.rsa_cert);
    EXPECT_FALSE(saml::detail::check_redirect_signature(url.substr(url.find('?') + 1), as_idp, true));
    EXPECT_NE(str(sp.metadata()).find("AuthnRequestsSigned=\"true\""), std::string::npos);
    // an Ed25519 identity: refused, SAML's algorithms have no Ed25519 here
    auto ed = crypto::ed25519::private_key::generate();
    auto ed_cert = value_of(crypto::x509::create_certificate(crypto::x509::certificate_template{}, ed));
    auto bad = make_config(idp);
    bad.identity = identity_of(ed_cert, ed);
    EXPECT_THROW(saml::service_provider{bad}, std::invalid_argument);
}

// The audit's findings (DESIGN 540, net-mail-cloud 1, 6, 7): each case below
// was taken by the module before the repair
namespace {
    // A message of HTTP-Redirect: its item, DEFLATE and base64 encoded
    std::string redirect_item(const std::string& field, const std::string& xml) {
        auto z = compress::flate::compress(span<const byte>(reinterpret_cast<const byte*>(xml.data()), xml.size()));
        return field + "=" + enc(encoding::base64::standard.encode(slice<const byte>(z)).as_string_view());
    }

    // The items signed by the IdP's RSA key as HTTP-Redirect signs them:
    // the items, SigAlg, then Signature over the two
    std::string signed_query(const Idp& idp, const std::string& items) {
        std::string q = items + "&SigAlg=" + enc("http://www.w3.org/2001/04/xmldsig-more#rsa-sha256");
        auto sig = idp.rsa.sign(crypto::hash_id::sha256, span<const byte>(reinterpret_cast<const byte*>(q.data()), q.size()));
        return q + "&Signature=" + enc(encoding::base64::standard.encode(slice<const byte>(sig)).as_string_view());
    }

    std::string logout_request_xml(const std::string& id, const std::string& name_id, const std::string& issue_instant) {
        std::string issued = issue_instant.empty() ? "" : " IssueInstant=\"" + issue_instant + "\"";
        return "<samlp:LogoutRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\""
               " ID=\"" + id + "\" Version=\"2.0\"" + issued + " Destination=\"https://app.example.com/saml/slo\">"
               "<saml:Issuer>https://idp.example.com</saml:Issuer><saml:NameID>" + name_id + "</saml:NameID>"
               "<samlp:SessionIndex>_s1</samlp:SessionIndex></samlp:LogoutRequest>";
    }

    std::string logout_response_xml(const std::string& id, const std::string& in_response_to, const std::string& status) {
        return "<samlp:LogoutResponse xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\""
               " ID=\"" + id + "\" Version=\"2.0\" IssueInstant=\"" + when(0) + "\" Destination=\"https://app.example.com/saml/slo\" InResponseTo=\"" + in_response_to +
               "\"><saml:Issuer>https://idp.example.com</saml:Issuer><samlp:Status><samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:" +
               status + "\"/></samlp:Status></samlp:LogoutResponse>";
    }

    http::request slo_get(const std::string& query) {
        return http::test_request("GET", sgcl::string("/saml/slo?" + query));
    }

    http::request slo_post(const std::string& field, const std::string& xml) {
        auto req = http::test_request("POST", "/saml/slo", sgcl::string(field + "=" + enc(b64(xml))));
        req.set_header("Content-Type", "application/x-www-form-urlencoded");
        return req;
    }

    // The text between the first `open` and the end of `close`, taken out
    std::string cut(std::string s, const std::string& open, const std::string& close) {
        size_t a = s.find(open);
        size_t b = s.find(close, a);
        EXPECT_NE(a, std::string::npos) << open;
        EXPECT_NE(b, std::string::npos) << close;
        if (a != std::string::npos && b != std::string::npos) {
            s.erase(a, b + close.size() - a);
        }
        return s;
    }

    std::string signed_xml(const Idp& idp, const std::string& xml, const std::string& id) {
        crypto::xmldsig::sign_options o;
        o.id = sgcl::string(id);
        o.insert_after = "Issuer";
        auto r = crypto::xmldsig::sign_enveloped(sgcl::string(xml), idp.key, o);
        EXPECT_TRUE(r) << (r ? "" : str(r.error().message()));
        return r ? str(*r) : std::string();
    }

    template<class T>
    std::string why_not(const expected<T, io::error>& r) {
        EXPECT_FALSE(r);
        return r ? std::string("accepted") : str(r.error().message());
    }
}

// net-mail-cloud 1: the item the signature of HTTP-Redirect covers is the
// item read. A signed message of one name beside a forged one of the other,
// a forged one of the same name first, one whose name is escaped: refused,
// never the forged message read
TEST(SamlAudit, RedirectSignedItemIsTheItemRead) {
    Idp idp;
    auto c = make_config(idp);
    saml::service_provider sp(c);
    const std::string forged = redirect_item("SAMLRequest", logout_request_xml("_forged", "victim@example.com", when(0)));
    // the IdP's signed LogoutResponse, a forged LogoutRequest beside it
    const std::string signed_response = signed_query(idp, redirect_item("SAMLResponse", logout_response_xml("_lo9", "_x", "Success")));
    auto a = sp.accept_logout(slo_get(forged + "&" + signed_response));
    EXPECT_NE(why_not(a).find("more than one"), std::string::npos) << why_not(a);
    auto a2 = sp.accept_logout(slo_get(signed_response + "&" + forged));
    EXPECT_FALSE(a2);
    // the IdP's signed LogoutRequest (alice), a forged one before it
    const std::string signed_request = signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lr2", "alice@example.com", when(0))));
    auto b = sp.accept_logout(slo_get(forged + "&" + signed_request));
    EXPECT_NE(why_not(b).find("more than one"), std::string::npos) << why_not(b);
    // the forged one's name escaped (SAML%52equest decodes to SAMLRequest)
    auto e = sp.accept_logout(slo_get("SAML%52equest" + forged.substr(11) + "&" + signed_request));
    EXPECT_NE(why_not(e).find("escape"), std::string::npos) << why_not(e);
    auto escaped_relay = sp.accept_logout(slo_get(signed_request + "&Relay%53tate=x"));
    EXPECT_NE(why_not(escaped_relay).find("escape"), std::string::npos);
    // RelayState, SigAlg or Signature twice
    EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_request + "&Signature=AAAA"))).find("twice"), std::string::npos);
    EXPECT_NE(why_not(sp.accept_logout(slo_get("RelayState=a&RelayState=b&" + signed_request))).find("twice"), std::string::npos);
    // a LogoutResponse where a LogoutRequest is expected, and the other way
    EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_response))).find("where a SAMLRequest is expected"), std::string::npos);
    EXPECT_NE(why_not(sp.accept_logout_response(slo_get(signed_request))).find("where a SAMLResponse is expected"), std::string::npos);
    // the status of a LogoutResponse forged beside a signed LogoutRequest
    const std::string forged_status = redirect_item("SAMLResponse", logout_response_xml("_lo10", "_x", "Success"));
    EXPECT_FALSE(sp.accept_logout_response(slo_get(forged_status + "&" + signed_request), {"_x"}));
    // no message; a Signature without SigAlg
    EXPECT_EQ(sp.accept_logout(slo_get("RelayState=a")).error().code(), net::errc::malformed_saml);
    std::string no_alg = signed_request;
    no_alg.erase(no_alg.find("&SigAlg="), no_alg.find("&Signature=") - no_alg.find("&SigAlg="));
    EXPECT_NE(why_not(sp.accept_logout(slo_get(no_alg))).find("without SigAlg"), std::string::npos);
    // the signed messages alone are taken: the request names alice
    auto ok = sp.accept_logout(slo_get(signed_request));
    ASSERT_TRUE(ok) << str(ok.error().message());
    EXPECT_EQ(str(ok->name_id), "alice@example.com");
    EXPECT_TRUE(sp.accept_logout_response(slo_get(signed_response), {"_x"}));
    // a RelayState with '+' and an escape decoded as a form's
    auto relayed = sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lr3", "alice@example.com", when(0))) + "&RelayState=a+b%2Fc")));
    ASSERT_TRUE(relayed) << str(relayed.error().message());
    EXPECT_NE(str(relayed->response_url).find("&RelayState=a%20b%2Fc"), std::string::npos) << str(relayed->response_url);
}

// net-mail-cloud 7: by HTTP-POST, a LogoutRequest whose Signature covers
// only a child (by its ID, without the enveloped transform) leaves the
// root's NameID unsigned: refused. A LogoutRequest is taken once, and only
// near its IssueInstant
TEST(SamlAudit, LogoutSignatureCoversTheMessageAndIsTakenOnce) {
    Idp idp;
    auto c = make_config(idp);
    saml::service_provider sp(c);
    const std::string open = "<samlp:LogoutRequest xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\""
                             " ID=\"_lr7\" Version=\"2.0\" IssueInstant=\"" + when(0) + "\" Destination=\"https://app.example.com/saml/slo\">"
                             "<saml:Issuer>https://idp.example.com</saml:Issuer>";
    const std::string inner = "<samlp:Extensions ID=\"_inner\"><samlp:Note>signed</samlp:Note></samlp:Extensions>";
    const std::string rest = "<saml:NameID>victim@example.com</saml:NameID></samlp:LogoutRequest>";
    auto unsigned_doc = encoding::xml::parse(sgcl::string(open + inner + rest), {.keep_whitespace = true});
    ASSERT_TRUE(unsigned_doc);
    auto inner_node = unsigned_doc->child("{urn:oasis:names:tc:SAML:2.0:protocol}Extensions");
    ASSERT_TRUE(inner_node.exists());
    auto c14n = crypto::xmldsig::detail::canonical("http://www.w3.org/TR/2001/REC-xml-c14n-20010315");
    ASSERT_TRUE(c14n);
    sgcl::string bytes = crypto::xmldsig::detail::canonical_of(*unsigned_doc, inner_node, *c14n, encoding::xml());
    std::string sig = str(crypto::xmldsig::sign_detached(span<const byte>(reinterpret_cast<const byte*>(bytes.as_string_view().data()), bytes.size()), "#_inner", idp.key));
    const std::string doc = open + sig + inner + rest;
    // the precondition: the signature verifies, over the child alone
    auto v = crypto::xmldsig::verify(sgcl::string(doc), idp.cert);
    ASSERT_TRUE(v) << str(v.error().message());
    ASSERT_EQ(v->references.size(), 1u);
    EXPECT_EQ(str(v->references[0].local_name()), "Extensions");
    auto r = sp.accept_logout(slo_post("SAMLRequest", doc));
    EXPECT_NE(why_not(r).find("whole message"), std::string::npos) << why_not(r);
    // enveloped over the whole message by POST: taken, then a replay
    const std::string whole = signed_xml(idp, logout_request_xml("_lr8", "alice@example.com", when(0)), "_lr8");
    auto first = sp.accept_logout(slo_post("SAMLRequest", whole));
    ASSERT_TRUE(first) << str(first.error().message());
    EXPECT_EQ(str(first->name_id), "alice@example.com");
    EXPECT_NE(why_not(sp.accept_logout(slo_post("SAMLRequest", whole))).find("replay"), std::string::npos);
    // by HTTP-Redirect the same: once
    const std::string q = signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lr9", "alice@example.com", when(0))));
    EXPECT_TRUE(sp.accept_logout(slo_get(q)));
    EXPECT_NE(why_not(sp.accept_logout(slo_get(q))).find("replay"), std::string::npos);
    // a replay cache shared by two SPs: taken at one, a replay at the other
    saml::replay_cache shared;
    saml::service_provider one(c, shared), two(c, shared);
    const std::string q2 = signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lr10", "alice@example.com", when(0))));
    EXPECT_TRUE(one.accept_logout(slo_get(q2)));
    EXPECT_FALSE(two.accept_logout(slo_get(q2)));
    // IssueInstant: none, an hour old, an hour ahead; within the skew taken
    const std::pair<std::string, std::string> stale[] = {{"_t1", ""}, {"_t2", when(-3600)}, {"_t3", when(3600)}};
    for (auto& [id, issued] : stale) {
        auto t = sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml(id, "alice@example.com", issued)))));
        EXPECT_NE(why_not(t).find("IssueInstant"), std::string::npos) << id << ": " << why_not(t);
    }
    EXPECT_TRUE(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_t4", "alice@example.com", when(-240)))))));
    EXPECT_TRUE(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_t5", "alice@example.com", when(120)))))));
    // without an ID
    std::string no_id = logout_request_xml("_t6", "alice@example.com", when(0));
    no_id = replace(no_id, " ID=\"_t6\"", "");
    EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", no_id))))).find("without an ID"), std::string::npos);
    // a signed message names its Destination (Bindings §3.4.5.2, §3.5.5.2): none, another
    for (const char* to : {"", "https://other.example.com/saml/slo"}) {
        std::string lr = replace(logout_request_xml("_t7", "alice@example.com", when(0)), " Destination=\"https://app.example.com/saml/slo\"",
                                 *to ? std::string(" Destination=\"") + to + "\"" : std::string());
        EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", lr))))).find("Destination"), std::string::npos) << to;
        std::string lo = replace(logout_response_xml("_t8", "_x", "Success"), " Destination=\"https://app.example.com/saml/slo\"",
                                 *to ? std::string(" Destination=\"") + to + "\"" : std::string());
        EXPECT_NE(why_not(sp.accept_logout_response(slo_get(signed_query(idp, redirect_item("SAMLResponse", lo))), {"_x"})).find("Destination"),
                  std::string::npos) << to;
        EXPECT_NE(why_not(sp.accept_logout_response(slo_post("SAMLResponse", signed_xml(idp, lo, "_t8")), {"_x"})).find("Destination"), std::string::npos)
            << to;
    }
    // whom to log out: a NameID of some text (an EncryptedID is not read)
    std::string encrypted = replace(logout_request_xml("_t9", "alice@example.com", when(0)), "<saml:NameID>alice@example.com</saml:NameID>",
                                    "<saml:EncryptedID><x/></saml:EncryptedID>");
    EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", encrypted))))).find("NameID"), std::string::npos);
    EXPECT_NE(why_not(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_t10", "", when(0))))))).find("NameID"),
              std::string::npos);
    // by HTTP-POST: no message, or not XML, is malformed
    EXPECT_EQ(sp.accept_logout(slo_post("RelayState", "x")).error().code(), net::errc::malformed_saml);
    EXPECT_EQ(sp.accept_logout(slo_post("SAMLRequest", "not xml")).error().code(), net::errc::malformed_saml);
}

// DESIGN 1248 (C11): a full replay cache dropped the id that expires
// soonest to take a new one, which reopened that id's replay window. A
// full cache now refuses the new assertion, and a new LogoutRequest, with
// net::errc::saml_replay_cache_full; no unexpired id ever leaves
TEST(SamlReplay, AFullCacheRefusesAndDropsNoId) {
    Idp idp;
    saml::replay_cache shared(2);
    saml::service_provider sp(make_config(idp), shared);
    Exchange x(idp);
    x.says.in_response_to.clear();
    auto assertion = [&](const char* id) {
        x.says.id = id;
        return sp.accept(sgcl::string(b64(response_xml(x.signed_by_idp(), ""))));
    };
    ASSERT_TRUE(assertion("_f0"));
    ASSERT_TRUE(assertion("_f1"));   // the last place taken
    EXPECT_EQ(shared.size(), 2u);
    auto full = assertion("_f2");    // the next refused
    ASSERT_FALSE(full);
    EXPECT_EQ(full.error().code(), net::errc::saml_replay_cache_full);
    EXPECT_NE(why_not(full).find("replay cache"), std::string::npos) << why_not(full);
    EXPECT_EQ(shared.size(), 2u);
    // the ids the full cache holds are still refused as replays
    for (const char* id : {"_f0", "_f1"}) {
        auto again = assertion(id);
        ASSERT_FALSE(again) << id;
        EXPECT_EQ(again.error().code(), net::errc::saml_rejected) << id;
        EXPECT_NE(why_not(again).find("replay"), std::string::npos) << why_not(again);
    }
    // a new LogoutRequest: refused the same way, the cache unchanged
    auto lr = sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lrf", "alice@example.com", when(0))))));
    ASSERT_FALSE(lr);
    EXPECT_EQ(lr.error().code(), net::errc::saml_replay_cache_full);
    EXPECT_EQ(shared.size(), 2u);
    // cleared: taken again
    shared.clear();
    EXPECT_TRUE(assertion("_f2"));
    EXPECT_TRUE(sp.accept_logout(slo_get(signed_query(idp, redirect_item("SAMLRequest", logout_request_xml("_lrf", "alice@example.com", when(0)))))));
    EXPECT_EQ(shared.size(), 2u);
}

// The expired ids leave first, so an expired id makes room; an id that
// expires at the clock's second is still held (white box: the cache's
// times given, ReplayState::take)
TEST(SamlReplay, AnExpiredIdMakesRoom) {
    using saml::detail::ReplayTake;
    saml::replay_cache c(2);
    auto& st = saml::detail::ReplayAccess::state(c);
    EXPECT_EQ(st.take("a", 100, 50), ReplayTake::taken);
    EXPECT_EQ(st.take("b", 200, 50), ReplayTake::taken);
    EXPECT_EQ(st.take("c", 300, 60), ReplayTake::full);
    EXPECT_EQ(st.take("a", 100, 60), ReplayTake::seen);
    EXPECT_EQ(st.take("c", 300, 100), ReplayTake::full);   // "a" expires at 100: still held
    EXPECT_EQ(st.take("c", 300, 101), ReplayTake::taken);  // "a" left first
    EXPECT_EQ(c.size(), 2u);
    EXPECT_EQ(st.take("a", 150, 101), ReplayTake::full);   // a new "a": no room
    EXPECT_EQ(st.take("b", 250, 150), ReplayTake::seen);
    EXPECT_EQ(st.take("d", 400, 201), ReplayTake::taken);  // "b" left
    EXPECT_EQ(c.size(), 2u);
    // a capacity of 0 counts as 1
    saml::replay_cache one(0);
    auto& o = saml::detail::ReplayAccess::state(one);
    EXPECT_EQ(o.take("x", 10, 0), ReplayTake::taken);
    EXPECT_EQ(o.take("y", 10, 0), ReplayTake::full);
    EXPECT_EQ(o.take("y", 10, 11), ReplayTake::taken);
}

// net-mail-cloud 6: what the Profiles require of a Response and its
// assertion. An assertion without an AudienceRestriction of the SP (or
// without Conditions), one without a NameID (an EncryptedID instead, or an
// empty one), a signed Response without Destination: refused
TEST(SamlAudit, ResponseRequiresAudienceNameIdDestination) {
    Idp idp;
    auto refused = [&](const char* name, auto change, const char* why) {
        Exchange x(idp);
        std::string a = change(assertion_xml(x.says));
        std::string r = why_not(x.accept(x.response(signed_xml(idp, a, x.says.id))));
        EXPECT_NE(r.find(why), std::string::npos) << name << ": " << r;
    };
    refused("no Conditions", [](std::string a) { return cut(a, "<saml:Conditions", "</saml:Conditions>"); }, "AudienceRestriction");
    refused("no AudienceRestriction",
            [](std::string a) { return cut(a, "<saml:AudienceRestriction>", "</saml:AudienceRestriction>"); }, "AudienceRestriction");
    refused("EncryptedID", [](std::string a) { return replace(cut(a, "<saml:NameID", "</saml:NameID>"), "<saml:Subject>", "<saml:Subject><saml:EncryptedID/>"); },
            "NameID");
    refused("no NameID", [](std::string a) { return cut(a, "<saml:NameID", "</saml:NameID>"); }, "NameID");
    refused("empty NameID", [](std::string a) { return replace(a, ">alice@example.com</saml:NameID>", "> </saml:NameID>"); }, "NameID");
    // a signed Response without Destination, or with an empty one
    for (const char* destination : {"", "none"}) {
        Exchange x(idp);
        std::string response = response_xml(x.signed_by_idp(), str(x.request.request_id), "urn:oasis:names:tc:SAML:2.0:status:Success", "");
        if (std::string_view(destination) == "none") {
            response = replace(response, " Destination=\"\"", "");
        }
        std::string r = why_not(x.accept(signed_response(idp, response)));
        EXPECT_NE(r.find("Destination"), std::string::npos) << r;
    }
    // unsigned, the Response's Destination is not read: its signed assertion is taken
    {
        Exchange x(idp);
        std::string response = replace(response_xml(x.signed_by_idp(), str(x.request.request_id), "urn:oasis:names:tc:SAML:2.0:status:Success", ""),
                                       " Destination=\"\"", "");
        auto ok = x.accept(response);
        EXPECT_TRUE(ok) << (ok ? "" : str(ok.error().message()));
    }
    // two AudienceRestrictions, the SP in each: taken; the SP in one only: refused
    {
        Exchange x(idp);
        std::string a = replace(assertion_xml(x.says), "</saml:AudienceRestriction>",
                                "</saml:AudienceRestriction><saml:AudienceRestriction><saml:Audience>https://app.example.com/saml</saml:Audience>"
                                "<saml:Audience>https://other.example.com</saml:Audience></saml:AudienceRestriction>");
        auto ok = x.accept(x.response(signed_xml(idp, a, x.says.id)));
        EXPECT_TRUE(ok) << (ok ? "" : str(ok.error().message()));
    }
    refused("SP in one only",
            [](std::string a) {
                return replace(a, "</saml:AudienceRestriction>",
                               "</saml:AudienceRestriction><saml:AudienceRestriction><saml:Audience>https://other.example.com</saml:Audience></saml:AudienceRestriction>");
            },
            "without the SP");
}

// The final review of P6, NIT 2: a Response's signature, as a logout
// message's, has one Reference and it is the document element. One over the
// unsigned Assertion alone verifies, and was refused only by what followed
// (no Assertion inside the node taken for the Response); now by its reference
TEST(SamlAudit, ResponseSignatureCoversTheWholeResponse) {
    Idp idp;
    Exchange x(idp);
    const std::string response = x.response(assertion_xml(x.says));
    auto doc = encoding::xml::parse(sgcl::string(response), {.keep_whitespace = true});
    ASSERT_TRUE(doc);
    auto assertion = doc->child("{urn:oasis:names:tc:SAML:2.0:assertion}Assertion");
    ASSERT_TRUE(assertion.exists());
    auto c14n = crypto::xmldsig::detail::canonical("http://www.w3.org/TR/2001/REC-xml-c14n-20010315");
    ASSERT_TRUE(c14n);
    sgcl::string bytes = crypto::xmldsig::detail::canonical_of(*doc, assertion, *c14n, encoding::xml());
    std::string sig = str(crypto::xmldsig::sign_detached(span<const byte>(reinterpret_cast<const byte*>(bytes.as_string_view().data()), bytes.size()),
                                                         sgcl::string("#" + x.says.id), idp.key));
    const std::string issuer_end = "</saml:Issuer>";
    std::string forged = response;
    forged.insert(forged.find(issuer_end) + issuer_end.size(), sig);
    // the precondition: the Response's signature verifies, over the Assertion alone
    auto v = crypto::xmldsig::verify(sgcl::string(forged), idp.cert);
    ASSERT_TRUE(v) << str(v.error().message());
    ASSERT_EQ(v->references.size(), 1u);
    EXPECT_EQ(str(v->references[0].local_name()), "Assertion");
    std::string r = why_not(x.accept(forged));
    EXPECT_NE(r.find("whole Response"), std::string::npos) << r;
    // the whole Response signed: taken
    auto ok = x.accept(signed_response(idp, x.response(x.signed_by_idp())));
    EXPECT_TRUE(ok) << (ok ? "" : str(ok.error().message()));
}

// The final review of P6, NIT 1: a logout message by HTTP-POST past 1 MB once
// decoded is refused before it is parsed or verified, as _accept and the
// redirect's inflation refuse one (it was parsed, then verified once per IdP
// certificate)
TEST(SamlAudit, PostLogoutPastAMegabyteRefused) {
    Idp idp;
    auto c = make_config(idp);
    saml::service_provider sp(c);
    std::string big = logout_request_xml("_big", "alice@example.com", when(0));
    big.insert(big.find("<saml:Issuer>"), "<!--" + std::string(size_t(1) << 20, 'x') + "-->");
    auto r = sp.accept_logout(slo_post("SAMLRequest", big));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), net::errc::malformed_saml);
    EXPECT_NE(str(r.error().message()).find("past 1 MB"), std::string::npos) << str(r.error().message());
    // just under it: read (and refused for its missing signature, not its size)
    std::string small = logout_request_xml("_small", "alice@example.com", when(0));
    small.insert(small.find("<saml:Issuer>"), "<!--" + std::string(1000, 'x') + "-->");
    auto s = sp.accept_logout(slo_post("SAMLRequest", small));
    ASSERT_FALSE(s);
    EXPECT_EQ(str(s.error().message()).find("past 1 MB"), std::string::npos) << str(s.error().message());
}

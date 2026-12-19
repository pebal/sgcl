//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// crypto::xmldsig. No xmlsec1 and no XML signature library of Python on this
// machine: one signature of the whole document (URI="") was made outside the
// library, its canonical form by Python's xml.etree canonicalize (C14N 2.0,
// which gives Exclusive C14N 1.0's bytes for that document: it has no
// prefixes) and its value by OpenSSL (openssl dgst -sha256 -sign) under a
// key made by openssl genpkey, and is verified and made again here byte for
// byte; no other XML Signature implementation was run; the others are
// checked against the specification's structure
// (the SignedInfo, the Reference, the transforms, the digest of the
// canonical form of encoding::xml, held to libxml2 by the encoding module)
// and round trips with RSA, P-256 and a certificate; and the known attacks
// are tried, each refused: the signed element moved and a forged one put
// under its ID (XSW), the Signature taken out of the element its enveloped
// transform names, a forged element beside the signed one, a comment split
// in a signed text, a Reference outside the document, an XPath transform,
// SHA-1, KeyInfo's certificate of another key; and damage: the data, the
// digest, the signature value changed. Then the JDK's XML Signature
// (javax.xml.crypto.dsig, Homebrew's openjdk, a verifier compiled here, as
// tests/crypto/xades.cpp runs it) verifies what sign_enveloped and
// sign_detached write: RSA-SHA256 and ECDSA-SHA256, documents with
// namespaces in scope, comments, attributes out of canonical order and
// escaped text; a tampered one refused by both (inventory 1273, crypto.11).
#include <sgcl/encoding/base64.h>
#include <tests/expected_access.h>
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <sgcl/crypto/crypto.h>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#include <unistd.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace {
    namespace crypto = sgcl::crypto;
    namespace xd = sgcl::crypto::xmldsig;
    using sgcl::string;
    using sgcl::encoding::xml;

    std::string s(const string& v) {
        return std::string(v.as_string_view());
    }

    const std::string invoice = "<Invoice xmlns=\"urn:example:invoice\" ID=\"inv-1\"><Issuer>ACME</Issuer>"
                                "<Line amount=\"10.00\">Bolts</Line><Total>42.00</Total></Invoice>";

    std::string replace(std::string t, const std::string& a, const std::string& b) {
        const size_t at = t.find(a);
        EXPECT_NE(at, std::string::npos) << a;
        if (at != std::string::npos) {
            t.replace(at, a.size(), b);
        }
        return t;
    }

    // The SignatureValue of the first Signature computed again over its
    // (changed) SignedInfo: an attacker's own signature cannot be made, but a
    // test of what verify refuses past the signature needs one that holds
    std::string resign(const std::string& doc, const crypto::p256::private_key& key, const std::vector<std::string>& prefixes = {}) {
        auto parsed = xml::parse(string(doc), {.keep_whitespace = true}).value();
        xml si;
        sgcl::vector<xml> stack;   // managed: a std::vector would hold tracked words outside the heap
        stack.push_back(parsed);
        while (!stack.empty() && !si.exists()) {
            xml n = stack.back();
            stack.pop_back();
            for (const auto& c : n.children()) {
                if (c.is_element() && s(c.local_name()) == "SignedInfo") {
                    si = c;
                }
                if (c.is_element()) {
                    stack.push_back(c);
                }
            }
        }
        auto o = *xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n#");
        o.subtree = si;
        for (const auto& p : prefixes) {
            o.inclusive_prefixes.push_back(string(p));
        }
        const string bytes = parsed.canonical(o);
        auto sig = key.sign_digest_raw(crypto::sha256::of(bytes));
        const std::string b64 = s(sgcl::encoding::base64::standard.encode(sig));
        const size_t a = doc.find("<ds:SignatureValue>") + 19, e = doc.find("</ds:SignatureValue>");
        std::string out = doc;
        out.replace(a, e - a, b64);
        return out;
    }
}

TEST(Crypto_XmlDsig, EnvelopedRoundTrips) {
    auto ec = crypto::p256::private_key::generate();
    auto signed_doc = xd::sign_enveloped(string(invoice), ec);
    ASSERT_TRUE(signed_doc.has_value()) << s(signed_doc.error().message());
    const std::string t = s(*signed_doc);
    // the structure the specification has
    EXPECT_NE(t.find("<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\"><ds:SignedInfo>"), std::string::npos);
    EXPECT_NE(t.find("<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"/>"), std::string::npos);
    EXPECT_NE(t.find("<ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256\"/>"), std::string::npos);
    EXPECT_NE(t.find("<ds:Reference URI=\"\"><ds:Transforms><ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"/>"),
              std::string::npos);
    EXPECT_NE(t.find("<ds:DigestMethod Algorithm=\"http://www.w3.org/2001/04/xmlenc#sha256\"/>"), std::string::npos);
    EXPECT_EQ(t.find("<Invoice"), 0u);
    EXPECT_NE(t.find("</ds:Signature></Invoice>"), std::string::npos);   // the last child
    // the digest is SHA-256 of the canonical document without the Signature
    auto doc = xml::parse(string(invoice), {.keep_whitespace = true}).value();
    const string c14n = doc.canonical(*xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n#"));
    const std::string digest = s(sgcl::encoding::base64::standard.encode(crypto::sha256::of(c14n)));
    EXPECT_NE(t.find("<ds:DigestValue>" + digest + "</ds:DigestValue>"), std::string::npos);
    auto v = xd::verify(*signed_doc, ec.public_key());
    ASSERT_TRUE(v.has_value()) << s(v.error().message());
    ASSERT_EQ(v->references.size(), 1u);
    EXPECT_EQ(s(v->references[0].child("Total").text()), "42.00");
    EXPECT_EQ(s(v->signature.local_name()), "Signature");
    // RSA and the ID form, after Issuer, with a certificate in KeyInfo
    auto rsa = crypto::rsa::private_key::generate(2048);
    crypto::x509::certificate_template tmpl;
    tmpl.common_name = "Signer";
    auto cert = value_of(crypto::x509::create_certificate(tmpl, crypto::x509::signing_key(rsa.clone())));
    auto r = xd::sign_enveloped(string(invoice), rsa, {.id = "inv-1", .insert_after = "Issuer", .certificate = cert});
    ASSERT_TRUE(r.has_value()) << s(r.error().message());
    EXPECT_NE(s(*r).find("<Issuer>ACME</Issuer><ds:Signature"), std::string::npos);
    EXPECT_NE(s(*r).find("URI=\"#inv-1\""), std::string::npos);
    EXPECT_NE(s(*r).find("<ds:X509Certificate>"), std::string::npos);
    EXPECT_TRUE(xd::verify(*r, rsa.public_key()).has_value());
    EXPECT_TRUE(xd::verify(*r, cert).has_value());
    // the wrong key, the wrong kind of key
    EXPECT_EQ(xd::verify(*r, crypto::rsa::private_key::generate(2048).public_key()).error().code(), crypto::errc::verification);
    EXPECT_EQ(xd::verify(*r, ec.public_key()).error().code(), crypto::errc::verification);
    // what cannot be signed
    EXPECT_EQ(xd::sign_enveloped("not xml", ec).error().code(), crypto::errc::malformed);
    EXPECT_EQ(xd::sign_enveloped(string(invoice), ec, {.id = "nope"}).error().code(), crypto::errc::malformed);
    EXPECT_EQ(xd::sign_enveloped(string(invoice), ec, {.insert_after = "Nope"}).error().code(), crypto::errc::malformed);
    EXPECT_EQ(xd::sign_enveloped("<Empty/>", ec).error().code(), crypto::errc::malformed);
    // a document element that holds a Signature already (found by the fuzz
    // harness: verify read the first one); one deeper in the tree is data
    EXPECT_EQ(xd::sign_enveloped(*signed_doc, ec).error().code(), crypto::errc::malformed);
    const string nested("<Batch><Item>" + s(*signed_doc) + "</Item></Batch>");
    auto outer = xd::sign_enveloped(nested, ec);
    ASSERT_TRUE(outer.has_value()) << s(outer.error().message());
    EXPECT_TRUE(xd::verify(*outer, ec.public_key()).has_value());
    // the text of a value marker in the document is only text
    const string marked("<a>SGCL-XMLDSIG-00000000000000000000000000000000 @@SGCL-XMLDSIG-VALUE@@</a>");
    auto m = xd::sign_enveloped(marked, ec);
    ASSERT_TRUE(m.has_value());
    EXPECT_TRUE(xd::verify(*m, ec.public_key()).has_value());
}

TEST(Crypto_XmlDsig, DamageIsRefused) {
    auto ec = crypto::p256::private_key::generate();
    const std::string t = s(xd::sign_enveloped(string(invoice), ec).value());
    auto code = [&](const std::string& d) {
        auto r = xd::verify(string(d), ec.public_key());
        return r ? crypto::errc{} : r.error().code();
    };
    EXPECT_EQ(code(replace(t, "42.00", "4200.00")), crypto::errc::verification);
    EXPECT_EQ(code(replace(t, "amount=\"10.00\"", "amount=\"1.00\"")), crypto::errc::verification);
    const size_t v = t.find("<ds:SignatureValue>") + 19;
    std::string bad = t;
    bad[v + 3] = bad[v + 3] == 'A' ? 'B' : 'A';
    EXPECT_EQ(code(bad), crypto::errc::verification);
    const size_t dv = t.find("<ds:DigestValue>") + 16;
    std::string digest = t;
    digest[dv + 2] = digest[dv + 2] == 'A' ? 'B' : 'A';
    EXPECT_EQ(code(digest), crypto::errc::verification);   // the SignedInfo changed: the signature fails
    EXPECT_EQ(code(replace(t, "<ds:SignedInfo>", "<ds:Nothing>")), crypto::errc::malformed);
    EXPECT_EQ(code("<a/>"), crypto::errc::malformed);
    EXPECT_EQ(code("<a"), crypto::errc::malformed);
    // white space the signature did not cover changes the canonical form, as it should
    EXPECT_EQ(code(replace(t, "<Total>", " <Total>")), crypto::errc::verification);
}

// XSW: the signed assertion moved into a wrapper, a forged one in its place
// under its ID
TEST(Crypto_XmlDsig, WrappingDuplicateId) {
    auto ec = crypto::p256::private_key::generate();
    const std::string assertion = "<Assertion ID=\"a1\"><Subject>alice</Subject></Assertion>";
    const std::string signed_assertion = s(xd::sign_enveloped(string(assertion), ec, {.id = "a1"}).value());
    const std::string response = "<Response>" + signed_assertion + "</Response>";
    auto ok = xd::verify(string(response), ec.public_key(), {.signature_of = "a1"});
    ASSERT_TRUE(ok.has_value()) << s(ok.error().message());
    EXPECT_EQ(s(ok->references[0].child("Subject").text()), "alice");
    const std::string evil = "<Response><Assertion ID=\"a1\"><Subject>mallory</Subject></Assertion><Extensions>" + signed_assertion +
                             "</Extensions></Response>";
    auto r = xd::verify(string(evil), ec.public_key(), {.signature_of = "a1"});
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), crypto::errc::verification);
    // the ID under another attribute name the program counts as an ID
    const std::string evil2 = "<Response><Assertion Id=\"a1\"><Subject>mallory</Subject></Assertion>" + signed_assertion + "</Response>";
    EXPECT_FALSE(xd::verify(string(evil2), ec.public_key(), {.signature_of = "a1"}).has_value());
}

// A forged element beside the signed one: the program reads the nodes
// verify gives, the signed one
TEST(Crypto_XmlDsig, WrappingSiblingAssertion) {
    auto ec = crypto::p256::private_key::generate();
    const std::string signed_assertion =
        s(xd::sign_enveloped("<Assertion ID=\"a1\"><Subject>alice</Subject></Assertion>", ec, {.id = "a1"}).value());
    const std::string doc = "<Response><Assertion ID=\"a2\"><Subject>mallory</Subject></Assertion>" + signed_assertion + "</Response>";
    auto r = xd::verify(string(doc), ec.public_key(), {.signature_of = "a1"});
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(s(r->references[0].attribute("ID", "")), "a1");
    EXPECT_EQ(s(r->references[0].child("Subject").text()), "alice");
    // no Signature in the element asked of: refused, not "nothing to check"
    EXPECT_FALSE(xd::verify(string(doc), ec.public_key(), {.signature_of = "a2"}).has_value());
    EXPECT_FALSE(xd::verify(string(doc), ec.public_key()).has_value());   // the Response itself has none
}

// The Signature of an enveloped transform taken out of its element, its
// digest still right (nothing to exclude): refused
TEST(Crypto_XmlDsig, WrappingEnvelopedOutside) {
    auto ec = crypto::p256::private_key::generate();
    const std::string signed_assertion =
        s(xd::sign_enveloped("<Assertion ID=\"a1\"><Subject>alice</Subject></Assertion>", ec, {.id = "a1"}).value());
    const size_t a = signed_assertion.find("<ds:Signature"), e = signed_assertion.find("</ds:Signature>") + 15;
    const std::string sig = signed_assertion.substr(a, e - a);
    const std::string bare = signed_assertion.substr(0, a) + signed_assertion.substr(e);
    const std::string doc = "<Response>" + bare + sig + "</Response>";
    auto r = xd::verify(string(doc), ec.public_key());
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), crypto::errc::verification);
}

// A comment in a signed text after the signing: the canonical form has no
// comments, so the signature holds, and the text the program reads is the
// whole text, not its part before the comment
TEST(Crypto_XmlDsig, CommentInSignedText) {
    auto ec = crypto::p256::private_key::generate();
    const std::string t = s(xd::sign_enveloped("<Assertion><NameID>alice@example.com.evil.com</NameID></Assertion>", ec).value());
    const std::string split = replace(t, "alice@example.com.evil.com", "alice@example.com<!---->.evil.com");
    auto r = xd::verify(string(split), ec.public_key());
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(s(r->references[0].child("NameID").text()), "alice@example.com.evil.com");
}

// What verify refuses beyond the signature: a signature made over a changed
// SignedInfo (the attacker would need the key; the test has it) still refused
TEST(Crypto_XmlDsig, RefusedAlgorithmsAndReferences) {
    auto ec = crypto::p256::private_key::generate();
    const std::string t = s(xd::sign_enveloped(string(invoice), ec).value());
    EXPECT_TRUE(xd::verify(string(resign(t, ec)), ec.public_key()).has_value());   // resign itself is sound
    auto code = [&](const std::string& d) {
        auto r = xd::verify(string(resign(d, ec)), ec.public_key());
        return r ? crypto::errc{} : r.error().code();
    };
    EXPECT_EQ(code(replace(t, "URI=\"\"", "URI=\"http://evil.example/doc.xml\"")), crypto::errc::unsupported);
    EXPECT_EQ(code(replace(t, "URI=\"\"", "URI=\"#nowhere\"")), crypto::errc::verification);
    EXPECT_EQ(code(replace(t, "<ds:Transform Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"/>",
                           "<ds:Transform Algorithm=\"http://www.w3.org/TR/1999/REC-xpath-19991116\"><ds:XPath>/</ds:XPath></ds:Transform>")),
              crypto::errc::unsupported);
    EXPECT_EQ(code(replace(t, "http://www.w3.org/2001/04/xmlenc#sha256", "http://www.w3.org/2000/09/xmldsig#sha1")), crypto::errc::unsupported);
    EXPECT_EQ(code(replace(t, "xmldsig-more#ecdsa-sha256", "xmldsig-more#ecdsa-sha1")), crypto::errc::unsupported);
    // more References than allowed
    std::string many = t;
    const size_t a = t.find("<ds:Reference"), e = t.find("</ds:Reference>") + 15;
    const std::string ref = t.substr(a, e - a);
    std::string refs;
    for (int i = 0; i < 17; ++i) {
        refs += ref;
    }
    many.replace(a, e - a, refs);
    EXPECT_EQ(code(many), crypto::errc::unsupported);
    // a Reference without transforms over a same-document ID: C14N 1.0, and the Signature inside it is digested
    // too, so an enveloped Signature without the transform does not verify
    EXPECT_EQ(code(replace(t, "<ds:Transform Algorithm=\"http://www.w3.org/2000/09/xmldsig#enveloped-signature\"/>", "")),
              crypto::errc::verification);
    // an Algorithm holding a line break (&#10;; XML has no ESC to give): in
    // the error escaped as \x0A, never a line of a log of its own
    auto message = [&](const std::string& d) {
        auto r = xd::verify(string(resign(d, ec)), ec.public_key());
        return r ? std::string() : std::string(r.error().message().as_string_view());
    };
    for (const auto& m : {message(replace(t, "xml-exc-c14n#\"/></ds:Transforms>", "x&#10;FORGED\"/></ds:Transforms>")),
                          message(replace(t, "xmldsig-more#ecdsa-sha256", "x&#10;FORGED"))}) {
        EXPECT_NE(m.find("FORGED"), std::string::npos) << m;
        EXPECT_EQ(m.find('\n'), std::string::npos) << m;
        EXPECT_NE(m.find("\\x0AFORGED"), std::string::npos) << m;
    }
}

// The InclusiveNamespaces PrefixList of exclusive C14N is read where a
// signer puts it: under a Reference's Transform, and under SignedInfo's own
// CanonicalizationMethod (the audit's crypto-pki 16: there it was not read,
// and such signatures, SAML's among them, did not verify)
TEST(Crypto_XmlDsig, APrefixListOfTheCanonicalizationMethod) {
    auto ec = crypto::p256::private_key::generate();
    const std::string t = s(xd::sign_enveloped(string(invoice), ec).value());
    // a namespace in scope of SignedInfo that it does not use, kept by the PrefixList
    std::string doc = replace(t, "<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\">",
                              "<ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig#\" xmlns:foo=\"urn:foo\">");
    doc = replace(doc, "<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\"/>",
                  "<ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xml-exc-c14n#\">"
                  "<ec:InclusiveNamespaces xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\" PrefixList=\"foo\"/></ds:CanonicalizationMethod>");
    // signed over SignedInfo canonical with foo: verifies
    auto v = xd::verify(string(resign(doc, ec, {"foo"})), ec.public_key());
    ASSERT_TRUE(v.has_value()) << s(v.error().message());
    EXPECT_EQ(s(v->references[0].child("Total").text()), "42.00");
    // signed over it without foo: the forms differ, it does not
    EXPECT_EQ(xd::verify(string(resign(doc, ec)), ec.public_key()).error().code(), crypto::errc::verification);
    // the list apart by any white space, an unused prefix beside it
    const std::string spaced = replace(doc, "PrefixList=\"foo\"", "PrefixList=\"\tbar\n foo \"");
    EXPECT_TRUE(xd::verify(string(resign(spaced, ec, {"bar", "foo"})), ec.public_key()).has_value());
    // at most 64 prefixes: SignedInfo is made canonical before its signature is checked, at a cost of the
    // prefixes times the namespaces in scope
    std::vector<std::string> many{"foo"};
    std::string list = "foo";
    for (int i = 1; i < 64; ++i) {
        many.push_back("p" + std::to_string(i));
        list += " p" + std::to_string(i);
    }
    const std::string sixty_four = replace(doc, "PrefixList=\"foo\"", "PrefixList=\"" + list + "\"");
    EXPECT_TRUE(xd::verify(string(resign(sixty_four, ec, many)), ec.public_key()).has_value());
    const std::string sixty_five = replace(doc, "PrefixList=\"foo\"", "PrefixList=\"" + list + " p64\"");
    EXPECT_EQ(xd::verify(string(resign(sixty_five, ec, many)), ec.public_key()).error().code(), crypto::errc::unsupported);
    // an InclusiveNamespaces of another namespace is no list of exclusive C14N: not read
    const std::string foreign = replace(doc, "xmlns:ec=\"http://www.w3.org/2001/10/xml-exc-c14n#\"", "xmlns:ec=\"urn:other\"");
    EXPECT_TRUE(xd::verify(string(resign(foreign, ec)), ec.public_key()).has_value());
    EXPECT_EQ(xd::verify(string(resign(foreign, ec, {"foo"})), ec.public_key()).error().code(), crypto::errc::verification);
}

TEST(Crypto_XmlDsig, Detached) {
    auto ec = crypto::p256::private_key::generate();
    const std::string data = "the octets of a file";
    const sgcl::span<const byte> bytes(reinterpret_cast<const sgcl::byte*>(data.data()), data.size());
    const string sig = xd::sign_detached(bytes, "file.bin", ec);
    EXPECT_NE(s(sig).find("<ds:Reference URI=\"file.bin\"><ds:DigestMethod"), std::string::npos);
    EXPECT_TRUE(xd::verify_detached(sig, bytes, ec.public_key()).has_value());
    const std::string other = "the octets of another file";
    EXPECT_EQ(xd::verify_detached(sig, sgcl::span<const byte>(reinterpret_cast<const sgcl::byte*>(other.data()), other.size()), ec.public_key())
                  .error()
                  .code(),
              crypto::errc::verification);
    EXPECT_EQ(xd::verify_detached("<x/>", bytes, ec.public_key()).error().code(), crypto::errc::malformed);
    auto rsa = crypto::rsa::private_key::generate(2048);
    const string rs = xd::sign_detached(bytes, "a&b<c", rsa);
    EXPECT_NE(s(rs).find("URI=\"a&amp;b&lt;c\""), std::string::npos);
    EXPECT_TRUE(xd::verify_detached(rs, bytes, rsa.public_key()).has_value());
    EXPECT_FALSE(xd::verify_detached(rs, bytes, ec.public_key()).has_value());
}

// URI="" is the whole document (XML Signature §4.4.3.3: its nodes but the
// comments): the instructions before and after the document element are
// signed with it. The signature below was made outside the library (see
// the top of the file):
// the canonical form of the document without its Signature, the
// stylesheet instruction, the Invoice and the archive instruction with a
// line break between each, digested; the SignedInfo signed by OpenSSL. The
// instructions outside the document element were not signed before
TEST(Crypto_XmlDsig, TheWholeDocumentAsOpenSslSignedIt) {
    const char* pem =
        "-----BEGIN PRIVATE KEY-----\n"
        "MIIEvAIBADANBgkqhkiG9w0BAQEFAASCBKYwggSiAgEAAoIBAQDmV7CiMd23Cm1j\n"
        "jLS5vfdIY0e/c6MML5NWrgk5kZDLdpNRGa4/NaP83myxTUEATLFMwBEm+5k0+AXf\n"
        "qwq3kHj4CvXsycolOFQRdO04IQoe2lNWpDFo5arunrM6z5n/w+ukT+pHl6Q/DVij\n"
        "53cBbiqHzpTNAGQi4OXvXoDPmvaVzSY7avjlQgJUcjAVf9vUpUfFENBtwa0WXZad\n"
        "MIM4Dz5MYcFL+eO5D2Ewm22cS9gD9x35m8Cy/53TIQvUYH7ys8UEGnBLJ/kY/nYu\n"
        "bUm720tCieB69YK2ERWTac/wPfLQf4Ouxjfex79GoB0Ea0jPQ4UD1Mn3fykAE8db\n"
        "19Zp9XapAgMBAAECggEADqaoOQDT+ecDYzAZdLEFEAkkkKRhzA4goIRMWOmN3Ksr\n"
        "np50C1g1mIlrP3HK/yJhqqCS1rhtG8Xk1b+y3E8nqptD3i5NmcV173BRAF91ndXE\n"
        "NEAYVnQ5RZk5jDWVNYP4MojUvX4DN/F44GACHUitEttMcqeiNue4KFwJ9GqGYau+\n"
        "Z4hNkfdCRjPoydY4SDuXR7+w5yqv01Kj8tjS/Vp60nTM0t+zyCP7OdIi8gIEQt3S\n"
        "GI5mQRzfxqsJ9z5XdPrB7paJ+4OA983SwqudK/qmOl4yZIywqJjdJq9phIwkcmQ4\n"
        "BU5ZJTenpGBaAATkIjJeM23yNoiEYOSqpyft8OHSyQKBgQD8IGa6ob4s6gf2YVHk\n"
        "SkhB2wm5a8FZZxoe1wC3g8Iph0snmq0uK/yl/MQIrUhv4miYe4WOOFJp3ukgVHsJ\n"
        "sPyoeg2U8nOdmZwB2mr25eCyGD9AgEWQwuIoDnWJktR5YgKRzoCOCFVNL2IgeSFL\n"
        "9+VQFQ7gfnetwd3F9YxfOdYa7QKBgQDp4Z0IS8E7XRO5y9KzMNS/NPvnRJkfc8mE\n"
        "Bt5XaG1fot+uEi1RTdUUsYAzw4Ep/QLPKjpCG6mts952tJm5OJzsnaxnRdIk0jZ6\n"
        "j90d9BzqWiMHOuO0FuTBowMQG+e9Ygqw/eGYDfoGAIUMhPhcRYrz0RIlwDkzXVg1\n"
        "rEUSmudHLQKBgECbpPeKXwtvZV7zjWKszlth39oODNv2GbFxcxOTxfuSWeXqMxqz\n"
        "1uhKH4oBraBOKnN4o77QG/5ZSvAn9eeD3RrnO/fBMXNfW6T17ZcbTTsWD49dz3XL\n"
        "Gt0c5227nIsGXJY0jqjW5dUDoWek4q1u9upQmyFYBx8VoNkLlU8JqR35AoGAWbhw\n"
        "Gj+daB2DtLHJKW6hHpy/ye9Z4mPzuU89OkDYPGjp8AgPFHKMPHz/Vlw4j5f83OYx\n"
        "JS0hgX5P6C/ODOz33hl6ir+RJwjxV0EbLSN5eDmN2Hcx5OMnbFURlrttwgv7V/x8\n"
        "72zlLipC4BOehx8yd+gLUyoTh23WqfhlIwcDlB0CgYAbScDBskG5+fhqybLsXQYS\n"
        "XXFYi5E1Q6t1+t/+cfqMqX55nVPecVzVMEEBDneytrxh6f/k9zRRRshSRZ6cYx3C\n"
        "Um40FvSYU29KYiQLyjyk/C+5QUUx7Tvx0YQpZg5ZxPu3+ZtHFFCZscMGJXe5Oak/\n"
        "mkXpnzfWe6/rWSaWQhk6Wg==\n"
        "-----END PRIVATE KEY-----\n";
    const std::string unsigned_doc =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<?xml-stylesheet type=\"text/xsl\" href=\"invoice.xsl\"?>\n"
        "<!-- prolog comment -->\n<Invoice xmlns=\"urn:example:invoice\"><Issuer>ACME</Issuer><Total>42.00</Total></Invoice>\n"
        "<?archive keep=\"10y\"?>\n<!-- epilog -->\n";
    const std::string signed_doc =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<?xml-stylesheet type=\"text/xsl\" href=\"invoic"
        "e.xsl\"?>\n<!-- prolog comment -->\n<Invoice xmlns=\"urn:example:invoice\"><Issuer>ACME</"
        "Issuer><Total>42.00</Total><ds:Signature xmlns:ds=\"http://www.w3.org/2000/09/xmldsig"
        "#\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"http://www.w3.org/2001/10/xm"
        "l-exc-c14n#\"/><ds:SignatureMethod Algorithm=\"http://www.w3.org/2001/04/xmldsig-more#"
        "rsa-sha256\"/><ds:Reference URI=\"\"><ds:Transforms><ds:Transform Algorithm=\"http://www"
        ".w3.org/2000/09/xmldsig#enveloped-signature\"/><ds:Transform Algorithm=\"http://www.w3"
        ".org/2001/10/xml-exc-c14n#\"/></ds:Transforms><ds:DigestMethod Algorithm=\"http://www."
        "w3.org/2001/04/xmlenc#sha256\"/><ds:DigestValue>R+YqTGmT75hYGhiwaXLtedp82a8wFkTT5Qe/A"
        "bMnFy8=</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue>SGzqOKGQT5"
        "GFissy/bNi2S+tgVf9G+mWcUtq4Yj6uEADDffeL31kQ3Xm19tFNnPalDr6dy6Ky0iSNqR0cHeSbxVuiOBJLq"
        "tZwW3a1tVBSnQwv1WivoD7LfPTs2AY0ZEgyoAnOe5TqQdzDhpsf93bM7OAqsK8/zKWtuslEMMvGV3uSerwSb"
        "o0WyBT9QSyLv5TD3Fw0sAboni/RwmcEG1Q9PZOteSM2D1UU9ORVFnTTzc/wNoXc72xEoZ+f/tihQ6OEW49pp"
        "Wub7+A44L5LXOH6hzco5PhN+l33q70W9ntPYkFspz8yEhSXtxFjnVP5qjoG/1m/i38oaVxTEpZag0Gmw==</"
        "ds:SignatureValue></ds:Signature></Invoice>\n<?archive keep=\"10y\"?>\n<!-- epilog -->\n";
    auto key = crypto::rsa::private_key::from_pem(sgcl::span<const byte>(reinterpret_cast<const sgcl::byte*>(pem), std::strlen(pem)));
    ASSERT_TRUE(key.has_value()) << s(key.error().message());
    const auto pub = key->public_key();
    // verified as made outside, the document element the node it covers
    auto v = xd::verify(string(signed_doc), pub);
    ASSERT_TRUE(v.has_value()) << s(v.error().message());
    ASSERT_EQ(v->references.size(), 1u);
    EXPECT_EQ(s(v->references[0].local_name()), "Invoice");
    // made again here: the same bytes (RSA PKCS #1 v1.5 is deterministic)
    auto made = xd::sign_enveloped(string(unsigned_doc), *key);
    ASSERT_TRUE(made.has_value()) << s(made.error().message());
    EXPECT_EQ(s(*made), signed_doc);
    // the instructions around the document element are signed: changed,
    // taken out or added, the digest does not match
    const std::pair<std::string, std::string> changes[] = {
        {"keep=\"10y\"", "keep=\"1y\""}, {"href=\"invoice.xsl\"", "href=\"evil.xsl\""}, {"<?archive keep=\"10y\"?>\n", ""},
        {"<!-- epilog -->", "<?run now?>"}};
    for (const auto& [from, to] : changes) {
        auto changed = xd::verify(string(replace(signed_doc, from, to)), pub);
        ASSERT_FALSE(changed.has_value()) << from;
        EXPECT_EQ(changed.error().code(), crypto::errc::verification) << from;
    }
    // the comments are not: changed, the signature holds; and the XML
    // declaration, white space outside the document element
    EXPECT_TRUE(xd::verify(string(replace(signed_doc, "<!-- epilog -->", "<!-- another -->")), pub).has_value());
    EXPECT_TRUE(xd::verify(string(replace(signed_doc, "<!-- prolog comment -->\n", "")), pub).has_value());
    EXPECT_TRUE(xd::verify(string(replace(signed_doc, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n", "")), pub).has_value());
    // an ID reference ("#id") covers the element alone, as before
    const std::string with_id = replace(unsigned_doc, "<Invoice xmlns", "<Invoice ID=\"i1\" xmlns");
    auto by_id = xd::sign_enveloped(string(with_id), *key, {.id = "i1"});
    ASSERT_TRUE(by_id.has_value()) << s(by_id.error().message());
    EXPECT_TRUE(xd::verify(string(replace(s(*by_id), "keep=\"10y\"", "keep=\"1y\"")), pub).has_value());
    // a document without anything around its element signs as before
    auto plain = xd::sign_enveloped(string(invoice), *key);
    ASSERT_TRUE(plain.has_value());
    auto doc = xml::parse(string(invoice), {.keep_whitespace = true}).value();
    const string c14n = doc.canonical(*xml::canonical_algorithm("http://www.w3.org/2001/10/xml-exc-c14n#"));
    const std::string digest = s(sgcl::encoding::base64::standard.encode(crypto::sha256::of(c14n)));
    EXPECT_NE(s(*plain).find("<ds:DigestValue>" + digest + "</ds:DigestValue>"), std::string::npos);
}

#if !defined(_WIN32)
namespace {
    // The JDK's bin directory: SGCL_JAVA_HOME's, else Homebrew's openjdk
    std::string jdk() {
        const char* e = std::getenv("SGCL_JAVA_HOME");
        const std::string home = e ? e : "/opt/homebrew/opt/openjdk";
        return ::access((home + "/bin/java").c_str(), X_OK) == 0 ? home + "/bin/" : "";
    }

    // The JDK's XML Signature: the first ds:Signature of the file validated
    // under the public key (SubjectPublicKeyInfo, DER, of the algorithm
    // given), every ID, Id and id attribute registered as an ID, a detached
    // Reference's octets from a file. Prints "valid <references> <method>",
    // "invalid <references>", or "error <the exception>"
    constexpr const char* XmlDsigCheck = R"(import javax.xml.crypto.*;
import javax.xml.crypto.dsig.*;
import javax.xml.crypto.dsig.dom.DOMValidateContext;
import javax.xml.parsers.DocumentBuilderFactory;
import org.w3c.dom.*;
import java.io.*;
import java.nio.file.*;
import java.security.*;
import java.security.spec.X509EncodedKeySpec;

public class XmlDsigCheck {
    public static void main(String[] a) {
        try {
            DocumentBuilderFactory f = DocumentBuilderFactory.newInstance();
            f.setNamespaceAware(true);
            Document d = f.newDocumentBuilder().parse(new File(a[0]));
            NodeList all = d.getElementsByTagNameNS("*", "*");
            for (int i = 0; i < all.getLength(); i++) {
                Element e = (Element) all.item(i);
                for (String id : new String[] {"ID", "Id", "id"}) {
                    if (e.hasAttribute(id)) e.setIdAttribute(id, true);
                }
            }
            PublicKey key = KeyFactory.getInstance(a[2]).generatePublic(new X509EncodedKeySpec(Files.readAllBytes(Path.of(a[1]))));
            Node sig = d.getElementsByTagNameNS(XMLSignature.XMLNS, "Signature").item(0);
            DOMValidateContext ctx = new DOMValidateContext(key, sig);
            XMLSignatureFactory fac = XMLSignatureFactory.getInstance("DOM");
            if (a.length > 3) {
                byte[] data = Files.readAllBytes(Path.of(a[3]));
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
                if (((Reference) r).validate(ctx)) refs++;
            }
            System.out.println((ok ? "valid " : "invalid ") + refs + " " + s.getSignedInfo().getSignatureMethod().getAlgorithm());
        } catch (Exception e) {
            System.out.println("error " + e);
        }
    }
}
)";

    struct Jdk {
        sgcl_test::TempDir dir{"xmldsig_jdk"};
        size_t runs = 0, dropped = 0;

        std::string path(const std::string& name) const {
            return (dir.path() / name).string();
        }

        bool build() {
            std::ofstream(path("XmlDsigCheck.java"), std::ios::binary) << XmlDsigCheck;
            auto c = sgcl_test::run_capped(jdk() + "javac -d '" + dir.path().string() + "' '" + path("XmlDsigCheck.java") + "'", 120, {.merge_err = true});
            EXPECT_FALSE(c.capped) << "a dropped query: javac past its cap of 120 s";
            EXPECT_EQ(c.status, 0) << c.out;
            return !c.capped && c.status == 0;
        }

        // The JDK's verdict on a signed text under a key; "" for a dropped query
        std::string check(const std::string& signed_text, sgcl::span<const sgcl::byte> spki, const char* algorithm,
                          const std::string* detached = nullptr) {
            std::ofstream(path("signed.xml"), std::ios::binary) << signed_text;
            std::ofstream(path("key.der"), std::ios::binary).write(reinterpret_cast<const char*>(spki.data()), std::streamsize(spki.size()));
            std::string cmd = jdk() + "java -cp '" + dir.path().string() + "' XmlDsigCheck '" + path("signed.xml") + "' '" + path("key.der") + "' " + algorithm;
            if (detached) {
                std::ofstream(path("data.bin"), std::ios::binary) << *detached;
                cmd += " '" + path("data.bin") + "'";
            }
            auto r = sgcl_test::run_capped(cmd, 120, {.merge_err = true});
            ++runs;
            if (r.capped) {
                ++dropped;
                return "";
            }
            std::string out = r.out;
            while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) {
                out.pop_back();
            }
            return out;
        }
    };

    const char* const Ecdsa = "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256";
    const char* const Rsa = "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256";
}

// Documents signed here verified by the JDK: the whole document (URI="")
// and the document element by its ID, the Signature last or after a named
// child, with RSA-SHA256 and ECDSA-SHA256; the documents hold namespaces in
// scope that the signed element does and does not use (a default one,
// prefixes declared on the way down and again under another URI), comments
// inside and around the document element, a processing instruction,
// attributes out of canonical order (Exclusive C14N 1.0 sorts them, the
// namespaced ones by URI), CDATA, character references, text and attribute
// values with &, <, >, quotes, tab, CR and LF, UTF-8 beyond ASCII, white
// space between elements. Each verified by the library too; then a
// character of the signed text changed: refused by both
TEST(Crypto_XmlDsig, EnvelopedVerifiedByTheJdk) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (Homebrew openjdk, or SGCL_JAVA_HOME): its XML Signature verifies";
    }
    Jdk j;
    ASSERT_TRUE(j.build());
    const std::vector<std::string> documents = {
        invoice,
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- before -->\n"
        "<r:Root xmlns:r=\"urn:example:root\" xmlns:unused=\"urn:example:unused\" xmlns=\"urn:example:default\" ID=\"d2\" "
        "zeta=\"z\" alpha=\"a &amp; &lt;b&gt; &quot;q&quot; '&#9;tab&#10;nl&#13;cr\" r:mid=\"m\" unused:u=\"1\"><!-- a comment inside -->\n"
        "  <Item xmlns:x=\"urn:example:x\" x:k=\"v\" k=\"w\">a &amp; b &lt; c &gt; d \" ' &#xD; &#x20AC; \xE2\x82\xAC "
        "<![CDATA[<raw & \"cdata\">]]></Item>\n"
        "  <x:Other xmlns:x=\"urn:example:other\" xml:lang=\"pl\">za\xC5\xBC\xC3\xB3\xC5\x82\xC4\x87</x:Other>\n"
        "  <Empty/><?pi data?>\n</r:Root>\n<!-- after -->\n",
        "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" "
        "ID=\"r1\" Version=\"2.0\"><saml:Issuer>https://idp.example</saml:Issuer><samlp:Status><samlp:StatusCode "
        "Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/></samlp:Status><saml:Assertion ID=\"a1\"><saml:Subject>"
        "alice@example.com</saml:Subject></saml:Assertion></samlp:Response>",
    };
    struct Form {
        const char* id;
        const char* after;
    };
    const Form forms[] = {{"", ""}, {"inv-1", "Issuer"}, {"", ""}, {"d2", "Item"}, {"", ""}, {"r1", "Issuer"}};
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto ec = crypto::p256::private_key::generate();
    const auto rsa_der = rsa.public_key().to_pkix_der();
    const auto ec_der = ec.public_key().to_pkix_der();
    size_t verified = 0;
    for (size_t k = 0; k < documents.size(); ++k) {
        for (size_t f = 2 * k; f < 2 * k + 2; ++f) {
            const xd::sign_options o{.id = string(forms[f].id), .insert_after = string(forms[f].after)};
            for (bool use_rsa : {true, false}) {
                auto signed_doc = use_rsa ? xd::sign_enveloped(string(documents[k]), rsa, o) : xd::sign_enveloped(string(documents[k]), ec, o);
                ASSERT_TRUE(signed_doc.has_value()) << k << " " << forms[f].id << ": " << s(signed_doc.error().message());
                const std::string t = s(*signed_doc);
                const auto& der = use_rsa ? rsa_der : ec_der;
                const char* algorithm = use_rsa ? "RSA" : "EC";
                EXPECT_TRUE(use_rsa ? xd::verify(*signed_doc, rsa.public_key()).has_value() : xd::verify(*signed_doc, ec.public_key()).has_value());
                EXPECT_EQ(j.check(t, der, algorithm), std::string("valid 1 ") + (use_rsa ? Rsa : Ecdsa)) << t;
                ++verified;
                // a character of the signed text changed: the digest does not hold for either
                const size_t at = t.find(k == 0 ? "42.00" : k == 1 ? "zeta=\"z\"" : "alice");
                ASSERT_NE(at, std::string::npos);
                std::string tampered = t;
                tampered[at + (k == 1 ? 6 : 0)] = k == 1 ? 'y' : 'X';
                EXPECT_FALSE(use_rsa ? xd::verify(string(tampered), rsa.public_key()).has_value() : xd::verify(string(tampered), ec.public_key()).has_value());
                const std::string verdict = j.check(tampered, der, algorithm);
                EXPECT_EQ(verdict.rfind("invalid 0 ", 0), 0u) << verdict << "\n" << tampered;
            }
        }
    }
    std::printf("[ JDK XML Signature ] %zu enveloped signatures verified, %zu runs, %zu dropped queries\n", verified, j.runs, j.dropped);
    EXPECT_EQ(j.dropped, 0u) << "java past its cap of 120 s";
}

// Detached signatures verified by the JDK, the octets given to its
// dereferencer: RSA-SHA256 and ECDSA-SHA256, bytes of every value and a
// URI that needs escaping in the Reference; other octets refused by both
TEST(Crypto_XmlDsig, DetachedVerifiedByTheJdk) {
    if (jdk().empty()) {
        GTEST_SKIP() << "no JDK (Homebrew openjdk, or SGCL_JAVA_HOME): its XML Signature verifies";
    }
    Jdk j;
    ASSERT_TRUE(j.build());
    std::string data;
    for (int i = 0; i < 4096; ++i) {
        data += char(i * 7 + i / 256);
    }
    const sgcl::span<const byte> bytes(reinterpret_cast<const sgcl::byte*>(data.data()), data.size());
    std::string other = data;
    other[100] ^= 1;
    const sgcl::span<const byte> other_bytes(reinterpret_cast<const sgcl::byte*>(other.data()), other.size());
    auto rsa = crypto::rsa::private_key::generate(2048);
    auto ec = crypto::p256::private_key::generate();
    for (const char* uri : {"file.bin", "dir/a&b<c>.bin"}) {
        for (bool use_rsa : {true, false}) {
            const string sig = use_rsa ? xd::sign_detached(bytes, uri, rsa) : xd::sign_detached(bytes, uri, ec);
            const auto der = use_rsa ? rsa.public_key().to_pkix_der() : ec.public_key().to_pkix_der();
            const char* algorithm = use_rsa ? "RSA" : "EC";
            EXPECT_EQ(j.check(s(sig), der, algorithm, &data), std::string("valid 1 ") + (use_rsa ? Rsa : Ecdsa)) << s(sig);
            EXPECT_EQ(j.check(s(sig), der, algorithm, &other).rfind("invalid 0 ", 0), 0u) << uri;
            EXPECT_FALSE(use_rsa ? xd::verify_detached(sig, other_bytes, rsa.public_key()).has_value()
                                 : xd::verify_detached(sig, other_bytes, ec.public_key()).has_value());
        }
    }
    std::printf("[ JDK XML Signature ] detached: %zu runs, %zu dropped queries\n", j.runs, j.dropped);
    EXPECT_EQ(j.dropped, 0u) << "java past its cap of 120 s";
}
#endif

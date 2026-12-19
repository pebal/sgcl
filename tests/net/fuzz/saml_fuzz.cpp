//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// SAML 2.0 (net::saml) on any bytes; the first byte picks what the rest is,
// the next two are a position:
//   0  a Response as the ACS takes it (base64 of the bytes): read, and,
//      unsigned by the IdP's key, never accepted
//   1  a signature wrapping hunt: an assertion of alice signed with the
//      IdP's key (P-256, fixed) in a Response, the bytes of the input
//      spliced into the signed document at the position; accepted only
//      as the signed assertion — its id and alice, never anything the
//      splice put there
//   2  the IdP's metadata, read
//   3  a query of HTTP-Redirect: read once (one message of one of the
//      two names), the signature over it checked, the message inflated
// Everything the module reads is a malloc'd block of exactly the bytes or
// their base64 (the XML goes through encoding::xml and crypto::xmldsig,
// whose own harnesses read them so). Built with libFuzzer
// (tests/fuzz/run.sh tests/net/fuzz/saml_fuzz.cpp) or replayed by the
// library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/saml.h>
#include <src/net/saml_state.h>
#include <tests/expected_access.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace saml = sgcl::net::saml;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    crypto::p256::private_key key() {
        std::string scalar(32, '\x11');
        return crypto::p256::private_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(scalar.data()), scalar.size())).value();
    }

    // The IdP's certificate, made once and kept as bytes (a handle is never
    // kept in a static)
    const std::string& certificate_der() {
        static const std::string der = [] {
            crypto::x509::certificate_template t;
            t.common_name = "idp.example.com";
            t.not_after = time::datetime::from_unix(4102444800, time::zone::utc());
            auto c = value_of(crypto::x509::create_certificate(t, key()));
            return std::string(reinterpret_cast<const char*>(c.raw().data()), c.raw().size());
        }();
        return der;
    }

    saml::config config() {
        saml::config c;
        c.entity_id = "https://sp.example.com";
        c.acs_url = "https://sp.example.com/acs";
        c.slo_url = "https://sp.example.com/slo";
        c.idp.entity_id = "https://idp.example.com";
        c.idp.sso_redirect_url = "https://idp.example.com/sso";
        c.idp.slo_redirect_url = "https://idp.example.com/slo";
        const std::string& der = certificate_der();
        c.idp.signing.push_back(crypto::x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(der.data()), der.size())).value());
        c.clock_skew = 100000 * hour;   // the fixed times of the template stay valid
        return c;
    }

    std::string b64(std::string_view s) {
        return std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())).as_string_view());
    }

    const char* const Assertion =
        "<saml:Assertion xmlns:saml=\"urn:oasis:names:tc:SAML:2.0:assertion\" ID=\"_a1\" Version=\"2.0\" IssueInstant=\"2026-01-01T00:00:00Z\">"
        "<saml:Issuer>https://idp.example.com</saml:Issuer><saml:Subject><saml:NameID>alice</saml:NameID>"
        "<saml:SubjectConfirmation Method=\"urn:oasis:names:tc:SAML:2.0:cm:bearer\"><saml:SubjectConfirmationData Recipient=\"https://sp.example.com/acs\""
        " NotOnOrAfter=\"2026-01-01T00:05:00Z\"/></saml:SubjectConfirmation></saml:Subject><saml:Conditions NotBefore=\"2025-12-31T23:59:00Z\""
        " NotOnOrAfter=\"2026-01-01T00:05:00Z\"><saml:AudienceRestriction><saml:Audience>https://sp.example.com</saml:Audience></saml:AudienceRestriction>"
        "</saml:Conditions><saml:AuthnStatement AuthnInstant=\"2026-01-01T00:00:00Z\" SessionIndex=\"_s\"/></saml:Assertion>";

    // The signed Response, made once per process (plain bytes)
    const std::string& signed_response() {
        static const std::string doc = [] {
            crypto::xmldsig::sign_options o;
            o.id = "_a1";
            o.insert_after = "Issuer";
            auto a = crypto::xmldsig::sign_enveloped(string(Assertion), key(), o).value();
            return "<samlp:Response xmlns:samlp=\"urn:oasis:names:tc:SAML:2.0:protocol\" ID=\"_r\" Version=\"2.0\" IssueInstant=\"2026-01-01T00:00:00Z\""
                   " Destination=\"https://sp.example.com/acs\"><samlp:Status><samlp:StatusCode Value=\"urn:oasis:names:tc:SAML:2.0:status:Success\"/>"
                   "</samlp:Status>" +
                   std::string(a.as_string_view()) + "</samlp:Response>";
        }();
        return doc;
    }

    void response(std::string_view text) {
        saml::service_provider sp(config());
        sgcl_fuzz::exact in(b64(text));
        auto r = sp.accept(string(in.view()));
        check(!r);
    }

    void wrapping(std::string_view text, size_t position) {
        const std::string& good = signed_response();
        std::string doc = good;
        doc.insert(position % (doc.size() + 1), text);
        saml::service_provider sp(config());
        sgcl_fuzz::exact in(b64(doc));
        auto r = sp.accept(string(in.view()));
        if (text.empty()) {
            check(r.has_value());   // the template itself is taken
        }
        if (r) {
            check(r->id == "_a1" && r->name_id == "alice" && r->session_index == "_s");
        }
    }

    void metadata(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto p = saml::identity_provider::parse(string(in.view()));
        if (p) {
            check(!p->entity_id.empty() && !p->signing.empty());
        } else {
            check(p.error().code() == net::errc::malformed_saml);
        }
    }

    void redirect(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto c = config();
        auto ok = saml::detail::check_redirect_signature(in.view(), c.idp, true);
        check(!ok);   // nothing but the IdP's key signs
        // read once: a query taken has one message, of one of the two
        // names, its item starting with that name
        auto q = saml::detail::redirect_query_of(in.view());
        if (q) {
            check(q->field == "SAMLRequest" || q->field == "SAMLResponse");
            check(q->message.substr(0, q->field.size()) == q->field);
        }
        (void)saml::detail::inflated(in.view());
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    size_t position = size_t(data[1]) << 8 | data[2];
    std::string_view text(reinterpret_cast<const char*>(data + 3), size - 3);
    switch (data[0] % 4) {
        case 0: response(text); break;
        case 1: wrapping(text, position); break;
        case 2: metadata(text); break;
        case 3: redirect(text); break;
    }
    return 0;
}

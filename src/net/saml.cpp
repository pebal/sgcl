//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/saml.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/error.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>
#include <src/crypto/detail/key_gate.h>

#include <sgcl/net/saml.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/compress/flate.h>
#include <src/net/tls_state.h>
#include <src/net/saml_state.h>
#include <map>
#include <memory>
#include <mutex>
#include <src/net/detail/url_text.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::saml {
    auto assertion::attribute(string_view name) const -> vector<string> {
        for (auto& a : attributes) {
            if (a.first == name) {
                return a.second;
            }
        }
        return vector<string>();
    }

    replay_cache::replay_cache(size_t capacity)
    : _s(make_tracked<detail::ReplayState>(capacity ? capacity : 1)) {
    }

    size_t replay_cache::size() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->seen.size();
    }

    void replay_cache::clear() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        _s->clear();
    }

    namespace detail {
        optional<int64_t> time_of(std::string_view s) {
            if (s.empty()) {
                return nullopt;
            }
            auto t = time::datetime::parse(string(s), time::rfc3339);
            if (!t) {
                return nullopt;
            }
            return t->unix_seconds();
        }

        expected<std::string, io::error> unbase64(std::string_view s) {
            if (s.size() > 2 * MaxMessage) {
                return unexpected(malformed("a message past 1 MB"));
            }
            std::string clean;
            clean.reserve(s.size());
            for (char c : s) {
                if (c != ' ' && c != '\r' && c != '\n' && c != '\t') {
                    clean += c;
                }
            }
            auto d = b64().decode(string(clean));
            if (!d) {
                return unexpected(malformed("not base64"));
            }
            return std::string(reinterpret_cast<const char*>(d->data()), d->size());
        }

        expected<std::string, io::error> inflated(std::string_view b) {
            auto raw = unbase64(b);
            if (!raw) {
                return unexpected(raw.error());
            }
            compress::limits l;
            l.max_size = MaxMessage;
            auto z = compress::flate::decompress(span<const byte>(reinterpret_cast<const byte*>(raw->data()), raw->size()), l);
            if (!z) {
                return unexpected(malformed("a SAMLRequest or SAMLResponse that does not inflate"));
            }
            return std::string(reinterpret_cast<const char*>(z->data()), z->size());
        }

        SpKey sp_key(const net::tls::detail::IdentityState& st) noexcept {
            SpKey k;
            if (st.key && st.key->rsa) {
                k.rsa = &*st.key->rsa;
            } else if (st.key && st.key->p256) {
                k.p256 = &*st.key->p256;
            }
            return k;
        }

        bool sp_signs(const optional<net::tls::identity>& id) noexcept {
            if (!id) {
                return false;
            }
            const auto& chain = net::tls::detail::IdentityAccess::state(*id).certificates;
            if (chain.empty()) {
                return false;
            }
            const auto kind = chain[0].public_key().kind();
            return kind == crypto::x509::key_kind::rsa || kind == crypto::x509::key_kind::p256;
        }

        io::error sp_closed() noexcept {
            return io::error(io::errc::closed, "saml", string("the service provider's identity is closed"));
        }

        expected<std::string, io::error> signed_enveloped(std::string xml, std::string_view id, const optional<net::tls::identity>& identity) {
            if (!identity) {
                return xml;
            }
            const auto& st = net::tls::detail::IdentityAccess::state(*identity);
            const crypto::detail::KeyUse<const net::tls::detail::IdentityState> use(st);
            if (!use) {
                return unexpected(sp_closed());
            }
            SpKey k = sp_key(st);
            if (!k) {
                return xml;
            }
            crypto::xmldsig::sign_options so;
            so.id = string(id);
            so.insert_after = string("Issuer");
            const auto& chain = st.certificates;
            if (!chain.empty()) {
                so.certificate = chain[0];
            }
            auto signed_xml = k.rsa ? crypto::xmldsig::sign_enveloped(string(xml), *k.rsa, so) : crypto::xmldsig::sign_enveloped(string(xml), *k.p256, so);
            return signed_xml ? std::string(signed_xml->as_string_view()) : xml;
        }

        expected<std::string, io::error> redirect_query(std::string_view field, std::string_view xml, std::string_view relay_state,
                                                        const optional<net::tls::identity>& identity) {
            std::string qs = std::string(field) + "=" + url_encoded(deflated64(xml));
            if (!relay_state.empty()) {
                qs += "&RelayState=" + url_encoded(relay_state);
            }
            if (!identity) {
                return qs;
            }
            const auto& st = net::tls::detail::IdentityAccess::state(*identity);
            const crypto::detail::KeyUse<const net::tls::detail::IdentityState> use(st);
            if (!use) {
                return unexpected(sp_closed());
            }
            SpKey k = sp_key(st);
            if (k) {
                qs += "&SigAlg=" + url_encoded(k.rsa ? RsaSha256 : EcdsaSha256);
                span<const byte> m(reinterpret_cast<const byte*>(qs.data()), qs.size());
                std::string sig64;
                if (k.rsa) {
                    auto sig = k.rsa->sign(crypto::hash_id::sha256, m);
                    sig64 = std::string(b64().encode(span<const byte>(sig)).as_string_view());
                } else {
                    auto sig = k.p256->sign_digest_raw(crypto::sha256::of(m));
                    sig64 = std::string(b64().encode(span<const byte>(sig)).as_string_view());
                }
                qs += "&Signature=" + url_encoded(sig64);
            }
            return qs;
        }

        std::string or_throw(expected<std::string, io::error> r) {
            if (!r) {
                throw std::logic_error(std::string(r.error().message().as_string_view()));
            }
            return std::move(*r);
        }

        std::string with_query(std::string_view url, std::string_view qs) {
            std::string out(url);
            out += url.find('?') == std::string_view::npos ? '?' : '&';
            out += qs;
            return out;
        }

        std::string post_form(std::string_view url, std::string_view field, std::string_view value, std::string_view relay_state) {
            std::string h = "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Signing in</title></head><body onload=\"document.forms[0].submit()\">";
            h += "<form method=\"post\" action=\"";
            escape(h, url);
            h += "\"><input type=\"hidden\" name=\"";
            h += field;
            h += "\" value=\"";
            escape(h, value);
            h += "\"/>";
            if (!relay_state.empty()) {
                h += "<input type=\"hidden\" name=\"RelayState\" value=\"";
                escape(h, relay_state);
                h += "\"/>";
            }
            h += "<noscript><p>JavaScript is off: press Continue.</p><input type=\"submit\" value=\"Continue\"/></noscript></form></body></html>";
            return h;
        }

        std::string form_decoded(std::string_view s) {
            std::string plus(s);
            for (char& c : plus) {
                c = c == '+' ? ' ' : c;
            }
            return sigv4::detail::percent_decoded(plus);
        }

        expected<RedirectQuery, io::error> redirect_query_of(std::string_view raw) {
            static constexpr std::string_view Names[] = {"SAMLRequest", "SAMLResponse", "RelayState", "SigAlg", "Signature"};
            RedirectQuery q;
            std::string_view* slots[] = {&q.message, &q.message, &q.relay, &q.alg, &q.signature};
            size_t at = 0;
            while (at < raw.size()) {
                size_t amp = raw.find('&', at);
                std::string_view item = raw.substr(at, amp == std::string_view::npos ? std::string_view::npos : amp - at);
                at = amp == std::string_view::npos ? raw.size() : amp + 1;
                std::string_view n = item.substr(0, item.find('='));
                std::string decoded;
                if (n.find('%') != std::string_view::npos) {
                    decoded = sigv4::detail::percent_decoded(n);
                }
                for (size_t i = 0; i < std::size(Names); ++i) {
                    if (!decoded.empty() && decoded == Names[i]) {
                        return unexpected(rejected("a parameter of SAML whose name is written with an escape"));
                    }
                    if (n != Names[i]) {
                        continue;
                    }
                    if (!slots[i]->empty()) {
                        return unexpected(rejected(i < 2 ? "a query of more than one SAMLRequest or SAMLResponse" : "a parameter of SAML given twice"));
                    }
                    *slots[i] = item;
                    if (i < 2) {
                        q.field = Names[i];
                    }
                }
            }
            if (q.message.empty()) {
                return unexpected(malformed("a query without SAMLRequest or SAMLResponse"));
            }
            return q;
        }

        expected<void, io::error> check_redirect_signature(const RedirectQuery& q, const identity_provider& idp, bool required) {
            if (q.signature.empty()) {
                if (required) {
                    return unexpected(rejected("an unsigned message where a signature is required"));
                }
                return expected<void, io::error>();
            }
            if (q.alg.empty()) {
                return unexpected(rejected("a Signature without SigAlg"));
            }
            std::string signed_part(q.message);
            if (!q.relay.empty()) {
                signed_part += '&';
                signed_part += q.relay;
            }
            signed_part += '&';
            signed_part += q.alg;
            std::string alg_value = sigv4::detail::percent_decoded(RedirectQuery::value(q.alg));
            if (alg_value != RsaSha256 && alg_value != EcdsaSha256) {
                return unexpected(rejected("a SigAlg other than rsa-sha256 and ecdsa-sha256"));
            }
            auto sig_bytes = unbase64(sigv4::detail::percent_decoded(RedirectQuery::value(q.signature)));
            if (!sig_bytes) {
                return unexpected(sig_bytes.error());
            }
            span<const byte> m(reinterpret_cast<const byte*>(signed_part.data()), signed_part.size());
            span<const byte> s(reinterpret_cast<const byte*>(sig_bytes->data()), sig_bytes->size());
            for (auto& cert : idp.signing) {
                const auto& k = cert.public_key();
                if (alg_value == RsaSha256 && k.kind() == crypto::x509::key_kind::rsa) {
                    if (k.rsa().verify(crypto::hash_id::sha256, m, s)) {
                        return expected<void, io::error>();
                    }
                } else if (alg_value == EcdsaSha256 && k.kind() == crypto::x509::key_kind::p256) {
                    if (k.p256().verify_digest_raw(crypto::sha256::of(m), s)) {
                        return expected<void, io::error>();
                    }
                }
            }
            return unexpected(rejected("the signature of the redirect does not verify under the IdP's certificates"));
        }

        expected<void, io::error> check_redirect_signature(std::string_view raw_query, const identity_provider& idp, bool required) {
            auto q = redirect_query_of(raw_query);
            if (!q) {
                return unexpected(q.error());
            }
            return check_redirect_signature(*q, idp, required);
        }

        optional<crypto::xmldsig::verified> verified_by(const std::string& xml, const identity_provider& idp, const std::string& signature_of) {
            crypto::xmldsig::verify_options o;
            o.signature_of = string(signature_of);
            for (auto& cert : idp.signing) {
                auto v = crypto::xmldsig::verify(string(xml), cert, o);
                if (v && !v->references.empty()) {
                    return std::move(*v);
                }
            }
            return nullopt;
        }

        bool among(const vector<string>& ids, std::string_view id) {
            for (auto& i : ids) {
                if (i.as_string_view() == id) {
                    return true;
                }
            }
            return false;
        }

        expected<void, io::error> success(const encoding::xml& response) {
            auto status = child(response, NsProtocol, "Status");
            auto code = child(status, NsProtocol, "StatusCode");
            std::string value = attr(code, "Value");
            if (value == StatusSuccess) {
                return expected<void, io::error>();
            }
            std::string why = "status " + value;
            auto sub = child(code, NsProtocol, "StatusCode");
            if (sub.exists()) {
                why += " / " + attr(sub, "Value");
            }
            auto msg = child(status, NsProtocol, "StatusMessage");
            if (msg.exists()) {
                why += ": " + text(msg);
            }
            return unexpected(rejected(why));
        }
    }

    expected<identity_provider, io::error> identity_provider::parse(string_view metadata_xml) {
        using namespace detail;
        auto doc = encoding::xml::parse(metadata_xml);
        if (!doc) {
            return unexpected(malformed("metadata that is not XML"));
        }
        encoding::xml entity;
        if (is(*doc, NsMetadata, "EntityDescriptor")) {
            entity = *doc;
        } else if (is(*doc, NsMetadata, "EntitiesDescriptor")) {
            for (auto e : doc->children(string(q(NsMetadata, "EntityDescriptor")))) {
                if (child(e, NsMetadata, "IDPSSODescriptor").exists()) {
                    entity = e;
                    break;
                }
            }
        }
        auto idp_desc = entity.exists() ? child(entity, NsMetadata, "IDPSSODescriptor") : encoding::xml();
        if (!idp_desc.exists()) {
            return unexpected(malformed("metadata without an IDPSSODescriptor"));
        }
        identity_provider p;
        p.entity_id = string(attr(entity, "entityID"));
        p.want_requests_signed = attr(idp_desc, "WantAuthnRequestsSigned") == "true";
        for (auto& c : idp_desc.children()) {
            if (!c.is_element() || c.namespace_uri().as_string_view() != NsMetadata) {
                continue;
            }
            std::string n(c.local_name().as_string_view());
            std::string binding = attr(c, "Binding"), location = attr(c, "Location");
            if (n == "SingleSignOnService") {
                if (binding == BindingRedirect && p.sso_redirect_url.empty()) {
                    p.sso_redirect_url = string(location);
                } else if (binding == BindingPost && p.sso_post_url.empty()) {
                    p.sso_post_url = string(location);
                }
            } else if (n == "SingleLogoutService") {
                if (binding == BindingRedirect && p.slo_redirect_url.empty()) {
                    p.slo_redirect_url = string(location);
                } else if (binding == BindingPost && p.slo_post_url.empty()) {
                    p.slo_post_url = string(location);
                }
            } else if (n == "KeyDescriptor") {
                std::string use = attr(c, "use");
                if (!use.empty() && use != "signing") {
                    continue;
                }
                auto data = child(child(child(c, NsDsig, "KeyInfo"), NsDsig, "X509Data"), NsDsig, "X509Certificate");
                auto der = unbase64(text(data));
                if (!der) {
                    continue;
                }
                auto cert = crypto::x509::certificate::parse(span<const byte>(reinterpret_cast<const byte*>(der->data()), der->size()));
                if (cert) {
                    p.signing.push_back(std::move(*cert));
                }
            }
        }
        if (p.entity_id.empty() || (p.sso_redirect_url.empty() && p.sso_post_url.empty())) {
            return unexpected(malformed("metadata without an entityID or a SingleSignOnService"));
        }
        if (p.signing.empty()) {
            return unexpected(malformed("metadata without a signing certificate"));
        }
        return p;
    }

    async::task<expected<identity_provider, io::error>> identity_provider::async_fetch(string url, net::http::client c) noexcept {
        auto res = co_await c.async_get(url);
        if (!res) {
            co_return unexpected(res.error());
        }
        if (!res->ok()) {
            res->close();
            co_return unexpected(net::detail::net_error(net::errc::http_status, "saml metadata", net::detail::url_in_message(url)));
        }
        auto body = co_await io::async_read_all(io::limit_reader(res->body(), 8 << 20));
        if (!body) {
            co_return unexpected(body.error());
        }
        co_return identity_provider::parse(std::string_view(reinterpret_cast<const char*>(body->data()), body->size()));   // read where the body lies, no copy
    }

    service_provider::service_provider(const config& c, optional<replay_cache> replays)
    : _s(make_tracked<detail::SpState>(c, replays ? *replays : replay_cache())) {
        if (c.identity) {
            const auto& st = net::tls::detail::IdentityAccess::state(*c.identity);
            const crypto::detail::KeyUse<const net::tls::detail::IdentityState> use(st);
            if (!use) {
                throw invalid_argument("saml::service_provider: the identity is closed");
            }
            if (!detail::sp_key(st)) {
                throw invalid_argument("saml::service_provider: the identity's key is neither RSA nor P-256");
            }
        }
    }

    auto service_provider::metadata() const -> string {
        using namespace detail;
        const config& c = _s->cfg;
        std::string m = "<md:EntityDescriptor xmlns:md=\"" + std::string(NsMetadata) + "\" entityID=\"" + escaped(c.entity_id.as_string_view()) + "\">";
        m += "<md:SPSSODescriptor AuthnRequestsSigned=\"";
        m += sp_signs(c.identity) ? "true" : "false";
        m += "\" WantAssertionsSigned=\"";
        m += c.want_assertions_signed ? "true" : "false";
        m += "\" protocolSupportEnumeration=\"" + std::string(NsProtocol) + "\">";
        if (c.identity && !net::tls::detail::IdentityAccess::state(*c.identity).certificates.empty()) {
            auto der = net::tls::detail::IdentityAccess::state(*c.identity).certificates[0].raw();
            m += "<md:KeyDescriptor use=\"signing\"><ds:KeyInfo xmlns:ds=\"" + std::string(NsDsig) + "\"><ds:X509Data><ds:X509Certificate>";
            m += b64().encode(der).as_string_view();
            m += "</ds:X509Certificate></ds:X509Data></ds:KeyInfo></md:KeyDescriptor>";
        }
        if (!c.slo_url.empty()) {
            m += "<md:SingleLogoutService Binding=\"" + std::string(BindingRedirect) + "\" Location=\"" + escaped(c.slo_url.as_string_view()) + "\"/>";
        }
        if (!c.name_id_format.empty()) {
            m += "<md:NameIDFormat>" + escaped(c.name_id_format.as_string_view()) + "</md:NameIDFormat>";
        }
        m += "<md:AssertionConsumerService Binding=\"" + std::string(BindingPost) + "\" Location=\"" + escaped(c.acs_url.as_string_view()) + "\" index=\"0\" isDefault=\"true\"/>";
        m += "</md:SPSSODescriptor></md:EntityDescriptor>";
        return string(m);
    }

    auto service_provider::login(string_view relay_state) const -> outgoing {
        if (_s->cfg.idp.sso_redirect_url.empty()) {
            return login_post(relay_state);
        }
        std::string id = detail::new_id();
        std::string xml = _authn_request(id, _s->cfg.idp.sso_redirect_url.as_string_view());
        outgoing o;
        o.request_id = string(id);
        o.url = string(detail::with_query(_s->cfg.idp.sso_redirect_url.as_string_view(), detail::or_throw(detail::redirect_query("SAMLRequest", xml, relay_state, _s->cfg.identity))));
        return o;
    }

    auto service_provider::login_post(string_view relay_state) const -> outgoing {
        std::string id = detail::new_id();
        std::string_view to = _s->cfg.idp.sso_post_url.empty() ? _s->cfg.idp.sso_redirect_url.as_string_view() : _s->cfg.idp.sso_post_url.as_string_view();
        std::string xml = _authn_request(id, to);
        xml = detail::or_throw(detail::signed_enveloped(std::move(xml), id, _s->cfg.identity));
        outgoing o;
        o.request_id = string(id);
        o.url = string(to);
        o.form_html = string(detail::post_form(to, "SAMLRequest", detail::b64().encode(span<const byte>(reinterpret_cast<const byte*>(xml.data()), xml.size())).as_string_view(), relay_state));
        return o;
    }

    auto service_provider::accept(string_view saml_response, const string& relay_state, const vector<string>& request_ids) const -> expected<assertion, io::error> {
        return _accept(*_s, saml_response, relay_state, request_ids, time::now().unix_seconds());
    }

    auto service_provider::logout(string_view name_id, string_view session_index, string_view relay_state) const -> outgoing {
        using namespace detail;
        const config& c = _s->cfg;
        std::string id = new_id();
        std::string_view to = c.idp.slo_redirect_url.empty() ? c.idp.slo_post_url.as_string_view() : c.idp.slo_redirect_url.as_string_view();
        std::string x = "<samlp:LogoutRequest xmlns:samlp=\"" + std::string(NsProtocol) + "\" xmlns:saml=\"" + std::string(NsAssertion) + "\" ID=\"" + id +
                        "\" Version=\"2.0\" IssueInstant=\"" + instant(time::now()) + "\" Destination=\"" + escaped(to) + "\"><saml:Issuer>" + escaped(c.entity_id.as_string_view()) +
                        "</saml:Issuer><saml:NameID>" + escaped(name_id) + "</saml:NameID>";
        if (!session_index.empty()) {
            x += "<samlp:SessionIndex>" + escaped(session_index) + "</samlp:SessionIndex>";
        }
        x += "</samlp:LogoutRequest>";
        outgoing o;
        o.request_id = string(id);
        if (c.idp.slo_redirect_url.empty()) {
            // an endpoint of HTTP-POST alone reads no message of the Redirect binding (Bindings §3.4, §3.5): the form,
            // as login_post's
            x = or_throw(signed_enveloped(std::move(x), id, c.identity));
            o.url = string(to);
            o.form_html = string(post_form(to, "SAMLRequest", b64().encode(span<const byte>(reinterpret_cast<const byte*>(x.data()), x.size())).as_string_view(), relay_state));
            return o;
        }
        o.url = string(with_query(to, or_throw(redirect_query("SAMLRequest", x, relay_state, c.identity))));
        return o;
    }

    auto service_provider::settings() const noexcept -> const config& {
        return _s->cfg;
    }

    auto service_provider::_authn_request(std::string_view id, std::string_view destination) const -> std::string {
        using namespace detail;
        const config& c = _s->cfg;
        std::string x = "<samlp:AuthnRequest xmlns:samlp=\"" + std::string(NsProtocol) + "\" xmlns:saml=\"" + std::string(NsAssertion) + "\" ID=\"" + std::string(id) +
                        "\" Version=\"2.0\" IssueInstant=\"" + instant(time::now()) + "\" Destination=\"" + escaped(destination) + "\" AssertionConsumerServiceURL=\"" +
                        escaped(c.acs_url.as_string_view()) + "\" ProtocolBinding=\"" + std::string(BindingPost) + "\"";
        if (c.force_authn) {
            x += " ForceAuthn=\"true\"";
        }
        x += "><saml:Issuer>" + escaped(c.entity_id.as_string_view()) + "</saml:Issuer>";
        if (!c.name_id_format.empty()) {
            x += "<samlp:NameIDPolicy Format=\"" + escaped(c.name_id_format.as_string_view()) + "\" AllowCreate=\"true\"/>";
        }
        x += "</samlp:AuthnRequest>";
        return x;
    }

    auto service_provider::_accept(detail::SpState& s, std::string_view b64response, const string& relay_state, const vector<string>& request_ids, int64_t now) -> expected<assertion, io::error> {
        using namespace detail;
        const config& c = s.cfg;
        const int64_t skew = c.clock_skew.milliseconds() / 1000;
        auto xml = unbase64(b64response);
        if (!xml) {
            return unexpected(xml.error());
        }
        if (xml->size() > MaxMessage) {
            return unexpected(malformed("a message past 1 MB"));
        }
        auto doc = encoding::xml::parse(string(*xml), {.keep_whitespace = true});
        if (!doc || !is(*doc, NsProtocol, "Response")) {
            return unexpected(malformed("not a samlp:Response"));
        }
        if (child(*doc, NsAssertion, "EncryptedAssertion").exists()) {
            return unexpected(net_error(net::errc::saml_rejected, "saml", string("an EncryptedAssertion: XML Encryption is not supported; ask the IdP for a signed, unencrypted assertion")));
        }
        // the signatures: of the Response (the document element's), of its assertion
        vector<encoding::xml> assertions;
        for (auto a : doc->children(string(q(NsAssertion, "Assertion")))) {
            assertions.push_back(a);
        }
        if (assertions.size() != 1) {
            return unexpected(rejected(assertions.empty() ? "a Response without an Assertion" : "a Response of more than one Assertion"));
        }
        optional<crypto::xmldsig::verified> response_signed;
        if (has_signature(*doc)) {
            response_signed = verified_by(*xml, c.idp, "");
            if (!response_signed) {
                return unexpected(rejected("the Response's signature does not verify under the IdP's certificates"));
            }
            // its one Reference is the document element itself (as a
            // logout message's): a signature over another node leaves
            // the Response's own content unsigned
            if (response_signed->references.size() != 1 || !(response_signed->references[0] == response_signed->document)) {
                return unexpected(rejected("a Response signature that does not cover the whole Response"));
            }
        }
        optional<crypto::xmldsig::verified> assertion_signed;
        if (has_signature(assertions[0])) {
            std::string aid = attr(assertions[0], "ID");
            if (aid.empty()) {
                return unexpected(rejected("a signed Assertion without an ID"));
            }
            assertion_signed = verified_by(*xml, c.idp, aid);
            if (!assertion_signed) {
                return unexpected(rejected("the Assertion's signature does not verify under the IdP's certificates"));
            }
        }
        if (!response_signed && !assertion_signed) {
            return unexpected(rejected("neither the Response nor the Assertion is signed"));
        }
        if (c.want_assertions_signed && !assertion_signed) {
            return unexpected(rejected("the Assertion is not signed"));
        }
        // from here, only signed nodes
        encoding::xml response = response_signed ? response_signed->references[0] : *doc;
        encoding::xml a;
        if (assertion_signed) {
            a = assertion_signed->references[0];
        } else {
            vector<encoding::xml> inside;
            for (auto x : response.children(string(q(NsAssertion, "Assertion")))) {
                inside.push_back(x);
            }
            if (inside.size() != 1) {
                return unexpected(rejected("the signed Response does not hold exactly one Assertion"));
            }
            a = inside[0];
        }
        if (!is(a, NsAssertion, "Assertion")) {
            return unexpected(rejected("the signature covers no Assertion"));
        }
        // the Response
        if (auto st = success(response); !st) {
            return unexpected(st.error());
        }
        std::string resp_issuer = text(child(response, NsAssertion, "Issuer"));
        if (!resp_issuer.empty() && resp_issuer != c.idp.entity_id.as_string_view()) {
            return unexpected(rejected("the Response's Issuer is not the IdP's"));
        }
        // a signed Response names where it was sent (Bindings §3.5.5.2)
        std::string destination = attr(response, "Destination");
        if (destination.empty() && response_signed) {
            return unexpected(rejected("a signed Response without Destination"));
        }
        if (!destination.empty() && destination != c.acs_url.as_string_view()) {
            return unexpected(rejected("the Response's Destination is not the ACS"));
        }
        std::string in_response_to = attr(response, "InResponseTo");
        if (!in_response_to.empty() && !among(request_ids, in_response_to)) {
            return unexpected(rejected("InResponseTo is not among the requests"));
        }
        if (in_response_to.empty() && !request_ids.empty()) {
            return unexpected(rejected("an unsolicited Response where a request was sent"));
        }
        // the Assertion
        if (attr(a, "Version") != "2.0") {
            return unexpected(rejected("an Assertion of another Version"));
        }
        if (text(child(a, NsAssertion, "Issuer")) != c.idp.entity_id.as_string_view()) {
            return unexpected(rejected("the Assertion's Issuer is not the IdP's"));
        }
        // the Conditions, with an AudienceRestriction naming the SP: an
        // assertion of bearer confirmation has one (Profiles §4.1.4.2)
        auto conditions = child(a, NsAssertion, "Conditions");
        int64_t expires = now + 3600;
        if (!child(conditions, NsAssertion, "AudienceRestriction").exists()) {
            return unexpected(rejected("an Assertion without an AudienceRestriction of the SP"));
        }
        if (auto nb = time_of(attr(conditions, "NotBefore")); nb && now + skew < *nb) {
            return unexpected(rejected("the Assertion is not yet valid (NotBefore)"));
        }
        if (auto na = time_of(attr(conditions, "NotOnOrAfter"))) {
            if (now - skew >= *na) {
                return unexpected(rejected("the Assertion has expired (NotOnOrAfter)"));
            }
            expires = *na + skew;
        }
        for (auto ar : conditions.children(string(q(NsAssertion, "AudienceRestriction")))) {
            bool ours = false;
            for (auto au : ar.children(string(q(NsAssertion, "Audience")))) {
                ours |= text(au) == c.entity_id.as_string_view();
            }
            if (!ours) {
                return unexpected(rejected("an AudienceRestriction without the SP"));
            }
        }
        // whom it names: a NameID of some text (an EncryptedID or a
        // BaseID is not read, and an empty name would sign in as "")
        auto subject = child(a, NsAssertion, "Subject");
        auto name_id = child(subject, NsAssertion, "NameID");
        if (text(name_id).empty()) {
            return unexpected(rejected("an Assertion without a NameID (an EncryptedID or a BaseID is not supported)"));
        }
        bool confirmed = false;
        std::string why = "no bearer SubjectConfirmation";
        for (auto sc : subject.children(string(q(NsAssertion, "SubjectConfirmation")))) {
            if (attr(sc, "Method") != Bearer) {
                continue;
            }
            auto d = child(sc, NsAssertion, "SubjectConfirmationData");
            std::string recipient = attr(d, "Recipient");
            if (recipient != c.acs_url.as_string_view()) {
                why = "a SubjectConfirmationData of another Recipient";
                continue;
            }
            auto na = time_of(attr(d, "NotOnOrAfter"));
            if (!na || now - skew >= *na) {
                why = "a SubjectConfirmationData expired or without NotOnOrAfter";
                continue;
            }
            if (auto nb = time_of(attr(d, "NotBefore")); nb && now + skew < *nb) {
                why = "a SubjectConfirmationData not yet valid";
                continue;
            }
            std::string irt = attr(d, "InResponseTo");
            if (!irt.empty() ? !among(request_ids, irt) : !request_ids.empty()) {
                why = "a SubjectConfirmationData answering another request";
                continue;
            }
            expires = std::min(expires, *na + skew);
            confirmed = true;
            break;
        }
        if (!confirmed) {
            return unexpected(rejected(why));
        }
        assertion out;
        out.id = string(attr(a, "ID"));
        out.issuer = c.idp.entity_id;
        out.name_id = string(text(name_id));
        out.name_id_format = string(attr(name_id, "Format"));
        out.in_response_to = string(in_response_to);
        out.relay_state = relay_state;
        out.signed_node = a;
        auto authn = child(a, NsAssertion, "AuthnStatement");
        if (authn.exists()) {
            out.session_index = string(attr(authn, "SessionIndex"));
            if (auto t = time_of(attr(authn, "AuthnInstant"))) {
                out.authn_instant = time::datetime::from_unix(*t, time::zone::utc());
            }
            if (auto t = time_of(attr(authn, "SessionNotOnOrAfter"))) {
                if (now - skew >= *t) {
                    return unexpected(rejected("the session has ended (SessionNotOnOrAfter)"));
                }
                out.session_not_on_or_after = time::datetime::from_unix(*t, time::zone::utc());
            }
            out.authn_context = string(text(child(child(authn, NsAssertion, "AuthnContext"), NsAssertion, "AuthnContextClassRef")));
        }
        for (auto st : a.children(string(q(NsAssertion, "AttributeStatement")))) {
            for (auto at : st.children(string(q(NsAssertion, "Attribute")))) {
                vector<string> values;
                for (auto v : at.children(string(q(NsAssertion, "AttributeValue")))) {
                    values.push_back(string(text(v)));
                }
                std::string name = attr(at, "Name");
                std::string friendly = attr(at, "FriendlyName");
                out.attributes.push_back({string(name), values});
                if (!friendly.empty() && friendly != name) {
                    out.attributes.push_back({string(friendly), values});
                }
            }
        }
        // the replay (§4.1.4.5): the assertion's id once
        if (out.id.empty()) {
            return unexpected(rejected("the Assertion was taken before (replay)"));
        }
        switch (ReplayAccess::state(s.replays).take(std::string(out.id.as_string_view()), expires, now)) {
            case ReplayTake::taken: break;
            case ReplayTake::seen: return unexpected(rejected("the Assertion was taken before (replay)"));
            case ReplayTake::full: return unexpected(replay_cache_full("the replay cache is full: the Assertion is refused, no id it holds leaves before it expires"));
        }
        return out;
    }

    auto service_provider::_co_accept(tracked_ptr<detail::SpState> s, net::http::request req, vector<string> ids) noexcept -> async::task<expected<assertion, io::error>> {
        auto form = co_await req.async_form();
        if (!form) {
            co_return unexpected(form.error());
        }
        string response = form->get("SAMLResponse");
        if (response.empty()) {
            co_return unexpected(detail::malformed("a request without SAMLResponse"));
        }
        co_return _accept(*s, response.as_string_view(), form->get("RelayState"), ids, time::now().unix_seconds());
    }

    auto service_provider::_incoming(tracked_ptr<detail::SpState> s, net::http::request req, const char* field) noexcept -> async::task<expected<Incoming, io::error>> {
        using namespace detail;
        Incoming in;
        if (req.method().as_string_view() == "POST") {
            auto form = co_await req.async_form();
            if (!form) {
                co_return unexpected(form.error());
            }
            auto x = unbase64(form->get(string(field)).as_string_view());
            if (!x) {
                co_return unexpected(x.error());
            }
            // the cap _accept and the redirect's inflation hold to, before
            // the parse and a verification per IdP certificate
            if (x->size() > MaxMessage) {
                co_return unexpected(malformed("a message past 1 MB"));
            }
            in.relay_state = form->get("RelayState");
            in.post = true;
            if (x->empty()) {
                co_return unexpected(malformed(std::string_view(field) == "SAMLRequest" ? "a request without SAMLRequest" : "a request without SAMLResponse"));
            }
            if (!encoding::xml::parse(string(*x))) {
                co_return unexpected(malformed("not XML"));
            }
            auto v = verified_by(*x, s->cfg.idp, "");
            if (!v) {
                co_return unexpected(rejected("the message's signature does not verify under the IdP's certificates"));
            }
            // xml's == compares structure: a node below the document
            // element is never equal to it, so this holds only for a
            // Reference to the document element itself
            if (v->references.size() != 1 || !(v->references[0] == v->document)) {
                co_return unexpected(rejected("a signature that does not cover the whole message"));
            }
            in.node = v->references[0];
            co_return in;
        }
        const std::string raw = _raw_query(req);   // the views of rq point into it
        auto rq = redirect_query_of(raw);
        if (!rq) {
            co_return unexpected(rq.error());
        }
        if (rq->field != field) {
            co_return unexpected(rejected(std::string_view(field) == "SAMLRequest" ? "a SAMLResponse where a SAMLRequest is expected"
                                                                                   : "a SAMLRequest where a SAMLResponse is expected"));
        }
        if (auto ok = check_redirect_signature(*rq, s->cfg.idp, true); !ok) {
            co_return unexpected(ok.error());
        }
        auto x = inflated(sigv4::detail::percent_decoded(RedirectQuery::value(rq->message)));
        if (!x) {
            co_return unexpected(x.error());
        }
        in.relay_state = string(form_decoded(RedirectQuery::value(rq->relay)));
        auto doc = encoding::xml::parse(string(*x), {.keep_whitespace = true});
        if (!doc) {
            co_return unexpected(malformed("not XML"));
        }
        in.node = *doc;
        co_return in;
    }

    auto service_provider::_co_accept_logout(tracked_ptr<detail::SpState> s, net::http::request req) noexcept -> async::task<expected<logout_request, io::error>> {
        using namespace detail;
        auto in = co_await _incoming(s, req, "SAMLRequest");
        if (!in) {
            co_return unexpected(in.error());
        }
        const encoding::xml& doc = in->node;
        if (!is(doc, NsProtocol, "LogoutRequest")) {
            co_return unexpected(malformed("not a samlp:LogoutRequest"));
        }
        const config& c = s->cfg;
        const int64_t now = time::now().unix_seconds();
        const int64_t skew = c.clock_skew.milliseconds() / 1000;
        if (text(child(doc, NsAssertion, "Issuer")) != c.idp.entity_id.as_string_view()) {
            co_return unexpected(rejected("the LogoutRequest's Issuer is not the IdP's"));
        }
        // a signed message names where it was sent (Bindings §3.4.5.2,
        // §3.5.5.2), and a logout message is always signed
        if (std::string d = attr(doc, "Destination"); d.empty() || d != c.slo_url.as_string_view()) {
            co_return unexpected(rejected("the LogoutRequest's Destination is not the SLO, or is missing"));
        }
        auto na = time_of(attr(doc, "NotOnOrAfter"));
        if (na && now - skew >= *na) {
            co_return unexpected(rejected("the LogoutRequest has expired"));
        }
        // its time (IssueInstant, required by Core §3.2.1): issued at most
        // MessageLifetime before now, not in the future, both within the
        // clock's skew; then its id once (the replay cache), kept until
        // the message could no longer be taken
        auto issued = time_of(attr(doc, "IssueInstant"));
        if (!issued) {
            co_return unexpected(rejected("a LogoutRequest without IssueInstant"));
        }
        if (*issued > now + skew || *issued + MessageLifetime + skew < now) {
            co_return unexpected(rejected("a LogoutRequest issued outside the time it may be taken (IssueInstant)"));
        }
        logout_request out;
        out.id = string(attr(doc, "ID"));
        out.name_id = string(text(child(doc, NsAssertion, "NameID")));
        if (out.id.empty()) {
            co_return unexpected(rejected("a LogoutRequest without an ID"));
        }
        if (out.name_id.empty()) {
            co_return unexpected(rejected("a LogoutRequest without a NameID (an EncryptedID or a BaseID is not supported)"));
        }
        for (auto si : doc.children(string(q(NsProtocol, "SessionIndex")))) {
            out.session_indexes.push_back(string(text(si)));
        }
        int64_t expires = *issued + MessageLifetime + skew;
        if (na) {
            expires = std::min(expires, *na + skew);
        }
        switch (ReplayAccess::state(s->replays).take("LogoutRequest " + std::string(out.id.as_string_view()), expires, now)) {
            case ReplayTake::taken: break;
            case ReplayTake::seen: co_return unexpected(rejected("the LogoutRequest was taken before (replay)"));
            case ReplayTake::full: co_return unexpected(replay_cache_full("the replay cache is full: the LogoutRequest is refused, no id it holds leaves before it expires"));
        }
        // the LogoutResponse
        std::string id = new_id();
        std::string_view to = c.idp.slo_redirect_url.empty() ? c.idp.slo_post_url.as_string_view() : c.idp.slo_redirect_url.as_string_view();
        std::string x = "<samlp:LogoutResponse xmlns:samlp=\"" + std::string(NsProtocol) + "\" xmlns:saml=\"" + std::string(NsAssertion) + "\" ID=\"" + id +
                        "\" Version=\"2.0\" IssueInstant=\"" + instant(time::now()) + "\" Destination=\"" + escaped(to) + "\" InResponseTo=\"" + escaped(out.id.as_string_view()) +
                        "\"><saml:Issuer>" + escaped(c.entity_id.as_string_view()) + "</saml:Issuer><samlp:Status><samlp:StatusCode Value=\"" + std::string(StatusSuccess) +
                        "\"/></samlp:Status></samlp:LogoutResponse>";
        if (!c.idp.slo_redirect_url.empty()) {
            auto q = redirect_query("SAMLResponse", x, in->relay_state.as_string_view(), c.identity);
            if (!q) {
                co_return unexpected(q.error());
            }
            out.response_url = string(with_query(c.idp.slo_redirect_url.as_string_view(), *q));
        } else {
            auto signed_x = signed_enveloped(std::move(x), id, c.identity);
            if (!signed_x) {
                co_return unexpected(signed_x.error());
            }
            x = std::move(*signed_x);
            out.response_url = c.idp.slo_post_url;
            out.form_html = string(post_form(c.idp.slo_post_url.as_string_view(), "SAMLResponse", b64().encode(span<const byte>(reinterpret_cast<const byte*>(x.data()), x.size())).as_string_view(), in->relay_state.as_string_view()));
        }
        co_return out;
    }

    auto service_provider::_co_logout_response(tracked_ptr<detail::SpState> s, net::http::request req, vector<string> ids) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        auto in = co_await _incoming(s, req, "SAMLResponse");
        if (!in) {
            co_return unexpected(in.error());
        }
        const encoding::xml& doc = in->node;
        if (!is(doc, NsProtocol, "LogoutResponse")) {
            co_return unexpected(malformed("not a samlp:LogoutResponse"));
        }
        if (text(child(doc, NsAssertion, "Issuer")) != s->cfg.idp.entity_id.as_string_view()) {
            co_return unexpected(rejected("the LogoutResponse's Issuer is not the IdP's"));
        }
        if (std::string d = attr(doc, "Destination"); d.empty() || d != s->cfg.slo_url.as_string_view()) {
            co_return unexpected(rejected("the LogoutResponse's Destination is not the SLO, or is missing"));
        }
        std::string irt = attr(doc, "InResponseTo");
        if (!ids.empty() && !among(ids, irt)) {
            co_return unexpected(rejected("InResponseTo is not among the requests"));
        }
        co_return success(doc);
    }
}

namespace sgcl::inline v1::net::saml {
    namespace detail {
        std::string q(std::string_view ns, std::string_view local) {
            std::string s = "{";
            s += ns;
            s += '}';
            s += local;
            return s;
        }

        std::string attr(const encoding::xml& e, const char* name) {
            auto a = e.attribute(string(name));
            return a ? std::string(a->as_string_view()) : std::string();
        }

        void escape(std::string& out, std::string_view s) {
            for (char c : s) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"': out += "&quot;"; break;
                    case '\'': out += "&#39;"; break;
                    default: out += c;
                }
            }
        }

        std::string escaped(std::string_view s) {
            std::string out;
            escape(out, s);
            return out;
        }

        std::string new_id() {
            unsigned char b[20];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(b), sizeof b));
            // rules-lint: ok K6: a message id, public
            return "_" + sigv4::detail::hex(b, sizeof b);
        }

        std::string instant(const time::datetime& t) {
            std::string a = sigv4::detail::amz_time(t.unix_seconds());
            return a.substr(0, 4) + "-" + a.substr(4, 2) + "-" + a.substr(6, 2) + "T" + a.substr(9, 2) + ":" + a.substr(11, 2) + ":" + a.substr(13, 2) + "Z";
        }

        std::string deflated64(std::string_view xml) {
            auto z = compress::flate::compress(span<const byte>(reinterpret_cast<const byte*>(xml.data()), xml.size()));
            return std::string(b64().encode(span<const byte>(z)).as_string_view());
        }

        auto RedirectQuery::value(std::string_view item) noexcept -> std::string_view {
            size_t eq = item.find('=');
            return eq == std::string_view::npos ? std::string_view() : item.substr(eq + 1);
        }
    }

    auto service_provider::_raw_query(const net::http::request& req) -> std::string {
        std::string target(req.url().request_target().as_string_view());
        size_t qm = target.find('?');
        return qm == std::string::npos ? std::string() : target.substr(qm + 1);
    }
}

namespace sgcl::inline v1::net::saml {
    expected<identity_provider, io::error> identity_provider::fetch(const string& url, const net::http::client& c) {
        return async_fetch(url, c).wait();
    }
}

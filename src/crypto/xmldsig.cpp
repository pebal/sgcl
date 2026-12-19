//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/xmldsig.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/detail/xml_c14n.h>
#include <src/crypto/detail/xmldsig.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::xmldsig {
    namespace detail {
        bool unb64(const string& text, std::vector<unsigned char>& out) {
            std::string t;
            for (char c : text.as_string_view()) {
                if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
                    t += c;
                }
            }
            auto d = encoding::base64::standard.decode(string(t));
            if (!d) {
                return false;
            }
            out.assign(reinterpret_cast<const unsigned char*>(d->data()), reinterpret_cast<const unsigned char*>(d->data()) + d->size());
            return true;
        }

        vector<xml> elements(const xml& n) {
            vector<xml> out;
            for (const auto& c : n.children()) {
                if (c.is_element()) {
                    out.push_back(c);
                }
            }
            return out;
        }

        xml first_ds(const xml& n, std::string_view local) {
            for (const auto& c : n.children()) {
                if (is_ds(c, local)) {
                    return c;
                }
            }
            return xml();
        }

        size_t find_id(const xml& root, const string& id, const vector<string>& attrs, xml& found, std::vector<size_t>& at) {
            size_t count = 0;
            std::vector<size_t> path;
            walk(root, path, [&](const xml& n, const std::vector<size_t>& p) {
                for (const auto& a : attrs) {
                    auto v = n.attribute(a);
                    if (v && *v == id) {
                        if (count++ == 0) {
                            found = n;
                            at = p;
                        }
                        break;
                    }
                }
            });
            return count;
        }

        string canonical_of(const xml& root, const xml& node, xml::canonical_options o, const xml& exclude) {
            if (!(node == root)) {
                o.subtree = node;
            }
            if (exclude.exists()) {
                o.exclude = exclude;
            }
            return root.canonical(o);
        }

        string canonical_at(const xml& root, const std::vector<size_t>& path, xml::canonical_options o, const xml& exclude) {
            o.subtree = xml();
            if (exclude.exists()) {
                o.exclude = exclude;
            }
            vector<xml> ancestors;   // managed: handles
            ancestors.reserve(path.size());
            xml node = root;
            for (size_t i : path) {
                ancestors.push_back(node);
                node = node.children()[i];
            }
            return encoding::detail::xml_canonical_under(ancestors.data(), ancestors.size(), node, o);
        }

        expected<string, error> canonical_document(const string& text, const xml& root, xml::canonical_options o, const xml& exclude) {
            o.comments = false;
            if (exclude.exists()) {
                o.exclude = exclude;
            }
            auto bytes = encoding::detail::xml_canonical_document(text, root, o);
            if (!bytes) {
                return unexpected(fail(errc::malformed, "xmldsig: the document is not XML: " + std::string(bytes.error().message().as_string_view())));
            }
            return *bytes;
        }

        std::string escape_attribute(std::string_view s) {
            std::string out;
            for (char c : s) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '"': out += "&quot;"; break;
                    default: out += c;
                }
            }
            return out;
        }

        auto Signer::sign(const string& signed_info) const -> std::vector<unsigned char> {
            const span<const byte> m(reinterpret_cast<const byte*>(signed_info.data()), signed_info.size());
            if (rsa) {
                auto s = rsa->sign(hash_id::sha256, m);
                return std::vector<unsigned char>(reinterpret_cast<const unsigned char*>(s.data()), reinterpret_cast<const unsigned char*>(s.data()) + s.size());
            }
            auto d = sha256::of(m);
            auto s = ec->sign_digest_raw(d);
            return std::vector<unsigned char>(reinterpret_cast<const unsigned char*>(s.data()), reinterpret_cast<const unsigned char*>(s.data()) + s.size());
        }

        auto Checker::check(const string& method, const string& signed_info, const std::vector<unsigned char>& sig) const -> expected<void, error> {
            const span<const byte> m(reinterpret_cast<const byte*>(signed_info.data()), signed_info.size());
            const span<const byte> s(reinterpret_cast<const byte*>(sig.data()), sig.size());
            if (method.as_string_view() == rsa_sha256) {
                if (!rsa) {
                    return unexpected(fail(errc::verification, "xmldsig: an RSA signature, and the key is not RSA"));
                }
                if (!rsa->verify(hash_id::sha256, m, s)) {
                    return unexpected(fail(errc::verification, "xmldsig: the signature value does not verify"));
                }
                return {};
            }
            if (method.as_string_view() == ecdsa_sha256) {
                if (!ec) {
                    return unexpected(fail(errc::verification, "xmldsig: an ECDSA signature, and the key is not P-256"));
                }
                if (!ec->verify_digest_raw(sha256::of(m), s)) {
                    return unexpected(fail(errc::verification, "xmldsig: the signature value does not verify"));
                }
                return {};
            }
            return unexpected(fail(errc::unsupported, "xmldsig: a SignatureMethod the module does not verify: " + ::sgcl::detail::escape_controls(method.as_string_view())));
        }

        std::string signed_info(std::string_view method, const std::string& uri, bool envelope, const std::string& digest) {
            std::string s = "<ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"" + std::string(exc_c14n) + "\"/>";
            s += "<ds:SignatureMethod Algorithm=\"" + std::string(method) + "\"/>";
            s += "<ds:Reference URI=\"" + escape_attribute(uri) + "\"><ds:Transforms>";
            if (envelope) {
                s += "<ds:Transform Algorithm=\"" + std::string(enveloped) + "\"/>";
            }
            s += "<ds:Transform Algorithm=\"" + std::string(exc_c14n) + "\"/></ds:Transforms>";
            s += "<ds:DigestMethod Algorithm=\"" + std::string(sha256_uri) + "\"/>";
            s += "<ds:DigestValue>" + digest + "</ds:DigestValue></ds:Reference></ds:SignedInfo>";
            return s;
        }

        std::string key_info(const sign_options& o) {
            if (!o.certificate) {
                return {};
            }
            auto der = o.certificate->raw();
            return "<ds:KeyInfo><ds:X509Data><ds:X509Certificate>" + b64(reinterpret_cast<const unsigned char*>(der.data()), der.size()) +
                   "</ds:X509Certificate></ds:X509Data></ds:KeyInfo>";
        }

        expected<size_t, error> insertion_point(const string& text, const string& after) {
            xml::reader r(text, {.keep_comments = true, .keep_whitespace = true});
            optional<size_t> before_end, after_child;
            for (;;) {
                const size_t at = size_t(r.offset());
                const uint32_t depth = r.depth();
                auto t = r.next();
                if (!t) {
                    break;
                }
                if (t->type() == xml::token::kind::end_element) {
                    if (depth == 1) {
                        before_end = at;
                    } else if (depth == 2 && !after_child && !after.empty() && t->local_name() == after) {
                        after_child = size_t(r.offset());
                    }
                }
            }
            if (r.last_error()) {
                return unexpected(fail(errc::malformed, "xmldsig: the document is not XML: " + std::string(r.last_error()->message().as_string_view())));
            }
            if (after_child) {
                return *after_child;
            }
            if (!after.empty()) {
                return unexpected(fail(errc::malformed, "xmldsig: the document element has no child " + std::string(after.as_string_view())));
            }
            if (!before_end) {
                return unexpected(fail(errc::malformed, "xmldsig: the document element has no end tag (an empty element is not signed)"));
            }
            return *before_end;
        }

        expected<string, error> sign_enveloped(const string& document, const Signer& signer, const sign_options& o) {
            auto doc = xml::parse(document, {.keep_whitespace = true});
            if (!doc) {
                return unexpected(fail(errc::malformed, "xmldsig: the document is not XML: " + std::string(doc.error().message().as_string_view())));
            }
            // a second enveloped signature of the same element would break
            // the first (each covers the other), and verify reads the first
            for (const auto& c : doc->children()) {
                if (is_ds(c, "Signature")) {
                    return unexpected(fail(errc::malformed, "xmldsig: the document element holds a Signature already"));
                }
            }
            std::string uri;
            if (!o.id.empty()) {
                bool has = false;
                for (const char* a : {"ID", "Id", "id"}) {
                    auto v = doc->attribute(string(a));
                    has |= v && *v == o.id;
                }
                if (!has) {
                    return unexpected(fail(errc::malformed, "xmldsig: the document element has no ID " + std::string(o.id.as_string_view())));
                }
                uri = "#" + std::string(o.id.as_string_view());
            }
            auto exc = *canonical(string(std::string(exc_c14n)));
            // the Signature not there yet: the enveloped transform's result;
            // URI="" the whole document, the instructions around the
            // document element too
            string bytes;
            if (uri.empty()) {
                auto whole = canonical_document(document, *doc, exc, xml());
                if (!whole) {
                    return unexpected(whole.error());
                }
                bytes = *whole;
            } else {
                bytes = doc->canonical(exc);
            }
            const auto digest = sha256::of(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
            const std::string info = signed_info(signer.method, uri, true, b64(reinterpret_cast<const unsigned char*>(digest.data()), 32));
            auto at = insertion_point(document, o.insert_after);
            if (!at) {
                return unexpected(at.error());
            }
            // the SignedInfo canonicalized where it will stand, then signed
            // the value's place held by a random marker (one the document
            // could already hold would name another Signature), replaced
            // where it was put, never searched for in the text
            unsigned char nonce[16];
            random::fill(span<byte>(reinterpret_cast<byte*>(nonce), 16));
            std::string marker = "SGCL-XMLDSIG-";
            for (unsigned char c : nonce) {
                marker += "0123456789abcdef"[c >> 4];
                marker += "0123456789abcdef"[c & 15];
            }
            const std::string sig_open = "<ds:Signature xmlns:ds=\"" + std::string(ns) + "\">";
            const std::string value_open = "<ds:SignatureValue>";
            const std::string sig_tail = value_open + marker + "</ds:SignatureValue>" + key_info(o) + "</ds:Signature>";
            std::string out(document.as_string_view());
            out.insert(*at, sig_open + info + sig_tail);
            const size_t m = *at + sig_open.size() + info.size() + value_open.size();
            auto placed = xml::parse(out, {.keep_whitespace = true});
            if (!placed) {
                return unexpected(fail(errc::malformed, "xmldsig: the signed document does not parse"));
            }
            xml sig, si;
            std::vector<size_t> path;
            walk(*placed, path, [&](const xml& n, const std::vector<size_t>&) {
                if (!sig.exists() && is_ds(n, "Signature") && first_ds(n, "SignatureValue").exists() &&
                    first_ds(n, "SignatureValue").text().as_string_view() == marker) {
                    sig = n;
                }
            });
            si = first_ds(sig, "SignedInfo");
            const string canonical_info = canonical_of(*placed, si, exc, xml());
            const auto value = signer.sign(canonical_info);
            // rules-lint: ok K6: the signature value, public
            out.replace(m, marker.size(), b64(value.data(), value.size()));
            return string(out);
        }

        string sign_detached(span<const byte> data, string_view uri, const Signer& signer, const sign_options& o) {
            const auto digest = sha256::of(data);
            // a Reference without transforms: the octets as they are
            std::string info = "<ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"" + std::string(exc_c14n) + "\"/>";
            info += "<ds:SignatureMethod Algorithm=\"" + std::string(signer.method) + "\"/>";
            info += "<ds:Reference URI=\"" + escape_attribute(uri) + "\"><ds:DigestMethod Algorithm=\"" + std::string(sha256_uri) + "\"/>";
            info += "<ds:DigestValue>" + b64(reinterpret_cast<const unsigned char*>(digest.data()), 32) + "</ds:DigestValue></ds:Reference></ds:SignedInfo>";
            const std::string whole = "<ds:Signature xmlns:ds=\"" + std::string(ns) + "\">" + info + "</ds:Signature>";
            auto doc = xml::parse(whole, {.keep_whitespace = true});
            auto exc = *canonical(string(std::string(exc_c14n)));
            const xml si = first_ds(*doc, "SignedInfo");
            const auto value = signer.sign(canonical_of(*doc, si, exc, xml()));
            return string("<ds:Signature xmlns:ds=\"" + std::string(ns) + "\">" + info + "<ds:SignatureValue>" + b64(value.data(), value.size()) +
                          "</ds:SignatureValue>" + key_info(o) + "</ds:Signature>");
        }

        bool read_prefix_list(const xml& method, xml::canonical_options& c) {
            for (const auto& in : method.children()) {
                if (in.is_element() && in.local_name().as_string_view() == "InclusiveNamespaces" && in.namespace_uri().as_string_view() == exc_c14n) {
                    auto list = in.attribute("PrefixList", "");
                    std::string_view v = list.as_string_view();
                    while (!v.empty()) {
                        const size_t sp = v.find_first_of(" \t\r\n");
                        if (sp != 0) {
                            if (c.inclusive_prefixes.size() == max_inclusive_prefixes) {
                                return false;
                            }
                            c.inclusive_prefixes.push_back(string(std::string(v.substr(0, sp))));
                        }
                        v = sp == std::string_view::npos ? std::string_view() : v.substr(sp + 1);
                    }
                }
            }
            return true;
        }

        expected<SignedInfo, error> read_signed_info(const xml& sig, size_t max_references) {
            SignedInfo s;
            s.node = first_ds(sig, "SignedInfo");
            if (!s.node.exists()) {
                return unexpected(fail(errc::malformed, "xmldsig: a Signature without SignedInfo"));
            }
            const auto cm = first_ds(s.node, "CanonicalizationMethod");
            auto c = cm.exists() ? canonical(cm.attribute("Algorithm", "")) : nullopt;
            if (!c) {
                return unexpected(fail(errc::unsupported, "xmldsig: a CanonicalizationMethod the module does not take"));
            }
            s.c14n = *c;
            if (!read_prefix_list(cm, s.c14n)) {
                return unexpected(fail(errc::unsupported, "xmldsig: an InclusiveNamespaces PrefixList of more prefixes than allowed"));
            }
            const auto sm = first_ds(s.node, "SignatureMethod");
            s.method = sm.exists() ? sm.attribute("Algorithm", "") : string();
            for (const auto& r : elements(s.node)) {
                if (!is_ds(r, "Reference")) {
                    continue;
                }
                if (s.references.size() == max_references) {
                    return unexpected(fail(errc::unsupported, "xmldsig: more References than allowed"));
                }
                Reference ref;
                ref.uri = r.attribute("URI", "");
                const auto transforms = first_ds(r, "Transforms");
                if (transforms.exists()) {
                    for (const auto& t : elements(transforms)) {
                        const string alg = t.attribute("Algorithm", "");
                        if (!is_ds(t, "Transform")) {
                            return unexpected(fail(errc::malformed, "xmldsig: Transforms holds what is no Transform"));
                        }
                        if (alg.as_string_view() == enveloped) {
                            if (ref.enveloped || ref.c14n) {
                                return unexpected(fail(errc::unsupported, "xmldsig: transforms in an order the module does not take"));
                            }
                            ref.enveloped = true;
                        } else if (auto tc = canonical(alg); tc && !ref.c14n) {
                            ref.c14n = *tc;
                            if (!read_prefix_list(t, *ref.c14n)) {
                                return unexpected(fail(errc::unsupported, "xmldsig: an InclusiveNamespaces PrefixList of more prefixes than allowed"));
                            }
                        } else {
                            return unexpected(fail(errc::unsupported, "xmldsig: a Transform the module does not take: " + ::sgcl::detail::escape_controls(alg.as_string_view())));
                        }
                    }
                }
                const auto dm = first_ds(r, "DigestMethod");
                if (!dm.exists() || dm.attribute("Algorithm", "").as_string_view() != sha256_uri) {
                    return unexpected(fail(errc::unsupported, "xmldsig: a DigestMethod other than SHA-256"));
                }
                const auto dv = first_ds(r, "DigestValue");
                if (!dv.exists() || !unb64(dv.text(), ref.digest) || ref.digest.size() != 32) {
                    return unexpected(fail(errc::malformed, "xmldsig: a DigestValue that is not base64 of 32 bytes"));
                }
                s.references.push_back(std::move(ref));
            }
            if (s.references.empty()) {
                return unexpected(fail(errc::malformed, "xmldsig: a SignedInfo without a Reference"));
            }
            return s;
        }

        expected<std::vector<unsigned char>, error> signature_value(const xml& sig) {
            const auto v = first_ds(sig, "SignatureValue");
            std::vector<unsigned char> out;
            if (!v.exists() || !unb64(v.text(), out)) {
                return unexpected(fail(errc::malformed, "xmldsig: a SignatureValue that is not base64"));
            }
            return out;
        }

        expected<verified, error> verify(const string& document, const Checker& key, const verify_options& o) {
            auto doc = xml::parse(document, {.keep_whitespace = true});
            if (!doc) {
                return unexpected(fail(errc::malformed, "xmldsig: the document is not XML: " + std::string(doc.error().message().as_string_view())));
            }
            const xml root = *doc;
            xml holder = root;
            std::vector<size_t> holder_path;
            if (!o.signature_of.empty()) {
                const size_t n = find_id(root, o.signature_of, o.id_attributes, holder, holder_path);
                if (n != 1) {
                    return unexpected(fail(errc::verification, n == 0 ? "xmldsig: no element of the ID the signature is asked of"
                                                                      : "xmldsig: two elements carry the ID the signature is asked of"));
                }
            }
            // the holder's Signature child, and its path
            xml sig;
            std::vector<size_t> sig_path = holder_path;
            const auto children = holder.children();
            for (size_t i = 0; i < children.size(); ++i) {
                if (is_ds(children[i], "Signature")) {
                    sig = children[i];
                    sig_path.push_back(i);
                    break;
                }
            }
            if (!sig.exists()) {
                return unexpected(fail(errc::malformed, "xmldsig: no Signature where it is looked for"));
            }
            auto info = read_signed_info(sig, o.max_references);
            if (!info) {
                return unexpected(info.error());
            }
            auto value = signature_value(sig);
            if (!value) {
                return unexpected(value.error());
            }
            // the signature over the canonical SignedInfo first: a forged reference is not looked at before
            const string canonical_info = canonical_of(root, info->node, info->c14n, xml());
            if (auto ok = key.check(info->method, canonical_info, *value); !ok) {
                return unexpected(ok.error());
            }
            verified out;
            out.document = root;
            out.signature = sig;
            for (const auto& ref : info->references) {
                xml node;
                std::vector<size_t> node_path;
                if (ref.uri.empty()) {
                    node = root;
                } else if (ref.uri.as_string_view().size() > 1 && ref.uri.as_string_view()[0] == '#') {
                    const size_t n = find_id(root, string(std::string(ref.uri.as_string_view().substr(1))), o.id_attributes, node, node_path);
                    if (n == 0) {
                        return unexpected(fail(errc::verification, "xmldsig: a Reference to an ID no element carries"));
                    }
                    if (n > 1) {
                        return unexpected(fail(errc::verification, "xmldsig: a Reference to an ID two elements carry (signature wrapping)"));
                    }
                } else {
                    return unexpected(fail(errc::unsupported, "xmldsig: a Reference outside the document (verify_detached takes those)"));
                }
                if (ref.enveloped && !path_within(sig_path, node_path)) {
                    return unexpected(fail(errc::verification, "xmldsig: an enveloped signature outside the element it references"));
                }
                // no canonicalization named: C14N 1.0 of the node-set (§4.4.3.2)
                auto c = ref.c14n ? *ref.c14n : *canonical(string(std::string(c14n_10)));
                string bytes;
                if (ref.uri.empty()) {
                    // the whole document: the instructions around the
                    // document element are signed too
                    auto whole = canonical_document(document, root, c, ref.enveloped ? sig : xml());
                    if (!whole) {
                        return unexpected(whole.error());
                    }
                    bytes = *whole;
                } else {
                    bytes = canonical_of(root, node, c, ref.enveloped ? sig : xml());
                }
                const auto d = sha256::of(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
                if (!constant_time::equal(span<const byte>(d.data(), 32), span<const byte>(reinterpret_cast<const byte*>(ref.digest.data()), 32))) {
                    return unexpected(fail(errc::verification, "xmldsig: a Reference's digest does not match"));
                }
                out.references.push_back(node);
            }
            return out;
        }

        expected<void, error> verify_detached(string_view signature, span<const byte> data, const Checker& key) {
            auto doc = xml::parse(signature, {.keep_whitespace = true});
            if (!doc || !is_ds(*doc, "Signature")) {
                return unexpected(fail(errc::malformed, "xmldsig: not a Signature element"));
            }
            auto info = read_signed_info(*doc, 1);
            if (!info) {
                return unexpected(info.error());
            }
            const auto& ref = info->references.front();
            if (ref.enveloped || ref.c14n) {
                return unexpected(fail(errc::unsupported, "xmldsig: a detached Reference with transforms"));
            }
            auto value = signature_value(*doc);
            if (!value) {
                return unexpected(value.error());
            }
            if (auto ok = key.check(info->method, canonical_of(*doc, info->node, info->c14n, xml()), *value); !ok) {
                return unexpected(ok.error());
            }
            const auto d = sha256::of(data);
            if (!constant_time::equal(span<const byte>(d.data(), 32), span<const byte>(reinterpret_cast<const byte*>(ref.digest.data()), 32))) {
                return unexpected(fail(errc::verification, "xmldsig: the data's digest does not match the Reference's"));
            }
            return {};
        }

        expected<Checker, error> checker_of(const x509::certificate& c) {
            const auto k = c.public_key();
            Checker ch;
            if (k.kind() == x509::key_kind::rsa) {
                ch.rsa = k.rsa();
            } else if (k.kind() == x509::key_kind::p256) {
                ch.ec = k.p256();
            } else {
                return unexpected(fail(errc::unsupported, "xmldsig: a certificate whose key is neither RSA nor P-256"));
            }
            return ch;
        }
    }

    expected<verified, error> verify(const string& document, const rsa::public_key& key, const verify_options& o) {
        return detail::verify(document, detail::Checker{key, nullopt}, o);
    }

    expected<verified, error> verify(const string& document, const p256::public_key& key, const verify_options& o) {
        return detail::verify(document, detail::Checker{nullopt, key}, o);
    }

    expected<verified, error> verify(const string& document, const x509::certificate& signer, const verify_options& o) {
        auto c = detail::checker_of(signer);
        if (!c) {
            return unexpected(c.error());
        }
        return detail::verify(document, *c, o);
    }

    expected<void, error> verify_detached(string_view signature, span<const byte> data, const rsa::public_key& key) {
        return detail::verify_detached(signature, data, detail::Checker{key, nullopt});
    }

    expected<void, error> verify_detached(string_view signature, span<const byte> data, const p256::public_key& key) {
        return detail::verify_detached(signature, data, detail::Checker{nullopt, key});
    }

    expected<void, error> verify_detached(string_view signature, span<const byte> data, const x509::certificate& signer) {
        auto c = detail::checker_of(signer);
        if (!c) {
            return unexpected(c.error());
        }
        return detail::verify_detached(signature, data, *c);
    }
}

namespace sgcl::inline v1::crypto::xmldsig {
    expected<string, error> sign_enveloped(const string& document, const rsa::private_key& key, const sign_options& o) {
        return detail::sign_enveloped(document, detail::Signer{detail::rsa_sha256, &key, nullptr}, o);
    }

    expected<string, error> sign_enveloped(const string& document, const p256::private_key& key, const sign_options& o) {
        return detail::sign_enveloped(document, detail::Signer{detail::ecdsa_sha256, nullptr, &key}, o);
    }

    string sign_detached(span<const byte> data, string_view uri, const rsa::private_key& key, const sign_options& o) {
        return detail::sign_detached(data, uri, detail::Signer{detail::rsa_sha256, &key, nullptr}, o);
    }

    string sign_detached(span<const byte> data, string_view uri, const p256::private_key& key, const sign_options& o) {
        return detail::sign_detached(data, uri, detail::Signer{detail::ecdsa_sha256, nullptr, &key}, o);
    }
}

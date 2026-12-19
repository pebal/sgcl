//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// XAdES baseline signatures (ETSI EN 319 132-1): made, raised to a level,
// verified, on the canonical forms of detail/xmldsig.h
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/crypto/xades.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/detail/xml_c14n.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/time/zone.h>
#include <src/crypto/detail/cms.h>
#include <src/crypto/detail/esig_core.h>
#include <src/crypto/detail/signed_data.h>
#include <src/crypto/detail/xmldsig.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/random.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::xades::detail {
    namespace cms = crypto::detail::cms;
    namespace ec = crypto::detail::esig;
    namespace xd = crypto::xmldsig::detail;
    using encoding::xml;
    using esig::level;

    namespace {
        constexpr std::string_view Who = "sgcl::crypto::xades: ";
        constexpr std::string_view Ds = "http://www.w3.org/2000/09/xmldsig#";
        constexpr std::string_view Xades = "http://uri.etsi.org/01903/v1.3.2#";
        constexpr std::string_view Xades141 = "http://uri.etsi.org/01903/v1.4.1#";
        constexpr std::string_view SignedPropertiesType = "http://uri.etsi.org/01903#SignedProperties";
        // The canonicalizations of the SignatureValue the signature
        // time-stamps of a verification may ask for (each a walk of it)
        constexpr size_t MaxValueCanonicalizations = 4;
        constexpr std::string_view Base64Transform = "http://www.w3.org/2000/09/xmldsig#base64";
        constexpr std::string_view Sha256Uri = "http://www.w3.org/2001/04/xmlenc#sha256";
        constexpr std::string_view Sha384Uri = "http://www.w3.org/2001/04/xmldsig-more#sha384";
        constexpr std::string_view Sha512Uri = "http://www.w3.org/2001/04/xmlenc#sha512";
        constexpr std::string_view More = "http://www.w3.org/2001/04/xmldsig-more#";
        constexpr std::string_view Pss = "http://www.w3.org/2007/05/xmldsig-more#";
        constexpr std::string_view EdDsa = "http://www.w3.org/2021/04/xmldsig-more#eddsa-ed25519";
        constexpr std::string_view Commitments = "http://uri.etsi.org/01903/v1.2.2#";
        constexpr size_t MaxReferences = 16;
        // The attributes an ID is read from (made per call: a managed vector
        // in a static would not be a root the collector sees)
        vector<string> id_attributes() {
            return vector<string>{"Id", "ID", "id"};
        }

        error fail(errc code, std::string_view what) {
            return cms::fail(code, Who, what);
        }

        std::string b64(span<const byte> b) {
            return std::string(encoding::base64::standard.encode(b).as_string_view());
        }

        optional<vector<byte>> unb64(const string& text) {
            std::vector<unsigned char> out;
            if (!xd::unb64(text, out)) {
                return nullopt;
            }
            return vector<byte>(reinterpret_cast<const byte*>(out.data()), reinterpret_cast<const byte*>(out.data()) + out.size());
        }

        span<const byte> bytes_of(std::string_view s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        span<const byte> bytes_of(const string& s) noexcept {
            return bytes_of(s.as_string_view());
        }

        bool same(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }

        std::string escape(std::string_view s) {
            std::string out;
            for (char c : s) {
                switch (c) {
                    case '&': out += "&amp;"; break;
                    case '<': out += "&lt;"; break;
                    case '>': out += "&gt;"; break;
                    case '"': out += "&quot;"; break;
                    default: out += c;
                }
            }
            return out;
        }

        std::string fresh_id(const char* prefix) {
            byte r[8];
            random::fill(span<byte>(r, 8));
            std::string s = prefix;
            for (byte b : r) {
                s += "0123456789abcdef"[uint8_t(b) >> 4];
                s += "0123456789abcdef"[uint8_t(b) & 15];
            }
            return s;
        }

        const char* digest_uri(hash_id h) noexcept {
            return h == hash_id::sha384 ? Sha384Uri.data() : h == hash_id::sha512 ? Sha512Uri.data() : Sha256Uri.data();
        }

        optional<hash_id> hash_of_uri(std::string_view u) noexcept {
            if (u == Sha256Uri) {
                return hash_id::sha256;
            }
            if (u == Sha384Uri) {
                return hash_id::sha384;
            }
            if (u == Sha512Uri) {
                return hash_id::sha512;
            }
            return nullopt;
        }

        const char* commitment_uri(esig::commitment c) noexcept {
            switch (c) {
                case esig::commitment::proof_of_origin: return "http://uri.etsi.org/01903/v1.2.2#ProofOfOrigin";
                case esig::commitment::proof_of_receipt: return "http://uri.etsi.org/01903/v1.2.2#ProofOfReceipt";
                case esig::commitment::proof_of_delivery: return "http://uri.etsi.org/01903/v1.2.2#ProofOfDelivery";
                case esig::commitment::proof_of_sender: return "http://uri.etsi.org/01903/v1.2.2#ProofOfSender";
                case esig::commitment::proof_of_approval: return "http://uri.etsi.org/01903/v1.2.2#ProofOfApproval";
                case esig::commitment::proof_of_creation: return "http://uri.etsi.org/01903/v1.2.2#ProofOfCreation";
                default: return "";
            }
        }

        esig::commitment commitment_of_uri(std::string_view u) noexcept {
            if (u.starts_with("urn:oid:")) {
                return ec::commitment_of(u.substr(8));
            }
            if (!u.starts_with(Commitments)) {
                return esig::commitment::none;
            }
            const auto n = u.substr(Commitments.size());
            return n == "ProofOfOrigin" ? esig::commitment::proof_of_origin
                 : n == "ProofOfReceipt" ? esig::commitment::proof_of_receipt
                 : n == "ProofOfDelivery" ? esig::commitment::proof_of_delivery
                 : n == "ProofOfSender" ? esig::commitment::proof_of_sender
                 : n == "ProofOfApproval" ? esig::commitment::proof_of_approval
                 : n == "ProofOfCreation" ? esig::commitment::proof_of_creation
                 : esig::commitment::none;
        }

        std::string method_of(x509::key_kind k) {
            switch (k) {
                case x509::key_kind::p256: return std::string(More) + "ecdsa-sha256";
                case x509::key_kind::p384: return std::string(More) + "ecdsa-sha384";
                case x509::key_kind::p521: return std::string(More) + "ecdsa-sha512";
                case x509::key_kind::ed25519: return std::string(EdDsa);
                default: return std::string(More) + "rsa-sha256";
            }
        }

        // The signature value XML Signature has: ECDSA as r || s (RFC 4051);
        // the key's failure as it is (a token's error, errc::closed for a
        // closed pkcs12 file's key)
        expected<vector<byte>, error> sign_value(const x509::detail::SignerUse& use, const string& canonical) {
            const x509::signing_key& key = use.key();
            auto signed_ = x509::detail::SignerAccess::sign(use, bytes_of(canonical));
            if (!signed_) {
                return unexpected(signed_.error());
            }
            auto& sig = *signed_;
            const size_t n = key.kind() == x509::key_kind::p256 ? 32 : key.kind() == x509::key_kind::p384 ? 48 : key.kind() == x509::key_kind::p521 ? 66 : 0;
            if (n == 0) {
                return std::move(sig);
            }
            auto e = encoding::asn1::parse(slice<const byte>(sig));
            vector<byte> out(2 * n, byte{0});
            for (size_t i = 0; i < 2 && e && e->size() == 2; ++i) {
                auto v = (*e)[i].content();
                size_t from = 0;
                while (from < v.size() && v[from] == byte{0}) {
                    ++from;
                }
                const size_t len = v.size() - from;
                for (size_t k = 0; k < len && len <= n; ++k) {
                    out[i * n + n - len + k] = v[from + k];
                }
            }
            return out;
        }

        expected<void, error> check_value(const string& method, const x509::certificate& signer, const string& canonical, const vector<byte>& sig) {
            const auto& k = signer.public_key();
            const auto m = bytes_of(canonical);
            const span<const byte> s(sig.data(), sig.size());
            const std::string_view u = method.as_string_view();
            bool ok = false, matched = true;
            auto hash_named = [](std::string_view tail) -> optional<hash_id> {
                return tail == "256" ? optional<hash_id>(hash_id::sha256) : tail == "384" ? optional<hash_id>(hash_id::sha384)
                     : tail == "512" ? optional<hash_id>(hash_id::sha512) : nullopt;
            };
            if (u.starts_with(More) && u.substr(More.size()).starts_with("ecdsa-sha")) {
                auto h = hash_named(u.substr(More.size() + 9));
                if (!h) {
                    return unexpected(fail(errc::unsupported, "a SignatureMethod the module does not verify: " + std::string(u)));
                }
                const auto d = cms::digest_of_bytes(*h, m);
                const span<const byte> ds(d.data(), d.size());
                switch (k.kind()) {
                    case x509::key_kind::p256: ok = k.p256().verify_digest_raw(ds, s); break;
                    case x509::key_kind::p384: ok = k.p384().verify_digest_raw(ds, s); break;
                    case x509::key_kind::p521: ok = k.p521().verify_digest_raw(ds, s); break;
                    default: matched = false;
                }
            } else if (u.starts_with(More) && u.substr(More.size()).starts_with("rsa-sha")) {
                auto h = hash_named(u.substr(More.size() + 7));
                if (!h) {
                    return unexpected(fail(errc::unsupported, "a SignatureMethod the module does not verify: " + std::string(u)));
                }
                if ((matched = k.kind() == x509::key_kind::rsa)) {
                    ok = k.rsa().verify(*h, m, s);
                }
            } else if (u.starts_with(Pss) && u.ends_with("-rsa-MGF1") && u.substr(Pss.size()).starts_with("sha")) {
                auto h = hash_named(u.substr(Pss.size() + 3, 3));
                if (!h || u.size() != Pss.size() + 6 + 9) {
                    return unexpected(fail(errc::unsupported, "a SignatureMethod the module does not verify: " + std::string(u)));
                }
                if ((matched = k.kind() == x509::key_kind::rsa)) {
                    ok = k.rsa().verify_pss(*h, m, s);
                }
            } else if (u == EdDsa) {
                if ((matched = k.kind() == x509::key_kind::ed25519)) {
                    ok = k.ed25519().verify(m, s);
                }
            } else {
                return unexpected(fail(errc::unsupported, "a SignatureMethod the module does not verify: " + ::sgcl::detail::escape_controls(u)));
            }
            if (!matched) {
                return unexpected(fail(errc::verification, "a SignatureMethod of another key than the signer's"));
            }
            if (!ok) {
                return unexpected(fail(errc::verification, "the signature value does not verify"));
            }
            return {};
        }

        bool is(const xml& n, std::string_view ns, std::string_view local) {
            return n.is_element() && n.namespace_uri().as_string_view() == ns && n.local_name().as_string_view() == local;
        }

        xml child_of(const xml& n, std::string_view ns, std::string_view local) {
            for (const auto& c : n.children()) {
                if (is(c, ns, local)) {
                    return c;
                }
            }
            return xml();
        }

        // The path of a child of the node at parent_path (child the node
        // itself, found by identity); the parent's path when child is none
        std::vector<size_t> path_of(const std::vector<size_t>& parent_path, const xml& parent, const xml& child) {
            std::vector<size_t> out = parent_path;
            const auto c = parent.children();
            const void* want = child.exists() ? encoding::detail::XmlIdentity::of(child) : nullptr;
            for (size_t i = 0; i < c.size() && want; ++i) {
                if (encoding::detail::XmlIdentity::of(c[i]) == want) {   // the node, not an equal one (== compares trees)
                    out.push_back(i);
                    break;
                }
            }
            return out;
        }

        // The element's index among its parent's children (the path step)
        optional<size_t> index_of(const xml& parent, std::string_view ns, std::string_view local) {
            const auto c = parent.children();
            for (size_t i = 0; i < c.size(); ++i) {
                if (is(c[i], ns, local)) {
                    return i;
                }
            }
            return nullopt;
        }

        string trimmed(const string& s) {
            std::string_view v = s.as_string_view();
            while (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.front() == '\r' || v.front() == '\n')) {
                v.remove_prefix(1);
            }
            while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n')) {
                v.remove_suffix(1);
            }
            return string(v);
        }

        xml::canonical_options exc() {
            return *xd::canonical(string(std::string(xd::exc_c14n)));
        }

        // A time-stamp container's canonical form: its CanonicalizationMethod,
        // C14N 1.0 when it names none (XML Signature's default)
        expected<xml::canonical_options, error> c14n_of(const xml& container) {
            const xml cm = xd::first_ds(container, "CanonicalizationMethod");
            auto c = xd::canonical(cm.exists() ? cm.attribute("Algorithm", "") : string(std::string(xd::c14n_10)));
            if (!c) {
                return unexpected(fail(errc::unsupported, "a time-stamp's CanonicalizationMethod the module does not take"));
            }
            if (cm.exists() && !xd::read_prefix_list(cm, *c)) {
                return unexpected(fail(errc::unsupported, "an InclusiveNamespaces PrefixList of more prefixes than allowed"));
            }
            return *c;
        }

        // --- a Signature read ---------------------------------------------------

        struct Reference {
            string uri;
            string type;
            string id;
            bool enveloped = false;
            bool base64 = false;
            optional<xml::canonical_options> c14n;
            hash_id hash = hash_id::sha256;
            vector<byte> digest;
        };

        struct Located {
            xml root;
            xml sig;
            std::vector<size_t> sig_path;
            string sig_id;
            xml signed_info;
            std::vector<size_t> si_path, value_path, key_info_path, usp_path;   // the paths of the parts canonicalized (canonical_at)
            xml::canonical_options c14n;
            string method;
            vector<Reference> references;
            xml value;                 // ds:SignatureValue
            xml key_info;
            xml qp;                    // xades:QualifyingProperties
            std::vector<size_t> sp_path;
            xml sp;                    // xades:SignedProperties
            xml usp;                   // xades:UnsignedSignatureProperties (may not exist)
        };

        // draft: the DigestValues markers still (a signature being made)
        expected<vector<Reference>, error> read_references(const xml& si, bool draft) {
            vector<Reference> out;
            for (const auto& r : xd::elements(si)) {
                if (!xd::is_ds(r, "Reference")) {
                    continue;
                }
                if (out.size() == MaxReferences) {
                    return unexpected(fail(errc::unsupported, "more than 16 References"));
                }
                Reference ref;
                ref.uri = r.attribute("URI", "");
                ref.type = r.attribute("Type", "");
                ref.id = r.attribute("Id", "");
                const xml transforms = xd::first_ds(r, "Transforms");
                if (transforms.exists()) {
                    for (const auto& t : xd::elements(transforms)) {
                        const string alg = t.attribute("Algorithm", "");
                        if (!xd::is_ds(t, "Transform")) {
                            return unexpected(fail(errc::malformed, "Transforms holds what is no Transform"));
                        }
                        if (alg.as_string_view() == xd::enveloped && !ref.enveloped && !ref.c14n && !ref.base64) {
                            ref.enveloped = true;
                        } else if (alg.as_string_view() == Base64Transform && !ref.base64 && !ref.c14n && !ref.enveloped) {
                            ref.base64 = true;
                        } else if (auto c = xd::canonical(alg); c && !ref.c14n && !ref.base64) {
                            ref.c14n = *c;
                            if (!xd::read_prefix_list(t, *ref.c14n)) {
                                return unexpected(fail(errc::unsupported, "an InclusiveNamespaces PrefixList of more prefixes than allowed"));
                            }
                        } else {
                            return unexpected(fail(errc::unsupported, "a Transform (or an order of them) the module does not take: " +
                                                                          ::sgcl::detail::escape_controls(alg.as_string_view())));
                        }
                    }
                }
                const xml dm = xd::first_ds(r, "DigestMethod");
                auto h = dm.exists() ? hash_of_uri(dm.attribute("Algorithm", "").as_string_view()) : nullopt;
                if (!h) {
                    return unexpected(fail(errc::unsupported, "a DigestMethod other than SHA-256, SHA-384, SHA-512"));
                }
                ref.hash = *h;
                const xml dv = xd::first_ds(r, "DigestValue");
                auto d = dv.exists() && !draft ? unb64(dv.text()) : optional<vector<byte>>(vector<byte>(cms::digest_of_bytes(*h, span<const byte>()).size()));
                if (!d || d->size() != cms::digest_of_bytes(*h, span<const byte>()).size()) {
                    return unexpected(fail(errc::malformed, "a DigestValue that is not base64 of a digest"));
                }
                ref.digest = std::move(*d);
                out.push_back(std::move(ref));
            }
            if (out.empty()) {
                return unexpected(fail(errc::malformed, "a SignedInfo without a Reference"));
            }
            return out;
        }

        // The Signature of the text (the document element when it is one,
        // else its ds:Signature child), its parts and its QualifyingProperties
        expected<Located, error> locate(const string& text, bool draft = false) {
            auto doc = xml::parse(text, {.keep_whitespace = true});
            if (!doc) {
                return unexpected(fail(errc::malformed, "the document is not XML: " + std::string(doc.error().message().as_string_view())));
            }
            Located l;
            l.root = *doc;
            if (xd::is_ds(l.root, "Signature")) {
                l.sig = l.root;
            } else {
                const auto c = l.root.children();
                for (size_t i = 0; i < c.size(); ++i) {
                    if (xd::is_ds(c[i], "Signature")) {
                        l.sig = c[i];
                        l.sig_path.push_back(i);
                        break;
                    }
                }
            }
            if (!l.sig.exists()) {
                return unexpected(fail(errc::malformed, "no Signature where it is looked for (the document element or its child)"));
            }
            l.sig_id = l.sig.attribute("Id", "");
            l.signed_info = xd::first_ds(l.sig, "SignedInfo");
            if (!l.signed_info.exists()) {
                return unexpected(fail(errc::malformed, "a Signature without SignedInfo"));
            }
            const xml cm = xd::first_ds(l.signed_info, "CanonicalizationMethod");
            auto c = cm.exists() ? xd::canonical(cm.attribute("Algorithm", "")) : nullopt;
            if (!c) {
                return unexpected(fail(errc::unsupported, "a CanonicalizationMethod the module does not take"));
            }
            l.c14n = *c;
            if (!xd::read_prefix_list(cm, l.c14n)) {
                return unexpected(fail(errc::unsupported, "an InclusiveNamespaces PrefixList of more prefixes than allowed"));
            }
            const xml sm = xd::first_ds(l.signed_info, "SignatureMethod");
            l.method = sm.exists() ? sm.attribute("Algorithm", "") : string();
            auto refs = read_references(l.signed_info, draft);
            if (!refs) {
                return unexpected(refs.error());
            }
            l.references = std::move(*refs);
            l.value = xd::first_ds(l.sig, "SignatureValue");
            l.key_info = xd::first_ds(l.sig, "KeyInfo");
            l.si_path = path_of(l.sig_path, l.sig, l.signed_info);
            l.value_path = path_of(l.sig_path, l.sig, l.value);
            l.key_info_path = path_of(l.sig_path, l.sig, l.key_info);
            // the one QualifyingProperties, in a ds:Object of the Signature (EN 319 132-1 §4.4.1)
            const auto children = l.sig.children();
            for (size_t i = 0; i < children.size(); ++i) {
                if (!xd::is_ds(children[i], "Object")) {
                    continue;
                }
                const auto inner = children[i].children();
                for (size_t k = 0; k < inner.size(); ++k) {
                    if (is(inner[k], Xades, "QualifyingProperties")) {
                        if (l.qp.exists()) {
                            return unexpected(fail(errc::malformed, "a Signature of two QualifyingProperties"));
                        }
                        l.qp = inner[k];
                        auto sp = index_of(inner[k], Xades, "SignedProperties");
                        if (sp) {
                            l.sp_path = l.sig_path;
                            l.sp_path.push_back(i);
                            l.sp_path.push_back(k);
                            l.sp_path.push_back(*sp);
                            l.sp = inner[k].children()[*sp];
                        }
                    }
                }
            }
            if (!l.qp.exists() || !l.sp.exists()) {
                return unexpected(fail(errc::verification, "a Signature without XAdES SignedProperties (an XML signature, not XAdES)"));
            }
            if (l.qp.attribute("Target", "").as_string_view() != "#" + std::string(l.sig_id.as_string_view()) || l.sig_id.empty()) {
                return unexpected(fail(errc::verification, "QualifyingProperties whose Target is not its Signature's Id"));
            }
            const xml up = child_of(l.qp, Xades, "UnsignedProperties");
            l.usp = child_of(up, Xades, "UnsignedSignatureProperties");
            if (l.usp.exists()) {
                // the QualifyingProperties' path is the SignedProperties' but its last step
                const std::vector<size_t> qp_path(l.sp_path.begin(), l.sp_path.end() - 1);
                l.usp_path = path_of(path_of(qp_path, l.qp, up), up, l.usp);
            }
            return l;
        }

        // The octets a Reference digests (XML Signature §4.4.3, the
        // transforms the module takes): the node it covers into node
        expected<string, error> octets_of(const string& text, const Located& l, const Reference& r, const span<const byte>* detached, xml& node) {
            const std::string_view u = r.uri.as_string_view();
            if (u.empty() || u[0] == '#') {
                std::vector<size_t> path;
                if (u.empty()) {
                    node = l.root;
                } else {
                    const size_t n = xd::find_id(l.root, string(u.substr(1)), id_attributes(), node, path);
                    if (n != 1) {
                        return unexpected(fail(errc::verification, n == 0 ? "a Reference to an ID no element carries"
                                                                            : "a Reference to an ID two elements carry (signature wrapping)"));
                    }
                }
                const bool covers = xd::path_within(l.sig_path, path);
                if (r.enveloped && !covers) {
                    return unexpected(fail(errc::verification, "an enveloped transform on a Reference outside the signature's element"));
                }
                if (r.base64) {
                    auto d = unb64(node.text());
                    if (!d) {
                        return unexpected(fail(errc::verification, "a base64 transform over text that is not base64"));
                    }
                    return string(std::string_view(reinterpret_cast<const char*>(d->data()), d->size()));
                }
                const auto c = r.c14n ? *r.c14n : *xd::canonical(string(std::string(xd::c14n_10)));
                if (u.empty()) {
                    return xd::canonical_document(text, l.root, c, r.enveloped ? l.sig : xml());
                }
                return xd::canonical_at(l.root, path, c, r.enveloped ? l.sig : xml());
            }
            if (!detached) {
                return unexpected(fail(errc::malformed, "a Reference outside the document without its data (verify_detached, extend_detached)"));
            }
            if (r.enveloped || r.base64 || r.c14n) {
                return unexpected(fail(errc::unsupported, "a Reference outside the document with transforms"));
            }
            node = xml();
            return string(std::string_view(reinterpret_cast<const char*>(detached->data()), detached->size()));
        }

        // The external References: at most one, the data given covers it
        expected<void, error> check_externals(const Located& l, const span<const byte>* detached) {
            size_t external = 0;
            for (const auto& r : l.references) {
                external += !r.uri.empty() && r.uri.as_string_view()[0] != '#' ? 1 : 0;
            }
            if (external > 1) {
                return unexpected(fail(errc::unsupported, "more than one Reference outside the document"));
            }
            if (detached && external == 0) {
                return unexpected(fail(errc::malformed, "data given for a signature with no Reference outside the document"));
            }
            return {};
        }

        // The signer's certificate: the first of SigningCertificateV2 (or
        // SigningCertificate) among KeyInfo's and the extra
        expected<x509::certificate, error> signer_of(const Located& l, const x509::chain& extra) {
            const xml ssp = child_of(l.sp, Xades, "SignedSignatureProperties");
            xml list = child_of(ssp, Xades, "SigningCertificateV2");
            if (!list.exists()) {
                list = child_of(ssp, Xades, "SigningCertificate");
            }
            const xml cert = child_of(list, Xades, "Cert");
            const xml digest = child_of(cert, Xades, "CertDigest");
            if (!digest.exists()) {
                return unexpected(fail(errc::verification, "SignedProperties without SigningCertificateV2"));
            }
            const xml dm = xd::first_ds(digest, "DigestMethod");
            auto h = dm.exists() ? hash_of_uri(dm.attribute("Algorithm", "").as_string_view()) : nullopt;
            auto want = unb64(xd::first_ds(digest, "DigestValue").text());
            if (!h || !want) {
                return unexpected(fail(errc::unsupported, "a SigningCertificateV2 digest other than SHA-256, SHA-384, SHA-512"));
            }
            auto matches = [&](const x509::certificate& c) {
                auto d = cms::digest_of_bytes(*h, c.raw());
                return same(span<const byte>(d.data(), d.size()), span<const byte>(want->data(), want->size()));
            };
            for (const auto& data : xd::elements(l.key_info)) {
                if (!xd::is_ds(data, "X509Data")) {
                    continue;
                }
                for (const auto& x : xd::elements(data)) {
                    if (!xd::is_ds(x, "X509Certificate")) {
                        continue;
                    }
                    auto der = unb64(x.text());
                    auto c = der ? x509::certificate::parse(span<const byte>(der->data(), der->size())) : unexpected(fail(errc::malformed, "x"));
                    if (c && matches(*c)) {
                        return *c;
                    }
                }
            }
            for (const auto& c : extra) {
                if (matches(c)) {
                    return c;
                }
            }
            return unexpected(fail(errc::verification, "the certificate SigningCertificateV2 names is neither in KeyInfo nor given (signing certificate)"));
        }

        x509::chain key_info_certificates(const Located& l) {
            x509::chain out;
            for (const auto& data : xd::elements(l.key_info)) {
                for (const auto& x : xd::elements(data)) {
                    if (xd::is_ds(x, "X509Certificate")) {
                        if (auto der = unb64(x.text())) {
                            if (auto c = x509::certificate::parse(span<const byte>(der->data(), der->size()))) {
                                out.push_back(*c);
                            }
                        }
                    }
                }
            }
            ec::make_unique(out);
            return out;
        }

        // CertificateValues and RevocationValues into data
        void direct_values_of(const xml& p, esig::validation_data& d) {
            if (is(p, Xades, "CertificateValues")) {
                for (const auto& c : xd::elements(p)) {
                    if (is(c, Xades, "EncapsulatedX509Certificate")) {
                        if (auto der = unb64(c.text())) {
                            if (auto cert = x509::certificate::parse(span<const byte>(der->data(), der->size()))) {
                                d.certificates.push_back(*cert);   // the caller makes them unique once
                            }
                        }
                    }
                }
            } else if (is(p, Xades, "RevocationValues")) {
                for (const auto& c : xd::elements(child_of(p, Xades, "CRLValues"))) {
                    if (is(c, Xades, "EncapsulatedCRLValue")) {
                        if (auto der = unb64(c.text())) {
                            if (auto crl = x509::revocation_list::parse(span<const byte>(der->data(), der->size()))) {
                                d.crls.push_back(std::move(*crl));
                            }
                        }
                    }
                }
                for (const auto& c : xd::elements(child_of(p, Xades, "OCSPValues"))) {
                    if (is(c, Xades, "EncapsulatedOCSPValue")) {
                        if (auto der = unb64(c.text())) {
                            if (auto r = x509::ocsp_response::parse(span<const byte>(der->data(), der->size()))) {
                                d.ocsp.push_back(std::move(*r));
                            }
                        }
                    }
                }
            }
        }

        // The same of an unsigned property: alone, or the children of
        // TimeStampValidationData and AnyValidationData (one level: their
        // type holds the two, nothing nested)
        void values_of(const xml& p, esig::validation_data& d) {
            if (is(p, Xades141, "TimeStampValidationData") || is(p, Xades141, "AnyValidationData")) {
                for (const auto& c : xd::elements(p)) {
                    direct_values_of(c, d);
                }
            } else {
                direct_values_of(p, d);
            }
        }

        vector<tsp::token> tokens_of(const xml& container) {
            vector<tsp::token> out;
            for (const auto& c : xd::elements(container)) {
                if (is(c, Xades, "EncapsulatedTimeStamp")) {
                    if (auto der = unb64(c.text())) {
                        if (auto t = tsp::token::parse(span<const byte>(der->data(), der->size()))) {
                            out.push_back(std::move(*t));
                        }
                    }
                }
            }
            return out;
        }

        // Whether two canonicalizations write the same bytes of a node
        bool same_c14n(const xml::canonical_options& a, const xml::canonical_options& b) noexcept {
            if (a.method != b.method || a.comments != b.comments || a.inclusive_prefixes.size() != b.inclusive_prefixes.size()) {
                return false;
            }
            for (size_t i = 0; i < a.inclusive_prefixes.size(); ++i) {
                if (a.inclusive_prefixes[i] != b.inclusive_prefixes[i]) {
                    return false;
                }
            }
            return true;
        }

        std::vector<size_t> step(std::vector<size_t> path, size_t i) {
            path.push_back(i);
            return path;
        }

        // The digests of archive time-stamps' inputs (EN 319 132-1
        // §5.5.2.3): the references' octets, SignedInfo, SignatureValue,
        // KeyInfo, the unsigned signature properties before the time-stamp,
        // the other ds:Objects. Each part canonicalized from its own node
        // (canonical_at: its path and its subtree, never the document from
        // the root, which made a part per unsigned property or ds:Object
        // cost the whole document, the review of c1-g13's C1). The
        // references' octets are made once and hashed once for each hash
        // asked (prepare); a time-stamp of the same canonicalization and
        // hash as the one before, further on, carries on from that one's
        // hash by the properties between them (the ds:Objects' bytes
        // kept for the run). So a verification costs its references once
        // and its signature once for each change of canonicalization or
        // hash among its archive time-stamps (at most 64 of them,
        // MaxArchiveTimeStamps): linear in the input
        class ArchiveInputs {
        public:
            ArchiveInputs(const string& text, const Located& l, const span<const byte>* detached) noexcept
            : _text(text), _l(l), _detached(detached) {
            }

            // The references' octets hashed by each of the hashes
            expected<void, error> prepare(const std::vector<hash_id>& hashes) {
                std::vector<ec::Hasher> hs;
                for (hash_id h : hashes) {
                    if (ec::stamp_hash(h) && !prefix(h)) {
                        hs.emplace_back(h);
                    }
                }
                if (hs.empty()) {
                    return {};
                }
                for (const auto& r : _l.references) {
                    xml node;
                    auto o = octets_of(_text, _l, r, _detached, node);
                    if (!o) {
                        return unexpected(o.error());
                    }
                    for (auto& h : hs) {
                        h.update(o->as_string_view());
                    }
                }
                for (auto& h : hs) {
                    _prefixes.push_back(std::move(h));
                }
                return {};
            }

            // The digest by h of the input of a time-stamp after the first
            // `before` unsigned signature properties, canonicalized by c
            expected<vector<byte>, error> digest(size_t before, const xml::canonical_options& c, hash_id h) {
                if (!ec::stamp_hash(h)) {
                    return unexpected(fail(errc::unsupported, "an archive time-stamp of a hash other than SHA-256, SHA-384, SHA-512"));
                }
                if (!_run || !same_c14n(c, _c) || h != _run->id() || before < _done) {
                    if (!prefix(h)) {
                        if (auto p = prepare({h}); !p) {
                            return unexpected(p.error());
                        }
                    }
                    if (!_l.value.exists()) {
                        return unexpected(fail(errc::malformed, "a Signature without SignatureValue"));
                    }
                    _run = *prefix(h);
                    _c = c;
                    _run->update(canon(_l.si_path).as_string_view());
                    _run->update(canon(_l.value_path).as_string_view());
                    if (_l.key_info.exists()) {
                        _run->update(canon(_l.key_info_path).as_string_view());
                    }
                    _done = 0;
                    _at = 0;
                    _objects.clear();
                    const auto children = _l.sig.children();
                    for (size_t i = 0; i < children.size(); ++i) {
                        if (xd::is_ds(children[i], "Object") && !child_of(children[i], Xades, "QualifyingProperties").exists()) {
                            _objects += canon(step(_l.sig_path, i)).as_string_view();
                        }
                    }
                }
                const auto props = _l.usp.children();
                while (_done < before && _at < props.size()) {
                    if (props[_at].is_element()) {
                        _run->update(canon(step(_l.usp_path, _at)).as_string_view());
                        ++_done;
                    }
                    ++_at;
                }
                ec::Hasher out = *_run;
                out.update(std::string_view(_objects));
                return out.digest();
            }

        private:
            const ec::Hasher* prefix(hash_id h) const noexcept {
                for (const auto& p : _prefixes) {
                    if (p.id() == h) {
                        return &p;
                    }
                }
                return nullptr;
            }

            string canon(const std::vector<size_t>& path) const {
                return xd::canonical_at(_l.root, path, _c, xml());
            }

            const string& _text;
            const Located& _l;
            const span<const byte>* _detached;   // the caller's, for the verification that made this object and outlives it
            std::vector<ec::Hasher> _prefixes;    // the references' octets, one a hash
            optional<ec::Hasher> _run;            // the run: the prefix, SignedInfo .. the first _done properties
            xml::canonical_options _c;            // the run's canonicalization (its subtree and exclusion none)
            size_t _done = 0;                     // the properties hashed
            size_t _at = 0;                       // the next child of UnsignedSignatureProperties to look at
            std::string _objects;                 // the other ds:Objects canonicalized by _c
        };

        std::string time_text(const time::datetime& t) {
            return std::string(time::datetime::from_unix(t.unix_seconds(), time::zone::utc()).format(time::rfc3339).as_string_view());
        }

        std::string digest_xml(hash_id h, const vector<byte>& d) {
            return "<ds:DigestMethod Algorithm=\"" + std::string(digest_uri(h)) + "\"/><ds:DigestValue>" + b64(span<const byte>(d.data(), d.size())) +
                   "</ds:DigestValue>";
        }

        std::string signed_properties(const std::string& sp_id, const x509::certificate& signer, const esig::sign_options& o, hash_id h,
                                      const std::string& data_ref, const std::string& mime) {
            std::string s = "<xades:SignedProperties Id=\"" + sp_id + "\"><xades:SignedSignatureProperties>";
            s += "<xades:SigningTime>" + time_text(o.signing_time ? *o.signing_time : time::now()) + "</xades:SigningTime>";
            s += "<xades:SigningCertificateV2><xades:Cert><xades:CertDigest>" + digest_xml(h, cms::digest_of_bytes(h, signer.raw())) +
                 "</xades:CertDigest></xades:Cert></xades:SigningCertificateV2>";
            if (o.policy) {
                s += "<xades:SignaturePolicyIdentifier><xades:SignaturePolicyId><xades:SigPolicyId><xades:Identifier Qualifier=\"OIDAsURN\">urn:oid:" +
                     escape(o.policy->id.as_string_view()) + "</xades:Identifier></xades:SigPolicyId><xades:SigPolicyHash>" +
                     digest_xml(o.policy->hash == hash_id::sha1 ? hash_id::sha256 : o.policy->hash, o.policy->digest) + "</xades:SigPolicyHash>";
                if (!o.policy->uri.empty()) {
                    s += "<xades:SigPolicyQualifiers><xades:SigPolicyQualifier><xades:SPURI>" + escape(o.policy->uri.as_string_view()) +
                         "</xades:SPURI></xades:SigPolicyQualifier></xades:SigPolicyQualifiers>";
                }
                s += "</xades:SignaturePolicyId></xades:SignaturePolicyIdentifier>";
            }
            if (o.place) {
                const auto& p = *o.place;
                s += "<xades:SignatureProductionPlaceV2>";
                auto part = [&](const char* name, const string& v) {
                    if (!v.empty()) {
                        s += std::string("<xades:") + name + ">" + escape(v.as_string_view()) + "</xades:" + name + ">";
                    }
                };
                part("City", p.city);
                part("StreetAddress", p.street);
                part("StateOrProvince", p.region);
                part("PostalCode", p.postal_code);
                part("CountryName", p.country);
                s += "</xades:SignatureProductionPlaceV2>";
            }
            if (!o.roles.empty()) {
                s += "<xades:SignerRoleV2><xades:ClaimedRoles>";
                for (const auto& r : o.roles) {
                    s += "<xades:ClaimedRole>" + escape(r.as_string_view()) + "</xades:ClaimedRole>";
                }
                s += "</xades:ClaimedRoles></xades:SignerRoleV2>";
            }
            s += "</xades:SignedSignatureProperties><xades:SignedDataObjectProperties>";
            s += "<xades:DataObjectFormat ObjectReference=\"#" + data_ref + "\"><xades:MimeType>" + escape(mime) + "</xades:MimeType></xades:DataObjectFormat>";
            if (o.commitment != esig::commitment::none) {
                s += "<xades:CommitmentTypeIndication><xades:CommitmentTypeId><xades:Identifier>" + std::string(commitment_uri(o.commitment)) +
                     "</xades:Identifier></xades:CommitmentTypeId><xades:AllSignedDataObjects/></xades:CommitmentTypeIndication>";
            }
            s += "</xades:SignedDataObjectProperties></xades:SignedProperties>";
            return s;
        }

        enum class Form : uint8_t { enveloped, detached, enveloping };

        // A random marker the value's place is held by (one the document
        // could hold already would name another place); replaced where it
        // was put, never searched for
        std::string marker() {
            return fresh_id("SGCL-XADES-") + fresh_id("-");
        }

        // The offset in text the new unsigned property goes to, and what
        // wraps it: the end of UnsignedSignatureProperties, else the start of
        // UnsignedProperties' content, else the end of QualifyingProperties
        struct Insertion {
            size_t at = 0;
            std::string open, close;
        };

        expected<Insertion, error> insertion_of(const string& text, const string& sig_id) {
            xml::reader r(text, {.keep_comments = true, .keep_whitespace = true});
            int in_sig = -1, in_qp = -1, in_up = -1, in_usp = -1;
            optional<size_t> usp_end, up_start, qp_end;
            for (;;) {
                const size_t at = size_t(r.offset());
                const int depth = int(r.depth());
                auto t = r.next();
                if (!t) {
                    break;
                }
                if (t->type() == xml::token::kind::start_element) {
                    if (in_sig < 0 && t->namespace_uri().as_string_view() == Ds && t->local_name().as_string_view() == "Signature" && t->attribute("Id", "") == sig_id) {
                        in_sig = depth;
                    } else if (in_sig >= 0 && in_qp < 0 && t->namespace_uri().as_string_view() == Xades && t->local_name().as_string_view() == "QualifyingProperties") {
                        in_qp = depth;
                    } else if (in_qp >= 0 && in_up < 0 && depth == in_qp + 1 && t->namespace_uri().as_string_view() == Xades && t->local_name().as_string_view() == "UnsignedProperties") {
                        in_up = depth;
                        up_start = size_t(r.offset());
                    } else if (in_up >= 0 && in_usp < 0 && depth == in_up + 1 && t->namespace_uri().as_string_view() == Xades &&
                               t->local_name().as_string_view() == "UnsignedSignatureProperties") {
                        in_usp = depth;
                    }
                } else if (t->type() == xml::token::kind::end_element) {
                    if (in_usp >= 0 && depth == in_usp + 1 && !usp_end) {
                        usp_end = at;
                    } else if (in_qp >= 0 && depth == in_qp + 1 && !qp_end) {
                        qp_end = at;
                    }
                }
            }
            if (r.last_error()) {
                return unexpected(fail(errc::malformed, "the document is not XML: " + std::string(r.last_error()->message().as_string_view())));
            }
            const std::string_view v = text.as_string_view();
            auto end_tag = [&](size_t at) {
                return at + 1 < v.size() && v[at] == '<' && v[at + 1] == '/';
            };
            Insertion ins;
            if (usp_end) {
                if (!end_tag(*usp_end)) {
                    return unexpected(fail(errc::unsupported, "an empty-element UnsignedSignatureProperties"));
                }
                ins.at = *usp_end;
                return ins;
            }
            const std::string ns = " xmlns:xades=\"" + std::string(Xades) + "\"";
            if (up_start) {
                if (*up_start < 2 || v[*up_start - 2] == '/') {
                    return unexpected(fail(errc::unsupported, "an empty-element UnsignedProperties"));
                }
                ins.at = *up_start;
                ins.open = "<xades:UnsignedSignatureProperties" + ns + ">";
                ins.close = "</xades:UnsignedSignatureProperties>";
                return ins;
            }
            if (!qp_end || !end_tag(*qp_end)) {
                return unexpected(fail(errc::malformed, "no QualifyingProperties of the Signature to raise"));
            }
            ins.at = *qp_end;
            ins.open = "<xades:UnsignedProperties" + ns + "><xades:UnsignedSignatureProperties>";
            ins.close = "</xades:UnsignedSignatureProperties></xades:UnsignedProperties>";
            return ins;
        }

        expected<string, error> add_unsigned(const string& text, const string& sig_id, const std::string& property) {
            auto ins = insertion_of(text, sig_id);
            if (!ins) {
                return unexpected(ins.error());
            }
            std::string out(text.as_string_view());
            out.insert(ins->at, ins->open + property + ins->close);
            return string(out);
        }

        // Namespace declarations a new property carries, whatever prefixes the signature uses
        std::string declarations(bool v141) {
            std::string s = " xmlns:ds=\"" + std::string(Ds) + "\" xmlns:xades=\"" + std::string(Xades) + "\"";
            if (v141) {
                s += " xmlns:xades141=\"" + std::string(Xades141) + "\"";
            }
            return s;
        }

        std::string time_stamp_xml(const char* element, bool v141, const tsp::token& t) {
            return std::string("<") + element + declarations(v141) + " Id=\"" + fresh_id("TS-") + "\"><ds:CanonicalizationMethod Algorithm=\"" +
                   std::string(xd::exc_c14n) + "\"/><xades:EncapsulatedTimeStamp>" + b64(t.raw()) + "</xades:EncapsulatedTimeStamp></" + element + ">";
        }

        std::string certificate_values(const x509::chain& certs) {
            std::string s = "<xades:CertificateValues>";
            for (const auto& c : certs) {
                s += "<xades:EncapsulatedX509Certificate>" + b64(c.raw()) + "</xades:EncapsulatedX509Certificate>";
            }
            return s + "</xades:CertificateValues>";
        }

        std::string revocation_values(const vector<x509::revocation_list>& crls, const vector<x509::ocsp_response>& ocsp) {
            std::string s = "<xades:RevocationValues>";
            if (!crls.empty()) {
                s += "<xades:CRLValues>";
                for (const auto& c : crls) {
                    s += "<xades:EncapsulatedCRLValue>" + b64(c.raw()) + "</xades:EncapsulatedCRLValue>";
                }
                s += "</xades:CRLValues>";
            }
            if (!ocsp.empty()) {
                s += "<xades:OCSPValues>";
                for (const auto& r : ocsp) {
                    s += "<xades:EncapsulatedOCSPValue>" + b64(r.raw()) + "</xades:EncapsulatedOCSPValue>";
                }
                s += "</xades:OCSPValues>";
            }
            return s + "</xades:RevocationValues>";
        }

        // Whether revocation data is about a certificate of the chain: a CRL
        // of an issuer in it, an OCSP response naming a serial of it; the
        // chain's subjects and serials looked up by their bytes (the chain
        // holds KeyInfo's certificates: a scan of it per item was quadratic)
        struct ChainNames {
            explicit ChainNames(const x509::chain& chain) {
                for (const auto& c : chain) {
                    subjects.insert(c.raw_subject());
                    serials.insert(span<const byte>(c.serial_number().data(), c.serial_number().size()));
                }
            }

            bool about(const x509::revocation_list& crl) const noexcept {
                return subjects.contains(crl.raw_issuer());
            }

            bool about(const x509::ocsp_response& r) const noexcept {
                for (const auto& s : r.responses()) {
                    if (serials.contains(span<const byte>(s.serial_number.data(), s.serial_number.size()))) {
                        return true;
                    }
                }
                return false;
            }

            ec::BytesSet subjects, serials;
        };

        async::task<expected<string, error>> raise(string text, span<const byte> detached, esig::sign_options o, x509::chain known) {
            if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                throw std::invalid_argument("sgcl::crypto::xades: a level of B-T or above without sign_options::timestamps");
            }
            const span<const byte>* data = detached.empty() ? nullptr : &detached;
            const hash_id h = o.hash == hash_id::sha1 ? hash_id::sha256 : o.hash;
            auto l = locate(text);
            if (!l) {
                co_return unexpected(l.error());
            }
            if (int(o.level) >= int(level::b_t)) {
                bool stamped = false;
                for (const auto& p : xd::elements(l->usp)) {
                    // as verify reads it: a container whose tokens do not read is no time-stamp
                    stamped = stamped || (is(p, Xades, "SignatureTimeStamp") && !tokens_of(p).empty());
                }
                if (!stamped) {
                    if (!l->value.exists()) {
                        co_return unexpected(fail(errc::malformed, "a Signature without SignatureValue"));
                    }
                    const string sv = xd::canonical_at(l->root, l->value_path, exc(), xml());
                    auto t = co_await ec::stamp(o, h, cms::digest_of_bytes(h, bytes_of(sv)));
                    if (!t) {
                        co_return unexpected(t.error());
                    }
                    auto next = add_unsigned(text, l->sig_id, time_stamp_xml("xades:SignatureTimeStamp", false, *t));
                    if (!next) {
                        co_return unexpected(next.error());
                    }
                    text = *next;
                }
            }
            if (int(o.level) >= int(level::b_lt)) {
                l = locate(text);
                if (!l) {
                    co_return unexpected(l.error());
                }
                const x509::chain in_key_info = key_info_certificates(*l);
                x509::chain extra = known;
                ec::append_unique(extra, in_key_info);
                ec::append_unique(extra, o.certificates);
                auto signer = signer_of(*l, extra);
                if (!signer) {
                    co_return unexpected(signer.error());
                }
                x509::chain chain{*signer};
                ec::append_unique(chain, extra);
                x509::chain tsas;
                esig::validation_data have;
                bool has_values = false;
                for (const auto& p : xd::elements(l->usp)) {
                    if (is(p, Xades, "SignatureTimeStamp") || is(p, Xades141, "ArchiveTimeStamp")) {
                        for (const auto& t : tokens_of(p)) {
                            for (const auto& c : t.certificates()) {
                                tsas.push_back(c);
                            }
                        }
                    }
                    has_values = has_values || is(p, Xades, "CertificateValues") || is(p, Xades, "RevocationValues");
                    values_of(p, have);
                }
                ec::make_unique(tsas);
                ec::make_unique(have.certificates);
                vector<x509::chain> chains{chain};
                if (!tsas.empty()) {
                    chains.push_back(tsas);
                }
                auto got = co_await ec::gather(o, chains);
                if (!got) {
                    co_return unexpected(got.error());
                }
                // the signer's chain in CertificateValues and RevocationValues (once);
                // the rest, and what a later raise adds, in AnyValidationData
                x509::chain own_certs, other_certs;
                vector<x509::revocation_list> own_crls, other_crls;
                vector<x509::ocsp_response> own_ocsp, other_ocsp;
                x509::chain all = chain;
                ec::append_unique(all, tsas);
                ec::append_unique(all, got->certificates);
                // what the signature holds, looked up by the bytes (a scan of
                // the held ones for each was quadratic in a signature's data)
                ec::BytesSet present, in_chain, crls_held, ocsp_held;
                const ChainNames names(chain);
                for (const auto& c : in_key_info) {
                    present.insert(c.raw());
                }
                for (const auto& c : have.certificates) {
                    present.insert(c.raw());
                }
                for (const auto& c : chain) {
                    in_chain.insert(c.raw());
                }
                for (const auto& c : have.crls) {
                    crls_held.insert(c.raw());
                }
                for (const auto& r : have.ocsp) {
                    ocsp_held.insert(r.raw());
                }
                for (const auto& c : all) {
                    if (present.contains(c.raw())) {
                        continue;
                    }
                    (!has_values && in_chain.contains(c.raw()) ? own_certs : other_certs).push_back(c);
                }
                for (const auto& c : got->crls) {
                    if (!crls_held.contains(c.raw())) {
                        (!has_values && names.about(c) ? own_crls : other_crls).push_back(c);
                    }
                }
                for (const auto& r : got->ocsp) {
                    if (!ocsp_held.contains(r.raw())) {
                        (!has_values && names.about(r) ? own_ocsp : other_ocsp).push_back(r);
                    }
                }
                std::string props;
                if (!own_certs.empty()) {
                    props += "<xades:CertificateValues" + declarations(false) + certificate_values(own_certs).substr(std::string("<xades:CertificateValues").size());
                }
                if (!own_crls.empty() || !own_ocsp.empty()) {
                    props += "<xades:RevocationValues" + declarations(false) +
                             revocation_values(own_crls, own_ocsp).substr(std::string("<xades:RevocationValues").size());
                }
                if (!other_certs.empty() || !other_crls.empty() || !other_ocsp.empty()) {
                    props += "<xades141:AnyValidationData" + declarations(true) + ">";
                    if (!other_certs.empty()) {
                        props += certificate_values(other_certs);
                    }
                    if (!other_crls.empty() || !other_ocsp.empty()) {
                        props += revocation_values(other_crls, other_ocsp);
                    }
                    props += "</xades141:AnyValidationData>";
                }
                if (!props.empty()) {
                    auto next = add_unsigned(text, l->sig_id, props);
                    if (!next) {
                        co_return unexpected(next.error());
                    }
                    text = *next;
                }
            }
            if (o.level == level::b_lta) {
                l = locate(text);
                if (!l) {
                    co_return unexpected(l.error());
                }
                if (auto e = check_externals(*l, nullptr); !e) {
                    co_return unexpected(e.error());
                }
                bool external = false;
                for (const auto& r : l->references) {
                    external = external || (!r.uri.empty() && r.uri.as_string_view()[0] != '#');
                }
                if (external && !data) {
                    co_return unexpected(fail(errc::malformed, "a detached signature raised to B-LTA without its data: extend_detached"));
                }
                ArchiveInputs inputs(text, *l, external ? data : nullptr);
                auto digest = inputs.digest(xd::elements(l->usp).size(), exc(), h);
                if (!digest) {
                    co_return unexpected(digest.error());
                }
                auto t = co_await ec::stamp(o, h, std::move(*digest));
                if (!t) {
                    co_return unexpected(t.error());
                }
                auto next = add_unsigned(text, l->sig_id, time_stamp_xml("xades141:ArchiveTimeStamp", true, *t));
                if (!next) {
                    co_return unexpected(next.error());
                }
                text = *next;
            }
            co_return text;
        }

        // The signature made, the key's one use on this thread's stack:
        // opened before anything reads the key (a pkcs12 file's held open
        // against its close()), ended before make's first co_await (DESIGN
        // 1035 round 3)
        expected<std::string, error> signed_text(Form form, const string& document, span<const byte> data, const string& uri,
                                                 const x509::certificate& signer, const x509::signing_key& key, const esig::sign_options& o) {
            const x509::detail::SignerUse use(key);
            if (!use) {
                return unexpected(x509::detail::SignerUse::closed());
            }
            auto spki = key.public_key_der();
            if (!same(span<const byte>(spki.data(), spki.size()), signer.raw_subject_public_key_info())) {
                throw std::invalid_argument("sgcl::crypto::xades: the certificate is not the key's");
            }
            if (key.kind() == x509::key_kind::ed448) {
                throw std::invalid_argument("sgcl::crypto::xades: an Ed448 key does not sign XAdES");
            }
            if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                throw std::invalid_argument("sgcl::crypto::xades: a level of B-T or above without sign_options::timestamps");
            }
            const hash_id h = o.hash == hash_id::sha1 ? hash_id::sha256 : o.hash;
            const std::string sig_id = fresh_id("S-"), ref_id = fresh_id("R-"), sp_id = fresh_id("SP-"), obj_id = fresh_id("O-");
            const std::string m_data = marker(), m_sp = marker(), m_value = marker();
            // the data's Reference
            std::string data_ref = "<ds:Reference Id=\"" + ref_id + "\" URI=\"";
            std::string mime(o.content_type.as_string_view());
            size_t at = 0;
            if (form == Form::enveloped) {
                auto doc = xml::parse(document, {.keep_whitespace = true});
                if (!doc) {
                    return unexpected(fail(errc::malformed, "the document is not XML: " + std::string(doc.error().message().as_string_view())));
                }
                if (xd::is_ds(*doc, "Signature")) {
                    return unexpected(fail(errc::malformed, "the document element is a Signature (extend raises one)"));
                }
                for (const auto& c : doc->children()) {
                    if (xd::is_ds(c, "Signature")) {
                        return unexpected(fail(errc::malformed, "the document element holds a Signature already"));
                    }
                }
                if (!o.id.empty()) {
                    bool has = false;
                    for (const auto& a : id_attributes()) {
                        auto v = doc->attribute(a);
                        has = has || (v && *v == o.id);
                    }
                    if (!has) {
                        return unexpected(fail(errc::malformed, "the document element has no ID " + std::string(o.id.as_string_view())));
                    }
                    data_ref += "#" + escape(o.id.as_string_view());
                }
                data_ref += "\"><ds:Transforms><ds:Transform Algorithm=\"" + std::string(xd::enveloped) + "\"/><ds:Transform Algorithm=\"" +
                            std::string(xd::exc_c14n) + "\"/></ds:Transforms>";
                auto ip = xd::insertion_point(document, o.insert_after);
                if (!ip) {
                    return unexpected(fail(ip.error().code(), std::string(ip.error().message().as_string_view())));
                }
                at = *ip;
                if (mime.empty()) {
                    mime = "text/xml";
                }
            } else if (form == Form::detached) {
                if (uri.empty() || uri.as_string_view()[0] == '#') {
                    throw std::invalid_argument("sgcl::crypto::xades: a detached signature's URI names data outside the document (not empty, no '#')");
                }
                data_ref += escape(uri.as_string_view()) + "\">";
                if (mime.empty()) {
                    mime = "application/octet-stream";
                }
            } else {
                data_ref += "#" + obj_id + "\"><ds:Transforms><ds:Transform Algorithm=\"" + std::string(Base64Transform) + "\"/></ds:Transforms>";
                if (mime.empty()) {
                    mime = "application/octet-stream";
                }
            }
            data_ref += "<ds:DigestMethod Algorithm=\"" + std::string(digest_uri(h)) + "\"/><ds:DigestValue>";
            std::string sig = "<ds:Signature xmlns:ds=\"" + std::string(Ds) + "\" Id=\"" + sig_id + "\"><ds:SignedInfo><ds:CanonicalizationMethod Algorithm=\"" +
                              std::string(xd::exc_c14n) + "\"/><ds:SignatureMethod Algorithm=\"" + method_of(key.kind()) + "\"/>" + data_ref;
            const size_t data_at = sig.size();
            sig += m_data + "</ds:DigestValue></ds:Reference><ds:Reference Type=\"" + std::string(SignedPropertiesType) + "\" URI=\"#" + sp_id +
                   "\"><ds:Transforms><ds:Transform Algorithm=\"" + std::string(xd::exc_c14n) + "\"/></ds:Transforms><ds:DigestMethod Algorithm=\"" +
                   std::string(digest_uri(h)) + "\"/><ds:DigestValue>";
            const size_t sp_at = sig.size();
            sig += m_sp + "</ds:DigestValue></ds:Reference></ds:SignedInfo><ds:SignatureValue Id=\"" + fresh_id("SV-") + "\">";
            const size_t value_at = sig.size();
            sig += m_value + "</ds:SignatureValue><ds:KeyInfo><ds:X509Data><ds:X509Certificate>" + b64(signer.raw()) + "</ds:X509Certificate>";
            for (const auto& c : o.certificates) {
                sig += "<ds:X509Certificate>" + b64(c.raw()) + "</ds:X509Certificate>";
            }
            sig += "</ds:X509Data></ds:KeyInfo>";
            if (form == Form::enveloping) {
                sig += "<ds:Object Id=\"" + obj_id + "\" Encoding=\"" + std::string(Base64Transform) + "\">" + b64(data) + "</ds:Object>";
            }
            sig += "<ds:Object><xades:QualifyingProperties xmlns:xades=\"" + std::string(Xades) + "\" Target=\"#" + sig_id + "\">" +
                   signed_properties(sp_id, signer, o, h, ref_id, mime) + "</xades:QualifyingProperties></ds:Object></ds:Signature>";
            std::string out;
            if (form == Form::enveloped) {
                out = std::string(document.as_string_view());
                out.insert(at, sig);
            } else {
                out = sig;
                at = 0;
            }
            // the digests over the Signature as it stands (the enveloped
            // transform leaves it out; the markers are inside SignedInfo, which
            // no Reference covers), then the value over the canonical SignedInfo
            auto l = locate(string(out), true);
            if (!l) {
                return unexpected(l.error());
            }
            const span<const byte>* ext = form == Form::detached ? &data : nullptr;
            xml node;
            auto data_octets = octets_of(string(out), *l, l->references[0], ext, node);
            if (!data_octets) {
                return unexpected(data_octets.error());
            }
            auto d1 = cms::digest_of_bytes(h, bytes_of(*data_octets));
            const string sp_bytes = xd::canonical_at(l->root, l->sp_path, exc(), xml());
            auto d2 = cms::digest_of_bytes(h, bytes_of(sp_bytes));
            const std::string v1 = b64(span<const byte>(d1.data(), d1.size())), v2 = b64(span<const byte>(d2.data(), d2.size()));
            out.replace(at + data_at, m_data.size(), v1);
            const ptrdiff_t shift1 = ptrdiff_t(v1.size()) - ptrdiff_t(m_data.size());
            out.replace(size_t(ptrdiff_t(at + sp_at) + shift1), m_sp.size(), v2);
            const ptrdiff_t shift2 = shift1 + ptrdiff_t(v2.size()) - ptrdiff_t(m_sp.size());
            l = locate(string(out), true);
            if (!l) {
                return unexpected(l.error());
            }
            const string si = xd::canonical_at(l->root, l->si_path, exc(), xml());
            const auto value = sign_value(use, si);
            if (!value) {
                return unexpected(value.error());   // review 1000 O-3: the token's failure, the signing function's error
            }
            out.replace(size_t(ptrdiff_t(at + value_at) + shift2), m_value.size(), b64(span<const byte>(value->data(), value->size())));
            return out;
        }

        async::task<expected<string, error>> make(Form form, string document, span<const byte> data, string uri, x509::certificate signer,
                                                  x509::signing_key key, esig::sign_options o) {
            auto out = signed_text(form, document, data, uri, signer, key, o);
            if (!out) {
                co_return unexpected(out.error());
            }
            if (o.level == level::b_b) {
                co_return string(*out);
            }
            co_return co_await raise(string(*out), form == Form::detached ? data : span<const byte>(), std::move(o), x509::chain{signer});
        }

        void read_properties(const Located& l, esig::report& rep) {
            const xml ssp = child_of(l.sp, Xades, "SignedSignatureProperties");
            if (auto t = time::datetime::parse(trimmed(child_of(ssp, Xades, "SigningTime").text()), time::rfc3339)) {
                rep.signing_time = *t;
            }
            const xml pid = child_of(child_of(ssp, Xades, "SignaturePolicyIdentifier"), Xades, "SignaturePolicyId");
            if (pid.exists()) {
                esig::policy p;
                const string id = trimmed(child_of(child_of(pid, Xades, "SigPolicyId"), Xades, "Identifier").text());
                p.id = id.as_string_view().starts_with("urn:oid:") ? string(id.as_string_view().substr(8)) : id;
                const xml hash = child_of(pid, Xades, "SigPolicyHash");
                const xml dm = xd::first_ds(hash, "DigestMethod");
                p.hash = dm.exists() ? hash_of_uri(dm.attribute("Algorithm", "").as_string_view()).value_or(hash_id::sha256) : hash_id::sha256;
                if (auto d = unb64(xd::first_ds(hash, "DigestValue").text())) {
                    p.digest = std::move(*d);
                }
                for (const auto& q : xd::elements(child_of(pid, Xades, "SigPolicyQualifiers"))) {
                    const xml u = child_of(q, Xades, "SPURI");
                    if (u.exists()) {
                        p.uri = trimmed(u.text());
                    }
                }
                rep.policy = p;
            }
            const xml place = child_of(ssp, Xades, "SignatureProductionPlaceV2");
            if (place.exists()) {
                esig::place p;
                p.city = trimmed(child_of(place, Xades, "City").text());
                p.street = trimmed(child_of(place, Xades, "StreetAddress").text());
                p.region = trimmed(child_of(place, Xades, "StateOrProvince").text());
                p.postal_code = trimmed(child_of(place, Xades, "PostalCode").text());
                p.country = trimmed(child_of(place, Xades, "CountryName").text());
                rep.place = p;
            }
            for (const auto& r : xd::elements(child_of(child_of(ssp, Xades, "SignerRoleV2"), Xades, "ClaimedRoles"))) {
                if (is(r, Xades, "ClaimedRole")) {
                    rep.roles.push_back(trimmed(r.text()));
                }
            }
            const xml sdop = child_of(l.sp, Xades, "SignedDataObjectProperties");
            const xml cti = child_of(sdop, Xades, "CommitmentTypeIndication");
            if (cti.exists()) {
                rep.commitment = commitment_of_uri(trimmed(child_of(child_of(cti, Xades, "CommitmentTypeId"), Xades, "Identifier").text()).as_string_view());
            }
        }

        expected<verified, error> check(const string& text, const span<const byte>* detached, const esig::verify_options& o) {
            auto l = locate(text);
            if (!l) {
                return unexpected(l.error());
            }
            if (auto e = check_externals(*l, detached); !e) {
                return unexpected(e.error());
            }
            // the SignedProperties Reference: one, of the Type, covering this Signature's SignedProperties
            size_t sp_refs = 0;
            for (const auto& r : l->references) {
                if (r.type.as_string_view() != SignedPropertiesType) {
                    continue;
                }
                ++sp_refs;
                xml node;
                std::vector<size_t> path;
                const size_t n = r.uri.as_string_view().size() > 1 && r.uri.as_string_view()[0] == '#' ? xd::find_id(l->root, string(r.uri.as_string_view().substr(1)), id_attributes(), node, path) : 0;
                if (n != 1 || path != l->sp_path) {
                    return unexpected(fail(errc::verification, "a SignedProperties Reference that does not cover the Signature's SignedProperties"));
                }
            }
            if (sp_refs != 1) {
                return unexpected(fail(errc::verification, sp_refs == 0 ? "no Reference of Type SignedProperties (the properties unsigned)"
                                                                        : "two References of Type SignedProperties"));
            }
            esig::validation_data data;
            data.certificates = key_info_certificates(*l);
            auto signer = signer_of(*l, o.chain.intermediates.certificates());
            if (!signer) {
                return unexpected(signer.error());
            }
            auto value = xd::signature_value(l->sig);
            if (!value) {
                return unexpected(fail(errc::malformed, "a SignatureValue that is not base64"));
            }
            const vector<byte> sig_bytes(reinterpret_cast<const byte*>(value->data()), reinterpret_cast<const byte*>(value->data()) + value->size());
            if (auto ok = check_value(l->method, *signer, xd::canonical_at(l->root, l->si_path, l->c14n, xml()), sig_bytes); !ok) {
                return unexpected(ok.error());
            }
            verified out;
            out.document = l->root;
            out.signature = l->sig;
            for (const auto& r : l->references) {
                xml node;
                auto bytes = octets_of(text, *l, r, detached, node);
                if (!bytes) {
                    return unexpected(bytes.error());
                }
                const auto d = cms::digest_of_bytes(r.hash, bytes_of(*bytes));
                if (!constant_time::equal(span<const byte>(d.data(), d.size()), span<const byte>(r.digest.data(), r.digest.size()))) {
                    return unexpected(fail(errc::verification, "a Reference's digest does not match"));
                }
                if (r.type.as_string_view() != SignedPropertiesType && node.exists()) {
                    out.references.push_back(node);
                }
            }
            esig::report rep;
            read_properties(*l, rep);
            const auto now = ec::now_of(o);
            // the unsigned properties: validation data, time-stamps
            struct Stamp {
                tsp::token token;
                size_t index;
                xml::canonical_options c14n;
            };
            vector<Stamp> sigtst, arcs;
            const auto props = xd::elements(l->usp);
            for (size_t i = 0; i < props.size(); ++i) {
                const auto& p = props[i];
                const bool sts = is(p, Xades, "SignatureTimeStamp"), ats = is(p, Xades141, "ArchiveTimeStamp");
                if (sts || ats) {
                    auto c = c14n_of(p);
                    if (!c) {
                        return unexpected(c.error());
                    }
                    for (auto& t : tokens_of(p)) {
                        for (const auto& cert : t.certificates()) {
                            data.certificates.push_back(cert);
                        }
                        (sts ? sigtst : arcs).push_back(Stamp{std::move(t), i, *c});
                    }
                } else {
                    values_of(p, data);
                }
            }
            // each certificate once (a scan per one added was quadratic), then one
            // pool of them for every time-stamp (TsaCheck)
            ec::make_unique(data.certificates);
            ec::TsaCheck tsa(o, data.certificates);
            std::string why;
            bool lta = !arcs.empty();
            if (arcs.size() > ec::MaxArchiveTimeStamps) {
                why = "more than 64 archive time-stamps";
                lta = false;
            }
            if (lta) {
                ArchiveInputs inputs(text, *l, detached);
                std::vector<hash_id> hashes;
                for (const auto& a : arcs) {
                    if (std::find(hashes.begin(), hashes.end(), a.token.hash()) == hashes.end()) {
                        hashes.push_back(a.token.hash());
                    }
                }
                if (auto p = inputs.prepare(hashes); !p) {
                    return unexpected(p.error());
                }
                for (size_t k = 0; k < arcs.size() && lta; ++k) {
                    const auto& tok = arcs[k].token;
                    const auto when = k + 1 < arcs.size() ? arcs[k + 1].token.time() : now;
                    if (!ec::stamp_hash(tok.hash())) {
                        why = "an archive time-stamp of a message imprint other than SHA-256, SHA-384, SHA-512 (SHA-1 refused as insecure)";
                        lta = false;
                        break;
                    }
                    auto d = inputs.digest(arcs[k].index, arcs[k].c14n, tok.hash());
                    if (!d) {
                        return unexpected(d.error());
                    }
                    auto v = tsa.check(tok, tok.hash(), span<const byte>(d->data(), d->size()), when);
                    if (!v) {
                        why = "an archive time-stamp that does not verify: " + std::string(v.error().message().as_string_view());
                        lta = false;
                        break;
                    }
                    rep.timestamps.push_back({esig::timestamp_kind::archive, v->time, v->tsa});
                }
            }
            const auto stamp_time = !arcs.empty() && lta ? arcs[0].token.time() : now;
            // the SignatureValue canonicalized once for each canonicalization asked
            vector<pair<xml::canonical_options, string>> values;
            ec::BytesSet seen_tokens;
            for (const auto& s : sigtst) {
                if (!seen_tokens.insert(s.token.raw())) {   // the token kept in sigtst: its bytes live
                    continue;   // the same token again: verified once
                }
                const string* sv = nullptr;
                for (const auto& v : values) {
                    sv = sv || !same_c14n(v.first, s.c14n) ? sv : &v.second;
                }
                if (!sv) {
                    // each costs the SignatureValue's size, which white space in its
                    // base64 lets an input choose: a few, not one a token
                    if (values.size() == MaxValueCanonicalizations) {
                        return unexpected(fail(errc::unsupported, "signature time-stamps of more than 4 canonicalizations"));
                    }
                    values.emplace_back(s.c14n, xd::canonical_at(l->root, l->value_path, s.c14n, xml()));
                    sv = &values.back().second;
                }
                auto v = tsa.check(s.token, s.token.hash(), cms::digest_of_bytes(s.token.hash(), bytes_of(*sv)), stamp_time);
                if (!v) {
                    return unexpected(fail(errc::verification, "a signature time-stamp that does not verify: " + std::string(v.error().message().as_string_view())));
                }
                rep.timestamps.push_back({esig::timestamp_kind::signature, v->time, v->tsa});
                if (!rep.proven_time || v->time.unix_micro() < rep.proven_time->unix_micro()) {
                    rep.proven_time = v->time;
                }
            }
            const auto at = rep.proven_time ? *rep.proven_time : now;
            auto chain = signer->verify(ec::signer_options(o, data.certificates, at));
            if (!chain) {
                return unexpected(chain.error());
            }
            rep.signer = *chain;
            level reached = level::b_b;
            if (rep.proven_time) {
                reached = level::b_t;
                ec::RevocationCheck revocation(data);   // each response and CRL verified once for a certificate
                auto lt = revocation.check(*chain, *rep.proven_time, Who);
                for (const auto& ts : rep.timestamps) {
                    if (lt && ts.kind == esig::timestamp_kind::signature) {
                        lt = revocation.check(ts.tsa, ts.time, Who);
                    }
                }
                if (lt) {
                    reached = lta ? level::b_lta : level::b_lt;
                } else {
                    why = std::string(lt.error().message().as_string_view());
                }
            } else {
                why = "no signature time-stamp";
            }
            if (auto r = ec::require(o, reached, why, Who); !r) {
                return unexpected(r.error());
            }
            rep.level = reached;
            out.signatures.push_back(std::move(rep));
            return out;
        }

        expected<verified, error> checked(const string& text, const span<const byte>* detached, const esig::verify_options& o) {
            try {
                return check(text, detached, o);
            } catch (const std::bad_alloc&) {
                throw;
            } catch (const std::invalid_argument&) {
                return unexpected(fail(errc::malformed, "a signature that does not read"));
            }
        }
    }
}

namespace sgcl::inline v1::crypto::xades {
    expected<string, error> sign_enveloped(const string& document, const x509::certificate& signer, const x509::signing_key& key, const esig::sign_options& o) {
        return detail::make(detail::Form::enveloped, document, span<const byte>(), string(), signer, key, o).wait();
    }

    expected<string, error> sign_detached(span<const byte> data, const string& uri, const x509::certificate& signer, const x509::signing_key& key,
                                          const esig::sign_options& o) {
        return detail::make(detail::Form::detached, string(), data, uri, signer, key, o).wait();
    }

    expected<string, error> sign_enveloping(span<const byte> data, const x509::certificate& signer, const x509::signing_key& key,
                                            const esig::sign_options& o) {
        return detail::make(detail::Form::enveloping, string(), data, string(), signer, key, o).wait();
    }

    async::task<expected<string, error>> async_sign_enveloped(string document, x509::certificate signer, x509::signing_key key, esig::sign_options o) noexcept {
        co_return co_await detail::make(detail::Form::enveloped, document, span<const byte>(), string(), signer, key, std::move(o));
    }

    async::task<expected<string, error>> async_sign_detached(vector<byte> data, string uri, x509::certificate signer, x509::signing_key key,
                                                             esig::sign_options o) noexcept {
        co_return co_await detail::make(detail::Form::detached, string(), span<const byte>(data.data(), data.size()), uri, signer, key, std::move(o));
    }

    async::task<expected<string, error>> async_sign_enveloping(vector<byte> data, x509::certificate signer, x509::signing_key key, esig::sign_options o) noexcept {
        co_return co_await detail::make(detail::Form::enveloping, string(), span<const byte>(data.data(), data.size()), string(), signer, key, std::move(o));
    }

    expected<string, error> extend(const string& signed_document, const esig::sign_options& o) {
        return detail::raise(signed_document, span<const byte>(), o, o.certificates).wait();
    }

    expected<string, error> extend_detached(const string& signature, span<const byte> data, const esig::sign_options& o) {
        return detail::raise(signature, data, o, o.certificates).wait();
    }

    async::task<expected<string, error>> async_extend(string signed_document, esig::sign_options o) noexcept {
        auto certs = o.certificates;
        co_return co_await detail::raise(std::move(signed_document), span<const byte>(), std::move(o), std::move(certs));
    }

    expected<verified, error> verify(const string& document, const esig::verify_options& o) {
        return detail::checked(document, nullptr, o);
    }

    expected<verified, error> verify_detached(const string& signature, span<const byte> data, const esig::verify_options& o) {
        return detail::checked(signature, &data, o);
    }
}

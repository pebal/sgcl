//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JAdES baseline signatures (ETSI TS 119 182-1): made, raised to a level,
// verified, on JWS (RFC 7515)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/zone.h>
#include <src/encoding/detail/kind_values.h>
#include <src/crypto/detail/esig_core.h>
#include <src/crypto/detail/signed_data.h>
#include <src/crypto/detail/cms.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::jades::detail {
    namespace cms = crypto::detail::cms;
    namespace ec = crypto::detail::esig;
    using encoding::json;
    using esig::level;

    namespace {
        constexpr std::string_view Who = "sgcl::crypto::jades: ";
        constexpr size_t MaxSignatures = 64;   // of a general serialization

        error fail(errc code, std::string_view what) {
            return cms::fail(code, Who, what);
        }

        std::string b64url(span<const byte> b) {
            return std::string(encoding::base64::raw_url.encode(b).as_string_view());
        }

        std::string b64url(std::string_view s) {
            return b64url(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size()));
        }

        std::string b64(span<const byte> b) {
            return std::string(encoding::base64::standard.encode(b).as_string_view());
        }

        optional<vector<byte>> unb64url(std::string_view s) {
            auto d = encoding::base64::raw_url.decode(string(s));
            if (!d) {
                return nullopt;
            }
            return std::move(*d);
        }

        // x5c and the etsiU values: base64 (RFC 7515 §4.1.6); base64url taken too
        optional<vector<byte>> unb64(std::string_view s) {
            auto d = encoding::base64::standard.decode(string(s));
            if (!d) {
                return unb64url(s);
            }
            return std::move(*d);
        }

        span<const byte> bytes_of(std::string_view s) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
        }

        bool same(span<const byte> a, span<const byte> b) noexcept {
            return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
        }

        // the bytes as text where they lie, for a parse that reads a view
        std::string_view text(const vector<byte>& b) noexcept {
            return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
        }

        const char* alg_of(x509::key_kind k) noexcept {
            switch (k) {
                case x509::key_kind::p256: return "ES256";
                case x509::key_kind::p384: return "ES384";
                case x509::key_kind::p521: return "ES512";
                case x509::key_kind::ed25519: return "EdDSA";
                case x509::key_kind::rsa: return "RS256";
                default: return "";
            }
        }

        size_t field_of(x509::key_kind k) noexcept {
            return k == x509::key_kind::p256 ? 32 : k == x509::key_kind::p384 ? 48 : k == x509::key_kind::p521 ? 66 : 0;
        }

        // An ECDSA signature in DER as r || s of the field's size (RFC 7518 §3.4)
        vector<byte> raw_of(const vector<byte>& der, size_t n) {
            auto e = encoding::asn1::parse(slice<const byte>(der));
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

        // One JWS: its parts as written, the header read. The payload is
        // not here: every signature of a serialization shares one (Payload)
        struct Jws {
            std::string protected_b64;
            json header;
            std::string signature_b64;
            vector<std::string> etsiu;        // base64url elements, in order
            bool clear = false;               // etsiU elements in clear JSON
            vector<json> clear_elements;
        };

        // The payload's base64url as written, once for every signature of a
        // serialization (each signature held a copy of its own, and a
        // verification copied it again for each: 64 signatures of 8 MiB took
        // 811 MB, the re-review 4 of c1-g13, G1): a view of the string that
        // holds it (the input itself, or the JSON's string), shared, not copied
        struct Payload {
            string owner;
            std::string_view b64;             // empty and !attached: detached
            bool attached = true;
        };

        // The payload as a JSON string: the owner itself when the view is the whole of it
        string json_string_of(const Payload& p) {
            return p.b64.data() == p.owner.as_string_view().data() && p.b64.size() == p.owner.size() ? p.owner : string(p.b64);
        }

        string serialize(const Jws& j, const Payload& p) {
            if (j.etsiu.empty() && j.clear_elements.empty()) {
                return string::concat(std::string_view(j.protected_b64), ".", p.attached ? p.b64 : std::string_view(), ".", std::string_view(j.signature_b64));
            }
            // the elements collected, the array made once (json::push_back
            // copied the whole array for each: quadratic in the elements of
            // the input, 16000 of them, 98 KB, took 0.6 s)
            vector<json> elements;
            if (j.clear) {
                elements.reserve(j.clear_elements.size());
                for (const auto& e : j.clear_elements) {
                    elements.push_back(e);
                }
            } else {
                elements.reserve(j.etsiu.size());
                for (const auto& e : j.etsiu) {
                    elements.push_back(json(string(e)));
                }
            }
            const json etsiu = encoding::detail::JsonAccess::array_of(elements.data(), elements.size());
            json out = json::object({});
            if (p.attached) {
                out = out.set("payload", json(json_string_of(p)));
            }
            out = out.set("protected", json(string(j.protected_b64)));
            out = out.set("header", json::object({{"etsiU", etsiu}}));
            out = out.set("signature", json(string(j.signature_b64)));
            return out.to_string();
        }

        expected<json, error> header_of(std::string_view b) {
            auto raw = unb64url(b);
            if (!raw) {
                return unexpected(fail(errc::malformed, "a protected header that is not base64url"));
            }
            auto h = json::parse(text(*raw));
            if (!h || !h->is_object()) {
                return unexpected(fail(errc::malformed, "a protected header that is not a JSON object"));
            }
            return *h;
        }

        expected<void, error> read_unprotected(const json& header, Jws& j) {
            if (header.is_null()) {
                return {};
            }
            if (!header.is_object()) {
                return unexpected(fail(errc::malformed, "an unprotected header that is not an object"));
            }
            const json& e = header["etsiU"];
            if (e.is_null()) {
                return {};
            }
            if (!e.is_array()) {
                return unexpected(fail(errc::malformed, "an etsiU that is not an array"));
            }
            for (size_t i = 0; i < e.size(); ++i) {
                if (e[i].is_string()) {
                    j.etsiu.push_back(std::string(e[i].as_string().as_string_view()));
                } else if (e[i].is_object()) {
                    j.clear = true;
                    j.clear_elements.push_back(e[i]);
                } else {
                    return unexpected(fail(errc::malformed, "an etsiU element of neither form"));
                }
            }
            if (j.clear && !j.etsiu.empty()) {
                return unexpected(fail(errc::malformed, "an etsiU of elements both in clear and base64url-encoded (TS 119 182-1 §5.3.1)"));
            }
            return {};
        }

        // A serialization read: its signatures and their one payload
        struct Parsed {
            vector<Jws> signatures;
            Payload payload;
        };

        // Every JWS of a serialization: compact, flattened, general. A
        // general one of more than `most` signatures is errc::unsupported
        // before any is read (extend raises one). owner: the string v is
        // the whole of, which a compact payload keeps (extend serializes it
        // again), or null where the payload is read within the call alone
        // (verify: the view points into the caller's text)
        expected<Parsed, error> parse(std::string_view v, const string* owner, size_t most = MaxSignatures) {
            Parsed out;
            if (!v.empty() && v.find('{') == std::string_view::npos) {
                const size_t a = v.find('.'), b = a == std::string_view::npos ? a : v.find('.', a + 1);
                if (a == std::string_view::npos || b == std::string_view::npos || v.find('.', b + 1) != std::string_view::npos) {
                    return unexpected(fail(errc::malformed, "a compact serialization of other than three parts"));
                }
                Jws j;
                j.protected_b64 = std::string(v.substr(0, a));
                if (owner) {
                    out.payload.owner = *owner;
                }
                out.payload.b64 = v.substr(a + 1, b - a - 1);
                out.payload.attached = !out.payload.b64.empty();
                j.signature_b64 = std::string(v.substr(b + 1));
                auto h = header_of(j.protected_b64);
                if (!h) {
                    return unexpected(h.error());
                }
                j.header = *h;
                out.signatures.push_back(std::move(j));
                return out;
            }
            auto root = json::parse(v);
            if (!root || !root->is_object()) {
                return unexpected(fail(errc::malformed, "a JSON serialization that does not read"));
            }
            const json& r = *root;
            out.payload.attached = r.contains("payload");
            if (r["payload"].is_string()) {
                out.payload.owner = r["payload"].as_string();
                out.payload.b64 = out.payload.owner.as_string_view();
            }
            auto one = [&](const json& sig) -> expected<Jws, error> {
                if (!sig["protected"].is_string() || !sig["signature"].is_string()) {
                    return unexpected(fail(errc::malformed, "a JWS without its protected header or its signature"));
                }
                Jws j;
                j.protected_b64 = std::string(sig["protected"].as_string().as_string_view());
                j.signature_b64 = std::string(sig["signature"].as_string().as_string_view());
                auto h = header_of(j.protected_b64);
                if (!h) {
                    return unexpected(h.error());
                }
                j.header = *h;
                if (auto u = read_unprotected(sig["header"], j); !u) {
                    return unexpected(u.error());
                }
                return j;
            };
            if (r.contains("signatures")) {
                const json& sigs = r["signatures"];
                if (!sigs.is_array() || sigs.size() == 0) {
                    return unexpected(fail(errc::malformed, "a general serialization of no signatures"));
                }
                // more than the module reads (RFC 7515 §7.2.1 sets no bound):
                // unsupported, as jose::jws::parse has it
                if (sigs.size() > MaxSignatures) {
                    return unexpected(fail(errc::unsupported, "a general serialization of more than 64 signatures"));
                }
                if (sigs.size() > most) {
                    return unexpected(fail(errc::unsupported, "a general serialization of several signatures is raised one signature at a time"));
                }
                for (size_t i = 0; i < sigs.size(); ++i) {
                    auto j = one(sigs[i]);
                    if (!j) {
                        return unexpected(j.error());
                    }
                    out.signatures.push_back(std::move(*j));
                }
                return out;
            }
            auto j = one(r);
            if (!j) {
                return unexpected(j.error());
            }
            out.signatures.push_back(std::move(*j));
            return out;
        }

        // The signer's certificate of a header: x5c's first, else the
        // intermediates' of the x5t#S256
        expected<pair<x509::certificate, x509::chain>, error> signer_of(const json& h, const x509::chain& extra) {
            x509::chain x5c;
            const json& c = h["x5c"];
            if (!c.is_null()) {
                if (!c.is_array() || c.size() == 0 || c.size() > 16) {
                    return unexpected(fail(errc::malformed, "an x5c that is not an array of 1 to 16 certificates"));
                }
                for (size_t i = 0; i < c.size(); ++i) {
                    auto der = c[i].is_string() ? unb64(c[i].as_string().as_string_view()) : nullopt;
                    auto cert = der ? x509::certificate::parse(span<const byte>(der->data(), der->size())) : unexpected(fail(errc::malformed, "x5c"));
                    if (!cert) {
                        return unexpected(fail(errc::malformed, "an x5c certificate that does not read"));
                    }
                    x5c.push_back(*cert);
                }
            }
            const json& t = h["x5t#S256"];
            if (t.is_null()) {
                if (x5c.empty()) {
                    return unexpected(fail(errc::verification, "a header naming no signing certificate (x5t#S256 or x5c, TS 119 182-1 §5.1.7)"));
                }
                return pair<x509::certificate, x509::chain>(x5c[0], x5c);
            }
            auto want = t.is_string() ? unb64url(t.as_string().as_string_view()) : nullopt;
            if (!want) {
                return unexpected(fail(errc::malformed, "an x5t#S256 that is not base64url"));
            }
            auto matches = [&](const x509::certificate& cert) {
                auto d = cms::digest_of_bytes(hash_id::sha256, cert.raw());
                return same(span<const byte>(want->data(), want->size()), span<const byte>(d.data(), d.size()));
            };
            if (!x5c.empty()) {
                if (!matches(x5c[0])) {
                    return unexpected(fail(errc::verification, "the x5t#S256 names another certificate than x5c's first"));
                }
                return pair<x509::certificate, x509::chain>(x5c[0], x5c);
            }
            for (const auto& cert : extra) {
                if (matches(cert)) {
                    return pair<x509::certificate, x509::chain>(cert, x5c);
                }
            }
            return unexpected(fail(errc::verification, "the certificate of the x5t#S256 is neither in x5c nor given"));
        }

        // The JWS signature over its signing input, protected "." payload
        // (RFC 7515 §5.2), hashed in parts, never built: the payload is not
        // copied (Ed25519 alone takes the message whole: the input is built
        // for it, and freed)
        expected<void, error> check_signature(const std::string& alg, const x509::certificate& signer, std::string_view protected_b64, std::string_view payload_b64,
                                              const vector<byte>& sig) {
            const auto& k = signer.public_key();
            const span<const byte> s(sig.data(), sig.size());
            bool ok = false, matched = true;
            auto digest = [&](hash_id h) {
                ec::Hasher d(h);
                d.update(protected_b64);
                d.update(std::string_view("."));
                d.update(payload_b64);
                return d.digest();
            };
            if (alg == "ES256" || alg == "ES384" || alg == "ES512") {
                if (alg == "ES256" && k.kind() == x509::key_kind::p256) {
                    const auto d = digest(hash_id::sha256);
                    ok = k.p256().verify_digest_raw(span<const byte>(d.data(), d.size()), s);
                } else if (alg == "ES384" && k.kind() == x509::key_kind::p384) {
                    const auto d = digest(hash_id::sha384);
                    ok = k.p384().verify_digest_raw(span<const byte>(d.data(), d.size()), s);
                } else if (alg == "ES512" && k.kind() == x509::key_kind::p521) {
                    const auto d = digest(hash_id::sha512);
                    ok = k.p521().verify_digest_raw(span<const byte>(d.data(), d.size()), s);
                } else {
                    matched = false;
                }
            } else if (alg == "RS256" || alg == "RS384" || alg == "RS512" || alg == "PS256" || alg == "PS384" || alg == "PS512") {
                if ((matched = k.kind() == x509::key_kind::rsa)) {
                    const hash_id h = alg[2] == '2' ? hash_id::sha256 : alg[2] == '3' ? hash_id::sha384 : hash_id::sha512;
                    const auto d = digest(h);
                    const span<const byte> ds(d.data(), d.size());
                    ok = alg[0] == 'R' ? k.rsa().verify_digest(h, ds, s) : k.rsa().verify_digest_pss(h, ds, s);
                }
            } else if (alg == "EdDSA") {
                if (k.kind() == x509::key_kind::ed448) {
                    // RFC 8037's EdDSA of an Ed448 signer: not verified by the
                    // module's JAdES (as CMS's id-Ed448 and XAdES's eddsa-ed448)
                    return unexpected(fail(errc::unsupported, "an EdDSA signature of an Ed448 key the module does not verify"));
                }
                if ((matched = k.kind() == x509::key_kind::ed25519)) {
                    std::string input;
                    input.reserve(protected_b64.size() + 1 + payload_b64.size());
                    input.append(protected_b64).append(".").append(payload_b64);
                    ok = k.ed25519().verify(bytes_of(input), s);
                }
            } else {
                return unexpected(fail(errc::unsupported, "an alg the module does not verify: " + alg));
            }
            if (!matched) {
                return unexpected(fail(errc::verification, "an alg of another key than the signer's"));
            }
            if (!ok) {
                return unexpected(fail(errc::verification, "the JWS signature does not verify"));
            }
            return {};
        }

        json token_container(const tsp::token& t) {
            return json::object({{"tstTokens", json::array({json::object({{"val", json(string(b64(t.raw())))}})})}});
        }

        std::string element(const char* name, const json& value) {
            const json e = json::object({{string(name), value}});
            return b64url(e.to_string().as_string_view());
        }

        // The JSON value of an etsiU element and its one name
        optional<pair<std::string, json>> element_of(const Jws& j, size_t i) {
            json e;
            if (j.clear) {
                e = j.clear_elements[i];
            } else {
                auto raw = unb64url(j.etsiu[i]);
                if (!raw) {
                    return nullopt;
                }
                auto p = json::parse(text(*raw));
                if (!p) {
                    return nullopt;
                }
                e = *p;
            }
            if (!e.is_object() || e.size() != 1) {
                return nullopt;
            }
            return pair<std::string, json>(std::string(e.members()[0].key.as_string_view()), e.members()[0].value);
        }

        size_t element_count(const Jws& j) {
            return j.clear ? j.clear_elements.size() : j.etsiu.size();
        }

        vector<tsp::token> tokens_of(const json& container) {
            vector<tsp::token> out;
            const json& ts = container["tstTokens"];
            for (size_t i = 0; i < ts.size(); ++i) {
                auto der = ts[i]["val"].is_string() ? unb64(ts[i]["val"].as_string().as_string_view()) : nullopt;
                if (der) {
                    if (auto t = tsp::token::parse(span<const byte>(der->data(), der->size()))) {
                        out.push_back(std::move(*t));
                    }
                }
            }
            return out;
        }

        void validation_of(const json& v, esig::validation_data& d) {
            auto certs = [&](const json& xs) {
                for (size_t i = 0; i < xs.size(); ++i) {
                    auto der = xs[i]["x509Cert"]["val"].is_string() ? unb64(xs[i]["x509Cert"]["val"].as_string().as_string_view()) : nullopt;
                    if (der) {
                        if (auto c = x509::certificate::parse(span<const byte>(der->data(), der->size()))) {
                            d.certificates.push_back(*c);   // the caller makes them unique once
                        }
                    }
                }
            };
            auto revs = [&](const json& r) {
                const json& crls = r["crlVals"];
                for (size_t i = 0; i < crls.size(); ++i) {
                    auto der = crls[i]["val"].is_string() ? unb64(crls[i]["val"].as_string().as_string_view()) : nullopt;
                    if (der) {
                        if (auto c = x509::revocation_list::parse(span<const byte>(der->data(), der->size()))) {
                            d.crls.push_back(std::move(*c));
                        }
                    }
                }
                const json& ocsps = r["ocspVals"];
                for (size_t i = 0; i < ocsps.size(); ++i) {
                    auto der = ocsps[i]["val"].is_string() ? unb64(ocsps[i]["val"].as_string().as_string_view()) : nullopt;
                    if (der) {
                        if (auto c = x509::ocsp_response::parse(span<const byte>(der->data(), der->size()))) {
                            d.ocsp.push_back(std::move(*c));
                        }
                    }
                }
            };
            certs(v["xVals"]);
            revs(v["rVals"]);
        }

        json header_for(const x509::certificate& signer, const x509::signing_key& key, const esig::sign_options& o) {
            json h = json::object({{"alg", json(alg_of(key.kind()))}});
            if (!o.content_type.empty()) {
                h = h.set("cty", json(o.content_type));
            }
            auto thumb = cms::digest_of_bytes(hash_id::sha256, signer.raw());
            h = h.set("x5t#S256", json(string(b64url(span<const byte>(thumb.data(), thumb.size())))));
            json x5c = json::array({json(string(b64(signer.raw())))});
            for (const auto& c : o.certificates) {
                x5c = x5c.push_back(json(string(b64(c.raw()))));
            }
            h = h.set("x5c", x5c);
            h = h.set("iat", json(int64_t((o.signing_time ? *o.signing_time : time::now()).unix_seconds())));
            if (o.commitment != esig::commitment::none) {
                h = h.set("srCms", json::array({json::object({{"commId", json::object({{"id", json(string(std::string("urn:oid:") + ec::commitment_oid(o.commitment)))}})}})}));
            }
            if (o.place) {
                json pl = json::object({});
                if (!o.place->country.empty()) {
                    pl = pl.set("addressCountry", json(o.place->country));
                }
                if (!o.place->city.empty()) {
                    pl = pl.set("addressLocality", json(o.place->city));
                }
                if (!o.place->region.empty()) {
                    pl = pl.set("addressRegion", json(o.place->region));
                }
                if (!o.place->postal_code.empty()) {
                    pl = pl.set("postalCode", json(o.place->postal_code));
                }
                if (!o.place->street.empty()) {
                    pl = pl.set("streetAddress", json(o.place->street));
                }
                h = h.set("sigPl", pl);
            }
            if (!o.roles.empty()) {
                json vals = json::array({});
                for (const auto& r : o.roles) {
                    vals = vals.push_back(json(r));
                }
                h = h.set("srAts", json::object({{"claimed", json::array({json::object({{"mediaType", json("text/plain")}, {"encoding", json("UTF-8")}, {"qVals", vals}})})}}));
            }
            if (o.policy) {
                json p = json::object({{"id", json::object({{"id", json(string("urn:oid:" + std::string(o.policy->id.as_string_view())))}})}});
                if (!o.policy->digest.empty()) {
                    const char* alg = o.policy->hash == hash_id::sha384 ? "sha-384" : o.policy->hash == hash_id::sha512 ? "sha-512" : "sha-256";
                    p = p.set("digAlg", json(alg));
                    p = p.set("digVal", json(string(b64url(span<const byte>(o.policy->digest.data(), o.policy->digest.size())))));
                }
                if (!o.policy->uri.empty()) {
                    p = p.set("sigPQuals", json::array({json::object({{"spURI", json(o.policy->uri)}})}));
                }
                h = h.set("sigPId", p);
            }
            return h;
        }

        // Whether an etsiU element of the name holds a token that reads (as
        // verify reads them: one whose tokens do not is no time-stamp)
        bool has(const Jws& j, std::string_view name) {
            for (size_t i = 0; i < element_count(j); ++i) {
                auto e = element_of(j, i);
                if (e && e->first == name && !tokens_of(e->second).empty()) {
                    return true;
                }
            }
            return false;
        }

        // payload: the signature's own (its owner shared), or, detached, the
        // payload sign_detached encoded, or none: then detached is encoded
        async::task<expected<Jws, error>> raise(Jws j, Payload payload, span<const byte> detached, esig::sign_options o, x509::chain known) {
            if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                throw std::invalid_argument("sgcl::crypto::jades: a level of B-T or above without sign_options::timestamps");
            }
            if (j.clear && int(o.level) >= int(level::b_t)) {
                co_return unexpected(fail(errc::unsupported, "an etsiU in clear JSON: raised only in its base64url form"));
            }
            const hash_id h = o.hash == hash_id::sha1 ? hash_id::sha256 : o.hash;
            if (int(o.level) >= int(level::b_t) && !has(j, "sigTst")) {
                auto t = co_await ec::stamp(o, h, cms::digest_of_bytes(h, bytes_of(j.signature_b64)));
                if (!t) {
                    co_return unexpected(t.error());
                }
                j.etsiu.push_back(element("sigTst", token_container(*t)));
            }
            if (int(o.level) >= int(level::b_lt)) {
                auto signer = signer_of(j.header, known);
                if (!signer) {
                    co_return unexpected(signer.error());
                }
                x509::chain chain{signer->first};
                ec::append_unique(chain, signer->second);
                ec::append_unique(chain, o.certificates);
                x509::chain tsas;
                for (size_t i = 0; i < element_count(j); ++i) {
                    auto e = element_of(j, i);
                    if (e && (e->first == "sigTst" || e->first == "arcTst")) {
                        for (const auto& t : tokens_of(e->second)) {
                            for (const auto& c : t.certificates()) {
                                tsas.push_back(c);
                            }
                        }
                    }
                }
                ec::make_unique(tsas);
                vector<x509::chain> chains{chain};
                if (!tsas.empty()) {
                    chains.push_back(tsas);
                }
                auto data = co_await ec::gather(o, chains);
                if (!data) {
                    co_return unexpected(data.error());
                }
                // what the signature does not hold yet: the certificates beyond x5c and the revocation data
                esig::validation_data held;
                for (size_t i = 0; i < element_count(j); ++i) {
                    auto e = element_of(j, i);
                    if (e && (e->first == "anyValData" || e->first == "tstVD")) {
                        validation_of(e->second, held);
                    } else if (e && e->first == "xVals") {
                        validation_of(json::object({{"xVals", e->second}}), held);
                    } else if (e && e->first == "rVals") {
                        validation_of(json::object({{"rVals", e->second}}), held);
                    }
                }
                // each array made once from its values (json::push_back copied
                // the whole array for each: quadratic in the certificates of the
                // input's time-stamp tokens)
                vector<json> xvals, crls, ocsps;
                // what the signature holds, looked up by the bytes (a scan of the
                // held ones for each was quadratic in a signature's data)
                ec::BytesSet present, crls_held, ocsp_held;
                for (const auto& x : signer->second) {
                    present.insert(x.raw());
                }
                for (const auto& x : held.certificates) {
                    present.insert(x.raw());
                }
                for (const auto& x : held.crls) {
                    crls_held.insert(x.raw());
                }
                for (const auto& x : held.ocsp) {
                    ocsp_held.insert(x.raw());
                }
                x509::chain all = chain;
                ec::append_unique(all, tsas);
                ec::append_unique(all, data->certificates);
                for (const auto& c : all) {
                    if (!present.contains(c.raw())) {
                        xvals.push_back(json::object({{"x509Cert", json::object({{"val", json(string(b64(c.raw())))}})}}));
                    }
                }
                for (const auto& c : data->crls) {
                    if (!crls_held.contains(c.raw())) {
                        crls.push_back(json::object({{"val", json(string(b64(c.raw())))}}));
                    }
                }
                for (const auto& c : data->ocsp) {
                    if (!ocsp_held.contains(c.raw())) {
                        ocsps.push_back(json::object({{"val", json(string(b64(c.raw())))}}));
                    }
                }
                auto array_of = [](vector<json>& v) {
                    return encoding::detail::JsonAccess::array_of(v.data(), v.size());
                };
                json any = json::object({});
                if (xvals.size() > 0) {
                    any = any.set("xVals", array_of(xvals));
                }
                json rvals = json::object({});
                if (crls.size() > 0) {
                    rvals = rvals.set("crlVals", array_of(crls));
                }
                if (ocsps.size() > 0) {
                    rvals = rvals.set("ocspVals", array_of(ocsps));
                }
                if (rvals.size() > 0) {
                    any = any.set("rVals", rvals);
                }
                if (any.size() > 0) {
                    j.etsiu.push_back(element("anyValData", any));
                }
            }
            if (o.level == level::b_lta) {
                if (!payload.attached && detached.empty()) {
                    co_return unexpected(fail(errc::malformed, "a detached signature raised to B-LTA without its payload: extend_detached"));
                }
                // the input (§5.3.6.2.3) hashed in parts, never built; a hash
                // ec::stamp refuses is not computed
                vector<byte> digest;
                if (ec::stamp_hash(h)) {
                    const bool have = payload.attached || !payload.b64.empty();
                    const std::string encoded = have ? std::string() : b64url(detached);
                    ec::Hasher d(h);
                    d.update(have ? payload.b64 : std::string_view(encoded));
                    d.update(std::string_view("."));
                    d.update(std::string_view(j.protected_b64));
                    d.update(std::string_view("."));
                    d.update(std::string_view(j.signature_b64));
                    d.update(std::string_view("."));
                    for (const auto& e : j.etsiu) {
                        d.update(std::string_view(e));
                    }
                    digest = d.digest();
                }
                auto t = co_await ec::stamp(o, h, std::move(digest));
                if (!t) {
                    co_return unexpected(t.error());
                }
                j.etsiu.push_back(element("arcTst", token_container(*t)));
            }
            co_return j;
        }

        async::task<expected<string, error>> make(span<const byte> payload, bool detached, x509::certificate signer, x509::signing_key key, esig::sign_options o) {
            Jws j;
            Payload p;
            // the key's one use, on this thread's stack: opened before
            // anything reads the key (a pkcs12 file's held open against its
            // close()), ended before the first co_await (DESIGN 1035 round 3)
            auto signed_ = [&]() -> expected<vector<byte>, error> {
                const x509::detail::SignerUse use(key);
                if (!use) {
                    return unexpected(x509::detail::SignerUse::closed());
                }
                auto spki = key.public_key_der();
                const auto c = signer.raw_subject_public_key_info();
                if (spki.size() != c.size() || std::memcmp(spki.data(), c.data(), c.size()) != 0) {
                    throw std::invalid_argument("sgcl::crypto::jades: the certificate is not the key's");
                }
                if (key.kind() == x509::key_kind::ed448) {
                    throw std::invalid_argument("sgcl::crypto::jades: an Ed448 key does not sign JAdES");
                }
                if (int(o.level) >= int(level::b_t) && !o.timestamps) {
                    throw std::invalid_argument("sgcl::crypto::jades: a level of B-T or above without sign_options::timestamps");
                }
                j.header = header_for(signer, key, o);
                j.protected_b64 = b64url(j.header.to_string().as_string_view());
                p.owner = encoding::base64::raw_url.encode(payload);
                p.b64 = p.owner.as_string_view();
                p.attached = !detached;
                const string input = string::concat(std::string_view(j.protected_b64), ".", p.b64);
                return x509::detail::SignerAccess::sign(use, bytes_of(input.as_string_view()));
            }();
            if (!signed_) {
                co_return unexpected(signed_.error());   // review 1000 O-3: the token's failure, the signing function's error
            }
            auto sig = std::move(*signed_);
            if (const size_t n = field_of(key.kind())) {
                sig = raw_of(sig, n);
            }
            j.signature_b64 = b64url(span<const byte>(sig.data(), sig.size()));
            if (o.level != level::b_b) {
                x509::chain known{signer};
                auto raised = co_await raise(std::move(j), p, payload, o, known);
                if (!raised) {
                    co_return unexpected(raised.error());
                }
                co_return serialize(*raised, p);
            }
            co_return serialize(j, p);
        }

        // One signature raised: a general serialization of several is
        // refused before any of them is read (parse's `most`), a detached one
        // without its payload before anything is asked of a time-stamp
        // authority or a revocation source
        async::task<expected<string, error>> lift(string signature, span<const byte> detached, esig::sign_options o) {
            auto all = parse(signature.as_string_view(), &signature, 1);
            if (!all) {
                co_return unexpected(all.error());
            }
            if (!all->payload.attached && detached.empty() && o.level == level::b_lta) {
                co_return unexpected(fail(errc::malformed, "a detached signature raised to B-LTA without its payload: extend_detached"));
            }
            auto raised = co_await raise(std::move(all->signatures[0]), all->payload, detached, o, o.certificates);
            if (!raised) {
                co_return unexpected(raised.error());
            }
            co_return serialize(*raised, all->payload);
        }

        void read_properties(const json& h, esig::report& rep) {
            if (auto iat = encoding::detail::number_int(h["iat"])) {
                rep.signing_time = time::datetime::from_unix(*iat, time::zone::utc());
            } else if (h["sigT"].is_string()) {
                if (auto t = time::datetime::parse(h["sigT"].as_string(), time::rfc3339)) {
                    rep.signing_time = *t;
                }
            }
            const json& cms = h["srCms"];
            if (cms.size() > 0) {
                auto id = encoding::detail::string_of(cms[0]["commId"]["id"]);
                if (id && id->as_string_view().starts_with("urn:oid:")) {
                    rep.commitment = ec::commitment_of(id->as_string_view().substr(8));
                }
            }
            const json& pl = h["sigPl"];
            if (pl.is_object()) {
                esig::place p;
                p.country = encoding::detail::string_or(pl["addressCountry"]);
                p.city = encoding::detail::string_or(pl["addressLocality"]);
                p.region = encoding::detail::string_or(pl["addressRegion"]);
                p.postal_code = encoding::detail::string_or(pl["postalCode"]);
                p.street = encoding::detail::string_or(pl["streetAddress"]);
                rep.place = p;
            }
            const json& claimed = h["srAts"]["claimed"];
            for (size_t i = 0; i < claimed.size(); ++i) {
                const json& vals = claimed[i]["qVals"];
                for (size_t k = 0; k < vals.size(); ++k) {
                    if (vals[k].is_string()) {
                        rep.roles.push_back(vals[k].as_string());
                    }
                }
            }
            const json& pid = h["sigPId"];
            if (pid.is_object()) {
                esig::policy p;
                auto id = encoding::detail::string_or(pid["id"]["id"]);
                p.id = id.as_string_view().starts_with("urn:oid:") ? string((id.as_string_view().substr(8))) : id;
                const auto alg = encoding::detail::string_or(pid["digAlg"]);
                p.hash = alg.as_string_view() == "sha-384" ? hash_id::sha384 : alg.as_string_view() == "sha-512" ? hash_id::sha512 : hash_id::sha256;
                if (auto d = encoding::detail::string_of(pid["digVal"]); d && unb64url(d->as_string_view())) {
                    p.digest = *unb64url(d->as_string_view());
                }
                const json& q = pid["sigPQuals"];
                for (size_t i = 0; i < q.size(); ++i) {
                    if (q[i]["spURI"].is_string()) {
                        p.uri = q[i]["spURI"].as_string();
                    }
                }
                rep.policy = p;
            }
        }

        expected<verified, error> check(std::string_view signature, const span<const byte>* detached, const esig::verify_options& o) {
            auto all = parse(signature, nullptr);
            if (!all) {
                return unexpected(all.error());
            }
            const Payload& payload = all->payload;
            if (payload.attached && detached) {
                return unexpected(fail(errc::malformed, "a detached payload given for a signature that carries its own"));
            }
            if (!payload.attached && !detached) {
                return unexpected(fail(errc::malformed, "a detached signature without its payload"));
            }
            // the payload's base64url once for every signature: a detached
            // payload encoded once
            const std::string encoded = payload.attached ? std::string() : b64url(*detached);
            const std::string_view payload_b64 = payload.attached ? payload.b64 : std::string_view(encoded);
            // the archive input's front, payload ".", shared by every
            // signature: hashed once a hash, each signature's state a copy
            std::array<std::optional<ec::Hasher>, 3> front;
            // the (protected, signature) pairs checked: SHA-256 of protected
            // "." signature, unambiguous as "." is no base64url character and
            // both decoded; the signer and the alg are read from the
            // protected header, the payload is the same, so a copy of a
            // signature is not checked again (each copy hashed the payload);
            // one signature alone keeps no key
            const bool several = all->signatures.size() > 1;
            std::vector<array<byte, 32>> checked;
            const auto now = ec::now_of(o);
            verified out;
            bool first = true;
            for (const auto& j : all->signatures) {
                const json& h = j.header;
                if (!h["b64"].is_null()) {
                    return unexpected(fail(errc::unsupported, "the b64 header parameter (RFC 7797) the module does not take"));
                }
                const json& crit = h["crit"];
                if (!crit.is_null()) {
                    static constexpr std::string_view Known[] = {"sigT", "srCms", "sigPl", "srAts", "sigPId"};
                    if (!crit.is_array() || crit.size() == 0) {
                        return unexpected(fail(errc::malformed, "a crit that is not a non-empty array"));
                    }
                    for (size_t i = 0; i < crit.size(); ++i) {
                        auto n = encoding::detail::string_of(crit[i]);
                        bool known = false;
                        for (auto k : Known) {
                            known = known || (n && n->as_string_view() == k);
                        }
                        if (!known || h[*n].is_null()) {
                            return unexpected(fail(errc::unsupported, "a critical header parameter the module does not take: " + (n ? std::string(n->as_string_view()) : std::string("?"))));
                        }
                    }
                }
                if (!h["alg"].is_string()) {
                    return unexpected(fail(errc::malformed, "a header without its alg"));
                }
                auto alg = h["alg"].as_string();
                auto signer = signer_of(h, o.chain.intermediates.certificates());
                if (!signer) {
                    return unexpected(signer.error());
                }
                auto sig = unb64url(j.signature_b64);
                if (!sig) {
                    return unexpected(fail(errc::malformed, "a signature that is not base64url"));
                }
                array<byte, 32> key{};
                bool done = false;
                if (several) {
                    sha256 keyed;
                    keyed.update(bytes_of(j.protected_b64));
                    keyed.update(bytes_of("."));
                    keyed.update(bytes_of(j.signature_b64));
                    key = keyed.digest();
                    for (const auto& c : checked) {
                        done = done || c == key;
                    }
                }
                if (!done) {
                    if (auto r = check_signature(std::string(alg.as_string_view()), signer->first, j.protected_b64, payload_b64, *sig); !r) {
                        return unexpected(r.error());
                    }
                    if (several) {
                        checked.push_back(key);
                    }
                }
                esig::report rep;
                read_properties(h, rep);
                // the etsiU elements: validation data, time-stamps
                esig::validation_data data;
                data.certificates = signer->second;
                vector<pair<tsp::token, size_t>> sigtst, arcs;
                for (size_t i = 0; i < element_count(j); ++i) {
                    auto e = element_of(j, i);
                    if (!e) {
                        return unexpected(fail(errc::malformed, "an etsiU element that does not read"));
                    }
                    if (e->first == "sigTst" || e->first == "arcTst") {
                        for (auto& t : tokens_of(e->second)) {
                            for (const auto& c : t.certificates()) {
                                data.certificates.push_back(c);
                            }
                            (e->first == "sigTst" ? sigtst : arcs).emplace_back(std::move(t), i);
                        }
                    } else if (e->first == "anyValData" || e->first == "tstVD") {
                        validation_of(e->second, data);
                    } else if (e->first == "xVals") {
                        validation_of(json::object({{"xVals", e->second}}), data);
                    } else if (e->first == "rVals") {
                        validation_of(json::object({{"rVals", e->second}}), data);
                    }
                }
                // each certificate once (a scan per one added was quadratic), then
                // one pool of them for every time-stamp (TsaCheck)
                ec::make_unique(data.certificates);
                ec::TsaCheck tsa(o, data.certificates);
                std::string why;
                bool lta = !arcs.empty() && !j.clear;
                if (arcs.size() > ec::MaxArchiveTimeStamps) {
                    why = "more than 64 archive time-stamps";
                    lta = false;
                }
                if (!arcs.empty() && j.clear) {
                    why = "archive time-stamps over an etsiU in clear JSON (canonicalization) the module does not verify";
                }
                // each hash's state along the input (§5.3.6.2.3: payload "."
                // protected "." signature "." then the etsiU elements before the
                // token): the tokens, in the elements' order, continue it, so the
                // input is hashed once a hash, not once a token (the re-review 3
                // of c1-g13: 64 tokens each hashed the whole signature); each
                // state starts from a copy of the shared front (payload "."),
                // so the payload is hashed once a hash in the verification
                std::array<std::optional<ec::Hasher>, 3> states;
                std::array<size_t, 3> upto{};
                for (size_t k = 0; k < arcs.size() && lta; ++k) {
                    const auto& tok = arcs[k].first;
                    const auto when = k + 1 < arcs.size() ? arcs[k + 1].first.time() : now;
                    vector<byte> digest;
                    if (ec::stamp_hash(tok.hash())) {   // else TsaCheck refuses the token, by its name
                        const hash_id th = tok.hash();
                        const size_t s = th == hash_id::sha384 ? 1 : th == hash_id::sha512 ? 2 : 0;
                        if (!states[s]) {
                            if (!front[s]) {
                                front[s].emplace(th);
                                front[s]->update(payload_b64);
                                front[s]->update(std::string_view("."));
                            }
                            states[s].emplace(*front[s]);
                            states[s]->update(std::string_view(j.protected_b64));
                            states[s]->update(std::string_view("."));
                            states[s]->update(std::string_view(j.signature_b64));
                            states[s]->update(std::string_view("."));
                        }
                        for (; upto[s] < arcs[k].second; ++upto[s]) {
                            states[s]->update(std::string_view(j.etsiu[upto[s]]));
                        }
                        digest = states[s]->digest();
                    }
                    auto v = tsa.check(tok, tok.hash(), span<const byte>(digest.data(), digest.size()), when);
                    if (!v) {
                        why = "an archive time-stamp that does not verify: " + std::string(v.error().message().as_string_view());
                        lta = false;
                        break;
                    }
                    rep.timestamps.push_back({esig::timestamp_kind::archive, v->time, v->tsa});
                }
                const auto stamp_time = !arcs.empty() && lta ? arcs[0].first.time() : now;
                ec::BytesSet seen_tokens;
                for (const auto& [tok, i] : sigtst) {
                    if (!seen_tokens.insert(tok.raw())) {
                        continue;   // the same token again (kept in sigtst): verified once
                    }
                    const auto digest = cms::digest_of_bytes(tok.hash(), bytes_of(j.signature_b64));
                    auto v = tsa.check(tok, tok.hash(), span<const byte>(digest.data(), digest.size()), stamp_time);
                    if (!v) {
                        return unexpected(fail(errc::verification, "a signature time-stamp that does not verify: " + std::string(v.error().message().as_string_view())));
                    }
                    rep.timestamps.push_back({esig::timestamp_kind::signature, v->time, v->tsa});
                    if (!rep.proven_time || v->time.unix_micro() < rep.proven_time->unix_micro()) {
                        rep.proven_time = v->time;
                    }
                }
                const auto at = rep.proven_time ? *rep.proven_time : now;
                auto chain = signer->first.verify(ec::signer_options(o, data.certificates, at));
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
                if (first) {
                    out.header = h;
                    if (payload.attached) {
                        auto p = unb64url(payload.b64);
                        if (!p) {
                            return unexpected(fail(errc::malformed, "a payload that is not base64url"));
                        }
                        out.payload = std::move(*p);
                    } else {
                        out.payload = vector<byte>(detached->data(), detached->data() + detached->size());
                    }
                    first = false;
                }
            }
            return out;
        }
    }
}

namespace sgcl::inline v1::crypto::jades {
    expected<string, error> sign(span<const byte> payload, const x509::certificate& signer, const x509::signing_key& key, const esig::sign_options& o) {
        return detail::make(payload, false, signer, key, o).wait();
    }

    expected<string, error> sign_detached(span<const byte> payload, const x509::certificate& signer, const x509::signing_key& key,
                                          const esig::sign_options& o) {
        return detail::make(payload, true, signer, key, o).wait();
    }

    async::task<expected<string, error>> async_sign(vector<byte> payload, x509::certificate signer, x509::signing_key key, esig::sign_options o) noexcept {
        co_return co_await detail::make(span<const byte>(payload.data(), payload.size()), false, signer, key, std::move(o));
    }

    async::task<expected<string, error>> async_sign_detached(vector<byte> payload, x509::certificate signer, x509::signing_key key, esig::sign_options o) noexcept {
        co_return co_await detail::make(span<const byte>(payload.data(), payload.size()), true, signer, key, std::move(o));
    }

    expected<string, error> extend(const string& signature, const esig::sign_options& o) {
        return detail::lift(signature, span<const byte>(), o).wait();
    }

    expected<string, error> extend_detached(const string& signature, span<const byte> payload, const esig::sign_options& o) {
        return detail::lift(signature, payload, o).wait();
    }

    async::task<expected<string, error>> async_extend(string signature, esig::sign_options o) noexcept {
        co_return co_await detail::lift(signature, span<const byte>(), std::move(o));
    }

    expected<verified, error> verify(string_view signature, const esig::verify_options& o) {
        return detail::check(signature, nullptr, o);
    }

    expected<verified, error> verify_detached(string_view signature, span<const byte> payload, const esig::verify_options& o) {
        return detail::check(signature, &payload, o);
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/jose.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/jose_text.h>
#include <sgcl/crypto/detail/key_pem.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/gcm.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/pkcs8.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x25519.h>
#include <sgcl/crypto/x448.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/crypto/detail/key_gate.h>
#include <src/encoding/detail/kind_values.h>
#include <src/crypto/jose_state.h>
#include <src/crypto/detail/secret_digest.h>
#include <src/crypto/detail/gcm_detached.h>
#include <sgcl/core/detail/small_vector.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::crypto::detail {
    namespace {
        // The most signatures of a general JSON serialization read (RFC 7515
        // §7.2.1 sets none): a signature of a protected header of its own
        // hashes the whole payload again (its signing input is protected "."
        // payload, §5.2), so this is the most passes over the payload a
        // verification makes under one key. More is errc::unsupported before
        // any signature is read; jws::sign_json makes no more
        constexpr size_t JwsMostSignatures = 64;
    }

    tracked_ptr<JwkState> jwk_made(std::unique_ptr<JoseKey> key, const string& kid, optional<algorithm> alg, const string& use) {
        std::string text = "{";
        text += jwk_key_members(*key);
        auto put = [&](std::string_view name, std::string_view value) {
            text += ",\"";
            text += name;
            text += "\":";
            text.append(encoding::json(string(value)).to_string().as_string_view());
        };
        if (!kid.empty()) {
            put("kid", kid.as_string_view());
        }
        if (!use.empty()) {
            put("use", use.as_string_view());
        }
        if (alg) {
            put("alg", jose_name(*alg));
        }
        text += '}';
        auto s = make_tracked<JwkState>();
        s->params = *encoding::json::parse(text);
        key->check_rsa();
        s->key = std::move(key);
        s->kind = s->key->type();
        s->kid = kid;
        s->use = use;
        s->alg = alg;
        return s;
    }

    tracked_ptr<JwkState> jwk_read(JwkRead&& r) {
        auto s = make_tracked<JwkState>();
        s->kid = encoding::detail::string_or(r.params["kid"]);
        s->use = encoding::detail::string_or(r.params["use"]);
        if (r.params["alg"].is_string()) {
            s->alg = jose_alg(r.params["alg"].as_string().as_string_view());
            if (!s->alg) {
                s->dir_enc = jose_enc(r.params["alg"].as_string().as_string_view());
                if (s->dir_enc) {
                    s->alg = algorithm::dir;
                }
            }
            s->alg_unknown = !s->alg;
        }
        s->params = std::move(r.params);
        r.key->check_rsa();
        s->key = std::move(r.key);
        s->kind = s->key->type();
        return s;
    }

    const char* jose_forbidden(const JwkState& s, JosePurpose p, algorithm a) noexcept {
        if (s.alg_unknown) {
            return "the key's alg is one the module does not have";
        }
        if (s.alg && *s.alg != a) {
            return "the key is for another algorithm";
        }
        const bool sig = p == JosePurpose::sign || p == JosePurpose::verify;
        if (!s.use.empty() && s.use.as_string_view() != (sig ? "sig" : "enc")) {
            return sig ? "the key's use is not sig" : "the key's use is not enc";
        }
        if (s.params.contains("key_ops")) {
            bool ok = false;
            for (const auto& o : s.params["key_ops"].elements()) {
                auto v = encoding::detail::string_or(o);
                std::string_view n = v.as_string_view();
                switch (p) {
                    case JosePurpose::sign: ok |= n == "sign"; break;
                    case JosePurpose::verify: ok |= n == "verify"; break;
                    case JosePurpose::encrypt: ok |= n == "encrypt" || n == "wrapKey" || n == "deriveKey" || n == "deriveBits"; break;
                    case JosePurpose::decrypt: ok |= n == "decrypt" || n == "unwrapKey" || n == "deriveKey" || n == "deriveBits"; break;
                }
            }
            if (!ok) {
                return "the key's key_ops do not allow it";
            }
        }
        return nullptr;
    }

    const char* jose_refusal(const JwkState& s, JosePurpose p, algorithm a) {
        if (auto why = jose_forbidden(s, p, a)) {
            return why;
        }
        return jose_misfit(*s.key, a, p);
    }

    expected<void, error> jose_header_ok(const encoding::json& h, const char* what) noexcept {
        if (!h.is_object()) {
            return unexpected(jose_error(errc::malformed, std::string(what) + ": the header is not a JSON object"));
        }
        if (!h["alg"].is_string()) {
            return unexpected(jose_error(errc::malformed, std::string(what) + ": the header has no alg"));
        }
        if (h.contains("crit")) {
            const auto& c = h["crit"];
            if (!c.is_array() || c.empty()) {
                return unexpected(jose_error(errc::malformed, std::string(what) + ": crit is not a list of names"));
            }
            return unexpected(jose_error(errc::unsupported, std::string(what) + ": crit names an extension the module does not understand"));
        }
        if (h.contains("b64") && encoding::detail::boolean_of(h["b64"]) != optional<bool>(true)) {
            return unexpected(jose_error(errc::unsupported, std::string(what) + ": an unencoded payload (RFC 7797)"));
        }
        return {};
    }

    expected<encoding::json, error> jose_protected(std::string_view b64, const char* what) noexcept {
        auto raw = b64url_bytes(b64);
        if (!raw) {
            return unexpected(jose_error(errc::malformed, std::string(what) + ": the protected header is not base64url"));
        }
        auto h = encoding::json::parse(jose_text(raw->as_slice()));
        if (!h || !h->is_object()) {
            return unexpected(jose_error(errc::malformed, std::string(what) + ": the protected header is not a JSON object"));
        }
        return *h;
    }

    expected<tracked_ptr<JwsData>, error> jws_parse(std::string_view v, bool compact_only) noexcept {
        auto d = make_tracked<JwsData>();
        size_t at = 0;
        while (at < v.size() && (v[at] == ' ' || v[at] == '\t' || v[at] == '\r' || v[at] == '\n')) {
            ++at;
        }
        if (!compact_only && at < v.size() && v[at] == '{') {
            // JSON: flattened or general (RFC 7515 7.2)
            auto j = encoding::json::parse(v);
            if (!j || !j->is_object()) {
                return unexpected(jose_error(errc::malformed, "JWS: not a JSON object"));
            }
            if (!(*j)["payload"].is_string()) {
                return unexpected(jose_error(errc::malformed, "JWS: no payload"));
            }
            auto payload = (*j)["payload"].as_string();
            d->payload_b64 = payload;
            const bool general = j->contains("signatures");
            if (general && (j->contains("signature") || j->contains("protected") || j->contains("header"))) {
                return unexpected(jose_error(errc::malformed, "JWS: signatures beside a flattened signature"));
            }
            vector<encoding::json> entries;
            if (general) {
                const auto& sigs = (*j)["signatures"];
                if (!sigs.is_array() || sigs.empty()) {
                    return unexpected(jose_error(errc::malformed, "JWS: signatures is not a list of signatures"));
                }
                if (sigs.size() > JwsMostSignatures) {
                    return unexpected(jose_error(errc::unsupported, "JWS: a general serialization of more than 64 signatures"));
                }
                for (const auto& s : sigs.elements()) {
                    entries.push_back(s);
                }
            } else {
                entries.push_back(*j);
            }
            for (const auto& e : entries) {
                if (!e.is_object()) {
                    return unexpected(jose_error(errc::malformed, "JWS: a signature is not a JSON object"));
                }
                JwsSignature s;
                if (!e["signature"].is_string()) {
                    return unexpected(jose_error(errc::malformed, "JWS: no signature"));
                }
                auto sig = e["signature"].as_string();
                auto sb = b64url_bytes(sig.as_string_view());
                if (!sb) {
                    return unexpected(jose_error(errc::malformed, "JWS: the signature is not base64url"));
                }
                s.signature = std::move(*sb);
                encoding::json merged = encoding::json::object({});
                if (e.contains("protected")) {
                    if (!e["protected"].is_string()) {
                        return unexpected(jose_error(errc::malformed, "JWS: protected is not a string"));
                    }
                    auto p = e["protected"].as_string();
                    s.protected_b64 = p;
                    auto h = jose_protected(p.as_string_view(), "JWS");
                    if (!h) {
                        return unexpected(h.error());
                    }
                    merged = *h;
                }
                if (e.contains("header")) {
                    const auto& u = e["header"];
                    if (!u.is_object()) {
                        return unexpected(jose_error(errc::malformed, "JWS: header is not a JSON object"));
                    }
                    // the protected members and the unprotected ones made into
                    // one object once (json::set copied the whole object for
                    // every member: quadratic in the header). The keys are
                    // distinct: a parse refuses a key given twice, and one
                    // in both headers is refused here
                    vector<encoding::json::member> all;
                    const auto pm = merged.members();
                    const auto um = u.members();
                    all.reserve(pm.size() + um.size());
                    for (const auto& m : pm) {
                        all.push_back(m);
                    }
                    for (const auto& m : um) {
                        if (merged.contains(m.key)) {
                            return unexpected(jose_error(errc::malformed, "JWS: a member in both the protected and the unprotected header"));
                        }
                        if (m.key.as_string_view() == "crit") {
                            return unexpected(jose_error(errc::malformed, "JWS: crit in the unprotected header"));
                        }
                        all.push_back(m);
                    }
                    merged = encoding::detail::JsonAccess::object_of(all.data(), all.size());
                }
                if (auto ok = jose_header_ok(merged, "JWS"); !ok) {
                    return unexpected(ok.error());
                }
                s.header = merged;
                d->signatures.push_back(std::move(s));
            }
        } else {
            // compact: three parts
            const size_t a = v.find('.');
            const size_t b = a == std::string_view::npos ? a : v.find('.', a + 1);
            if (b == std::string_view::npos || v.find('.', b + 1) != std::string_view::npos) {
                return unexpected(jose_error(errc::malformed, "JWS: a compact JWS is three parts"));
            }
            JwsSignature s;
            s.protected_b64 = string(v.substr(0, a));
            d->payload_b64 = string(v.substr(a + 1, b - a - 1));
            auto sb = b64url_bytes(v.substr(b + 1));
            if (!sb) {
                return unexpected(jose_error(errc::malformed, "JWS: the signature is not base64url"));
            }
            s.signature = std::move(*sb);
            auto h = jose_protected(s.protected_b64.as_string_view(), "JWS");
            if (!h) {
                return unexpected(h.error());
            }
            if (auto ok = jose_header_ok(*h, "JWS"); !ok) {
                return unexpected(ok.error());
            }
            s.header = *h;
            d->signatures.push_back(std::move(s));
        }
        auto p = b64url_bytes(d->payload_b64.as_string_view());
        if (!p) {
            return unexpected(jose_error(errc::malformed, "JWS: the payload is not base64url"));
        }
        d->payload = std::move(*p);
        return d;
    }

    namespace {
        // The algorithm signature s is checked with under the key, or why it is not
        expected<algorithm, error> jws_fit(const JwsSignature& s, const JwkState& key) {
            auto name = encoding::detail::string_or(s.header["alg"]);
            auto a = jose_alg(name.as_string_view());
            if (!a || !is_signature(*a)) {
                return unexpected(jose_error(errc::verification, std::string("JWS: an algorithm that is not a signature the module verifies: ") + std::string(name.as_string_view())));
            }
            if (auto why = jose_forbidden(key, JosePurpose::verify, *a)) {
                return unexpected(jose_error(errc::invalid_key, std::string("JWS: ") + why));
            }
            if (auto why = jose_misfit(*key.key, *a, JosePurpose::verify)) {
                return unexpected(jose_error(errc::invalid_key, std::string("JWS: ") + why));
            }
            return *a;
        }

        error jws_not_verified() {
            return jose_error(errc::verification, "JWS: the signature does not verify");
        }

        // The work of one verification, each part of it done once (a general
        // serialization of n signatures over one payload hashed the payload n
        // times, and a key set copied it for every signature and key: 1024
        // signatures over 8 MiB took 5.5 s). A signing input, protected "."
        // payload (RFC 7515 §5.2), is hashed in parts, never built, once for every
        // signature of that protected header and every key (an HMAC's tag once a
        // key: next_key forgets the tags); a signature that repeats an earlier one
        // whole (protected header, value and unprotected members) is not checked:
        // its verdict and its reason are the earlier one's. One signature alone
        // keeps no table
        class JwsChecks {
        public:
            explicit JwsChecks(const JwsData& d)
            : _d(d) {
                const size_t n = d.signatures.size();
                if (n < 2) {
                    return;
                }
                // sorted by protected header, then value, then place: a run of one
                // protected header begins with its first signature, a run of one
                // value too
                std::vector<uint32_t> order(n);
                for (size_t i = 0; i < n; ++i) {
                    order[i] = uint32_t(i);
                }
                const auto& sigs = d.signatures;
                auto value = [&](uint32_t i) {
                    return std::string_view(reinterpret_cast<const char*>(sigs[i].signature.data()), sigs[i].signature.size());
                };
                std::sort(order.begin(), order.end(), [&](uint32_t x, uint32_t y) {
                    if (const int c = sigs[x].protected_b64.as_string_view().compare(sigs[y].protected_b64.as_string_view())) {
                        return c < 0;
                    }
                    if (const int c = value(x).compare(value(y))) {
                        return c < 0;
                    }
                    return x < y;
                });
                _group.resize(n);
                _repeat.assign(n, false);
                uint32_t group = order[0], same = order[0];
                for (size_t k = 0; k < n; ++k) {
                    const uint32_t i = order[k];
                    if (k && sigs[i].protected_b64.as_string_view() != sigs[group].protected_b64.as_string_view()) {
                        group = i;
                        same = i;
                    } else if (k && value(i) != value(same)) {
                        same = i;
                    }
                    _group[i] = group;
                    _repeat[i] = same != i && sigs[i].header == sigs[same].header;
                }
            }

            JwsChecks(const JwsChecks&) = delete;
            JwsChecks& operator=(const JwsChecks&) = delete;

            ~JwsChecks() {
                next_key();
            }

            // Signature i repeats an earlier one whole
            bool repeat(size_t i) const noexcept {
                return !_repeat.empty() && _repeat[i];
            }

            // The tags of HMAC are the key's
            void next_key() noexcept {
                size_t kept = 0;
                for (size_t i = 0; i < _digests.size(); ++i) {
                    if (!_digests[i].mac) {
                        _digests[kept++] = _digests[i];
                    }
                }
                for (size_t i = kept; i < _digests.size(); ++i) {
                    secure_zero(_digests[i].value.data(), _digests[i].value.size());
                }
                _digests.resize(kept);
            }

            // Whether signature i verifies under the key with a (jws_fit's)
            bool verify(size_t i, const JoseKey& key, algorithm a) {
                const slice<const byte> sig = _d.signatures[i].signature.as_slice();
                const uint32_t g = _group.empty() ? uint32_t(i) : _group[i];
                const hash_id h = jose_hash(a);
                switch (a) {
                    case algorithm::hs256:
                    case algorithm::hs384:
                    case algorithm::hs512: {
                        const Digest& t = digest(g, h, std::get<1>(key.k).as_span());
                        return sig.size() == t.size && constant_time::equal(span<const byte>(t.value.data(), t.size), sig);
                    }
                    case algorithm::rs256:
                    case algorithm::rs384:
                    case algorithm::rs512:
                    case algorithm::ps256:
                    case algorithm::ps384:
                    case algorithm::ps512: {
                        optional<rsa::public_key> tmp;
                        auto p = key.rsa_public(tmp);
                        const Digest& t = digest(g, h, nullopt);
                        const span<const byte> ds(t.value.data(), t.size);
                        // PSS: the salt as long as the digest (RFC 7518 3.5)
                        return a >= algorithm::ps256 ? p->verify_digest_pss(h, ds, sig, t.size) : p->verify_digest(h, ds, sig);
                    }
                    case algorithm::es256: {
                        const Digest& t = digest(g, h, nullopt);
                        const span<const byte> ds(t.value.data(), t.size);
                        return key.k.index() == 2 ? std::get<2>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<3>(key.k).verify_digest_raw(ds, sig);
                    }
                    case algorithm::es384: {
                        const Digest& t = digest(g, h, nullopt);
                        const span<const byte> ds(t.value.data(), t.size);
                        return key.k.index() == 4 ? std::get<4>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<5>(key.k).verify_digest_raw(ds, sig);
                    }
                    case algorithm::es512: {
                        const Digest& t = digest(g, h, nullopt);
                        const span<const byte> ds(t.value.data(), t.size);
                        return key.k.index() == 12 ? std::get<12>(key.k).public_key().verify_digest_raw(ds, sig) : std::get<13>(key.k).verify_digest_raw(ds, sig);
                    }
                    case algorithm::eddsa: {
                        // Ed25519 and Ed448 hash R || A || M themselves: the
                        // signing input is built, once a protected header, into
                        // one buffer
                        if (_input_group != g) {
                            const auto& s = _d.signatures[g];
                            _input.clear();
                            _input.reserve(s.protected_b64.size() + 1 + _d.payload_b64.size());
                            _input.append(s.protected_b64.as_string_view()).append(".").append(_d.payload_b64.as_string_view());
                            _input_group = g;
                        }
                        const span<const byte> in(reinterpret_cast<const byte*>(_input.data()), _input.size());
                        switch (key.k.index()) {
                            case 8: return std::get<8>(key.k).public_key().verify(in, sig);
                            case 9: return std::get<9>(key.k).verify(in, sig);
                            case 14: return std::get<14>(key.k).public_key().verify(in, sig);
                            default: return std::get<15>(key.k).verify(in, sig);
                        }
                    }
                    default: return false;
                }
            }

        private:
            // The digest of a signing input, or its HMAC tag under the key's bytes
            struct Digest {
                uint32_t group = 0;
                hash_id h = hash_id::sha256;
                bool mac = false;
                uint8_t size = 0;
                array<byte, 64> value{};
            };

            const JwsData& _d;
            std::vector<uint32_t> _group;   // a signature's first of its protected header (none: one signature)
            std::vector<bool> _repeat;      // a signature that repeats an earlier one whole
            // at most 3 hashes a protected header, and as many tags; one
            // signature's in the object (no block for the common case)
            sgcl::detail::SmallVector<Digest, 2> _digests;
            std::string _input;             // EdDSA's signing input
            uint32_t _input_group = UINT32_MAX;

            template<class H>
            void hash_input(H& x, uint32_t g) const noexcept {
                x.update(jose_bytes(_d.signatures[g].protected_b64));
                x.update(span<const byte>(reinterpret_cast<const byte*>("."), 1));
                x.update(jose_bytes(_d.payload_b64));
            }

            template<class H>
            void fill(Digest& t, uint32_t g, const optional<span<const byte>>& mac) const noexcept {
                auto v = [&] {
                    if (mac) {
                        hmac<H> m(*mac);
                        hash_input(m, g);
                        return m.value();
                    }
                    H x;
                    hash_input(x, g);
                    return x.value();
                }();
                sgcl::detail::copy_bytes(t.value.data(), v.data(), v.size());
                secure_zero(v.data(), v.size());
                t.size = uint8_t(v.size());
            }

            const Digest& digest(uint32_t g, hash_id h, const optional<span<const byte>>& mac) {
                for (const auto& t : _digests) {
                    if (t.group == g && t.h == h && t.mac == bool(mac)) {
                        return t;
                    }
                }
                Digest d;
                d.group = g;
                d.h = h;
                d.mac = bool(mac);
                _digests.push_back(d);
                Digest& t = _digests[_digests.size() - 1];
                switch (h) {
                    case hash_id::sha384: fill<sha384>(t, g, mac); break;
                    case hash_id::sha512: fill<sha512>(t, g, mac); break;
                    default: fill<sha256>(t, g, mac); break;
                }
                return t;
            }
        };
    }

    // A key read after its close() (DESIGN 1001): an operation with an
    // error channel answers errc::closed, one without throws logic_error.
    // `what` the message's own prefix, as the module's other messages read
    // ("JWS: …", "JWE: …"; DESIGN 1035)
    error jose_closed(const char* what) noexcept {
        return jose_error(errc::closed, std::string(what) + ": the key is closed");
    }

    [[noreturn]] SGCL_NOINLINE void jose_closed_throw(const char* who) {
        throw logic_error(std::string("sgcl::crypto::jose::") + who + ": the key is closed");
    }

    expected<vector<byte>, error> jws_verify(const JwsData& d, const JwkState& key) noexcept {
        KeyUse<const JwkState> use(key);
        if (!use) {
            return unexpected(jose_closed("JWS"));
        }
        JwsChecks checks(d);
        optional<error> first;
        for (size_t i = 0; i < d.signatures.size(); ++i) {
            if (checks.repeat(i)) {
                continue;   // the earlier one's verdict, and its reason first
            }
            auto a = jws_fit(d.signatures[i], key);
            if (!a) {
                if (!first) {
                    first = a.error();
                }
                continue;
            }
            if (checks.verify(i, *key.key, *a)) {
                return d.payload;
            }
            if (!first) {
                first = jws_not_verified();
            }
        }
        return unexpected(first ? *first : jose_error(errc::verification, "JWS: no signature"));
    }

    string jose_header_text(algorithm a, const JwkState& key, const encoding::json& extra, std::initializer_list<encoding::json::member> more) {
        encoding::json h = encoding::json::object({{"alg", string(jose_name(a))}});
        for (const auto& m : more) {
            if (!extra.contains(m.key)) {
                h = h.set(m.key, m.value);
            }
        }
        if (!key.kid.empty() && !extra.contains("kid")) {
            h = h.set(string("kid"), key.kid);
        }
        for (const auto& m : extra.members()) {
            if (m.key.as_string_view() != "alg") {
                h = h.set(m.key, m.value);
            }
        }
        return h.to_string();
    }

    algorithm jws_algorithm(const JwkState& key, const optional<algorithm>& asked, const char* who) {
        optional<algorithm> a = asked ? asked : key.alg ? key.alg : jose_default(*key.key, true);
        if (!a) {
            throw invalid_argument(std::string("sgcl::crypto::jose::") + who + ": the key has no signature algorithm (an X25519 or X448 key)");
        }
        if (!is_signature(*a)) {
            throw invalid_argument(std::string("sgcl::crypto::jose::") + who + ": " + std::string(jose_name(*a)) + " is not a signature algorithm");
        }
        if (auto why = jose_refusal(key, JosePurpose::sign, *a)) {
            throw invalid_argument(std::string("sgcl::crypto::jose::") + who + ": " + why);
        }
        return *a;
    }

    JwsPart jws_sign_part(const JwkState& key, const string& payload_b64, const optional<algorithm>& asked, const encoding::json& header,
                                 std::initializer_list<encoding::json::member> more, const char* who) {
        jose_header_check(header, who);
        KeyUse<const JwkState> use(key);
        if (!use) {
            jose_closed_throw(who);
        }
        const algorithm a = jws_algorithm(key, asked, who);
        JwsPart p;
        const string h = jose_header_text(a, key, header, more);
        p.protected_b64 = b64url(jose_bytes(h));
        const string input = string::concat(p.protected_b64, ".", payload_b64);
        auto sig = jose_sign(*key.key, a, jose_bytes(input));
        p.signature_b64 = b64url(sig.as_slice());
        return p;
    }

    secret_bytes concat_kdf(span<const byte> z, std::string_view alg_id, span<const byte> apu, span<const byte> apv, size_t bytes) noexcept {
        secret_bytes out(bytes);
        unsigned char be[4];
        size_t done = 0;
        for (uint32_t counter = 1; done < bytes; ++counter) {
            sha256 h;
            put_be32(be, counter);
            h.update(span<const byte>(reinterpret_cast<const byte*>(be), 4));
            h.update(z);
            put_be32(be, uint32_t(alg_id.size()));
            h.update(span<const byte>(reinterpret_cast<const byte*>(be), 4));
            h.update(span<const byte>(reinterpret_cast<const byte*>(alg_id.data()), alg_id.size()));
            put_be32(be, uint32_t(apu.size()));
            h.update(span<const byte>(reinterpret_cast<const byte*>(be), 4));
            h.update(apu);
            put_be32(be, uint32_t(apv.size()));
            h.update(span<const byte>(reinterpret_cast<const byte*>(be), 4));
            h.update(apv);
            put_be32(be, uint32_t(bytes * 8));
            h.update(span<const byte>(reinterpret_cast<const byte*>(be), 4));
            // Z in the hasher's buffer (59 bytes for P-256 with no apu or
            // apv: one block): finished in place and zeroed (DESIGN 1484)
            unsigned char block[sha256::digest_size];
            finish_secret(h, block);
            const size_t k = bytes - done < sizeof block ? bytes - done : sizeof block;
            sgcl::detail::copy_bytes(out.as_span().data() + done, block, k);
            secure_zero(block, sizeof block);
            done += k;
        }
        return out;
    }

    AesOnce::AesOnce(const unsigned char* key, size_t n, bool decrypt) noexcept {
        aes_setup(enc, key, n);
        if (decrypt) {
            aes_setup_decrypt(dec, enc);
        }
    }

    void cbc_hs_tag_of(encryption e, unsigned char* tag, span<const byte> mac_key, span<const byte> aad, span<const byte> iv,
                              span<const byte> ct) noexcept {
        switch (e) {
            case encryption::a128cbc_hs256: cbc_hs_tag<sha256>(tag, 16, mac_key, aad, iv, ct); break;
            case encryption::a192cbc_hs384: cbc_hs_tag<sha384>(tag, 24, mac_key, aad, iv, ct); break;
            default: cbc_hs_tag<sha512>(tag, 32, mac_key, aad, iv, ct); break;
        }
    }

    void jwe_seal(encryption e, span<const byte> cek, span<const byte> plaintext, span<const byte> aad, JweData& out) {
        if (!is_cbc(e)) {
            out.iv = random::bytes(12);
            // sealed into the ciphertext's own vector, the tag into its own
            // (no sealed copy split after)
            sgcl::detail::VectorOverwrite::resize(out.ciphertext, plaintext.size());
            out.tag = vector<byte>(16);
            gcm_seal_apart(cek, out.iv.as_slice(), plaintext, aad, bytes(out.ciphertext.data()), bytes(out.tag.data()));
            return;
        }
        const size_t half = cek.size() / 2;
        out.iv = random::bytes(16);
        const size_t pad = 16 - plaintext.size() % 16;
        const size_t n = plaintext.size() + pad;
        out.ciphertext = vector<byte>(n);
        unsigned char* c = reinterpret_cast<unsigned char*>(out.ciphertext.data());
        sgcl::detail::copy_bytes(c, plaintext.data(), plaintext.size());
        sgcl::detail::fill_bytes(c + plaintext.size(), static_cast<unsigned char>(pad), pad);
        AesOnce k(reinterpret_cast<const unsigned char*>(cek.data()) + half, half, false);
        unsigned char chain[16];
        std::memcpy(chain, out.iv.data(), 16);
        for (size_t i = 0; i < n; i += 16) {
            for (int j = 0; j < 16; ++j) {
                c[i + j] ^= chain[j];
            }
            aes_encrypt_block(k.enc, c + i, c + i);
            std::memcpy(chain, c + i, 16);
        }
        out.tag = vector<byte>(half);
        cbc_hs_tag_of(e, reinterpret_cast<unsigned char*>(out.tag.data()), cek.first(half), aad, out.iv.as_slice(), out.ciphertext.as_slice());
    }

    expected<vector<byte>, error> jwe_open(encryption e, span<const byte> cek, const JweData& d, span<const byte> aad) noexcept {
        auto fail = [] {
            return unexpected(error(errc::authentication, string("sgcl::crypto::jose: JWE: the content does not authenticate")));
        };
        if (!is_cbc(e)) {
            if (d.iv.size() != 12 || d.tag.size() != 16) {
                return fail();
            }
            // opened from the ciphertext where it lies, its tag apart (no joined copy)
            vector<byte> out;
            sgcl::detail::VectorOverwrite::resize(out, d.ciphertext.size());
            if (!gcm_open_apart(cek, d.iv.as_slice(), d.ciphertext.as_slice(), bytes(d.tag.data()), aad, bytes(out.data()))) {
                return fail();
            }
            return out;
        }
        const size_t half = cek.size() / 2;
        if (d.iv.size() != 16 || d.tag.size() != half || d.ciphertext.empty() || d.ciphertext.size() % 16 != 0) {
            return fail();
        }
        unsigned char tag[32];
        cbc_hs_tag_of(e, tag, cek.first(half), aad, d.iv.as_slice(), d.ciphertext.as_slice());
        const bool ok = constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(tag), half), d.tag.as_slice());
        secure_zero(tag, sizeof tag);
        if (!ok) {
            return fail();
        }
        const size_t n = d.ciphertext.size();
        vector<byte> out(n);
        unsigned char* p = reinterpret_cast<unsigned char*>(out.data());
        AesOnce k(reinterpret_cast<const unsigned char*>(cek.data()) + half, half, true);
        unsigned char iv[16];
        std::memcpy(iv, d.iv.data(), 16);
        aes_cbc_decrypt(k.enc, k.dec, iv, reinterpret_cast<const unsigned char*>(d.ciphertext.data()), p, n / 16);
        // PKCS #7 padding, read over the last block without a branch on it
        const unsigned pad = p[n - 1];
        unsigned bad = unsigned(pad - 1) >> 8 | unsigned(16 - pad) >> 8;   // pad outside 1..16
        for (unsigned i = 1; i <= 16; ++i) {
            const unsigned in_pad = unsigned(pad - i) >> 8 ^ 1u;   // 1 when i <= pad
            bad |= in_pad & ((p[n - i] ^ pad) != 0);
        }
        if (bad) {
            return fail();
        }
        out.resize(n - pad);
        return out;
    }

    expected<secret_bytes, error> ecdh_z(const JoseKey& priv, const encoding::json& epk) noexcept {
        auto bad = [] {
            return unexpected(jose_error(errc::invalid_key, "JWE: epk is not a public key of the recipient's curve"));
        };
        if (!epk.is_object()) {
            return bad();
        }
        auto x = b64url_bytes(encoding::detail::string_or(epk["x"]).as_string_view());
        if (!x) {
            return bad();
        }
        auto take = [](const auto& s) {
            secret_bytes z(s.size);
            sgcl::detail::copy_bytes(z.as_span().data(), s.bytes().data(), s.size);
            return z;
        };
        const size_t i = priv.k.index();
        if (i == 16) {
            if (encoding::detail::string_or(epk["kty"]).as_string_view() != "OKP" || encoding::detail::string_or(epk["crv"]).as_string_view() != "X448" || x->size() != 56) {
                return bad();
            }
            auto p = x448::public_key::from_bytes(x->as_slice());
            if (!p) {
                return bad();
            }
            auto z = std::get<16>(priv.k).shared_secret(*p);
            if (!z) {
                return unexpected(jose_error(errc::invalid_key, "JWE: epk is a point of small order"));
            }
            return take(*z);
        }
        if (i == 10) {
            if (encoding::detail::string_or(epk["kty"]).as_string_view() != "OKP" || encoding::detail::string_or(epk["crv"]).as_string_view() != "X25519" || x->size() != 32) {
                return bad();
            }
            auto p = x25519::public_key::from_bytes(x->as_slice());
            if (!p) {
                return bad();
            }
            auto z = std::get<10>(priv.k).shared_secret(*p);
            if (!z) {
                return unexpected(jose_error(errc::invalid_key, "JWE: epk is a point of small order"));
            }
            return take(*z);
        }
        const size_t n = i == 2 ? 32 : i == 4 ? 48 : 66;
        const std::string_view crv = n == 32 ? "P-256" : n == 48 ? "P-384" : "P-521";
        auto y = b64url_bytes(encoding::detail::string_or(epk["y"]).as_string_view());
        if (!y || encoding::detail::string_or(epk["kty"]).as_string_view() != "EC" || encoding::detail::string_or(epk["crv"]).as_string_view() != crv || x->size() != n || y->size() != n) {
            return bad();
        }
        unsigned char point[1 + 2 * 66];
        point[0] = 0x04;
        sgcl::detail::copy_bytes(point + 1, x->data(), n);
        sgcl::detail::copy_bytes(point + 1 + n, y->data(), n);
        const span<const byte> pt(reinterpret_cast<const byte*>(point), 1 + 2 * n);
        auto agree = [&](const auto& key, auto curve) -> expected<secret_bytes, error> {
            auto p = decltype(curve)::type::from_bytes(pt);
            if (!p) {
                return bad();
            }
            auto z = key.to_ecdh().shared_secret(*p);
            if (!z) {
                return bad();
            }
            return take(*z);
        };
        if (n == 32) {
            return agree(std::get<2>(priv.k), std::type_identity<p256::public_key>());
        }
        if (n == 48) {
            return agree(std::get<4>(priv.k), std::type_identity<p384::public_key>());
        }
        return agree(std::get<12>(priv.k), std::type_identity<p521::public_key>());
    }

    pair<secret_bytes, encoding::json> ecdh_ephemeral(const JoseKey& to) {
        auto take = [](const auto& s) {
            secret_bytes z(s.size);
            sgcl::detail::copy_bytes(z.as_span().data(), s.bytes().data(), s.size);
            return z;
        };
        JoseKey eph;
        secret_bytes z;
        switch (to.k.index()) {
            case 2:
            case 3: {
                auto k = p256::private_key::generate();
                p256::public_key peer = to.k.index() == 2 ? std::get<2>(to.k).public_key() : std::get<3>(to.k);
                z = take(*k.to_ecdh().shared_secret(peer));
                eph.k.emplace<p256::public_key>(k.public_key());
                break;
            }
            case 4:
            case 5: {
                auto k = p384::private_key::generate();
                p384::public_key peer = to.k.index() == 4 ? std::get<4>(to.k).public_key() : std::get<5>(to.k);
                z = take(*k.to_ecdh().shared_secret(peer));
                eph.k.emplace<p384::public_key>(k.public_key());
                break;
            }
            case 12:
            case 13: {
                auto k = p521::private_key::generate();
                p521::public_key peer = to.k.index() == 12 ? std::get<12>(to.k).public_key() : std::get<13>(to.k);
                z = take(*k.to_ecdh().shared_secret(peer));
                eph.k.emplace<p521::public_key>(k.public_key());
                break;
            }
            case 16:
            case 17: {
                auto k = x448::private_key::generate();
                x448::public_key peer = to.k.index() == 16 ? std::get<16>(to.k).public_key() : std::get<17>(to.k);
                auto s = k.shared_secret(peer);
                if (!s) {
                    throw invalid_argument("sgcl::crypto::jose::jwe: the recipient's X448 key is of small order");
                }
                z = take(*s);
                eph.k.emplace<x448::public_key>(k.public_key());
                break;
            }
            default: {
                auto k = x25519::private_key::generate();
                x25519::public_key peer = to.k.index() == 10 ? std::get<10>(to.k).public_key() : std::get<11>(to.k);
                auto s = k.shared_secret(peer);
                if (!s) {
                    throw invalid_argument("sgcl::crypto::jose::jwe: the recipient's X25519 key is of small order");
                }
                z = take(*s);
                eph.k.emplace<x25519::public_key>(k.public_key());
                break;
            }
        }
        std::string text = "{" + jwk_key_members(eph) + "}";
        return pair<secret_bytes, encoding::json>(std::move(z), *encoding::json::parse(text));
    }

    expected<tracked_ptr<JweData>, error> jwe_parse(std::string_view v) noexcept {
        // the four dots by find (memchr, a vector scan), and no fifth
        size_t dots[4];
        size_t found = 0;
        for (size_t at = 0; found < 4; ++found) {
            const size_t p = v.find('.', at);
            if (p == std::string_view::npos) {
                break;
            }
            dots[found] = p;
            at = p + 1;
        }
        if (found != 4 || v.find('.', dots[3] + 1) != std::string_view::npos) {
            return unexpected(jose_error(errc::malformed, "JWE: a compact JWE is five parts"));
        }
        auto d = make_tracked<JweData>();
        d->protected_b64 = string(v.substr(0, dots[0]));
        auto h = jose_protected(d->protected_b64.as_string_view(), "JWE");
        if (!h) {
            return unexpected(h.error());
        }
        if (auto ok = jose_header_ok(*h, "JWE"); !ok) {
            return unexpected(ok.error());
        }
        if (!(*h)["enc"].is_string()) {
            return unexpected(jose_error(errc::malformed, "JWE: the header has no enc"));
        }
        d->header = *h;
        vector<byte>* parts[4] = {&d->encrypted_key, &d->iv, &d->ciphertext, &d->tag};
        for (int i = 0; i < 4; ++i) {
            const size_t from = dots[i] + 1;
            const size_t to = i == 3 ? v.size() : dots[i + 1];
            auto b = b64url_bytes(v.substr(from, to - from));
            if (!b) {
                return unexpected(jose_error(errc::malformed, "JWE: a part that is not base64url"));
            }
            *parts[i] = std::move(*b);
        }
        return d;
    }

    expected<vector<byte>, error> jwe_decrypt(const JweData& d, const JwkState& key) noexcept {
        KeyUse<const JwkState> use(key);
        if (!use) {
            return unexpected(jose_closed("JWE"));
        }
        auto name = encoding::detail::string_or(d.header["alg"]);
        auto a = jose_alg(name.as_string_view());
        auto e = jose_enc(encoding::detail::string_or(d.header["enc"]).as_string_view());
        if (!a || is_signature(*a)) {
            return unexpected(jose_error(errc::unsupported, std::string("JWE: an algorithm the module does not have: ") + std::string(name.as_string_view())));
        }
        if (!e) {
            return unexpected(jose_error(errc::unsupported, "JWE: an enc the module does not have"));
        }
        if (d.header.contains("zip")) {
            return unexpected(jose_error(errc::unsupported, "JWE: compressed content (zip)"));
        }
        if (auto why = jose_refusal(key, JosePurpose::decrypt, *a)) {
            return unexpected(jose_error(errc::invalid_key, std::string("JWE: ") + why));
        }
        if (key.dir_enc && *key.dir_enc != *e) {
            return unexpected(jose_error(errc::invalid_key, "JWE: the key is for another enc"));
        }
        const size_t cek_size = jose_cek_size(*e);
        const JoseKey& k = *key.key;
        secret_bytes cek;
        switch (*a) {
            case algorithm::dir: {
                const auto& s = std::get<1>(k.k);
                if (!d.encrypted_key.empty()) {
                    return unexpected(jose_error(errc::malformed, "JWE: dir with an encrypted key"));
                }
                if (s.size() != cek_size) {
                    return unexpected(jose_error(errc::invalid_key, "JWE: a dir key of another size than the enc's"));
                }
                cek = s.clone();
                break;
            }
            case algorithm::rsa_oaep:
            case algorithm::rsa_oaep_256: {
                const auto& r = std::get<6>(k.k);
                const hash_id h = *a == algorithm::rsa_oaep ? hash_id::sha1 : hash_id::sha256;
                secret_bytes out(r.public_key().max_oaep_message_size(h));
                auto n = r.decrypt_oaep_to(out, h, d.encrypted_key.as_slice());
                // the size is part of the verdict; both paths copy the same bytes
                const size_t got = n ? *n : 0;
                const unsigned char good = static_cast<unsigned char>(0 - unsigned(n.has_value() & (got == cek_size)));
                auto rnd = random::secret(cek_size);
                cek = secret_bytes(cek_size);
                unsigned char* c = reinterpret_cast<unsigned char*>(cek.as_span().data());
                const unsigned char* o = reinterpret_cast<const unsigned char*>(out.as_span().data());
                const unsigned char* q = reinterpret_cast<const unsigned char*>(rnd.as_span().data());
                const size_t span = out.size() < cek_size ? out.size() : cek_size;
                for (size_t i = 0; i < cek_size; ++i) {
                    const unsigned char from_out = i < span ? o[i] : 0;
                    c[i] = static_cast<unsigned char>((from_out & good) | (q[i] & ~good));
                }
                break;
            }
            case algorithm::a128gcmkw:
            case algorithm::a192gcmkw:
            case algorithm::a256gcmkw: {
                auto iv = b64url_bytes(encoding::detail::string_or(d.header["iv"]).as_string_view());
                auto tag = b64url_bytes(encoding::detail::string_or(d.header["tag"]).as_string_view());
                if (!iv || !tag || iv->size() != 12 || tag->size() != 16) {
                    return unexpected(jose_error(errc::malformed, "JWE: an AES-GCM key wrap without its iv and tag"));
                }
                if (d.encrypted_key.size() != cek_size) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::jose: JWE: the content does not authenticate")));
                }
                cek = secret_bytes(cek_size);
                if (!gcm_open_apart(std::get<1>(k.k).as_span(), iv->as_span(), d.encrypted_key.as_span(), bytes(tag->data()), slice<const byte>(),
                                    bytes(cek.as_span().data()))) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::jose: JWE: the content does not authenticate")));
                }
                break;
            }
            case algorithm::ecdh_es: {
                if (!d.encrypted_key.empty()) {
                    return unexpected(jose_error(errc::malformed, "JWE: ECDH-ES with an encrypted key"));
                }
                auto z = ecdh_z(k, d.header["epk"]);
                if (!z) {
                    return unexpected(z.error());
                }
                auto apu = b64url_bytes(encoding::detail::string_or(d.header["apu"]).as_string_view());
                auto apv = b64url_bytes(encoding::detail::string_or(d.header["apv"]).as_string_view());
                if (!apu || !apv) {
                    return unexpected(jose_error(errc::malformed, "JWE: apu or apv is not base64url"));
                }
                cek = concat_kdf(*z, jose_name(*e), apu->as_slice(), apv->as_slice(), cek_size);
                break;
            }
            case algorithm::a128kw:
            case algorithm::a192kw:
            case algorithm::a256kw:
            case algorithm::ecdh_es_a128kw:
            case algorithm::ecdh_es_a192kw:
            case algorithm::ecdh_es_a256kw: {
                // the content key wrapped (RFC 3394, RFC 7518 4.4) under the
                // key itself or, for ECDH-ES+A*KW, under the Concat KDF of Z
                // for the alg (4.6.2)
                secret_bytes kek;
                if (*a >= algorithm::ecdh_es_a128kw) {
                    auto z = ecdh_z(k, d.header["epk"]);
                    if (!z) {
                        return unexpected(z.error());
                    }
                    auto apu = b64url_bytes(encoding::detail::string_or(d.header["apu"]).as_string_view());
                    auto apv = b64url_bytes(encoding::detail::string_or(d.header["apv"]).as_string_view());
                    if (!apu || !apv) {
                        return unexpected(jose_error(errc::malformed, "JWE: apu or apv is not base64url"));
                    }
                    kek = concat_kdf(*z, jose_name(*a), apu->as_slice(), apv->as_slice(), jose_wrap_key_size(*a));
                } else {
                    kek = std::get<1>(k.k).clone();
                }
                auto unwrapped = aes_kw(kek.as_span()).unwrap(d.encrypted_key.as_span());
                if (!unwrapped) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::jose: JWE: the content key does not unwrap")));
                }
                if (unwrapped->size() != cek_size) {
                    return unexpected(error(errc::authentication, string("sgcl::crypto::jose: JWE: a content key of another size than the enc's")));
                }
                cek = std::move(*unwrapped);
                break;
            }
            default:
                return unexpected(jose_error(errc::unsupported, "JWE: not an algorithm of key management"));
        }
        return jwe_open(*e, cek, d, jose_bytes(d.protected_b64));
    }
}

namespace sgcl::inline v1::crypto::jose {
    jwk jwk::symmetric(span<const byte> key, const options& o) {
        if (key.size() == 0) {
            throw invalid_argument("sgcl::crypto::jose::jwk: an empty symmetric key");
        }
        auto k = std::make_unique<detail::JoseKey>();
        secret_bytes s(key.size());
        sgcl::detail::copy_bytes(s.as_span().data(), key.data(), key.size());
        k->k.emplace<secret_bytes>(std::move(s));
        return jwk(std::move(k), o);
    }

    jwk jwk::generate(algorithm a, const options& o) {
        options with = o;
        if (!with.alg) {
            with.alg = a;
        }
        switch (a) {
            case algorithm::hs256:
            case algorithm::hs384:
            case algorithm::hs512: {
                auto s = random::secret(digest_size(detail::jose_hash(a)));
                return symmetric(s, with);
            }
            case algorithm::rs256:
            case algorithm::rs384:
            case algorithm::rs512:
            case algorithm::ps256:
            case algorithm::ps384:
            case algorithm::ps512:
            case algorithm::rsa_oaep:
            case algorithm::rsa_oaep_256: return jwk(rsa::private_key::generate(2048), with);
            case algorithm::es256:
            case algorithm::ecdh_es:
            case algorithm::ecdh_es_a128kw:
            case algorithm::ecdh_es_a192kw:
            case algorithm::ecdh_es_a256kw: return jwk(p256::private_key::generate(), with);
            case algorithm::es384: return jwk(p384::private_key::generate(), with);
            case algorithm::es512: return jwk(p521::private_key::generate(), with);
            case algorithm::eddsa: return jwk(ed25519::private_key::generate(), with);
            case algorithm::dir: throw invalid_argument("sgcl::crypto::jose::jwk::generate: dir has no key of its own (symmetric of the enc's size)");
            default: {
                auto s = random::secret(detail::jose_wrap_key_size(a));
                if (s.size() == 0) {
                    throw invalid_argument("sgcl::crypto::jose::jwk::generate: an algorithm of no value of its enumeration");
                }
                return symmetric(s, with);
            }
        }
    }

    void jwk::close() noexcept {
        detail::close_keys(*sgcl::detail::nonnull(_s));
    }

    // A public fact, written when the state is made: no use, open or closed
    auto jwk::type() const noexcept -> key_type {
        return _s->kind;
    }

    bool jwk::is_private() const noexcept {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        return use && _s->key->is_private();
    }

    auto jwk::kid() const noexcept -> string {
        return _s->kid;
    }

    auto jwk::alg() const noexcept -> optional<algorithm> {
        return _s->alg;
    }

    auto jwk::use() const noexcept -> string {
        return _s->use;
    }

    auto jwk::crv() const noexcept -> string {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (use) {
            return string(_s->key->crv());
        }
        return encoding::detail::string_or(_s->params["crv"]);
    }

    auto jwk::parameters() const noexcept -> encoding::json {
        return _s->params;
    }

    jwk jwk::public_key() const {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            detail::jose_closed_throw("jwk::public_key");
        }
        auto k = _s->key->public_half();
        auto s = make_tracked<detail::JwkState>();
        s->key = std::move(k);
        s->kind = s->key->type();
        s->params = _s->params;
        s->kid = _s->kid;
        s->use = _s->use;
        s->alg = _s->alg;
        s->dir_enc = _s->dir_enc;
        s->alg_unknown = _s->alg_unknown;
        return jwk(std::move(s));
    }

    auto jwk::to_json() const -> string {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            detail::jose_closed_throw("jwk::to_json");
        }
        if (_s->key->type() == key_type::oct) {
            throw logic_error("sgcl::crypto::jose::jwk::to_json: a symmetric key has no public form (to_private_json)");
        }
        return _s->params.to_string();
    }

    auto jwk::to_private_json() const -> secret_text {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            detail::jose_closed_throw("jwk::to_private_json");
        }
        detail::SecretText t;
        string pub = _s->params.to_string();
        std::string_view v = pub.as_string_view();
        t.put(v.substr(0, v.size() - 1));
        detail::jwk_private_members(*_s->key, t);
        t.put("}");
        return secret_text(t.take());
    }

    auto jwk::to_pem() const -> secret_text {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            detail::jose_closed_throw("jwk::to_pem");
        }
        const auto& k = _s->key->k;
        switch (k.index()) {
            case 2: return std::get<2>(k).to_pem();
            case 4: return std::get<4>(k).to_pem();
            case 6: return secret_text(detail::write_key_pem("PRIVATE KEY", std::get<6>(k).to_pkcs8_der()));
            case 8: return std::get<8>(k).to_pem();
            case 10: return secret_text(detail::write_key_pem("PRIVATE KEY", std::get<10>(k).to_pkcs8_der()));
            case 12: return std::get<12>(k).to_pem();
            case 14: return std::get<14>(k).to_pem();
            case 16: return std::get<16>(k).to_pem();
            default: throw logic_error("sgcl::crypto::jose::jwk::to_pem: only a private key of an asymmetric kind has a PEM");
        }
    }

    auto jwk::thumbprint(hash_id h) const -> string {
        detail::KeyUse<const detail::JwkState> use(*sgcl::detail::nonnull(_s));
        if (!use) {
            detail::jose_closed_throw("jwk::thumbprint");
        }
        auto d = detail::jwk_thumbprint(*_s->key, h);
        return detail::b64url(d.as_slice());
    }

    bool operator==(const jwk& a, const jwk& b) noexcept {
        if (a._s == b._s) {
            return true;
        }
        // a closed key is the same as itself alone: its key is gone. Under
        // the two uses the states are read directly, never through the
        // public forms: a use of their own would answer closed beside a
        // close() on another thread, while these two still hold the keys
        // (DESIGN 1001: the nesting is these two at most)
        detail::KeyUse<const detail::JwkState> ua(*sgcl::detail::nonnull(a._s));
        detail::KeyUse<const detail::JwkState> ub(*sgcl::detail::nonnull(b._s));
        if (!ua || !ub) {
            return false;
        }
        const detail::JoseKey& x = *a._s->key;
        const detail::JoseKey& y = *b._s->key;
        const bool secret = x.is_private();
        if (secret != y.is_private() || a._s->kind != b._s->kind || !(a._s->params == b._s->params)) {
            return false;
        }
        if (!secret) {
            return true;
        }
        // the private members written side by side, compared in constant time
        detail::SecretText tx;
        detail::SecretText ty;
        detail::jwk_private_members(x, tx);
        detail::jwk_private_members(y, ty);
        return secret_text(tx.take()) == secret_text(ty.take());
    }

    expected<jwk, error> jwk::_parse(std::string_view text) noexcept {
        auto r = detail::read_jwk(text);
        if (!r) {
            return unexpected(r.error());
        }
        return jwk(detail::jwk_read(std::move(*r)));
    }

    expected<jwk, error> jwk::_from_pem(span<const byte> pem) noexcept {
        return _from_key_pem(detail::read_key_pem(pem, "sgcl::crypto::jose::jwk: "));
    }

    expected<jwk, error> jwk::_from_pem(span<const byte> pem, span<const byte> password) noexcept {
        return _from_key_pem(detail::read_key_pem(pem, password, pkcs8::options(), "sgcl::crypto::jose::jwk: "));
    }

    expected<jwk, error> jwk::_from_key_pem(const expected<detail::KeyPem, error>& block) noexcept {
        if (!block) {
            return unexpected(block.error());
        }
        auto k = std::make_unique<detail::JoseKey>();
        const span<const byte> der = block->der.as_span();
        if (block->label == "PRIVATE KEY") {
            if (auto e = ed25519::private_key::from_pkcs8_der(der)) {
                k->k.emplace<ed25519::private_key>(std::move(*e));
            } else if (auto x = x25519::private_key::from_pkcs8_der(der)) {
                k->k.emplace<x25519::private_key>(std::move(*x));
            } else if (auto e4 = ed448::private_key::from_pkcs8_der(der)) {
                k->k.emplace<ed448::private_key>(std::move(*e4));
            } else if (auto x4 = x448::private_key::from_pkcs8_der(der)) {
                k->k.emplace<x448::private_key>(std::move(*x4));
            } else if (auto p = p256::private_key::from_pkcs8_der(der)) {
                k->k.emplace<p256::private_key>(std::move(*p));
            } else if (auto q = p384::private_key::from_pkcs8_der(der)) {
                k->k.emplace<p384::private_key>(std::move(*q));
            } else if (auto u = p521::private_key::from_pkcs8_der(der)) {
                k->k.emplace<p521::private_key>(std::move(*u));
            } else if (auto r = rsa::private_key::from_pkcs8_der(der)) {
                k->k.emplace<rsa::private_key>(std::move(*r));
            }
        } else if (block->label == "EC PRIVATE KEY") {
            if (auto p = p256::private_key::from_sec1_der(der)) {
                k->k.emplace<p256::private_key>(std::move(*p));
            } else if (auto q = p384::private_key::from_sec1_der(der)) {
                k->k.emplace<p384::private_key>(std::move(*q));
            } else if (auto u = p521::private_key::from_sec1_der(der)) {
                k->k.emplace<p521::private_key>(std::move(*u));
            }
        } else if (auto r = rsa::private_key::from_pkcs1_der(der)) {
            k->k.emplace<rsa::private_key>(std::move(*r));
        }
        if (k->k.index() == 0) {
            // a block a password decrypted: as a wrong password, the answer of
            // a padding that does not read (RULES 14.32)
            if (block->decrypted) {
                return unexpected(detail::wrong_password_error("sgcl::crypto::jose::jwk: "));
            }
            return unexpected(detail::jose_error(errc::unsupported, "jwk: PEM: no key of a kind the module has, or one that does not read"));
        }
        return jwk(std::move(k), options());
    }

    auto jwk_set::to_json() const -> string {
        std::string s = "{\"keys\":[";
        bool first = true;
        for (const auto& k : _keys) {
            if (k.type() == key_type::oct) {
                continue;
            }
            if (!first) {
                s += ',';
            }
            first = false;
            s.append(k.to_json().as_string_view());
        }
        s += "]}";
        return string(std::string_view(s));
    }

    void jwk_set::close() noexcept {
        for (const auto& k : _keys) {
            detail::close_keys(*sgcl::detail::nonnull(k._s));
        }
    }

    auto jwk_set::to_private_json() const -> secret_text {
        detail::SecretText t;
        t.put("{\"keys\":[");
        bool first = true;
        for (const auto& k : _keys) {
            if (!first) {
                t.put(",");
            }
            first = false;
            t.put(k.to_private_json().as_string_view());
        }
        t.put("]}");
        return secret_text(t.take());
    }

    expected<jwk_set, error> jwk_set::_parse(std::string_view v) noexcept {

        std::vector<detail::JsonPlace> places;
        if (!detail::JsonPlaces::read(v, places)) {
            return unexpected(detail::jose_error(errc::malformed, "JWK Set: not one JSON object"));
        }
        const detail::JsonPlace* keys = nullptr;
        for (const auto& p : places) {
            if (p.key == "keys") {
                keys = &p;
            }
        }
        if (!keys || keys->kind != '[') {
            return unexpected(detail::jose_error(errc::malformed, "JWK Set: no keys array"));
        }
        std::vector<std::string_view> items;
        if (!detail::JsonPlaces::elements(keys->value, items)) {
            return unexpected(detail::jose_error(errc::malformed, "JWK Set: keys is not an array"));
        }
        jwk_set out;
        for (auto item : items) {
            auto k = jwk::_parse(item);
            if (!k) {
                if (k.error().code() == errc::unsupported) {
                    continue;
                }
                return unexpected(k.error());
            }
            out._keys.push_back(*k);
        }
        return out;
    }

    auto jws::sign_json(span<const byte> payload, const jwk_set& keys, const sign_options& o) -> string {
        if (keys.empty()) {
            throw invalid_argument("sgcl::crypto::jose::jws::sign_json: an empty key set");
        }
        if (keys.size() > detail::JwsMostSignatures) {
            throw invalid_argument("sgcl::crypto::jose::jws::sign_json: more than 64 keys (jws::parse reads at most 64 signatures)");
        }
        const string p = detail::b64url(payload);
        std::string s = "{\"payload\":\"";
        s.append(p.as_string_view());
        s += "\",\"signatures\":[";
        for (size_t i = 0; i < keys.size(); ++i) {
            auto part = detail::jws_sign_part(detail::JwkAccess::state(keys[i]), p, o.alg, o.header, {}, "jws::sign_json");
            if (i) {
                s += ',';
            }
            s += "{\"protected\":\"";
            s.append(part.protected_b64.as_string_view());
            s += "\",\"signature\":\"";
            s.append(part.signature_b64.as_string_view());
            s += "\"}";
        }
        s += "]}";
        return string(std::string_view(s));
    }

    expected<jws, error> jws::parse(string_view text) noexcept {
        auto d = detail::jws_parse(text);
        if (!d) {
            return unexpected(d.error());
        }
        return jws(std::move(*d));
    }

    auto jws::verify(string_view text, const jwk& key) noexcept -> expected<vector<byte>, error> {
        auto j = parse(text);
        if (!j) {
            return unexpected(j.error());
        }
        return j->verify(key);
    }

    auto jws::verify(string_view text, const jwk_set& keys) noexcept -> expected<vector<byte>, error> {
        auto j = parse(text);
        if (!j) {
            return unexpected(j.error());
        }
        return j->verify(keys);
    }

    auto jws::verify(const jwk& key) const noexcept -> expected<vector<byte>, error> {
        return detail::jws_verify(*_d, detail::JwkAccess::state(key));
    }

    auto jws::verify(const jwk_set& keys) const noexcept -> expected<vector<byte>, error> {
        bool oct = false;
        bool other = false;
        for (const auto& k : keys.keys()) {
            (k.type() == key_type::oct ? oct : other) = true;
        }
        if (oct && other) {
            return unexpected(detail::jose_error(errc::invalid_key, "JWS: a key set that mixes symmetric and public keys"));
        }
        // The signatures in order, each under the keys of its kid (every key
        // when it names none), up to one whose kid two keys share: what each
        // pair is checked with, or why it is not, before any is checked
        // (a check that fails is jws_not_verified, the same reason for all)
        struct Attempt {
            uint32_t key;
            uint32_t signature;
            algorithm alg;
        };
        std::vector<Attempt> attempts;
        optional<error> first;
        const auto& all = keys.keys();
        // each key in use while it is read, one at a time (a thread
        // publishes few uses at once: detail::ThreadGate); a key closed is
        // left out (closed for good: its use answers so again, nothing
        // marks it), and when a closed key could have been the one, the
        // answer is closed (DESIGN 1001)
        bool any_closed = false;
        detail::JwsChecks checks(*_d);
        size_t i = 0;
        for (; i < _d->signatures.size(); ++i) {
            if (checks.repeat(i)) {
                continue;   // the earlier one's verdict and reasons
            }
            const string kid = this->kid(i);
            size_t matches = 0;
            for (const auto& k : all) {
                matches += !kid.empty() && k.kid() == kid;
            }
            if (matches > 1) {
                break;
            }
            for (size_t k = 0; k < all.size(); ++k) {
                if (!kid.empty() && all[k].kid() != kid) {
                    continue;
                }
                const auto& s = detail::JwkAccess::state(all[k]);
                detail::KeyUse<const detail::JwkState> use(s);
                if (!use) {
                    any_closed = true;
                    continue;
                }
                auto a = detail::jws_fit(_d->signatures[i], s);
                if (!a) {
                    if (!first) {
                        first = a.error();
                    }
                    continue;
                }
                if (!first) {
                    first = detail::jws_not_verified();
                }
                attempts.push_back({uint32_t(k), uint32_t(i), *a});
            }
        }
        // checked a key at a time (an HMAC's tag is the key's), the
        // signatures of a key in their order: the payload is the same
        // whichever verifies
        std::stable_sort(attempts.begin(), attempts.end(), [](const Attempt& x, const Attempt& y) { return x.key < y.key; });
        bool closed_attempt = false;   // a key closed between its fit and its check
        for (size_t at = 0; at < attempts.size(); ++at) {
            if (at && attempts[at].key != attempts[at - 1].key) {
                checks.next_key();
            }
            const auto& t = attempts[at];
            const auto& s = detail::JwkAccess::state(all[t.key]);
            detail::KeyUse<const detail::JwkState> use(s);
            if (!use) {
                closed_attempt = true;
                continue;
            }
            if (checks.verify(t.signature, *s.key, t.alg)) {
                return _d->payload;
            }
        }
        if (i < _d->signatures.size()) {
            return unexpected(detail::jose_error(errc::invalid_key, "JWS: two keys of the signature's kid"));
        }
        if ((attempts.empty() && any_closed) || closed_attempt) {
            return unexpected(detail::jose_closed("JWS"));
        }
        return unexpected(first ? *first : detail::jose_error(errc::verification, "JWS: no key of the set for the signature"));
    }

    size_t jws::signature_count() const noexcept {
        return _d->signatures.size();
    }

    auto jws::header(size_t i) const noexcept -> encoding::json {
        return i < _d->signatures.size() ? _d->signatures[i].header : encoding::json();
    }

    auto jws::alg(size_t i) const noexcept -> optional<algorithm> {
        return detail::jose_alg(encoding::detail::string_or(header(i)["alg"]).as_string_view());
    }

    auto jws::kid(size_t i) const noexcept -> string {
        return encoding::detail::string_or(header(i)["kid"]);
    }

    auto jws::unverified_payload() const -> vector<byte> {
        return _d->payload;
    }

    auto jwe::encrypt(span<const byte> plaintext, const jwk& key, const encrypt_options& o) -> string {
        const auto& s = detail::JwkAccess::state(key);
        detail::KeyUse<const detail::JwkState> use(s);
        if (!use) {
            detail::jose_closed_throw("jwe::encrypt");
        }
        detail::jose_header_check(o.header, "jwe::encrypt");
        optional<algorithm> a = o.alg ? o.alg : s.alg ? s.alg : detail::jose_default(*s.key, false);
        if (!a || detail::is_signature(*a)) {
            throw invalid_argument("sgcl::crypto::jose::jwe::encrypt: the algorithm is not one of key management");
        }
        if (auto why = detail::jose_refusal(s, detail::JosePurpose::encrypt, *a)) {
            throw invalid_argument(std::string("sgcl::crypto::jose::jwe::encrypt: ") + why);
        }
        if (s.dir_enc && *s.dir_enc != o.enc) {
            throw invalid_argument("sgcl::crypto::jose::jwe::encrypt: the key is for another enc");
        }
        const size_t cek_size = detail::jose_cek_size(o.enc);
        if (cek_size == 0) {
            throw invalid_argument("sgcl::crypto::jose::jwe::encrypt: an encryption of no value of its enumeration");
        }
        const auto& k = *s.key;
        secret_bytes cek;
        vector<byte> encrypted_key;
        encoding::json h = encoding::json::object({{"alg", string(detail::jose_name(*a))}, {"enc", string(detail::jose_name(o.enc))}});
        if (!s.kid.empty() && !o.header.contains("kid")) {
            h = h.set(string("kid"), s.kid);
        }
        switch (*a) {
            case algorithm::dir: {
                const auto& key_bytes = std::get<1>(k.k);
                if (key_bytes.size() != cek_size) {
                    throw invalid_argument("sgcl::crypto::jose::jwe::encrypt: a dir key of another size than the enc's");
                }
                cek = key_bytes.clone();
                break;
            }
            case algorithm::rsa_oaep:
            case algorithm::rsa_oaep_256: {
                cek = random::secret(cek_size);
                optional<rsa::public_key> tmp;
                auto p = k.rsa_public(tmp);
                encrypted_key = p->encrypt_oaep(*a == algorithm::rsa_oaep ? hash_id::sha1 : hash_id::sha256, cek);
                break;
            }
            case algorithm::a128gcmkw:
            case algorithm::a192gcmkw:
            case algorithm::a256gcmkw: {
                cek = random::secret(cek_size);
                auto iv = random::bytes(12);
                aes_gcm g(std::get<1>(k.k).as_span());
                auto sealed = g.seal(iv.as_slice(), cek);
                // rules-lint: ok no secret: encrypted_key is the CEK sealed under the key's AES-GCM (ciphertext without its tag); the CEK
                // stays in cek (secret_bytes), handed to jwe_seal
                encrypted_key = vector<byte>(sealed.data(), sealed.data() + cek_size);
                h = h.set(string("iv"), detail::b64url(iv.as_slice()));
                h = h.set(string("tag"), detail::b64url(span<const byte>(sealed.data() + cek_size, 16)));
                break;
            }
            case algorithm::ecdh_es: {
                auto [z, epk] = detail::ecdh_ephemeral(k);
                h = h.set(string("epk"), epk);
                cek = detail::concat_kdf(z, detail::jose_name(o.enc), {}, {}, cek_size);
                break;
            }
            case algorithm::a128kw:
            case algorithm::a192kw:
            case algorithm::a256kw:
            case algorithm::ecdh_es_a128kw:
            case algorithm::ecdh_es_a192kw:
            case algorithm::ecdh_es_a256kw: {
                secret_bytes kek;
                if (*a >= algorithm::ecdh_es_a128kw) {
                    auto [z, epk] = detail::ecdh_ephemeral(k);
                    h = h.set(string("epk"), epk);
                    kek = detail::concat_kdf(z, detail::jose_name(*a), {}, {}, detail::jose_wrap_key_size(*a));
                } else {
                    kek = std::get<1>(k.k).clone();
                }
                cek = random::secret(cek_size);
                encrypted_key = aes_kw(kek.as_span()).wrap(cek.as_span());
                break;
            }
            default: throw invalid_argument("sgcl::crypto::jose::jwe::encrypt: an algorithm of no value of its enumeration");
        }
        for (const auto& m : o.header.members()) {
            if (m.key.as_string_view() != "alg" && m.key.as_string_view() != "enc") {
                h = h.set(m.key, m.value);
            }
        }
        detail::JweData d;
        d.protected_b64 = detail::b64url(detail::jose_bytes(h.to_string()));
        detail::jwe_seal(o.enc, cek, plaintext, detail::jose_bytes(d.protected_b64), d);
        return string::concat(d.protected_b64, ".", detail::b64url(encrypted_key.as_slice()), ".", detail::b64url(d.iv.as_slice()), ".",
                              detail::b64url(d.ciphertext.as_slice()), ".", detail::b64url(d.tag.as_slice()));
    }

    auto jwe::decrypt(string_view compact, const jwk& key) noexcept -> expected<vector<byte>, error> {
        auto j = parse(compact);
        if (!j) {
            return unexpected(j.error());
        }
        return j->decrypt(key);
    }

    auto jwe::decrypt(string_view compact, const jwk_set& keys) noexcept -> expected<vector<byte>, error> {
        auto j = parse(compact);
        if (!j) {
            return unexpected(j.error());
        }
        const string kid = j->kid();
        optional<error> first;
        for (const auto& k : keys.keys()) {
            if (!kid.empty() && k.kid() != kid) {
                continue;
            }
            auto r = j->decrypt(k);
            if (r) {
                return r;
            }
            if (!first) {
                first = r.error();
            }
        }
        return unexpected(first ? *first : detail::jose_error(errc::invalid_key, "JWE: no key of the set for it"));
    }

    expected<jwe, error> jwe::parse(string_view compact) noexcept {
        auto d = detail::jwe_parse(compact);
        if (!d) {
            return unexpected(d.error());
        }
        return jwe(std::move(*d));
    }

    auto jwe::decrypt(const jwk& key) const noexcept -> expected<vector<byte>, error> {
        return detail::jwe_decrypt(*_d, detail::JwkAccess::state(key));
    }

    auto jwe::header() const noexcept -> encoding::json {
        return _d->header;
    }

    auto jwe::alg() const noexcept -> optional<algorithm> {
        return detail::jose_alg(encoding::detail::string_or(_d->header["alg"]).as_string_view());
    }

    auto jwe::enc() const noexcept -> optional<encryption> {
        return detail::jose_enc(encoding::detail::string_or(_d->header["enc"]).as_string_view());
    }

    auto jwe::kid() const noexcept -> string {
        return encoding::detail::string_or(_d->header["kid"]);
    }

    auto jwt::sign(const encoding::json& claims, const jwk& key, const sign_options& o) -> string {
        if (!claims.is_object()) {
            throw invalid_argument("sgcl::crypto::jose::jwt::sign: the claims are not a JSON object");
        }
        const string text = claims.to_string();
        const string p = detail::b64url(detail::jose_bytes(text));
        auto part = detail::jws_sign_part(detail::JwkAccess::state(key), p, o.alg, o.header, {{"typ", "JWT"}}, "jwt::sign");
        return string::concat(part.protected_b64, ".", p, ".", part.signature_b64);
    }

    expected<jwt, error> jwt::verify(string_view token, const jwk& key) noexcept {
        return verify(token, key, verify_options());
    }

    expected<jwt, error> jwt::verify(string_view token, const jwk& key, const verify_options& o) noexcept {
        return _verify(token, key, o);
    }

    expected<jwt, error> jwt::_parse_unverified(std::string_view token) noexcept {
        auto j = _compact(token);
        if (!j) {
            return unexpected(j.error());
        }
        auto c = _claims(j->unverified_payload());
        if (!c) {
            return unexpected(c.error());
        }
        return jwt(j->header(), *c);
    }

    expected<jwt, error> jwt::verify(string_view token, const jwk_set& keys) noexcept {
        return verify(token, keys, verify_options());
    }

    expected<jwt, error> jwt::verify(string_view token, const jwk_set& keys, const verify_options& o) noexcept {
        return _verify(token, keys, o);
    }

    auto jwt::claims() const noexcept -> encoding::json {
        return _d->claims;
    }

    auto jwt::header() const noexcept -> encoding::json {
        return _d->header;
    }

    auto jwt::issuer() const noexcept -> string {
        return encoding::detail::string_or(_d->claims["iss"]);
    }

    auto jwt::subject() const noexcept -> string {
        return encoding::detail::string_or(_d->claims["sub"]);
    }

    auto jwt::id() const noexcept -> string {
        return encoding::detail::string_or(_d->claims["jti"]);
    }

    auto jwt::audience() const -> vector<string> {
        vector<string> out;
        const auto& a = _d->claims["aud"];
        if (a.is_string()) {
            out.push_back(a.as_string());
        }
        for (const auto& e : a.elements()) {
            if (e.is_string()) {
                out.push_back(e.as_string());
            }
        }
        return out;
    }

    jwt::jwt(const encoding::json& header, const encoding::json& claims) {
        _d = make_tracked<detail::JwtData>();
        _d->header = header;
        _d->claims = claims;
    }

    auto jwt::_compact(std::string_view v) noexcept -> expected<jws, error> {
        if (v.empty() || v.find('{') != std::string_view::npos) {
            return unexpected(detail::jose_error(errc::malformed, "JWT: a token is a compact JWS"));
        }
        return detail::JoseTextAccess::jws_of(v, true);
    }

    auto jwt::_claims(const vector<byte>& payload) noexcept -> expected<encoding::json, error> {
        auto c = encoding::json::parse(detail::jose_text(payload.as_slice()));
        if (!c || !c->is_object()) {
            return unexpected(detail::jose_error(errc::malformed, "JWT: the claims are not a JSON object"));
        }
        return *c;
    }

    auto jwt::_numeric(const encoding::json& v) noexcept -> optional<double> {
        if (!v.is_number()) {
            return nullopt;
        }
        return encoding::detail::number_double(v);
    }

    auto jwt::_time(const char* name) const noexcept -> optional<time::datetime> {
        auto t = _numeric(_d->claims[std::string_view(name)]);
        if (!t || !(*t > -1e15 && *t < 1e15)) {
            return nullopt;
        }
        return time::datetime::from_unix(int64_t(*t), time::zone::utc());
    }

    expected<jwt, error> jwt::_checked(const jws& j, const vector<byte>& payload, const verify_options& o) noexcept {
        using detail::jose_error;
        auto c = _claims(payload);
        if (!c) {
            return unexpected(c.error());
        }
        const auto& claims = *c;
        const double now = double(o.at ? o.at->unix_seconds() : time::now().unix_seconds());
        const double leeway = o.leeway.seconds();
        auto date = [&](const char* name) -> expected<optional<double>, error> {
            if (!claims.contains(std::string_view(name))) {
                return optional<double>();
            }
            auto t = _numeric(claims[std::string_view(name)]);
            if (!t) {
                return unexpected(jose_error(errc::malformed, std::string("JWT: ") + name + " is not a number"));
            }
            return t;
        };
        auto exp = date("exp");
        auto nbf = date("nbf");
        auto iat = date("iat");
        for (const auto* d : {&exp, &nbf, &iat}) {
            if (!*d) {
                return unexpected(d->error());
            }
        }
        if (*exp) {
            if (now >= **exp + leeway) {
                return unexpected(jose_error(errc::expired, "JWT: the token has expired (exp)"));
            }
        } else if (o.require_expiration) {
            return unexpected(jose_error(errc::verification, "JWT: the token has no exp"));
        }
        if (*nbf && now + leeway < **nbf) {
            return unexpected(jose_error(errc::not_yet_valid, "JWT: the token is not valid yet (nbf)"));
        }
        if (*iat && **iat > now + leeway) {
            return unexpected(jose_error(errc::not_yet_valid, "JWT: the token was issued in the future (iat)"));
        }
        if (!o.issuer.empty() && encoding::detail::string_of(claims["iss"]) != optional<string>(o.issuer)) {
            return unexpected(jose_error(errc::verification, "JWT: the issuer (iss) is not the one expected"));
        }
        const auto& aud = claims["aud"];
        if (claims.contains("aud")) {
            if (!aud.is_string() && !aud.is_array()) {
                return unexpected(jose_error(errc::malformed, "JWT: aud is neither a string nor a list"));
            }
            bool found = false;
            if (aud.is_string()) {
                found = !o.audience.empty() && encoding::detail::string_of(aud) == optional<string>(o.audience);
            }
            for (const auto& e : aud.elements()) {
                if (!e.is_string()) {
                    return unexpected(jose_error(errc::malformed, "JWT: aud holds a value that is not a string"));
                }
                found |= !o.audience.empty() && encoding::detail::string_of(e) == optional<string>(o.audience);
            }
            if (!found) {
                return unexpected(jose_error(errc::verification, o.audience.empty() ? "JWT: the token names an audience (aud) and none was expected"
                                                                                   : "JWT: the audience (aud) does not hold the one expected"));
            }
        } else if (!o.audience.empty()) {
            return unexpected(jose_error(errc::verification, "JWT: the token names no audience (aud)"));
        }
        return jwt(j.header(), claims);
    }
}

namespace sgcl::inline v1::crypto::detail {
    expected<jose::jws, error> JoseTextAccess::jws_of(std::string_view text, bool compact_only) noexcept {
        auto d = jws_parse(text, compact_only);
        if (!d) {
            return unexpected(d.error());
        }
        return jose::jws(std::move(*d));
    }

    expected<jose::jwe, error> JoseTextAccess::jwe_of(std::string_view text) noexcept {
        auto d = jwe_parse(text);
        if (!d) {
            return unexpected(d.error());
        }
        return jose::jwe(std::move(*d));
    }
}

namespace sgcl::inline v1::crypto::detail {
    void jose_header_check(const encoding::json& h, const char* who) {
        if (!h.is_null() && !h.is_object()) {
            throw invalid_argument(std::string("sgcl::crypto::jose::") + who + ": the header is not a JSON object");
        }
    }
}

namespace sgcl::inline v1::crypto::jose {
    jwk_set::jwk_set(std::initializer_list<jwk> keys) {
        for (const auto& k : keys) {
            _keys.push_back(k);
        }
    }

    jwk_set::jwk_set(string_view text)
    : jwk_set(parse(text).value()) {
    }

    auto jwk_set::keys() const noexcept -> slice<const jwk> {
        // a snapshot: the set's vector destroys its keys when the set grows
        // or goes; the copy's buffer is taken over, its keys dying with it
        vector<jwk> copy(_keys);
        return sgcl::detail::VectorRelease::release(copy);
    }

    auto jwk_set::find(string_view kid) const noexcept -> optional<jwk> {
        for (const auto& k : _keys) {
            if (k.kid() == kid) {
                return k;
            }
        }
        return nullopt;
    }

    auto jws::sign(span<const byte> payload, const jwk& key) -> string {
        return sign(payload, key, sign_options());
    }

    auto jws::sign(span<const byte> payload, const jwk& key, const sign_options& o) -> string {
        const string p = detail::b64url(payload);
        auto part = detail::jws_sign_part(detail::JwkAccess::state(key), p, o.alg, o.header, {}, "jws::sign");
        return string::concat(part.protected_b64, ".", p, ".", part.signature_b64);
    }

    auto jws::sign_json(span<const byte> payload, const jwk& key) -> string {
        return sign_json(payload, key, sign_options());
    }

    auto jws::sign_json(span<const byte> payload, const jwk& key, const sign_options& o) -> string {
        const string p = detail::b64url(payload);
        auto part = detail::jws_sign_part(detail::JwkAccess::state(key), p, o.alg, o.header, {}, "jws::sign_json");
        return string::concat("{\"payload\":\"", p, "\",\"protected\":\"", part.protected_b64, "\",\"signature\":\"", part.signature_b64, "\"}");
    }

    auto jws::sign_json(span<const byte> payload, const jwk_set& keys) -> string {
        return sign_json(payload, keys, sign_options());
    }

    auto jwt::sign(const encoding::json& claims, const jwk& key) -> string {
        return sign(claims, key, sign_options());
    }
}

namespace sgcl::inline v1::crypto::detail {
    expected<jose::jwk, error> JoseTextAccess::jwk_of(std::string_view text) noexcept {
        return jose::jwk::_parse(text);
    }

    expected<jose::jwk_set, error> JoseTextAccess::jwk_set_of(std::string_view text) noexcept {
        return jose::jwk_set::_parse(text);
    }

    expected<jose::jwt, error> JoseTextAccess::jwt_unverified(std::string_view token) noexcept {
        return jose::jwt::_parse_unverified(token);
    }

    expected<jose::jwk, error> JwkAccess::from_pem(span<const byte> pem) noexcept {
        return jose::jwk::_from_pem(pem);
    }
}

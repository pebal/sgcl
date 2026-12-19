//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/webauthn.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/webauthn.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/base64.h>
#include <src/crypto/detail/webauthn.h>
#include <src/encoding/detail/kind_values.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::crypto::webauthn {
    namespace detail {
        bool unb64url(const string& s, Bytes& out) {
            auto d = encoding::base64::raw_url.decode(s);
            if (!d) {
                // the padded form some browsers' polyfills send
                d = encoding::base64::url.decode(s);
                if (!d) {
                    return false;
                }
            }
            out.assign(reinterpret_cast<const unsigned char*>(d->data()), reinterpret_cast<const unsigned char*>(d->data()) + d->size());
            return true;
        }

        std::string quote(std::string_view s) {
            std::string out = "\"";
            for (char c : s) {
                switch (c) {
                    case '"': out += "\\\""; break;
                    case '\\': out += "\\\\"; break;
                    case '\n': out += "\\n"; break;
                    case '\r': out += "\\r"; break;
                    case '\t': out += "\\t"; break;
                    default:
                        if ((unsigned char)c < 0x20) {
                            char u[8];
                            std::snprintf(u, sizeof u, "\\u%04x", unsigned(c));
                            out += u;
                        } else {
                            out += c;
                        }
                }
            }
            return out + "\"";
        }

        size_t cbor_size(const unsigned char* p, size_t n, int depth) {
            if (n == 0 || depth > 16) {
                return 0;
            }
            const unsigned major = p[0] >> 5, info = p[0] & 31;
            size_t at = 1;
            uint64_t v = info;
            if (info == 24 || info == 25 || info == 26 || info == 27) {
                const size_t k = size_t(1) << (info - 24);
                if (n < 1 + k) {
                    return 0;
                }
                v = 0;
                for (size_t i = 0; i < k; ++i) {
                    v = v << 8 | p[1 + i];
                }
                at += k;
            } else if (info >= 28 && info != 31) {
                return 0;
            }
            if (info == 31) {
                if (major < 2 || major == 6 || major == 7) {
                    return 0;   // no indefinite length there
                }
                // items until the break
                while (at < n && p[at] != 0xff) {
                    const size_t k = cbor_size(p + at, n - at, depth + 1);
                    if (k == 0) {
                        return 0;
                    }
                    at += k;
                }
                return at < n ? at + 1 : 0;
            }
            switch (major) {
                case 0: case 1: case 7:
                    return at;
                case 2: case 3:
                    return v <= n - at ? at + size_t(v) : 0;
                case 4: case 5: {
                    const uint64_t items = major == 5 ? v * 2 : v;
                    if (items > n) {
                        return 0;
                    }
                    for (uint64_t i = 0; i < items; ++i) {
                        const size_t k = cbor_size(p + at, n - at, depth + 1);
                        if (k == 0) {
                            return 0;
                        }
                        at += k;
                    }
                    return at;
                }
                default: {   // 6: a tag and its item
                    const size_t k = cbor_size(p + at, n - at, depth + 1);
                    return k == 0 ? 0 : at + k;
                }
            }
        }

        expected<AuthData, error> read_auth_data(const Bytes& d) {
            AuthData a;
            if (d.size() < 37) {
                return unexpected(fail(errc::malformed, "webauthn: authenticator data shorter than 37 bytes"));
            }
            a.rp_id_hash = d.data();
            a.flags = d[32];
            a.sign_count = uint32_t(d[33]) << 24 | uint32_t(d[34]) << 16 | uint32_t(d[35]) << 8 | d[36];
            size_t at = 37;
            if ((a.flags & flag_bs) && !(a.flags & flag_be)) {
                return unexpected(fail(errc::malformed, "webauthn: backed up (BS) without backup eligible (BE)"));
            }
            if (a.flags & flag_at) {
                if (d.size() < at + 18) {
                    return unexpected(fail(errc::malformed, "webauthn: attested credential data cut short"));
                }
                std::memcpy(a.aaguid, d.data() + at, 16);
                const size_t len = size_t(d[at + 16]) << 8 | d[at + 17];
                at += 18;
                if (len > 1023 || d.size() - at < len) {
                    return unexpected(fail(errc::malformed, "webauthn: a credential id cut short or longer than 1023 bytes"));
                }
                a.credential_id.assign(d.begin() + long(at), d.begin() + long(at + len));
                at += len;
                const size_t k = cbor_size(d.data() + at, d.size() - at);
                if (k == 0) {
                    return unexpected(fail(errc::malformed, "webauthn: the credential's public key is not CBOR"));
                }
                auto key = cose::key::parse(span<const byte>(reinterpret_cast<const byte*>(d.data() + at), k));
                if (!key) {
                    return unexpected(key.error());
                }
                a.key = *key;
                at += k;
            }
            if (a.flags & flag_ed) {
                const size_t k = cbor_size(d.data() + at, d.size() - at);
                if (k == 0) {
                    return unexpected(fail(errc::malformed, "webauthn: the extensions are not CBOR"));
                }
                at += k;
            }
            if (at != d.size()) {
                return unexpected(fail(errc::malformed, "webauthn: bytes past the authenticator data"));
            }
            return a;
        }

        expected<array<byte, 32>, error> check_client_data(const Bytes& c, const char* type, const relying_party& rp,
                                                                  span<const byte> want, bool cross_origin) {
            auto j = json::parse(std::string_view(reinterpret_cast<const char*>(c.data()), c.size()));
            if (!j) {
                return unexpected(fail(errc::malformed, "webauthn: clientDataJSON is not JSON"));
            }
            if (encoding::detail::string_or((*j)["type"]).as_string_view() != type) {
                return unexpected(fail(errc::verification, std::string("webauthn: clientDataJSON's type is not ") + type));
            }
            Bytes got;
            if (!unb64url(encoding::detail::string_or((*j)["challenge"]), got) ||
                !constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(got.data()), got.size()), want)) {
                return unexpected(fail(errc::verification, "webauthn: the challenge is not the one given"));
            }
            const string origin = encoding::detail::string_or((*j)["origin"]);
            bool known = false;
            for (const auto& o : rp.origins) {
                known |= o == origin;
            }
            if (!known) {
                return unexpected(fail(errc::verification, "webauthn: an origin the relying party does not accept: " + std::string(origin.as_string_view())));
            }
            if (encoding::detail::boolean_of((*j)["crossOrigin"]).value_or(false) && !cross_origin) {
                return unexpected(fail(errc::verification, "webauthn: a ceremony of a cross-origin frame"));
            }
            return sha256::of(span<const byte>(reinterpret_cast<const byte*>(c.data()), c.size()));
        }

        expected<void, error> check_flags(const AuthData& a, const relying_party& rp, bool require_uv) {
            const auto h = sha256::of(rp.id);
            if (!constant_time::equal(span<const byte>(h.data(), 32), span<const byte>(reinterpret_cast<const byte*>(a.rp_id_hash), 32))) {
                return unexpected(fail(errc::verification, "webauthn: the RP ID hash is not the relying party's"));
            }
            if (!(a.flags & flag_up)) {
                return unexpected(fail(errc::verification, "webauthn: the user was not present (UP)"));
            }
            if (require_uv && !(a.flags & flag_uv)) {
                return unexpected(fail(errc::verification, "webauthn: the user was not verified (UV)"));
            }
            return {};
        }

        bool verify_by(const x509::certificate& c, int64_t alg, const Bytes& data, const Bytes& sig) {
            const auto& k = c.public_key();
            switch (k.kind()) {
                case x509::key_kind::p256:
                    return alg == int64_t(cose::algorithm::es256) && cose::key(k.p256()).verify_der(view(data), view(sig));
                case x509::key_kind::p384:
                    return alg == int64_t(cose::algorithm::es384) && cose::key(k.p384()).verify_der(view(data), view(sig));
                case x509::key_kind::p521:
                    return alg == int64_t(cose::algorithm::es512) && cose::key(k.p521()).verify_der(view(data), view(sig));
                case x509::key_kind::ed25519:
                    return alg == int64_t(cose::algorithm::eddsa) && cose::key(k.ed25519()).verify(view(data), view(sig));
                case x509::key_kind::rsa:
                    if (alg == int64_t(cose::algorithm::rs256)) {
                        return cose::key(k.rsa()).verify(view(data), view(sig));
                    }
                    return alg == int64_t(cose::algorithm::ps256) && cose::key(k.rsa(), cose::algorithm::ps256).verify(view(data), view(sig));
                default:
                    return false;
            }
        }

        expected<vector<x509::certificate>, error> chain_of(const cbor& x5c) {
            if (!x5c.is_array() || x5c.size() == 0) {
                return unexpected(fail(errc::malformed, "webauthn: x5c is not an array of certificates"));
            }
            vector<x509::certificate> out;
            for (size_t i = 0; i < x5c.size(); ++i) {
                auto b = encoding::detail::byte_string_of(x5c[i]);
                if (!b) {
                    return unexpected(fail(errc::malformed, "webauthn: an x5c entry that is no byte string"));
                }
                auto c = x509::certificate::parse(*b);
                if (!c) {
                    return unexpected(c.error());
                }
                out.push_back(*c);
            }
            return out;
        }

        bool packed_leaf_ok(const x509::certificate& leaf, const unsigned char* aaguid) {
            bool ou = false;
            for (const auto& u : leaf.subject().organizational_unit()) {
                ou |= u.as_string_view() == "Authenticator Attestation";
            }
            if (leaf.version() != 3 || !ou || leaf.is_ca()) {
                return false;
            }
            for (const auto& e : leaf.extensions()) {
                if (e.oid.as_string_view() == "1.3.6.1.4.1.45724.1.1.4") {
                    // id-fido-gen-ce-aaguid: an OCTET STRING of the AAGUID, never critical
                    if (e.critical || e.value.size() != 18 || uint8_t(e.value[0]) != 0x04 || uint8_t(e.value[1]) != 16 ||
                        std::memcmp(e.value.data() + 2, aaguid, 16) != 0) {
                        return false;
                    }
                }
            }
            return true;
        }

        bool apple_nonce(const x509::certificate& leaf, const unsigned char* want) {
            for (const auto& e : leaf.extensions()) {
                if (e.oid.as_string_view() != "1.2.840.113635.100.8.2") {
                    continue;
                }
                const auto* v = reinterpret_cast<const unsigned char*>(e.value.data());
                const size_t n = e.value.size();
                return n == 38 && v[0] == 0x30 && v[1] == 36 && v[2] == 0xa1 && v[3] == 34 && v[4] == 0x04 && v[5] == 32 &&
                       constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(v + 6), 32), span<const byte>(reinterpret_cast<const byte*>(want), 32));
            }
            return false;
        }

        expected<Response, error> read_response(std::string_view text) {
            auto j = json::parse(text);
            if (!j) {
                return unexpected(fail(errc::malformed, "webauthn: the credential is not JSON"));
            }
            Response r;
            r.root = *j;
            r.response = (*j)["response"];
            if (encoding::detail::string_or((*j)["type"]).as_string_view() != "public-key" || !unb64url(encoding::detail::string_or((*j)["rawId"]), r.raw_id)) {
                return unexpected(fail(errc::malformed, "webauthn: not a public-key credential with a rawId"));
            }
            Bytes id;
            if (!unb64url(encoding::detail::string_or((*j)["id"]), id) || id != r.raw_id) {
                return unexpected(fail(errc::malformed, "webauthn: the credential's id is not its rawId"));
            }
            return r;
        }
    }

    string creation_options(const relying_party& rp, const user& u, span<const byte> challenge, const creation_settings& s) {
        using detail::quote;
        std::string j = "{\"rp\":{\"id\":" + quote(rp.id.as_string_view()) + ",\"name\":" + quote(rp.name.as_string_view()) + "}";
        j += ",\"user\":{\"id\":" + quote(detail::b64url(u.id)) + ",\"name\":" + quote(u.name.as_string_view()) + ",\"displayName\":" + quote(u.display_name.as_string_view()) + "}";
        j += ",\"challenge\":" + quote(detail::b64url(challenge)) + ",\"pubKeyCredParams\":[";
        for (size_t i = 0; i < s.algorithms.size(); ++i) {
            j += std::string(i ? "," : "") + "{\"type\":\"public-key\",\"alg\":" + std::to_string(int32_t(s.algorithms[i])) + "}";
        }
        j += "],\"timeout\":" + std::to_string(s.timeout_ms) + ",\"excludeCredentials\":[";
        for (size_t i = 0; i < s.exclude.size(); ++i) {
            j += std::string(i ? "," : "") + "{\"type\":\"public-key\",\"id\":" + quote(detail::b64url(s.exclude[i])) + "}";
        }
        j += "],\"authenticatorSelection\":{\"residentKey\":" + quote(s.resident_key.as_string_view()) + ",\"requireResidentKey\":" +
             (s.resident_key.as_string_view() == "required" ? "true" : "false") + ",\"userVerification\":" + quote(s.user_verification.as_string_view()) + "}";
        j += ",\"attestation\":" + quote(s.attestation.as_string_view()) + "}";
        return string(j);
    }

    string request_options(const relying_party& rp, span<const byte> challenge, const vector<vector<byte>>& allow,
                                  string_view user_verification) {
        using detail::quote;
        std::string j = "{\"challenge\":" + quote(detail::b64url(challenge)) + ",\"timeout\":300000,\"rpId\":" + quote(rp.id.as_string_view()) + ",\"allowCredentials\":[";
        for (size_t i = 0; i < allow.size(); ++i) {
            j += std::string(i ? "," : "") + "{\"type\":\"public-key\",\"id\":" + quote(detail::b64url(allow[i])) + "}";
        }
        j += "],\"userVerification\":" + quote(user_verification) + "}";
        return string(j);
    }

    expected<credential, error> verify_registration(const relying_party& rp, string_view response_json, span<const byte> challenge,
                                                    const registration_options& o) {
        using namespace detail;
        auto r = read_response(response_json);
        if (!r) {
            return unexpected(r.error());
        }
        Bytes client_data, attestation;
        if (!field(r->response, "clientDataJSON", client_data) || !field(r->response, "attestationObject", attestation)) {
            return unexpected(fail(errc::malformed, "webauthn: a registration without clientDataJSON or attestationObject"));
        }
        auto hash = check_client_data(client_data, "webauthn.create", rp, challenge, o.allow_cross_origin);
        if (!hash) {
            return unexpected(hash.error());
        }
        auto obj = cbor::parse(view(attestation));
        if (!obj || !obj->is_map()) {
            return unexpected(fail(errc::malformed, "webauthn: the attestationObject is not a CBOR map"));
        }
        const string fmt = encoding::detail::string_or((*obj)["fmt"]);
        const cbor stmt = (*obj)["attStmt"];
        auto auth_bytes = bytes_of((*obj)["authData"]);
        if (!auth_bytes || !stmt.is_map()) {
            return unexpected(fail(errc::malformed, "webauthn: the attestationObject has no authData or attStmt"));
        }
        auto auth = read_auth_data(*auth_bytes);
        if (!auth) {
            return unexpected(auth.error());
        }
        if (auto ok = check_flags(*auth, rp, o.require_user_verification); !ok) {
            return unexpected(ok.error());
        }
        if (!auth->key) {
            return unexpected(fail(errc::malformed, "webauthn: a registration without attested credential data (AT)"));
        }
        bool allowed = false;
        for (auto a : o.algorithms) {
            allowed |= a == auth->key->alg();
        }
        if (!allowed) {
            return unexpected(fail(errc::verification, "webauthn: a credential of an algorithm not asked for"));
        }
        if (auth->credential_id != r->raw_id) {
            return unexpected(fail(errc::verification, "webauthn: the credential id is not the authenticator data's"));
        }
        credential c{to_vector(auth->credential_id), *auth->key};
        c.sign_count = auth->sign_count;
        c.user_verified = auth->flags & flag_uv;
        c.backup_eligible = auth->flags & flag_be;
        c.backed_up = auth->flags & flag_bs;
        std::memcpy(c.aaguid.data(), auth->aaguid, 16);
        c.attestation_format = fmt;
        const json transports = r->response["transports"];
        for (size_t i = 0; i < transports.size(); ++i) {
            c.transports.push_back(encoding::detail::string_or(transports[i]));
        }
        const Bytes data = signed_data(*auth_bytes, *hash);
        if (fmt.as_string_view() == "none") {
            if (stmt.size() != 0) {
                return unexpected(fail(errc::malformed, "webauthn: an attestation of none with a statement"));
            }
            c.attestation = attestation_type::none;
            return c;
        }
        if (fmt.as_string_view() == "packed") {
            const auto alg = encoding::detail::number_int(stmt["alg"]);
            const auto sig = bytes_of(stmt["sig"]);
            if (!alg || !sig) {
                return unexpected(fail(errc::malformed, "webauthn: a packed attestation without alg or sig"));
            }
            if (stmt.contains(cbor("x5c"))) {
                auto chain = chain_of(stmt["x5c"]);
                if (!chain) {
                    return unexpected(chain.error());
                }
                if (!packed_leaf_ok(chain->front(), auth->aaguid)) {
                    return unexpected(fail(errc::verification, "webauthn: a packed attestation certificate that is not one (§8.2.1)"));
                }
                if (!verify_by(chain->front(), *alg, data, *sig)) {
                    return unexpected(fail(errc::verification, "webauthn: the packed attestation's signature does not verify"));
                }
                c.attestation = attestation_type::basic;
                c.certificates = *chain;
                return c;
            }
            if (*alg != int64_t(auth->key->alg()) || !verify_by(*auth->key, data, *sig)) {
                return unexpected(fail(errc::verification, "webauthn: the self attestation's signature does not verify"));
            }
            c.attestation = attestation_type::self;
            return c;
        }
        if (fmt.as_string_view() == "fido-u2f") {
            const auto sig = bytes_of(stmt["sig"]);
            auto chain = sig ? chain_of(stmt["x5c"]) : expected<vector<x509::certificate>, error>(unexpected(fail(errc::malformed, "webauthn: a fido-u2f attestation without sig")));
            if (!chain) {
                return unexpected(chain.error());
            }
            const auto* ec = auth->key->p256();
            if (chain->size() != 1 || chain->front().public_key().kind() != x509::key_kind::p256 || !ec) {
                return unexpected(fail(errc::verification, "webauthn: a fido-u2f attestation needs one P-256 certificate and a P-256 credential"));
            }
            Bytes v;
            v.push_back(0x00);
            v.insert(v.end(), auth->rp_id_hash, auth->rp_id_hash + 32);
            v.insert(v.end(), reinterpret_cast<const unsigned char*>(hash->data()), reinterpret_cast<const unsigned char*>(hash->data()) + 32);
            v.insert(v.end(), auth->credential_id.begin(), auth->credential_id.end());
            const auto point = ec->bytes();
            v.insert(v.end(), reinterpret_cast<const unsigned char*>(point.data()), reinterpret_cast<const unsigned char*>(point.data()) + point.size());
            if (!verify_by(chain->front(), int64_t(cose::algorithm::es256), v, *sig)) {
                return unexpected(fail(errc::verification, "webauthn: the fido-u2f attestation's signature does not verify"));
            }
            c.attestation = attestation_type::basic;
            c.certificates = *chain;
            return c;
        }
        if (fmt.as_string_view() == "apple") {
            auto chain = chain_of(stmt["x5c"]);
            if (!chain) {
                return unexpected(chain.error());
            }
            const auto nonce = sha256::of(view(data));
            if (!apple_nonce(chain->front(), reinterpret_cast<const unsigned char*>(nonce.data()))) {
                return unexpected(fail(errc::verification, "webauthn: the apple attestation's nonce is not the data's"));
            }
            const auto& lk = chain->front().public_key();
            bool same = false;
            if (lk.kind() == x509::key_kind::p256 && auth->key->p256()) {
                same = cose::key(lk.p256()) == *auth->key;
            }
            if (!same) {
                return unexpected(fail(errc::verification, "webauthn: the apple attestation's certificate is not of the credential's key"));
            }
            c.attestation = attestation_type::basic;
            c.certificates = *chain;
            return c;
        }
        return unexpected(fail(errc::unsupported, "webauthn: an attestation format the module does not verify: " + std::string(fmt.as_string_view())));
    }

    expected<vector<byte>, error> credential_id(string_view response_json) {
        auto r = detail::read_response(response_json);
        if (!r) {
            return unexpected(r.error());
        }
        return detail::to_vector(r->raw_id);
    }

    expected<authentication, error> verify_authentication(const relying_party& rp, string_view response_json, span<const byte> challenge,
                                                          const credential& stored, const authentication_options& o) {
        using namespace detail;
        auto r = read_response(response_json);
        if (!r) {
            return unexpected(r.error());
        }
        if (!constant_time::equal(view(r->raw_id), stored.id)) {
            return unexpected(fail(errc::verification, "webauthn: the answer is of another credential"));
        }
        Bytes client_data, auth_bytes, sig, user_handle;
        if (!field(r->response, "clientDataJSON", client_data) || !field(r->response, "authenticatorData", auth_bytes) ||
            !field(r->response, "signature", sig)) {
            return unexpected(fail(errc::malformed, "webauthn: an assertion without clientDataJSON, authenticatorData or signature"));
        }
        if (auto uh = encoding::detail::string_of(r->response["userHandle"]); uh && !uh->empty()) {
            if (!unb64url(*uh, user_handle)) {
                return unexpected(fail(errc::malformed, "webauthn: a userHandle that is not base64url"));
            }
        }
        auto hash = check_client_data(client_data, "webauthn.get", rp, challenge, o.allow_cross_origin);
        if (!hash) {
            return unexpected(hash.error());
        }
        auto auth = read_auth_data(auth_bytes);
        if (!auth) {
            return unexpected(auth.error());
        }
        if (auto ok = check_flags(*auth, rp, o.require_user_verification); !ok) {
            return unexpected(ok.error());
        }
        if (bool(auth->flags & flag_be) != stored.backup_eligible) {
            return unexpected(fail(errc::verification, "webauthn: the credential's backup eligibility changed"));
        }
        if (!verify_by(stored.public_key, signed_data(auth_bytes, *hash), sig)) {
            return unexpected(fail(errc::verification, "webauthn: the assertion's signature does not verify"));
        }
        if ((auth->sign_count != 0 || stored.sign_count != 0) && auth->sign_count <= stored.sign_count && !o.allow_counter_regression) {
            return unexpected(fail(errc::verification, "webauthn: the signature counter did not grow (a cloned authenticator?)"));
        }
        authentication a;
        a.credential_id = stored.id;
        a.sign_count = auth->sign_count;
        a.user_verified = auth->flags & flag_uv;
        a.backup_eligible = auth->flags & flag_be;
        a.backed_up = auth->flags & flag_bs;
        a.user_handle = to_vector(user_handle);
        return a;
    }
}

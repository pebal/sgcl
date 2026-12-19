//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/acme/detail/jws_verify.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/acme/key.h>
#include <src/net/acme/detail/jws_verify.h>
#include <src/net/detail/secret_base64.h>
#include <src/encoding/detail/kind_values.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::acme::detail {
    optional<vector<byte>> b64_decode(const string& text) noexcept {
        auto r = encoding::base64::raw_url.decode(text);
        if (!r) {
            return nullopt;
        }
        return std::move(*r);
    }

    optional<crypto::secret_bytes> b64_decode_secret(std::string_view text) noexcept {
        // decoded in place into a secret_bytes, the padded alphabet tried when the unpadded refuses, through
        // the constant-time coder (DESIGN 1582): the key's characters index no table
        return net::detail::decode_base64url_secret(text);
    }

    optional<JwkKey> jwk_key(const encoding::json& jwk) noexcept {
        if (!jwk.is_object()) {
            return nullopt;
        }
        if (!jwk["kty"].is_string()) {
            return nullopt;
        }
        auto kty = jwk["kty"].as_string();
        JwkKey k;
        if (kty == "EC") {
            auto crv = encoding::detail::string_of(jwk["crv"]);
            auto x = encoding::detail::string_of(jwk["x"]);
            auto y = encoding::detail::string_of(jwk["y"]);
            if (!crv || !x || !y) {
                return nullopt;
            }
            auto xb = b64_decode(*x);
            auto yb = b64_decode(*y);
            size_t n = *crv == "P-256" ? 32 : *crv == "P-384" ? 48 : 0;
            if (!n || !xb || !yb || xb->size() != n || yb->size() != n) {
                return nullopt;
            }
            vector<byte> point;
            point.push_back(byte(0x04));
            for (auto b : *xb) {
                point.push_back(b);
            }
            for (auto b : *yb) {
                point.push_back(b);
            }
            if (n == 32) {
                auto p = crypto::p256::public_key::from_bytes(point.as_slice());
                if (!p) {
                    return nullopt;
                }
                k.p256.emplace(*p);
            } else {
                auto p = crypto::p384::public_key::from_bytes(point.as_slice());
                if (!p) {
                    return nullopt;
                }
                k.p384.emplace(*p);
            }
            k.canonical = string::concat("{\"crv\":\"", *crv, "\",\"kty\":\"EC\",\"x\":\"", *x, "\",\"y\":\"", *y, "\"}");
        } else if (kty == "OKP") {
            auto crv = encoding::detail::string_of(jwk["crv"]);
            auto x = encoding::detail::string_of(jwk["x"]);
            if (!crv || *crv != "Ed25519" || !x) {
                return nullopt;
            }
            auto xb = b64_decode(*x);
            if (!xb) {
                return nullopt;
            }
            auto p = crypto::ed25519::public_key::from_bytes(xb->as_slice());
            if (!p) {
                return nullopt;
            }
            k.ed25519.emplace(*p);
            k.canonical = string::concat("{\"crv\":\"Ed25519\",\"kty\":\"OKP\",\"x\":\"", *x, "\"}");
        } else if (kty == "RSA") {
            auto n = encoding::detail::string_of(jwk["n"]);
            auto e = encoding::detail::string_of(jwk["e"]);
            if (!n || !e) {
                return nullopt;
            }
            auto nb = b64_decode(*n);
            auto eb = b64_decode(*e);
            if (!nb || !eb || eb->empty() || eb->size() > 8 || nb->empty() || (*nb)[0] == byte(0) || (*eb)[0] == byte(0)) {
                return nullopt;   // RFC 7518 §6.3.1: the shortest form, no leading zero
            }
            uint64_t ev = 0;
            for (auto b : *eb) {
                ev = ev << 8 | uint64_t(b);
            }
            auto p = crypto::rsa::public_key::from_modulus(nb->as_slice(), ev);
            if (!p || p->bits() < 2048) {
                return nullopt;
            }
            k.rsa.emplace(std::move(*p));
            k.canonical = string::concat("{\"e\":\"", *e, "\",\"kty\":\"RSA\",\"n\":\"", *n, "\"}");
        } else {
            return nullopt;
        }
        auto d = crypto::sha256::of(bytes_of(k.canonical.as_string_view()));
        k.thumbprint = b64(bytes_of(d));
        return k;
    }

    bool jws_verify(const JwkKey& k, std::string_view alg, span<const byte> input, span<const byte> sig) noexcept {
        if (alg == "ES256" && k.p256) {
            auto d = crypto::sha256::of(input);
            return sig.size() == 64 && k.p256->verify_digest_raw(bytes_of(d), sig);
        }
        if (alg == "ES384" && k.p384) {
            auto d = crypto::sha384::of(input);
            return sig.size() == 96 && k.p384->verify_digest_raw(bytes_of(d), sig);
        }
        if (alg == "EdDSA" && k.ed25519) {
            return k.ed25519->verify(input, sig);
        }
        if (alg == "RS256" && k.rsa) {
            auto d = crypto::sha256::of(input);
            return k.rsa->verify_digest(crypto::hash_id::sha256, bytes_of(d), sig);
        }
        return false;
    }

    expected<ParsedJws, string> parse_jws(const string& text) noexcept {
        auto j = encoding::json::parse(text);
        if (!j || !j->is_object()) {
            return unexpected(string("the body is not a JSON object"));
        }
        ParsedJws p;
        auto h = encoding::detail::string_of((*j)["protected"]);
        auto pl = encoding::detail::string_of((*j)["payload"]);
        auto sig = encoding::detail::string_of((*j)["signature"]);
        if (!h || !pl || !sig) {
            return unexpected(string("a JWS without protected, payload or signature"));
        }
        if (!(*j)["header"].is_null() || !(*j)["signatures"].is_null()) {
            return unexpected(string("a JWS with an unprotected header or several signatures"));
        }
        p.header_b64 = *h;
        p.payload_b64 = *pl;
        auto hb = b64_decode(*h);
        auto pb = b64_decode(*pl);
        auto sb = b64_decode(*sig);
        if (!hb || !pb || !sb) {
            return unexpected(string("a JWS part that is not base64url"));
        }
        p.signature = std::move(*sb);
        p.payload = string(std::string_view(reinterpret_cast<const char*>(pb->data()), pb->size()));
        auto hj = encoding::json::parse(std::string_view(reinterpret_cast<const char*>(hb->data()), hb->size()));   // the decoded bytes read where they lie (DESIGN 969)
        if (!hj || !hj->is_object()) {
            return unexpected(string("a protected header that is not a JSON object"));
        }
        p.header = *hj;
        p.alg = encoding::detail::string_or((*hj)["alg"]);
        p.nonce = encoding::detail::string_or((*hj)["nonce"]);
        p.url = encoding::detail::string_or((*hj)["url"]);
        p.kid = encoding::detail::string_or((*hj)["kid"]);
        p.jwk = (*hj)["jwk"];
        if (p.alg.empty()) {
            return unexpected(string("a protected header without alg"));
        }
        return p;
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>

#include <string_view>

// A JWS read and verified, the server's side of RFC 8555 §6.2 (the test
// server's, and the tests' oracle of the client): the flattened JSON form,
// its protected header (alg, nonce, url, kid or jwk), the payload, a
// signature checked under a JWK of the four kinds the client signs with
// (RFC 7518 §3.4: ECDSA as R || S) or under an HMAC key (HS256, an
// external account binding).
namespace sgcl::inline v1::net::acme::detail {
    // A public key of a JWK: one of the kinds, its canonical JWK (RFC 7638's
    // members in their order) and its thumbprint
    struct JwkKey {
        optional<crypto::p256::public_key> p256;
        optional<crypto::p384::public_key> p384;
        optional<crypto::ed25519::public_key> ed25519;
        optional<crypto::rsa::public_key> rsa;
        string canonical;
        string thumbprint;

        SGCL_INLINE_HOT const char* alg() const noexcept {
            return p256 ? "ES256" : p384 ? "ES384" : ed25519 ? "EdDSA" : "RS256";
        }
    };

    SGCL_API optional<vector<byte>> b64_decode(const string& text) noexcept;

    // A MAC key as the CA prints it, base64url without padding (RFC 8555
    // §7.3.4) or with it (as some CAs print it), decoded into a secret_bytes
    // of exactly its length; nullopt for text that is neither, or empty
    SGCL_API optional<crypto::secret_bytes> b64_decode_secret(std::string_view text) noexcept;

    // The key of a JWK object: EC of P-256 or P-384, OKP of Ed25519, RSA of
    // 2048 bits or more; nullopt for anything else
    SGCL_API optional<JwkKey> jwk_key(const encoding::json& jwk) noexcept;

    // Whether sig is the JWS signature of input under the key, by alg
    SGCL_API bool jws_verify(const JwkKey& k, std::string_view alg, span<const byte> input, span<const byte> sig) noexcept;

    // A JWS in the flattened JSON form taken apart: the header and the
    // payload decoded, the signing input, the signature's bytes
    struct ParsedJws {
        encoding::json header;
        string header_b64;
        string payload_b64;
        string payload;                  // decoded; "" for a POST-as-GET
        vector<byte> signature;
        string alg, nonce, url, kid;
        encoding::json jwk;              // null when the header has a kid

        SGCL_INLINE_HOT string signing_input() const {
            return string::concat(header_b64, ".", payload_b64);
        }
    };

    // The flattened JSON form of a JWS read (RFC 7515 §7.2.2), its protected
    // header a JSON object with alg; nullopt and why for anything else
    SGCL_API expected<ParsedJws, string> parse_jws(const string& text) noexcept;
}

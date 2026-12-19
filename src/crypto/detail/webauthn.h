//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the parsing and the checks of
// sgcl/crypto/webauthn.h that its source and the white-box tests call
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cose.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/webauthn.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/cbor.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/encoding/json.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::crypto::webauthn {
    namespace detail {
        using namespace sgcl::crypto::detail;
        using encoding::cbor;
        using encoding::json;
        using Bytes = std::vector<unsigned char>;

        inline error fail(errc code, const std::string& why) {
            return error(code, string(why));
        }

        inline optional<Bytes> bytes_of(const cbor& c) {
            auto b = encoding::detail::byte_string_of(c);
            if (!b) {
                return nullopt;
            }
            return Bytes(reinterpret_cast<const unsigned char*>(b->data()), reinterpret_cast<const unsigned char*>(b->data()) + b->size());
        }

        inline std::string b64url(span<const byte> b) {
            return std::string(encoding::base64::raw_url.encode(b).as_string_view());
        }

        SGCL_API bool unb64url(const string& s, Bytes& out);

        SGCL_API std::string quote(std::string_view s);

        // The length of the CBOR item at p (RFC 8949 §3), 0 when it does
        // not fit in n bytes or nests too deep: what follows a credential's
        // key in the authenticator data is the extensions
        SGCL_API size_t cbor_size(const unsigned char* p, size_t n, int depth = 0);

        inline constexpr uint8_t flag_up = 0x01, flag_uv = 0x04, flag_be = 0x08, flag_bs = 0x10, flag_at = 0x40, flag_ed = 0x80;

        // The authenticator data (§6.1)
        struct AuthData {
            const unsigned char* rp_id_hash = nullptr;
            uint8_t flags = 0;
            uint32_t sign_count = 0;
            unsigned char aaguid[16] = {};
            Bytes credential_id;
            optional<cose::key> key;
        };

        SGCL_API expected<AuthData, error> read_auth_data(const Bytes& d);

        // The client data (§5.8.1) checked: its type, its challenge, its
        // origin; the bytes' SHA-256 to hash
        SGCL_API expected<array<byte, 32>, error> check_client_data(const Bytes& c, const char* type, const relying_party& rp,
                                                                  span<const byte> want, bool cross_origin);

        SGCL_API expected<void, error> check_flags(const AuthData& a, const relying_party& rp, bool require_uv);

        inline span<const byte> view(const Bytes& b) noexcept {
            return span<const byte>(reinterpret_cast<const byte*>(b.data()), b.size());
        }

        // authData || clientDataHash, what an attestation and an assertion sign
        inline Bytes signed_data(const Bytes& auth, const array<byte, 32>& hash) {
            Bytes s = auth;
            s.insert(s.end(), reinterpret_cast<const unsigned char*>(hash.data()), reinterpret_cast<const unsigned char*>(hash.data()) + 32);
            return s;
        }

        // A signature of the attestation or the assertion by a COSE key (EC in DER)
        inline bool verify_by(const cose::key& k, const Bytes& data, const Bytes& sig) {
            return k.verify_der(view(data), view(sig));
        }

        // A signature by a certificate's key under alg (ES256/384/512 in DER, RS256, PS256, EdDSA)
        SGCL_API bool verify_by(const x509::certificate& c, int64_t alg, const Bytes& data, const Bytes& sig);

        SGCL_API expected<vector<x509::certificate>, error> chain_of(const cbor& x5c);

        // §8.2.1: what a packed attestation's leaf certificate must be
        SGCL_API bool packed_leaf_ok(const x509::certificate& leaf, const unsigned char* aaguid);

        // The nonce of Apple's extension 1.2.840.113635.100.8.2: SEQUENCE {
        // [1] EXPLICIT OCTET STRING (32) }
        SGCL_API bool apple_nonce(const x509::certificate& leaf, const unsigned char* want);

        // The JSON of PublicKeyCredential.toJSON(): its id, its type, its response
        struct Response {
            json root;
            json response;
            Bytes raw_id;
        };

        SGCL_API expected<Response, error> read_response(std::string_view text);

        inline bool field(const json& j, const char* name, Bytes& out) {
            return unb64url(encoding::detail::string_or(j[string(name)]), out);
        }

        inline vector<byte> to_vector(const Bytes& b) {
            return vector<byte>(reinterpret_cast<const byte*>(b.data()), reinterpret_cast<const byte*>(b.data()) + b.size());
        }
    }
}

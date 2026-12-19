//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/crypto/jose.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/json.h>
#include <src/crypto/detail/key_gate.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <variant>

namespace sgcl::inline v1::crypto::detail {
    struct JwkState {
        std::unique_ptr<JoseKey> key;   // read under a use of gate; plain memory, the keys' destructors zeroing
        encoding::json params;          // the public members, never wiped: what a closed key's crv() reads
        string kid;
        string use;
        optional<algorithm> alg;
        optional<encryption> dir_enc;   // an alg that names an enc (RFC 7520 5.6): dir with that enc alone
        bool alg_unknown = false;       // an alg the module does not have: the key does nothing
        key_type kind = key_type::oct;  // the key's kty, a public fact written with key: read with no use, open or closed
        mutable ThreadGate gate;        // the uses of key, published per thread; close() (DESIGN 1001)

        // The key destroyed, its bytes zeroed by its own destructor: by
        // close() or the last use after it, when no use reads it
        void wipe() const noexcept {
            if (key) {
                key->k.emplace<std::monostate>();
            }
        }
    };
}
namespace sgcl::inline v1::crypto::detail {
    struct JwsData {
        string payload_b64;
        vector<byte> payload;
        vector<JwsSignature> signatures;
    };
}
namespace sgcl::inline v1::crypto::detail {
    struct JweData {
        string protected_b64;
        encoding::json header;
        vector<byte> encrypted_key;
        vector<byte> iv;
        vector<byte> ciphertext;
        vector<byte> tag;
    };
}
namespace sgcl::inline v1::crypto::detail {
    struct JwtData {
        encoding::json header;
        encoding::json claims;
    };
}

// The encryption of JWE: the key derivation, the AES-CBC-HMAC tag, the
// seal and the open (jose.cpp alone)
namespace sgcl::inline v1::crypto::detail {
    SGCL_INLINE_HOT void put_be32(unsigned char* p, uint32_t v) noexcept {
        p[0] = static_cast<unsigned char>(v >> 24);
        p[1] = static_cast<unsigned char>(v >> 16);
        p[2] = static_cast<unsigned char>(v >> 8);
        p[3] = static_cast<unsigned char>(v);
    }

    // The Concat KDF of RFC 7518 4.6.2 (NIST SP 800-56A 5.8.1, SHA-256):
    // keydatalen bits of the shared secret Z, the algorithm's name and the
    // parties' information, into a secret
    SGCL_API secret_bytes concat_kdf(span<const byte> z, std::string_view alg_id, span<const byte> apu, span<const byte> apv, size_t bytes) noexcept;

    // An AES key schedule for one call, zeroed when it goes
    struct AesOnce {
        AesEncryptKey enc;
        AesDecryptKey dec;

        SGCL_API AesOnce(const unsigned char* key, size_t n, bool decrypt) noexcept;

        AesOnce(const AesOnce&) = delete;
        AesOnce& operator=(const AesOnce&) = delete;

        ~AesOnce() {
            secure_zero_object(enc);
            secure_zero_object(dec);
        }
    };

    // The tag of AES-CBC-HMAC-SHA2 (RFC 7518 5.2.2.1): HMAC over the aad,
    // the iv, the ciphertext and the aad's length in bits, its first half
    template<class H>
    inline void cbc_hs_tag(unsigned char* tag, size_t tag_size, span<const byte> mac_key, span<const byte> aad, span<const byte> iv,
                           span<const byte> ct) noexcept {
        hmac<H> m(mac_key);
        m.update(aad);
        m.update(iv);
        m.update(ct);
        unsigned char al[8];
        const uint64_t bits = uint64_t(aad.size()) * 8;
        for (int i = 0; i < 8; ++i) {
            al[i] = static_cast<unsigned char>(bits >> (56 - 8 * i));
        }
        m.update(span<const byte>(reinterpret_cast<const byte*>(al), 8));
        auto full = m.value();
        sgcl::detail::copy_bytes(tag, full.data(), tag_size);
        secure_zero(full.data(), full.size());
    }

    SGCL_API void cbc_hs_tag_of(encryption e, unsigned char* tag, span<const byte> mac_key, span<const byte> aad, span<const byte> iv,
                              span<const byte> ct) noexcept;

    SGCL_INLINE_HOT bool is_cbc(encryption e) noexcept {
        return e <= encryption::a256cbc_hs512;
    }

    // The content sealed under the CEK: iv, ciphertext, tag
    SGCL_API void jwe_seal(encryption e, span<const byte> cek, span<const byte> plaintext, span<const byte> aad, JweData& out);

    SGCL_API expected<vector<byte>, error> jwe_open(encryption e, span<const byte> cek, const JweData& d, span<const byte> aad) noexcept;

    // The ECDH-ES shared secret Z of the recipient's key and a peer's public
    // key given as a JWK (epk), the same curve
    SGCL_API expected<secret_bytes, error> ecdh_z(const JoseKey& priv, const encoding::json& epk) noexcept;

    // An ephemeral key of the recipient's curve: Z and the epk member
    SGCL_API pair<secret_bytes, encoding::json> ecdh_ephemeral(const JoseKey& to);

    SGCL_API expected<tracked_ptr<JweData>, error> jwe_parse(std::string_view v) noexcept;

    // The JWE opened under the key: the CEK by the algorithm, then the
    // content. A failure to find the CEK where an attacker could tell it from
    // a wrong tag (RSA-OAEP) goes on with a random CEK (RFC 7516 11.5)
    SGCL_API expected<vector<byte>, error> jwe_decrypt(const JweData& d, const JwkState& key) noexcept;
}

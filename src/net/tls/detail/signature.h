//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <src/net/tls/detail/messages.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/ed448.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/x509.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/types.h>

#include <cassert>
#include <cstdint>
#include <cstring>

// CertificateVerify's signature (RFC 8446 §4.4.3): what is signed, and the
// schemes of v1 over the module's keys. Signed is 64 spaces, the context
// string of the side, a zero byte and the transcript's hash; ECDSA and
// RSA-PSS sign its digest (the hash of the scheme; PSS with a salt as long
// as the digest, MGF1 over the same hash), Ed25519 and Ed448 (RFC 8032's
// pure form, the empty context: RFC 8446 §4.2.3) the content itself.
// rsa_pkcs1_* is for a certificate's signature (x509 checks those) and is
// refused here, as §4.2.3 says.
namespace sgcl::inline v1::net::tls::detail {
    // The content signed: 64 + 33 + 1 + the hash's length, at most 146 bytes
    struct VerifyContent {
        uint8_t bytes[64 + 33 + 1 + 48];
        size_t size = 0;

        SGCL_INLINE_HOT Bytes view() const noexcept {
            return bytes_of(bytes, size);
        }
    };

    inline VerifyContent certificate_verify_content(bool server, const Bytes& transcript_hash) noexcept {
        static constexpr char server_context[] = "TLS 1.3, server CertificateVerify";
        static constexpr char client_context[] = "TLS 1.3, client CertificateVerify";
        VerifyContent c;
        assert(transcript_hash.size() <= 48);
        std::memset(c.bytes, 0x20, 64);
        std::memcpy(c.bytes + 64, server ? server_context : client_context, 33);
        c.bytes[97] = 0;
        sgcl::detail::copy_bytes(c.bytes + 98, transcript_hash.data(), transcript_hash.size());
        c.size = 98 + transcript_hash.size();
        return c;
    }

    // Whether the scheme is one CertificateVerify may carry in v1
    inline constexpr bool verify_scheme(uint16_t s) noexcept {
        switch (SignatureScheme(s)) {
            case SignatureScheme::ecdsa_secp256r1_sha256:
            case SignatureScheme::ecdsa_secp384r1_sha384:
            case SignatureScheme::ecdsa_secp521r1_sha512:
            case SignatureScheme::rsa_pss_rsae_sha256:
            case SignatureScheme::rsa_pss_rsae_sha384:
            case SignatureScheme::rsa_pss_rsae_sha512:
            case SignatureScheme::ed25519:
            case SignatureScheme::ed448:
                return true;
            default:
                return false;
        }
    }

    namespace sig {
        inline Alert illegal(const char* what) noexcept {
            return Alert{AlertDescription::illegal_parameter, 0, what};
        }

        inline Alert bad() noexcept {
            return Alert{AlertDescription::decrypt_error, 0, "CertificateVerify's signature does not verify"};
        }
    }

    // The signature checked under a key of each kind: a scheme of another
    // kind of key is illegal_parameter, a signature that does not verify
    // decrypt_error (§4.4.3)
    SGCL_INLINE_HOT expected<void, Alert> verify(uint16_t scheme, const crypto::ed25519::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        if (SignatureScheme(scheme) != SignatureScheme::ed25519) {
            return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than Ed25519"));
        }
        if (!key.verify(content, signature)) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    SGCL_INLINE_HOT expected<void, Alert> verify(uint16_t scheme, const crypto::ed448::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        if (SignatureScheme(scheme) != SignatureScheme::ed448) {
            return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than Ed448"));
        }
        if (!key.verify(content, signature)) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    SGCL_API expected<void, Alert> verify(uint16_t scheme, const crypto::p256::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    SGCL_API expected<void, Alert> verify(uint16_t scheme, const crypto::p384::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    SGCL_API expected<void, Alert> verify(uint16_t scheme, const crypto::p521::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    // RSA: RSASSA-PSS with a salt as long as the digest (rsa_pss_rsae_*);
    // rsa_pkcs1_* is a certificate's, never CertificateVerify's (§4.2.3)
    SGCL_API expected<void, Alert> verify(uint16_t scheme, const crypto::rsa::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    // Under the peer's certificate key: a scheme v1 does not take is
    // illegal_parameter whatever the key; whether the scheme was offered is
    // the machine's to check
    SGCL_API expected<void, Alert> verify(uint16_t scheme, const crypto::x509::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    // A signature of TLS 1.2 (RFC 5246 §4.7, RFC 8422 §5.4, RFC 8446 §4.2.3:
    // the PSS schemes apply to 1.2 too): ServerKeyExchange's under the
    // server's leaf. Unlike 1.3, the hash of an ECDSA scheme does not bind
    // the curve (ecdsa_secp256r1_sha256 is "ECDSA with SHA-256" on any
    // curve), and PKCS #1 v1.5 is allowed; SHA-1 is not taken
    SGCL_API expected<void, Alert> verify12(uint16_t scheme, const crypto::x509::public_key& key, const Bytes& content, const Bytes& signature) noexcept;

    // The signature made with a key of the server's identity, written as
    // CertificateVerify's signature field wants it (DER for ECDSA). The
    // scheme must fit the key (the machine chooses it so): a mismatch is a
    // mistake of the program
    SGCL_INLINE_HOT void sign(Builder& w, uint16_t scheme, const crypto::ed25519::private_key& key, const Bytes& content) noexcept {
        assert(SignatureScheme(scheme) == SignatureScheme::ed25519);
        (void)scheme;
        auto s = key.sign(content);
        w.bytes(s.data(), s.size());
    }

    SGCL_INLINE_HOT void sign(Builder& w, uint16_t scheme, const crypto::ed448::private_key& key, const Bytes& content) noexcept {
        assert(SignatureScheme(scheme) == SignatureScheme::ed448);
        (void)scheme;
        auto s = key.sign(content);
        w.bytes(s.data(), s.size());
    }

    SGCL_API void sign(Builder& w, uint16_t scheme, const crypto::p256::private_key& key, const Bytes& content) noexcept;

    SGCL_API void sign(Builder& w, uint16_t scheme, const crypto::p384::private_key& key, const Bytes& content) noexcept;

    SGCL_API void sign(Builder& w, uint16_t scheme, const crypto::p521::private_key& key, const Bytes& content) noexcept;

    // Whether RSA-PSS with a salt as long as the digest fits a key of
    // `bits` (RFC 8017 §9.1.1: an encoding of bits - 1 bits holds the
    // digest, the salt and two bytes); a key of 1024 bits has no room for
    // SHA-512's
    SGCL_INLINE_HOT constexpr bool rsa_pss_fits(size_t bits, size_t digest_size) noexcept {
        return bits >= 2 && (bits - 1 + 7) / 8 >= 2 * digest_size + 2;
    }

    // (the scheme must fit the key, rsa_pss_fits: identity_of offers only
    // those). False, nothing written, for a signature that does not verify
    // under the key's own public key: a fault in the computation, or a key
    // that passed the reader's checks and still does not sign (DESIGN 1151)
    [[nodiscard]] SGCL_API bool sign(Builder& w, uint16_t scheme, const crypto::rsa::private_key& key, const Bytes& content) noexcept;
}

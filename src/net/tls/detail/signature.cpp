//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/signature.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/expected.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/p521.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/crypto/x509.h>
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/schedule.h>
#include <src/net/tls/detail/signature.h>
#include <src/net/tls/detail/types.h>

#include <cassert>
#include <cstdint>
#include <stdexcept>

namespace sgcl::inline v1::net::tls::detail {
    // An RSA signature by the scheme, into w (sign below)
    static void sign_rsa(Builder& w, uint16_t scheme, const crypto::rsa::private_key& key, const Bytes& content) {
        switch (SignatureScheme(scheme)) {
            case SignatureScheme::rsa_pss_rsae_sha256: {
                auto d = crypto::sha256::of(content);
                auto s = key.sign_digest_pss(crypto::hash_id::sha256, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
            case SignatureScheme::rsa_pss_rsae_sha384: {
                auto d = crypto::sha384::of(content);
                auto s = key.sign_digest_pss(crypto::hash_id::sha384, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
            // PKCS #1 v1.5: a TLS 1.2 client's CertificateVerify alone
            case SignatureScheme::rsa_pkcs1_sha256: {
                auto d = crypto::sha256::of(content);
                auto s = key.sign_digest(crypto::hash_id::sha256, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
            case SignatureScheme::rsa_pkcs1_sha384: {
                auto d = crypto::sha384::of(content);
                auto s = key.sign_digest(crypto::hash_id::sha384, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
            case SignatureScheme::rsa_pkcs1_sha512: {
                auto d = crypto::sha512::of(content);
                auto s = key.sign_digest(crypto::hash_id::sha512, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
            default: {
                assert(SignatureScheme(scheme) == SignatureScheme::rsa_pss_rsae_sha512);
                auto d = crypto::sha512::of(content);
                auto s = key.sign_digest_pss(crypto::hash_id::sha512, bytes_of(d.data(), d.size()));
                w.bytes(s.data(), s.size());
                return;
            }
        }
    }

    // A signature that does not verify under the key's own public key is
    // crypto's std::runtime_error: a fault in the computation, or a key
    // whose numbers pass the reader's checks and still do not sign (a p
    // that is no prime: e dP = 1 mod (p - 1) gives x^(e dP) = x mod p only
    // for a prime p). Answered false, nothing written: key_matches refuses
    // such a key, a handshake ends with internal_error (DESIGN 1151). The
    // other throws of an RSA key's signing are broken preconditions: the
    // scheme fits the key (identity_of offers only those, and a key read is
    // of 1024 bits or more, room for SHA-256's PSS), and a key of an
    // identity is never moved from
    bool sign(Builder& w, uint16_t scheme, const crypto::rsa::private_key& key, const Bytes& content) noexcept {
        try {
            sign_rsa(w, scheme, key, content);
            return true;
        } catch (const std::runtime_error&) {
            return false;
        }
    }

    // (DESIGN 574: out of the header, which the library's TLS sources and the white-box tests include: each
    // instantiated EcPublicKey<P-256/384/521>::verify_digest and the private keys' signing again)
    expected<void, Alert> verify(uint16_t scheme, const crypto::p256::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        if (SignatureScheme(scheme) != SignatureScheme::ecdsa_secp256r1_sha256) {
            return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than P-256"));
        }
        auto d = crypto::sha256::of(content);
        if (!key.verify_digest(bytes_of(d.data(), d.size()), signature)) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    expected<void, Alert> verify(uint16_t scheme, const crypto::p384::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        if (SignatureScheme(scheme) != SignatureScheme::ecdsa_secp384r1_sha384) {
            return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than P-384"));
        }
        auto d = crypto::sha384::of(content);
        if (!key.verify_digest(bytes_of(d.data(), d.size()), signature)) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    expected<void, Alert> verify(uint16_t scheme, const crypto::p521::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        if (SignatureScheme(scheme) != SignatureScheme::ecdsa_secp521r1_sha512) {
            return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than P-521"));
        }
        auto d = crypto::sha512::of(content);
        if (!key.verify_digest(bytes_of(d.data(), d.size()), signature)) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    expected<void, Alert> verify(uint16_t scheme, const crypto::rsa::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        bool ok = false;
        switch (SignatureScheme(scheme)) {
            case SignatureScheme::rsa_pss_rsae_sha256: {
                auto d = crypto::sha256::of(content);
                ok = key.verify_digest_pss(crypto::hash_id::sha256, bytes_of(d.data(), d.size()), signature, d.size());
                break;
            }
            case SignatureScheme::rsa_pss_rsae_sha384: {
                auto d = crypto::sha384::of(content);
                ok = key.verify_digest_pss(crypto::hash_id::sha384, bytes_of(d.data(), d.size()), signature, d.size());
                break;
            }
            case SignatureScheme::rsa_pss_rsae_sha512: {
                auto d = crypto::sha512::of(content);
                ok = key.verify_digest_pss(crypto::hash_id::sha512, bytes_of(d.data(), d.size()), signature, d.size());
                break;
            }
            case SignatureScheme::rsa_pkcs1_sha256:
            case SignatureScheme::rsa_pkcs1_sha384:
            case SignatureScheme::rsa_pkcs1_sha512:
                return unexpected<Alert>(sig::illegal("a PKCS #1 v1.5 signature in CertificateVerify"));
            default:
                return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than RSA"));
        }
        if (!ok) {
            return unexpected<Alert>(sig::bad());
        }
        return {};
    }

    expected<void, Alert> verify(uint16_t scheme, const crypto::x509::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        using crypto::x509::key_kind;
        if (!verify_scheme(scheme)) {
            bool pkcs1 = scheme == uint16_t(SignatureScheme::rsa_pkcs1_sha256) || scheme == uint16_t(SignatureScheme::rsa_pkcs1_sha384) || scheme == uint16_t(SignatureScheme::rsa_pkcs1_sha512);
            return unexpected<Alert>(sig::illegal(pkcs1 ? "a PKCS #1 v1.5 signature in CertificateVerify" : "a signature scheme v1 does not take"));
        }
        switch (key.kind()) {
            case key_kind::ed25519: return verify(scheme, key.ed25519(), content, signature);
            case key_kind::p256: return verify(scheme, key.p256(), content, signature);
            case key_kind::p384: return verify(scheme, key.p384(), content, signature);
            case key_kind::p521: return verify(scheme, key.p521(), content, signature);
            case key_kind::rsa: return verify(scheme, key.rsa(), content, signature);
            case key_kind::ed448: return verify(scheme, key.ed448(), content, signature);
            case key_kind::none: break;
        }
        return unexpected<Alert>(Alert{AlertDescription::unsupported_certificate, 0, "a certificate key of a kind v1 does not verify"});
    }

    expected<void, Alert> verify12(uint16_t scheme, const crypto::x509::public_key& key, const Bytes& content, const Bytes& signature) noexcept {
        using crypto::x509::key_kind;
        const SignatureScheme s = SignatureScheme(scheme);
        switch (key.kind()) {
            case key_kind::ed25519:
                return verify(scheme, key.ed25519(), content, signature);
            case key_kind::p256:
            case key_kind::p384:
            case key_kind::p521: {
                bool ok = false;
                auto check = [&](const auto& d) noexcept {
                    const auto digest = bytes_of(d.data(), d.size());
                    ok = key.kind() == key_kind::p256   ? key.p256().verify_digest(digest, signature)
                       : key.kind() == key_kind::p384 ? key.p384().verify_digest(digest, signature)
                                                       : key.p521().verify_digest(digest, signature);
                };
                if (s == SignatureScheme::ecdsa_secp256r1_sha256) {
                    check(crypto::sha256::of(content));
                } else if (s == SignatureScheme::ecdsa_secp384r1_sha384) {
                    check(crypto::sha384::of(content));
                } else if (s == SignatureScheme::ecdsa_secp521r1_sha512) {   // SHA-512 on the key's curve
                    check(crypto::sha512::of(content));
                } else {
                    return unexpected<Alert>(sig::illegal("a signature scheme of another kind of key than ECDSA"));
                }
                if (!ok) {
                    return unexpected<Alert>(sig::bad());
                }
                return {};
            }
            case key_kind::rsa: {
                bool ok = false;
                switch (s) {
                    case SignatureScheme::rsa_pkcs1_sha256: {
                        auto d = crypto::sha256::of(content);
                        ok = key.rsa().verify_digest(crypto::hash_id::sha256, bytes_of(d.data(), d.size()), signature);
                        break;
                    }
                    case SignatureScheme::rsa_pkcs1_sha384: {
                        auto d = crypto::sha384::of(content);
                        ok = key.rsa().verify_digest(crypto::hash_id::sha384, bytes_of(d.data(), d.size()), signature);
                        break;
                    }
                    case SignatureScheme::rsa_pkcs1_sha512: {
                        auto d = crypto::sha512::of(content);
                        ok = key.rsa().verify_digest(crypto::hash_id::sha512, bytes_of(d.data(), d.size()), signature);
                        break;
                    }
                    default:
                        return verify(scheme, key.rsa(), content, signature);   // PSS, or illegal_parameter
                }
                if (!ok) {
                    return unexpected<Alert>(sig::bad());
                }
                return {};
            }
            case key_kind::ed448:   // RFC 8422 §5.1.1: ed448 in TLS 1.2 too
                return verify(scheme, key.ed448(), content, signature);
            case key_kind::none:
                break;
        }
        return unexpected<Alert>(Alert{AlertDescription::unsupported_certificate, 0, "a certificate key of a kind TLS 1.2 here does not verify"});
    }

    void sign(Builder& w, uint16_t scheme, const crypto::p256::private_key& key, const Bytes& content) noexcept {
        assert(SignatureScheme(scheme) == SignatureScheme::ecdsa_secp256r1_sha256);
        (void)scheme;
        auto d = crypto::sha256::of(content);
        auto s = key.sign_digest(bytes_of(d.data(), d.size()));
        w.bytes(s.data(), s.size());
    }

    void sign(Builder& w, uint16_t scheme, const crypto::p384::private_key& key, const Bytes& content) noexcept {
        assert(SignatureScheme(scheme) == SignatureScheme::ecdsa_secp384r1_sha384);
        (void)scheme;
        auto d = crypto::sha384::of(content);
        auto s = key.sign_digest(bytes_of(d.data(), d.size()));
        w.bytes(s.data(), s.size());
    }

    void sign(Builder& w, uint16_t scheme, const crypto::p521::private_key& key, const Bytes& content) noexcept {
        assert(SignatureScheme(scheme) == SignatureScheme::ecdsa_secp521r1_sha512);
        (void)scheme;
        auto d = crypto::sha512::of(content);
        auto s = key.sign_digest(bytes_of(d.data(), d.size()));
        w.bytes(s.data(), s.size());
    }
}

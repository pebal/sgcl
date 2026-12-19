//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the encodings and the key
// agreements of sgcl/crypto/cms.h that its source and smime's share, and
// the white-box tests read
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/encoding/asn1.h>

#include <cstring>
#include <string>

namespace sgcl::inline v1::crypto::detail::cms {
    using encoding::asn1;
    using oid = asn1::oid;

    inline constexpr oid data{"1.2.840.113549.1.7.1"};
    inline constexpr oid signed_data{"1.2.840.113549.1.7.2"};
    inline constexpr oid enveloped_data{"1.2.840.113549.1.7.3"};
    inline constexpr oid auth_enveloped_data{"1.2.840.113549.1.9.16.1.23"};
    inline constexpr oid attr_content_type{"1.2.840.113549.1.9.3"};
    inline constexpr oid attr_message_digest{"1.2.840.113549.1.9.4"};
    inline constexpr oid attr_signing_time{"1.2.840.113549.1.9.5"};
    inline constexpr oid d_sha1{"1.3.14.3.2.26"};
    inline constexpr oid d_sha224{"2.16.840.1.101.3.4.2.4"};
    inline constexpr oid d_sha256{"2.16.840.1.101.3.4.2.1"};
    inline constexpr oid d_sha384{"2.16.840.1.101.3.4.2.2"};
    inline constexpr oid d_sha512{"2.16.840.1.101.3.4.2.3"};
    inline constexpr oid rsa_encryption{"1.2.840.113549.1.1.1"};
    inline constexpr oid rsaes_oaep{"1.2.840.113549.1.1.7"};
    inline constexpr oid mgf1{"1.2.840.113549.1.1.8"};
    inline constexpr oid rsassa_pss{"1.2.840.113549.1.1.10"};
    inline constexpr oid sha256_rsa{"1.2.840.113549.1.1.11"};
    inline constexpr oid sha384_rsa{"1.2.840.113549.1.1.12"};
    inline constexpr oid sha512_rsa{"1.2.840.113549.1.1.13"};
    inline constexpr oid ecdsa_sha256{"1.2.840.10045.4.3.2"};
    inline constexpr oid ecdsa_sha384{"1.2.840.10045.4.3.3"};
    inline constexpr oid ecdsa_sha512{"1.2.840.10045.4.3.4"};
    inline constexpr oid ed25519_oid{"1.3.101.112"};
    inline constexpr oid ec_public_key{"1.2.840.10045.2.1"};
    inline constexpr oid aes128_cbc{"2.16.840.1.101.3.4.1.2"};
    inline constexpr oid aes192_cbc{"2.16.840.1.101.3.4.1.22"};
    inline constexpr oid aes256_cbc{"2.16.840.1.101.3.4.1.42"};
    inline constexpr oid aes128_gcm{"2.16.840.1.101.3.4.1.6"};
    inline constexpr oid aes192_gcm{"2.16.840.1.101.3.4.1.26"};
    inline constexpr oid aes256_gcm{"2.16.840.1.101.3.4.1.46"};
    inline constexpr oid aes128_wrap{"2.16.840.1.101.3.4.1.5"};
    inline constexpr oid aes192_wrap{"2.16.840.1.101.3.4.1.25"};
    inline constexpr oid aes256_wrap{"2.16.840.1.101.3.4.1.45"};
    inline constexpr oid kdf_sha1{"1.3.133.16.840.63.0.2"};    // dhSinglePass-stdDH-sha1kdf-scheme
    inline constexpr oid kdf_sha224{"1.3.132.1.11.0"};
    inline constexpr oid kdf_sha256{"1.3.132.1.11.1"};
    inline constexpr oid kdf_sha384{"1.3.132.1.11.2"};
    inline constexpr oid kdf_sha512{"1.3.132.1.11.3"};

    inline error bad(const char* what) {
        return error(errc::malformed, string("sgcl::crypto::cms: ") + string(what));
    }

    inline error unsupported(const std::string& what) {
        return error(errc::unsupported, string("sgcl::crypto::cms: ") + string(what));
    }

    SGCL_API optional<hash_id> digest_of(const oid& o) noexcept;

    SGCL_API oid oid_of(hash_id h) noexcept;

    SGCL_API vector<byte> digest_of_bytes(hash_id h, span<const byte> data);

    inline asn1 algorithm(const oid& o) {
        return asn1::sequence({asn1::object_identifier(o)});
    }

    // The hash a key signs with, as signing_key signs
    SGCL_API hash_id hash_of(x509::key_kind k) noexcept;

    inline bool same(span<const byte> a, span<const byte> b) noexcept {
        return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    // An INTEGER's content without its leading zero bytes
    SGCL_API span<const byte> stripped(span<const byte> b) noexcept;

    // IssuerAndSerialNumber of a certificate
    SGCL_API asn1 issuer_and_serial(const x509::certificate& c);

    // Whether a SignerIdentifier, a RecipientIdentifier or a
    // KeyAgreeRecipientIdentifier names the certificate: IssuerAndSerialNumber,
    // or [0] SubjectKeyIdentifier
    SGCL_API bool names(const asn1& id, const x509::certificate& c) noexcept;

    // --- signatures ---------------------------------------------------------

    // Whether sig is the signature of `signed_bytes` under the key of c by
    // the SignerInfo's algorithms (h the digest algorithm)
    SGCL_API expected<void, error> check_signature(const x509::certificate& c, const asn1& sig_alg, hash_id h, span<const byte> signed_bytes,
                                                 span<const byte> sig);

    // --- key transport and agreement -----------------------------------------

    // The KDF of ANSI X9.63 (SEC 1 3.6.1): n bytes of H(Z || counter || info)
    SGCL_API secret_bytes x963(hash_id h, span<const byte> z, span<const byte> info, size_t n);

    // ECC-CMS-SharedInfo (RFC 5753 7.2): the wrap algorithm, the UKM, the
    // KEK's length in bits
    SGCL_API vector<byte> shared_info(const oid& wrap, size_t kek_bytes, span<const byte> ukm);

    inline size_t wrap_size(const oid& o) noexcept {
        return o == aes128_wrap ? 16 : o == aes192_wrap ? 24 : o == aes256_wrap ? 32 : 0;
    }

    SGCL_API optional<hash_id> kdf_hash(const oid& o) noexcept;

    // Z of an ephemeral-static ECDH between the recipient's key and the
    // originator's point, of the recipient's curve
    template<class Private, class Public>
    inline expected<secret_bytes, error> ecdh_z(const Private& key, span<const byte> point) {
        auto p = Public::from_bytes(point);
        if (!p) {
            return unexpected(bad("the originator's key is not a point of the recipient's curve"));
        }
        auto z = key.to_ecdh().shared_secret(*p);
        if (!z) {
            return unexpected(bad("the originator's key is not a point of the recipient's curve"));
        }
        secret_bytes out(z->size);
        sgcl::detail::copy_bytes(out.as_span().data(), z->bytes().data(), z->size);
        return out;
    }

    // The KeyTransRecipientInfo of the content key to an RSA certificate
    SGCL_API asn1 ktri(const x509::certificate& c, span<const byte> cek);

    // The KeyAgreeRecipientInfo of the content key to an EC certificate
    template<class Private, class Public>
    inline asn1 kari(const x509::certificate& c, const Public& peer, hash_id h, const oid& kdf, span<const byte> cek) {
        auto eph = Private::generate();
        auto z = eph.to_ecdh().shared_secret(peer);
        if (!z) {
            throw invalid_argument("sgcl::crypto::cms::encrypt: a recipient's key that agrees on nothing");
        }
        auto info = shared_info(aes256_wrap, 32, slice<const byte>());
        auto kek = x963(h, z->bytes(), info, 32);
        auto wrapped = aes_kw(kek.as_span()).wrap(cek);
        auto point = eph.public_key().bytes();
        const asn1 originator = asn1::explicit_tag(0, asn1::implicit_tag(1, asn1::sequence({algorithm(ec_public_key), asn1::bit_string(point)})));
        const asn1 inner = asn1::sequence({asn1::integer(3), originator, asn1::sequence({asn1::object_identifier(kdf), algorithm(aes256_wrap)}),
                                           asn1::sequence({asn1::sequence({issuer_and_serial(c), asn1::octet_string(wrapped)})})});
        return asn1::implicit_tag(1, inner);
    }

    // The content key of the RecipientInfos for the certificate and its key:
    // an RSA transport that does not decrypt gives a random key of the size
    SGCL_API expected<secret_bytes, error> unwrap(const asn1& infos, const x509::certificate& me, const x509::signing_key& key, size_t cek_size);
}

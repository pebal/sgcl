//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a CMS SignedData (RFC 5652) made
// and read in parts, for what signs more than cms::sign does — a time-stamp
// token (RFC 3161: a content of TSTInfo, the signing-certificate-v2 of RFC
// 5035) and the CAdES levels (more signed attributes, unsigned attributes, the
// revocation data of RFC 5940 in the crls field). The signature checks are
// cms.h's (check_signature, names, issuer_and_serial).
#include <src/crypto/detail/cms.h>

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_signing_key.h>
#include <sgcl/time/datetime.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace sgcl::inline v1::crypto::detail::cms {
    inline constexpr oid ct_tst_info{"1.2.840.113549.1.9.16.1.4"};
    inline constexpr oid attr_signing_certificate{"1.2.840.113549.1.9.16.2.12"};
    inline constexpr oid attr_signing_certificate_v2{"1.2.840.113549.1.9.16.2.47"};
    inline constexpr oid attr_signature_time_stamp{"1.2.840.113549.1.9.16.2.14"};
    inline constexpr oid ri_ocsp_response{"1.3.6.1.5.5.7.16.2"};

    // An error of the caller's: who is "sgcl::crypto::tsp: ", "sgcl::crypto::cades: "
    SGCL_API error fail(errc code, std::string_view who, std::string_view what);

    // ESSCertIDv2 (RFC 5035 §4) of the certificate: the hash algorithm (left
    // out for SHA-256, its DEFAULT), the hash of the whole certificate, its
    // issuer and serial number (IssuerSerial: the issuer as a directoryName)
    SGCL_API asn1 ess_cert_id_v2(const x509::certificate& c, hash_id h);

    // The signing-certificate-v2 attribute of the certificate
    SGCL_API asn1 signing_certificate_v2(const x509::certificate& c, hash_id h);

    // Whether a SigningCertificate (v1, SHA-1) or SigningCertificateV2 value
    // names the certificate: the first ESSCertID's hash, and its
    // issuerSerial when there is one. errc::verification otherwise
    SGCL_API expected<void, error> check_signing_certificate(const asn1& value, bool v2, const x509::certificate& c, std::string_view who);

    // A SignerInfo made: the signed attributes (content type, message digest,
    // then `more` in DER's order of a SET OF), signed by the key; the
    // unsigned attributes when given. The key's failure as it is (a token's
    // error, errc::closed for a closed pkcs12 file's key)
    struct SignerInput {
        const x509::certificate* signer = nullptr;
        const x509::detail::SignerUse* use = nullptr;   // the caller's use of the key, open (DESIGN 1035 round 3)
        hash_id hash = hash_id::sha256;   // the digest algorithm
        oid content_type;
        vector<byte> content_digest;
        vector<asn1> more;                // signed attributes beyond the two
        vector<asn1> unsigned_attributes;
    };

    struct Signer {
        asn1 signer_info;
        vector<byte> signature;
    };

    SGCL_API expected<Signer, error> make_signer_info(const SignerInput& in);

    // A SignerInfo of the same fields with other unsigned attributes (none: no [1])
    SGCL_API asn1 with_unsigned(const asn1& signer_info, const vector<asn1>& unsigned_attributes);

    // A ContentInfo of SignedData: the content attached (content non-null)
    // or not, the certificates and the RevocationInfoChoices as given
    SGCL_API vector<byte> make_signed_data(const oid& content_type, const slice<const byte>* content, const vector<hash_id>& digests,
                                           const vector<asn1>& certificates, const vector<asn1>& crls, const vector<asn1>& signer_infos);

    // A SignedData read: its parts, views of the bytes it was read from
    struct Parsed {
        asn1 sd;                          // the SignedData
        oid content_type;
        bool attached = false;
        slice<const byte> content;        // the attached content
        asn1 digest_algorithms;           // the SET
        vector<asn1> certificate_elements;
        x509::chain certificates;         // the ones that parse
        vector<asn1> crls;                // RevocationInfoChoice elements
        asn1 signer_infos;                // the SET
    };

    SGCL_API expected<Parsed, error> parse_signed_data(const slice<const byte>& der, std::string_view who);

    // A SignerInfo checked over the content: its signer among the
    // certificates (the SignedData's, then `extra`), a keyUsage that signs,
    // a digest of SHA-2, the signed attributes there (content type the
    // SignedData's, message digest the content's, each once), the signature
    // valid. The chain is the caller's to verify
    struct Checked {
        x509::certificate signer;
        hash_id hash = hash_id::sha256;
        asn1 signed_attributes;           // the [0] element
        asn1 unsigned_attributes;         // the [1] element, or asn1()
        slice<const byte> signature;
        optional<time::datetime> signing_time;
    };

    SGCL_API expected<Checked, error> check_signer(const asn1& signer_info, const Parsed& p, span<const byte> content, const x509::chain& extra,
                                                   std::string_view who);

    // The content's digest of each hash asked, made once: a SignedData of
    // many SignerInfos (CAdES: 64) digests its content once a hash, not
    // once a SignerInfo or an archive time-stamp (the re-review of
    // c1-g13's R1). A view of the caller's content, kept while it lives
    class ContentDigests {
    public:
        explicit ContentDigests(span<const byte> content) noexcept
        : _content(content) {
        }

        SGCL_API span<const byte> of(hash_id h);

        span<const byte> content() const noexcept {
            return _content;
        }

    private:
        span<const byte> _content;   // the caller's, on the stack of the verification that made this object
        std::array<std::array<byte, 64>, 16> _digest{};
        std::array<uint8_t, 16> _size{};
    };

    // The certificates a SignerInfo's sid (RFC 5652 §5.3: issuerAndSerialNumber,
    // or subjectKeyIdentifier [0]) may name, indexed by what names() compares
    // (the issuer's DER and the serial without leading zeros; the key
    // identifier): find() gives the first certificate added that the sid
    // names, as a scan in the order added would. Made once for all
    // SignerInfos of a SignedData (the re-review 3 of c1-g13: a scan of every
    // certificate for each SignerInfo)
    class SignerIndex {
    public:
        SGCL_API void add(const x509::certificate& c);

        SGCL_API optional<x509::certificate> find(const asn1& sid) const;

    private:
        x509::chain _certs;
        // indexed at the first find() after an add (a TsaCheck whose tokens
        // carry their certificates never looks)
        mutable std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> _first;   // keys from input: keyed
        mutable size_t _indexed = 0;
    };

    // check_signer of a SignedData of one signer (a time-stamp token) beside
    // many certificates: its own certificates scanned up to the first the sid
    // names, then `extra` looked up (an index the caller made once for all
    // its tokens: a token that carries no certificate named a certificate of
    // the signature, found by a scan of all of them for each token before)
    SGCL_API expected<Checked, error> check_signer(const asn1& signer_info, const Parsed& p, span<const byte> content, const SignerIndex& extra,
                                                   std::string_view who);

    // check_signer of the content of `digests`, the signer found in `signers`
    // (the SignedData's certificates, then the caller's)
    SGCL_API expected<Checked, error> check_signer(const asn1& signer_info, const Parsed& p, ContentDigests& digests, const SignerIndex& signers,
                                                   std::string_view who);

    // The values of the attributes of a type in an attributes element ([0]
    // or [1]): each attribute's SET of values, in order
    SGCL_API vector<asn1> attribute_values(const asn1& attributes, const oid& type);

    // The DER of an attributes element as it is signed: a SET OF (the [0]
    // IMPLICIT tag turned back into 0x31)
    SGCL_API vector<byte> signed_bytes(const asn1& attributes);
}

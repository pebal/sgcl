//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <utility>

// Revocation (§11 of the design's net 1.0.0 plan): OCSP (RFC 6960) and
// CRLs (RFC 5280 §5), what Go has in golang.org/x/crypto/ocsp and in
// crypto/x509's RevocationList. Everything here is offline: a request
// written, a response or a CRL read and verified against the certificate
// and its issuer. Fetching them is net::tls's (its config's revocation
// setting, the OCSP staple of a server's identity), or the program's over
// an http::client.
//
//   auto req = crypto::x509::ocsp_request::make(cert, issuer);        // POST req->raw() or GET req->url(responder)
//   auto resp = crypto::x509::ocsp_response::parse(body);
//   auto single = resp->verify(cert, issuer);                         // the signer, the CertID, the times
//   if (single && single->status == crypto::x509::revocation_status::good) { ... }
//
//   auto crl = crypto::x509::revocation_list::parse(der);
//   auto status = crl->status_of(cert, issuer);                       // the signature, the scope, the times
//
// README: docs/sgcl/crypto/x509-ocsp_response/README.md,
// docs/sgcl/crypto/x509-revocation_list/README.md
namespace sgcl::inline v1::crypto::x509::detail {
    // Everything read from an OCSP request (one Request, as Go's ParseRequest)
    struct OcspRequestData;   // src/crypto/x509_revocation_state.h (the library's alone)
    // Everything read from an OCSP response, held by the response object
    // through a tracked_ptr and never changed after the parse
    struct OcspData;   // src/crypto/x509_revocation_state.h (the library's alone)
    // Everything read from a CRL, held by the list object through a
    // tracked_ptr and never changed after the parse
    struct CrlData;   // src/crypto/x509_revocation_state.h (the library's alone)
    // An entry of a CRL's index
    struct CrlEntry;  // src/crypto/x509_revocation_state.h (the library's alone)
    // The parts of ocsp_response::verify and revocation_list::status_of
    // apart from the signature, for a caller that checks one signature
    // for many certificates of an issuer
    struct RevocationAccess;   // src/crypto/detail/revocation_access.h (the library's alone)
}

// The values and the parsers of revocation: OCSP (RFC 6960) — the CertID
// a request and a response name a certificate by, a request written and
// read, a response read — and the CRL (RFC 5280 §5), over the module's one
// DER reader. Strict DER, as for a certificate; the times of RFC 5280's one
// form. The bounds: an OCSP message of at most 1 MiB, 256 single responses,
// 64 extensions to a list; a CRL of at most 4 GiB (its entries indexed by
// 32-bit offsets into its bytes, never copied out).
namespace sgcl::inline v1::crypto::x509 {
    // Why a certificate was revoked: CRLReason (RFC 5280 §5.3.1), in a CRL's
    // entry and an OCSP response's RevokedInfo. 7 is not used
    enum class revocation_reason : uint8_t {
        unspecified = 0,
        key_compromise = 1,
        ca_compromise = 2,
        affiliation_changed = 3,
        superseded = 4,
        cessation_of_operation = 5,
        certificate_hold = 6,
        remove_from_crl = 8,
        privilege_withdrawn = 9,
        aa_compromise = 10
    };

    // What is known of a certificate: OCSP's CertStatus; a CRL says good
    // or revoked
    enum class revocation_status : uint8_t {
        good,
        revoked,
        unknown
    };

    // OCSPResponseStatus (RFC 6960 §4.2.1): whether the responder answered
    // with a status, or why not. 4 is not used
    enum class ocsp_response_status : uint8_t {
        successful = 0,
        malformed_request = 1,
        internal_error = 2,
        try_later = 3,
        sig_required = 5,
        unauthorized = 6
    };

    // One SingleResponse of an OCSP response: the certificate it is for
    // (its CertID: the hash, the hashes of the issuer's name and key, the
    // serial number), the status, the times
    struct ocsp_single_response {
        hash_id hash = hash_id::sha1;
        vector<byte> issuer_name_hash;
        vector<byte> issuer_key_hash;
        vector<byte> serial_number;
        revocation_status status = revocation_status::unknown;
        time::datetime this_update;
        optional<time::datetime> next_update;
        optional<time::datetime> revocation_time;     // revoked: when
        revocation_reason reason = revocation_reason::unspecified;   // revoked: why, unspecified when not said
    };

    // A certificate a CRL lists: its serial number (the bytes of the CRL,
    // as the certificate's serial_number has them), when it was revoked,
    // why, and since when its key is suspect when the CRL says it
    struct revoked_certificate {
        slice<const byte> serial_number;
        time::datetime revocation_time;
        revocation_reason reason = revocation_reason::unspecified;
        optional<time::datetime> invalidity_date;
    };
}

namespace sgcl::inline v1::crypto::x509 {
    // How an OCSP request is made: the hash of its CertID (SHA-1, what
    // responders are required to take; SHA-256, SHA-384, SHA-512) and
    // whether it carries a nonce of 16 random bytes (RFC 8954), which the
    // response is then asked to echo
    struct ocsp_request_options {
        hash_id hash = hash_id::sha1;
        bool nonce = false;
    };

    // An OCSP request (RFC 6960 §4.1) of one certificate: a value that
    // costs a pointer to copy. raw() is the body of a POST
    // (application/ocsp-request), url() the GET of Appendix A
    class ocsp_request {
    public:
        // The request of the certificate's status from its issuer's
        // responder. errc::verification (unknown_authority) when issuer is
        // not the certificate's issuer by name; errc::unsupported for a
        // certificate whose serial number is longer than 64 bytes (RFC 5280
        // allows 20); std::invalid_argument for a hash other than SHA-1 and
        // SHA-2
        [[nodiscard]] SGCL_API static expected<ocsp_request, error> make(const certificate& cert, const certificate& issuer, const ocsp_request_options& o = {});

        // A request in DER of exactly one certificate, as Go's ParseRequest
        // takes; errc::malformed with the offset for anything else
        [[nodiscard]] SGCL_API static expected<ocsp_request, error> parse(span<const byte> der) noexcept;

        // The DER: the body of a POST
        SGCL_API slice<const byte> raw() const noexcept;

        // The GET of RFC 6960 Appendix A.1: the responder's URL, a '/', and
        // the base64 of the DER with '+', '/' and '=' escaped
        SGCL_API string url(string_view responder) const;

        // The CertID: the hash, the hashes of the issuer's name and key,
        // the certificate's serial number
        SGCL_API hash_id hash() const noexcept;

        SGCL_API const vector<byte>& issuer_name_hash() const noexcept;

        SGCL_API const vector<byte>& issuer_key_hash() const noexcept;

        SGCL_API const vector<byte>& serial_number() const noexcept;

        // The nonce the request carries; empty for none
        SGCL_API const vector<byte>& nonce() const noexcept;

        // Whether the request names this certificate of this issuer
        [[nodiscard]] SGCL_API bool matches(const certificate& cert, const certificate& issuer) const noexcept;

    private:
        tracked_ptr<const detail::OcspRequestData> _d;

        SGCL_INLINE_HOT explicit ocsp_request(tracked_ptr<const detail::OcspRequestData> d) noexcept
        : _d(std::move(d)) {
        }
    };

    // What ocsp_response::verify checks the times and the nonce against:
    //
    //   time     the instant the response must be current at; nullopt: now
    //   skew     how far the clocks may differ (thisUpdate ahead, nextUpdate
    //            behind); 5 minutes
    //   max_age  how long after its thisUpdate a response without a
    //            nextUpdate is current; 7 days
    //   nonce    the request's nonce the response must carry; empty: not
    //            asked for
    struct ocsp_verify_options {
        optional<time::datetime> time;
        duration skew = 5 * minute;
        duration max_age = 7 * 24 * hour;
        vector<byte> nonce;
    };

    // An OCSP response (RFC 6960 §4.2): read once, never changed, a value
    // that costs a pointer to copy. One that is not successful (try_later,
    // unauthorized...) parses too and holds nothing but its status
    class ocsp_response {
    public:
        // A response in DER (a BasicOCSPResponse inside): errc::malformed
        // with the offset for anything that is not one, or is not strict
        // DER, or passes the bounds (1 MiB, 256 single responses, 16
        // certificates); errc::unsupported for a response of another type
        [[nodiscard]] SGCL_API static expected<ocsp_response, error> parse(span<const byte> der) noexcept;

        // Whether the responder answered with a status
        SGCL_API ocsp_response_status status() const noexcept;

        // The whole response, and its ResponseData (what the signature
        // covers); empty for a response that is not successful
        SGCL_API slice<const byte> raw() const noexcept;

        SGCL_API slice<const byte> raw_tbs() const noexcept;

        // The responder: its Name's DER (byName) or the SHA-1 of its key
        // (byKey), the other empty
        SGCL_API const vector<byte>& responder_name() const noexcept;

        SGCL_API const vector<byte>& responder_key_hash() const noexcept;

        // When the responder signed it, in UTC
        SGCL_API time::datetime produced_at() const noexcept;

        // Every SingleResponse, in order
        SGCL_API const vector<ocsp_single_response>& responses() const noexcept;

        // The certificates the responder sent (a delegated responder's)
        SGCL_API const vector<certificate>& certificates() const noexcept;

        // The responseExtensions, and the nonce among them (empty: none)
        SGCL_API const vector<extension>& extensions() const noexcept;

        SGCL_API const vector<byte>& nonce() const noexcept;

        SGCL_API x509::signature_algorithm signature_algorithm() const noexcept;

        SGCL_API const string& signature_algorithm_oid() const noexcept;

        SGCL_API const vector<byte>& signature() const noexcept;

        // Whether the key of `signer` signed the response (the algorithm
        // one verified here); errc::verification with the reason, as
        // certificate::check_signature_from
        [[nodiscard]] SGCL_API expected<void, error> check_signature_from(const certificate& signer) const noexcept;

        // The single response of the certificate, verified: the response
        // successful; signed by the issuer, or by a responder the issuer
        // certified for it (a certificate of the response the issuer
        // signed, with id-kp-OCSPSigning, valid at the time); the
        // certificate named by a CertID (SHA-1 or SHA-2); current at the
        // time (thisUpdate no later than it, nextUpdate, or thisUpdate and
        // max_age, no earlier, each by the skew); the nonce asked for
        // echoed; no critical extension unknown. errc::verification with
        // the reason: revocation_unknown (not successful, no status of the
        // certificate, a nonce that differs), unknown_authority (a signer
        // the issuer did not authorize), invalid_signature,
        // unsupported_algorithm, insecure_algorithm, incompatible_usage, expired,
        // not_yet_valid, unhandled_critical_extension. The status is the
        // answer's: a revoked certificate verifies, its status revoked
        [[nodiscard]] SGCL_API expected<ocsp_single_response, error> verify(const certificate& cert, const certificate& issuer, const ocsp_verify_options& o = {}) const noexcept;

    private:
        friend struct detail::RevocationAccess;

        tracked_ptr<const detail::OcspData> _d;

        SGCL_INLINE_HOT explicit ocsp_response(tracked_ptr<const detail::OcspData> d) noexcept
        : _d(std::move(d)) {
        }

        SGCL_API static const char* _status_text(ocsp_response_status s) noexcept;

        // Whether the responderID names the certificate: its subject
        // (byName) or the SHA-1 of its key (byKey)
        SGCL_API bool _names(const detail::CertData& c) const noexcept;

        // A delegated responder (RFC 6960 §4.2.2.2): issued by the issuer
        // itself, id-kp-OCSPSigning among its extended key usages, valid
        // at the time, no critical extension unknown
        SGCL_API static expected<void, error> _delegated(const detail::CertData& r, const detail::CertData& issuer, int64_t now) noexcept;
    };

    // A certificate revocation list (RFC 5280 §5), Go's RevocationList:
    // read once, never changed, a value that costs a pointer to copy. Its
    // entries stay in its bytes, indexed: a list of a hundred thousand is
    // read without an allocation per entry, and operator[] makes the value
    // of one when asked
    class revocation_list {
    public:
        // A CRL in DER: errc::malformed with the offset for anything that
        // is not one or is not strict DER
        [[nodiscard]] SGCL_API static expected<revocation_list, error> parse(span<const byte> der) noexcept;

        // The first X509 CRL block of a PEM text, as certificate::from_pem
        // reads its CERTIFICATE
        [[nodiscard]] SGCL_API static expected<revocation_list, error> from_pem(string_view text) noexcept;

        // The whole list, its TBSCertList (what the signature covers), its
        // issuer's name, as the bytes of the encoding
        SGCL_API slice<const byte> raw() const noexcept;

        SGCL_API slice<const byte> raw_tbs() const noexcept;

        SGCL_API slice<const byte> raw_issuer() const noexcept;

        // 1 or 2
        SGCL_API int version() const noexcept;

        SGCL_API const name& issuer() const noexcept;

        // When it was issued, and when the next one is due (nullopt: the
        // list does not say), in UTC
        SGCL_API time::datetime this_update() const noexcept;

        SGCL_API optional<time::datetime> next_update() const noexcept;

        SGCL_API x509::signature_algorithm signature_algorithm() const noexcept;

        SGCL_API const string& signature_algorithm_oid() const noexcept;

        SGCL_API const vector<byte>& signature() const noexcept;

        // Every extension of the list, in its order
        SGCL_API const vector<extension>& extensions() const noexcept;

        // cRLNumber: the INTEGER's bytes, big-endian; empty when absent
        SGCL_API const vector<byte>& number() const noexcept;

        // A delta CRL (deltaCRLIndicator, RFC 5280 §5.2.4): the changes
        // since the complete list of number base_number()
        SGCL_API bool is_delta() const noexcept;

        SGCL_API const vector<byte>& base_number() const noexcept;

        // authorityKeyIdentifier's keyIdentifier; empty when absent
        SGCL_API const vector<byte>& authority_key_id() const noexcept;

        // issuingDistributionPoint: the URIs of its full name, and what it
        // limits the list to
        SGCL_API const vector<string>& distribution_point() const noexcept;

        SGCL_API bool only_user_certificates() const noexcept;

        SGCL_API bool only_ca_certificates() const noexcept;

        SGCL_API bool indirect() const noexcept;

        // The certificates listed
        SGCL_API size_t size() const noexcept;

        SGCL_API bool empty() const noexcept;

        // The entry at index; std::out_of_range past the end
        SGCL_API revoked_certificate operator[](size_t index) const;

        // The entry of a serial number (its INTEGER bytes, as
        // certificate::serial_number), or of a certificate's; nullopt when
        // the list does not hold it
        [[nodiscard]] SGCL_API optional<revoked_certificate> lookup(span<const byte> serial) const noexcept;

        [[nodiscard]] optional<revoked_certificate> lookup(const certificate& cert) const noexcept {
            return lookup(cert.serial_number().as_span());
        }

        // Whether `issuer` signed the list: its subject the list's issuer,
        // its keyUsage, where it has one, with cRLSign, its key the
        // signature's. errc::verification with the reason (unknown_authority,
        // missing_cert_sign, invalid_signature, unsupported_algorithm,
        // insecure_algorithm). Go's CheckSignatureFrom
        [[nodiscard]] SGCL_API expected<void, error> check_signature_from(const certificate& issuer) const noexcept;

        // The status of the certificate by this complete list (RFC 5280
        // §6.3): the list signed by `issuer` (check_signature_from), the
        // certificate's issuer, current at the time (thisUpdate no later,
        // nextUpdate no earlier), of a scope that covers the certificate
        // (issuingDistributionPoint: user or CA certificates, its point one
        // of the certificate's, not indirect, every reason), no critical
        // extension unknown. good or revoked (an entry of certificateHold
        // is revoked; removeFromCRL belongs to deltas); errc::verification
        // with the reason when the list cannot say: revocation_unknown (a
        // delta alone, a scope that does not cover it, an indirect list),
        // expired, not_yet_valid, unhandled_critical_extension, or what
        // check_signature_from gives
        [[nodiscard]] SGCL_API expected<revocation_status, error> status_of(const certificate& cert, const certificate& issuer, optional<time::datetime> time = nullopt) const noexcept;

        // The same by this complete list and a delta of it (RFC 5280
        // §5.2.4): both checked as above, the delta of the same issuer and
        // scope and of a base_number no greater than the list's number; an
        // entry of the delta decides (removeFromCRL: good again), else the
        // list's
        [[nodiscard]] SGCL_API expected<revocation_status, error> status_of(const certificate& cert, const certificate& issuer, const revocation_list& delta,
                                                                            optional<time::datetime> time = nullopt) const noexcept;

    private:
        friend struct detail::RevocationAccess;

        tracked_ptr<const detail::CrlData> _d;

        SGCL_INLINE_HOT explicit revocation_list(tracked_ptr<const detail::CrlData> d) noexcept
        : _d(std::move(d)) {
        }

        SGCL_API revoked_certificate _entry(const detail::CrlEntry& e) const noexcept;

        // The entry of a serial: a scan of the index, the serials compared
        // in place (no allocation; a list is looked up once or twice a
        // chain)
        SGCL_API const detail::CrlEntry* _find(const unsigned char* serial, size_t n) const noexcept;

        // Whether the list speaks of the certificate at the time
        SGCL_API expected<void, error> _applies(const certificate& cert, const certificate& issuer, int64_t now) const noexcept;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::x509::ocsp_request_options) == 2);
    static_assert(alignof(sgcl::crypto::x509::ocsp_request_options) == 1);
    static_assert(sizeof(sgcl::crypto::x509::ocsp_request) == 8);
    static_assert(alignof(sgcl::crypto::x509::ocsp_request) == 8);
    static_assert(sizeof(sgcl::crypto::x509::ocsp_verify_options) == 64);
    static_assert(alignof(sgcl::crypto::x509::ocsp_verify_options) == 8);
    static_assert(sizeof(sgcl::crypto::x509::ocsp_response) == 8);
    static_assert(alignof(sgcl::crypto::x509::ocsp_response) == 8);
    static_assert(sizeof(sgcl::crypto::x509::revocation_list) == 8);
    static_assert(alignof(sgcl::crypto::x509::revocation_list) == 8);
}
#endif
// ABI layout end

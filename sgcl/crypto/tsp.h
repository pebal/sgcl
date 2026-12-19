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
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/datetime.h>

#include <cstdint>
#include <utility>

// Time-stamps of RFC 3161 (the Time-Stamp Protocol) with RFC 5816's
// ESSCertIDv2: a time-stamping authority (TSA) signs a TSTInfo — the hash of
// the data, the time, a serial number, a policy — as a CMS SignedData; the
// token proves the data existed at that time. Both sides: requests made and
// read, tokens and responses read and verified, and the TSA's responder.
// What .NET's Rfc3161TimestampRequest, BouncyCastle, jarsigner -tsa and the
// advanced signatures' levels T and LTA (cades, xades, jades) use; Go has
// none. The HTTP transport (application/timestamp-query) is net's: crypto
// has no network, and a TSA inside a program (local_stamper) needs none.
// The implementation has not been through an independent audit.
namespace sgcl::inline v1::crypto::tsp {
    class request;
    class token;
    class response;

    namespace detail {
        struct RequestState;    // src/crypto/tsp_state.h (the library's alone)
        struct TokenState;      // src/crypto/tsp_state.h
        struct ResponseState;   // src/crypto/tsp_state.h

        struct TspAccess;
    }

    // What a request asks
    struct request_options {
        hash_id hash = hash_id::sha256;      // the message imprint's hash (SHA-256, SHA-384, SHA-512; SHA-1 refused)
        string policy;                       // reqPolicy, an OID; empty: the TSA's default
        bool nonce = true;                   // a random 64-bit nonce, which the response must repeat
        bool certificate = true;             // certReq: the TSA's certificate in the token
    };

    // A TimeStampReq (§2.4.1). A handle of one word
    class request {
    public:
        // A request for the data, hashed here by o.hash. std::invalid_argument
        // for a hash that is not SHA-256, SHA-384 or SHA-512
        SGCL_API explicit request(span<const byte> data, const request_options& o = {});

        // A request for a digest made by the caller. std::invalid_argument
        // for a digest of another length than the hash's, or another hash
        SGCL_API static request of_digest(hash_id hash, span<const byte> digest, const request_options& o = {});

        // A TimeStampReq read (DER): errc::malformed for bytes that do not
        // read, errc::unsupported for a hash the module does not have. Bytes
        // in an object with an owner (a vector, a slice) are read where they
        // lie; a span is copied once into a buffer of its own, since the
        // elements read from it are views into the bytes
        [[nodiscard]] static expected<request, error> parse(const req::declares<sgcl::family::bytes> auto& der) noexcept {
            return _parse(slice<const byte>(der));
        }

        // An expected of such an object, passed whole
        // (parse(io::read_file(p))), is taken as its value: read as the object
        // is; without a value, bad_expected_access<E> with the error's
        // message, as parse(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        [[nodiscard]] static expected<request, error> parse(const expected<B, E>& der) {
            return parse(der.value());
        }

        [[nodiscard]] SGCL_API static expected<request, error> parse(span<const byte> der) noexcept;

        SGCL_API vector<byte> to_der() const;

        SGCL_API hash_id hash() const noexcept;

        // The message imprint
        SGCL_API const vector<byte>& digest() const noexcept;

        // The nonce, the INTEGER's bytes (big-endian, minimal); empty: none
        SGCL_API const vector<byte>& nonce() const noexcept;

        // reqPolicy; empty: none
        SGCL_API const string& policy() const noexcept;

        SGCL_API bool certificate_requested() const noexcept;

    private:
        friend struct detail::TspAccess;
        tracked_ptr<detail::RequestState> _s;

        SGCL_API static expected<request, error> _parse(const slice<const byte>& der) noexcept;

        SGCL_INLINE_HOT explicit request(tracked_ptr<detail::RequestState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    // PKIStatus (§2.4.2)
    enum class status : uint8_t { granted, granted_with_mods, rejection, waiting, revocation_warning, revocation_notification };

    // The bits of PKIFailureInfo RFC 3161 names; the first set one
    enum class failure : uint8_t { none, bad_alg, bad_request, bad_data_format, time_not_available, unaccepted_policy,
                                   unaccepted_extension, add_info_not_available, system_failure };

    // How a token is checked: the TSA's chain (the roots, the intermediates,
    // the time — the token's own genTime when none is given; the key usage
    // is always time_stamping), and the TSA's certificate when the token
    // does not carry it
    struct verify_options {
        x509::verify_options chain;
        x509::chain certificates;
    };

    // What a verified token establishes
    struct verified {
        time::datetime time;                 // genTime
        x509::chain tsa;                     // the TSA's verified chain, its certificate first
    };

    // A TimeStampToken (§2.4.2): a CMS SignedData of a TSTInfo. A handle of one word
    class token {
    public:
        // errc::malformed for bytes that are not a SignedData of a TSTInfo
        // of version 1, errc::unsupported for a hash the module does not have
        [[nodiscard]] SGCL_API static expected<token, error> parse(span<const byte> der) noexcept;

        SGCL_API time::datetime time() const noexcept;             // genTime, to the microsecond

        SGCL_API optional<duration> accuracy() const noexcept;

        SGCL_API const string& policy() const noexcept;

        SGCL_API const vector<byte>& serial_number() const noexcept;

        SGCL_API hash_id hash() const noexcept;

        SGCL_API const vector<byte>& digest() const noexcept;      // the message imprint

        SGCL_API const vector<byte>& nonce() const noexcept;       // empty: none

        SGCL_API bool ordering() const noexcept;

        SGCL_API const x509::chain& certificates() const noexcept; // carried in the SignedData

        SGCL_API slice<const byte> raw() const noexcept;           // the ContentInfo's bytes

        // The token stamps the data (its imprint is the hash of data by the
        // token's hash) and is signed by a TSA: the SignerInfo verifies, its
        // signing-certificate(-v2) names the certificate that signed, that
        // certificate's extendedKeyUsage is critical and timeStamping alone
        // (§2.3), and its chain verifies under o at genTime unless o names a
        // time. errc::verification for each failure, named
        [[nodiscard]] SGCL_API expected<verified, error> verify(span<const byte> data, const verify_options& o = {}) const;

        [[nodiscard]] SGCL_API expected<verified, error> verify_digest(hash_id hash, span<const byte> digest, const verify_options& o = {}) const;

    private:
        friend struct detail::TspAccess;
        tracked_ptr<detail::TokenState> _s;

        SGCL_INLINE_HOT explicit token(tracked_ptr<detail::TokenState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    // A TimeStampResp (§2.4.2). A handle of one word
    class response {
    public:
        // A TimeStampResp read (DER or BER), as request::parse reads: bytes
        // with an owner where they lie, a span copied once
        [[nodiscard]] static expected<response, error> parse(const req::declares<sgcl::family::bytes> auto& der) noexcept {
            return _parse(slice<const byte>(der));
        }

        // An expected of such an object, passed whole
        // (parse(io::read_file(p))), is taken as its value: read as the object
        // is; without a value, bad_expected_access<E> with the error's
        // message, as parse(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        [[nodiscard]] static expected<response, error> parse(const expected<B, E>& der) {
            return parse(der.value());
        }

        [[nodiscard]] SGCL_API static expected<response, error> parse(span<const byte> der) noexcept;

        SGCL_API tsp::status status() const noexcept;

        SGCL_API const string& status_text() const noexcept;       // the statusString's texts, joined by "; "

        SGCL_API tsp::failure failure() const noexcept;

        SGCL_API optional<tsp::token> token() const noexcept;

        // The response to r: granted (or with modifications), the token's
        // imprint, nonce and policy r's (the policy when r names one), its
        // certificate carried when r asked for it, the token verified under
        // o. A rejection is errc::verification with the failure and the text
        [[nodiscard]] SGCL_API expected<tsp::token, error> verify(const request& r, const verify_options& o = {}) const;

    private:
        friend struct detail::TspAccess;
        tracked_ptr<detail::ResponseState> _s;

        SGCL_API static expected<response, error> _parse(const slice<const byte>& der) noexcept;

        SGCL_INLINE_HOT explicit response(tracked_ptr<detail::ResponseState> s) noexcept
        : _s(std::move(s)) {
        }
    };

    // The TSA's side: what a response is made with
    struct respond_options {
        string policy;                         // the TSA's policy OID; empty: std::invalid_argument (RFC 3161 requires one)
        optional<time::datetime> time;         // genTime; nullopt: now
        optional<duration> accuracy;           // none: not written
        bool ordering = false;
        x509::chain certificates;              // intermediates added when the request asks for certificates
        vector<string> policies;               // other policies a request may name; another one: rejection unacceptedPolicy
    };

    // A TimeStampResp (DER) for a TimeStampReq (DER): granted, with a token
    // signed by the TSA's key (ESSCertIDv2 of the TSA's certificate,
    // SHA-256; a random serial of 159 bits), or a rejection — badDataFormat,
    // badAlg (SHA-1 among them), unacceptedPolicy, unacceptedExtension — for a
    // request it cannot grant. A key that does not sign is the error: a
    // token's failure with the token's code and message, errc::closed for a
    // closed pkcs12 file's key (DESIGN 1035; local_stamper's task answers
    // the same). std::invalid_argument for an empty policy, a tsa whose key
    // is not the key, or a tsa without the critical timeStamping usage
    SGCL_API expected<vector<byte>, error> respond(span<const byte> request, const x509::certificate& tsa, const x509::signing_key& key,
                                                   const respond_options& o);

    // What gets a token for a request: a TSA over HTTP (net::tsp::client's
    // stamper()) or a TSA in the program (local_stamper). The advanced
    // signatures take one; the blocking forms wait on its task
    using stamper = function<async::task<expected<token, error>>(request)>;

    // A stamper that answers from respond(): for a program that is its own
    // TSA, and for tests. tsa and key are kept as given (a key of the
    // module's a view, as x509::signing_key is, which must outlive the
    // stamper; a token's key held by its handle)
    SGCL_API stamper local_stamper(const x509::certificate& tsa, const x509::signing_key& key, const respond_options& o);

    namespace detail {
        struct TspAccess {
            SGCL_INLINE_HOT static request make(tracked_ptr<RequestState> s) noexcept {
                return request(std::move(s));
            }

            SGCL_INLINE_HOT static tsp::token make(tracked_ptr<TokenState> s) noexcept {
                return tsp::token(std::move(s));
            }

            SGCL_INLINE_HOT static response make(tracked_ptr<ResponseState> s) noexcept {
                return response(std::move(s));
            }

            SGCL_INLINE_HOT static const tracked_ptr<RequestState>& state(const request& r) noexcept {
                return r._s;
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::tsp::request_options) == 24);
    static_assert(alignof(sgcl::crypto::tsp::request_options) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::request) == 8);
    static_assert(alignof(sgcl::crypto::tsp::request) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::verify_options) == 128);
    static_assert(alignof(sgcl::crypto::tsp::verify_options) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::verified) == 40);
    static_assert(alignof(sgcl::crypto::tsp::verified) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::token) == 8);
    static_assert(alignof(sgcl::crypto::tsp::token) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::response) == 8);
    static_assert(alignof(sgcl::crypto::tsp::response) == 8);
    static_assert(sizeof(sgcl::crypto::tsp::respond_options) == 104);
    static_assert(alignof(sgcl::crypto::tsp::respond_options) == 8);
}
#endif
// ABI layout end

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): what CAdES, XAdES and JAdES
// share — the commitment types' OIDs, the time-stamps and the validation
// data a level asks for, the check of revocation data at a time, the TSAs'
// verification options of a verify_options
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/esig.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/crypto/tsp.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/time/datetime.h>
#include <src/crypto/detail/signed_data.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace sgcl::inline v1::crypto::detail::esig {
    using namespace crypto::esig;

    // The archive time-stamps a verification checks: each is checked over
    // an input as large as the signature, so more would make the work
    // grow with the square of the signature's size
    inline constexpr size_t MaxArchiveTimeStamps = 64;

    // ETSI TS 119 172-1's commitment types (1.2.840.113549.1.9.16.6.n)
    SGCL_API const char* commitment_oid(commitment c) noexcept;

    SGCL_API commitment commitment_of(std::string_view oid) noexcept;

    // A time-stamp of the digest from o.timestamps; errc::unsupported for a
    // hash other than SHA-256, SHA-384, SHA-512 (stamp_hash)
    SGCL_API async::task<expected<tsp::token, error>> stamp(const sign_options& o, hash_id h, vector<byte> digest);

    // The validation data of the chains: o.validation, then what
    // o.revocation fetches for each chain (when it is set)
    SGCL_API async::task<expected<validation_data, error>> gather(const sign_options& o, vector<x509::chain> chains);

    // Whether the data shows every certificate of the chain but its last
    // (a root) not revoked at t: an OCSP response or a CRL of its issuer,
    // verified, current at or after t, its status good or revoked after t.
    // errc::verification (revocation_unknown, revoked) otherwise
    SGCL_API expected<void, error> check_revocation(const x509::chain& chain, const validation_data& data, time::datetime t, std::string_view who);

    // The same for the chains of one verification (the signer's, each
    // signature time-stamp's TSA; in CAdES of every SignerInfo): what does
    // not depend on t — an OCSP response verified for a certificate and its
    // issuer, a CRL's status of it — made once for each pair of certificate
    // and issuer and kept, the ones that verify in data's order; each check
    // then walks only those. A response's or a list's signature is checked
    // once for each issuer (RevocationAccess: the rest of verify/status_of
    // apart from it), a list of another issuer not at all. Before, every
    // chain checked every response and CRL again, signatures and all: n
    // time-stamps of one TSA beside m junk responses cost n·m verifications,
    // and each pair of an issuer re-checked each list's signature (the
    // re-review of c1-g13's R2)
    class RevocationCheck {
    public:
        explicit RevocationCheck(const validation_data& data) noexcept
        : _data(data) {
        }

        SGCL_API expected<void, error> check(const x509::chain& chain, time::datetime t, std::string_view who);

    private:
        struct Shown {
            bool ocsp = false;
            x509::revocation_status status = x509::revocation_status::unknown;
            int64_t this_update = 0;
            bool has_next = false;
            int64_t next_update = 0;
            bool has_revocation = false;
            int64_t revocation_time = 0;
        };

        // Of each response and list of the data, whether the issuer signed
        // it: 0 not checked yet, 1 yes, -1 no
        struct SignedBy {
            std::vector<int8_t> ocsp, crls;
        };

        const std::vector<Shown>& _of(const x509::certificate& cert, const x509::certificate& issuer);

        const validation_data& _data;
        std::unordered_map<std::string, std::vector<Shown>, sgcl::detail::KeyedHash, std::equal_to<>> _pairs;   // keys from input: keyed
        std::unordered_map<std::string, SignedBy, sgcl::detail::KeyedHash, std::equal_to<>> _issuers;           // the issuer's bytes: keyed
    };

    // The hashes a time-stamp's message imprint may be of in a verification:
    // SHA-256, SHA-384, SHA-512, as tsp::request and tsp::respond take them.
    // A token of a SHA-1 imprint (or SHA-224) is no time-stamp: a collision
    // of SHA-1 is within reach, and a signature time-stamp sets the time the
    // signer's chain is judged at (the review of c1-g13's M1)
    SGCL_INLINE_HOT bool stamp_hash(hash_id h) noexcept {
        return h == hash_id::sha256 || h == hash_id::sha384 || h == hash_id::sha512;
    }

    // The TSAs' check of a verification, made once for all its tokens:
    // o.timestamps' options, its roots o.chain's when it names none, one
    // pool of its intermediates, extra and the tokens' own certificates (a
    // pool a token rebuilt the whole signature's certificates for each, the
    // review of c1-g13's C1). check(): a token of a hash stamp_hash takes,
    // verified over the digest at the time t
    class TsaCheck {
    public:
        SGCL_API TsaCheck(const verify_options& o, const x509::chain& extra);

        SGCL_API expected<tsp::verified, error> check(const tsp::token& t, hash_id h, span<const byte> digest, time::datetime at);

    private:
        tsp::verify_options _v;
        cms::SignerIndex _signers;   // _v.certificates indexed: a token without its signer's certificate
    };

    // A hash of hash_id SHA-256, SHA-384 or SHA-512 fed in parts and copied
    // between them (an archive time-stamp's input shares its front with the
    // next one's)
    class Hasher {
    public:
        SGCL_API explicit Hasher(hash_id h) noexcept;

        SGCL_API void update(span<const byte> data) noexcept;

        SGCL_API void update(std::string_view data) noexcept;

        SGCL_API vector<byte> digest() const;

        hash_id id() const noexcept {
            return _h;
        }

    private:
        hash_id _h;
        sha256 _s256;
        sha384 _s384;
        sha512 _s512;
    };

    // The signer's chain options at t: o.chain with the intermediates added,
    // any key usage
    SGCL_API x509::verify_options signer_options(const verify_options& o, const x509::chain& extra, time::datetime t);

    // The level reached held to o.require: errc::verification below it
    SGCL_API expected<void, error> require(const verify_options& o, level reached, const std::string& why, std::string_view who);

    // The time of a verification: o.at, else now
    SGCL_API time::datetime now_of(const verify_options& o) noexcept;

    // The byte strings of objects the caller keeps alive (certificates,
    // CRLs, OCSP responses, tokens), each a lookup of its keyed hash: the
    // sets of the certificates and the revocation data an input carries,
    // which a scan of a chain per element made quadratic
    class BytesSet {
    public:
        // false when it was there
        SGCL_API bool insert(span<const byte> b);

        SGCL_API bool contains(span<const byte> b) const noexcept;

    private:
        std::unordered_set<std::string_view, sgcl::detail::KeyedHash, std::equal_to<>> _s;
    };

    // The certificates without duplicates (by their bytes), the first of
    // each kept, in order: one pass (BytesSet)
    SGCL_API void make_unique(x509::chain& c);

    // The same of what to and from hold: from's certificates not in to
    // appended to to
    SGCL_API void append_unique(x509::chain& to, const x509::chain& from);
}

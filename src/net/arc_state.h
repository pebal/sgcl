//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/arc.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dns.h>

#include <sgcl/net/arc.h>
#include <src/net/dkim_state.h>
#include <src/net/detail/mail_auth.h>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::arc {
    namespace detail {
        using sgcl::net::dkim::detail::DkimSignature;

        inline constexpr size_t MaxInstances = 50;   // §4.2.1

        enum class ArcKind : uint8_t { aar, ams, as };

        // The fields of one set: indexes into the head's fields
        struct ArcSet {
            size_t aar = SIZE_MAX;
            size_t ams = SIZE_MAX;
            size_t as = SIZE_MAX;
        };

        // i= of an AMS or an AS (a tag list), or of an AAR ("i=1; ...")
        SGCL_API size_t arc_instance(std::string_view value, ArcKind k);

        // The sets of a head by instance (index 0 unused); false for a
        // field of an ARC name without a valid i=, an instance past 50, or
        // one given twice
        SGCL_API bool arc_gather(const vector<MailHeaderField>& fields, vector<ArcSet>& sets, std::string& why);

        inline std::string_view arc_value(const MailHeaderField& f) noexcept {
            return f.raw.substr(f.raw.find(':') + 1);
        }

        SGCL_API bool arc_algorithm(std::string_view a, dkim::algorithm& out);

        SGCL_API bool arc_verify_digest(const net::dkim::detail::DkimPublic& key, const array<byte, 32>& hh, const vector<byte>& b);

        // What one verification fetched and hashed, so that a chain of
        // fifty sets made by one sealer asks its key once and hashes the
        // body once per canonicalization and l=; and its deadline
        struct ArcBodyHash {
            dkim::canonicalization c = dkim::canonicalization::simple;
            uint64_t length = UINT64_MAX;
            uint64_t total = 0;
            array<byte, 32> hash;
        };

        struct ArcKeyFetched {
            std::string selector;
            std::string domain;
            dkim::algorithm alg = dkim::algorithm::rsa_sha256;
            net::dkim::detail::DkimKeyLookup found;
        };

        struct ArcWork {
            vector<ArcBodyHash> bodies;
            vector<ArcKeyFetched> keys;
            std::vector<uint64_t> lengths[2];   // the chain's l= values, per body canonicalization (simple, relaxed)
            bool passed[2] = {false, false};    // the one pass of that canonicalization made
            time_point deadline = {};           // the epoch: none
        };

        // A canonicalization tag's value (c=, RFC 6376 §3.5): the head's and
        // the body's, simple when not named
        SGCL_API bool arc_canonicalization(std::string_view value, dkim::canonicalization& head, dkim::canonicalization& body);

        // The body canonicalization and l= a message signature names, for
        // the one pass of arc_body_hash; false for one that does not read
        // (its check says why)
        SGCL_API bool arc_ams_body(const MailHeaderField& f, dkim::canonicalization& body, uint64_t& length);

        // The body's hash under a canonicalization and l=, made once. The
        // first asked of a canonicalization hashes the body once for every
        // l= of the chain under it (ArcWork::lengths): a chain whose
        // signatures name fifty distinct l= costs one pass, not fifty
        SGCL_API const ArcBodyHash& arc_body_hash(ArcWork& w, std::string_view body, dkim::canonicalization c, uint64_t length);

        // A key of the sets, fetched once (its failure kept too); none
        // asked past the deadline
        SGCL_API async::task<net::dkim::detail::DkimKeyLookup> arc_key(ArcWork& w, std::string selector, std::string domain, dkim::algorithm alg, net::dns::options o);

        // An AMS checked (§5.2 step 5, RFC 6376 §6.1 with i= an instance):
        // "" when it verifies, else why. From must be among the fields it
        // signs, as DKIM's (RFC 6376 §5.4): the AMS has DKIM's semantics
        SGCL_API async::task<std::string> arc_verify_ams(const MailSplit& split, size_t index, int64_t now, net::dns::options o, ArcWork& w);

        // What an AS signs (§5.1.1): the sets 1..i in order, each AAR, AMS,
        // AS relaxed, the AS of i without b='s value and without its CRLF
        SGCL_API array<byte, 32> arc_seal_hash(const vector<MailHeaderField>& fields, const vector<ArcSet>& sets, size_t i, std::string_view own_raw);

        // What every AS of a chain of n sets signs, as arc_seal_hash has it,
        // in one pass: the sets before i hashed once, the hasher copied for
        // each seal (arc_seal_hash of each would hash the sets 1..i for
        // every i, the chain's fields fifty times over). [0] unused
        SGCL_API std::vector<array<byte, 32>> arc_seal_hashes(const vector<MailHeaderField>& fields, const vector<ArcSet>& sets, size_t n);

        // The tags of an AS that a verification and a hop need
        struct ArcSeal {
            dkim::algorithm alg = dkim::algorithm::rsa_sha256;
            std::string domain;
            std::string selector;
            std::string algorithm;
            arc::status cv = arc::status::none;
            vector<byte> b;
            bool ok = false;
            std::string why;
        };

        SGCL_API ArcSeal arc_parse_seal(std::string_view value);

        // A field folded at its spaces past 76 columns, CRLF after it
        SGCL_API std::string arc_folded(std::string_view name, std::string_view value);

        // b='s value written after "b=" at the field's end, folded as DKIM's
        SGCL_API void arc_append_b(std::string& field, size_t col, const std::string& sig);
    }
}

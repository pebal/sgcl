//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/io/error.h>
#include <src/net/tls/detail/types.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>

#include <cstddef>
#include <cstdint>
#include <string>

// The revocation of a peer's chain as a TLS connection checks it after
// verification (tls::config::revocation): the leaf's OCSP staple, the CRLs
// of the program's, and online the OCSP responders of each certificate's
// AIA and the CRLs of its distribution points, fetched over plain HTTP
// (RFC 6960 Appendix A, RFC 5280 §4.2.1.13: http URIs; an https one would
// need TLS for the check of TLS) with HTTP/1.1's wire of net::http (its
// parser and its body framing: the http::client itself is built over TLS,
// which includes this). What was fetched is kept in a cache until its
// nextUpdate. A server's staple is fetched the same way (stapler below).
namespace sgcl::inline v1::net::tls::detail {
    // Where a connection's revocation status came from
    enum class RevocationSource : uint8_t {
        none,
        staple,
        ocsp,
        crl,
    };

    // The policy (tls::revocation_mode's values)
    enum class RevocationMode : uint8_t {
        off,
        staple_only,
        soft_fail,
        hard_fail,
    };

    // What the online checks fetched: OCSP statuses by certificate, CRLs by
    // URL, each until its nextUpdate (an hour for one without), at most
    // `capacity`, the oldest dropped first; safe from many threads
    struct RevocationCacheState;   // src/net/tls/detail/revocation_state.h (the library's alone)

    // The process's cache, for a config without one of its own: made at the
    // first use, never destroyed (nothing of it runs at exit)
    SGCL_API const tracked_ptr<RevocationCacheState>& process_revocation_cache();

    // The most a fetched response may be: an OCSP response's bound, and a
    // CRL's (a large CA's is tens of megabytes)
    inline constexpr size_t MaxOcspFetch = size_t(1) << 20;
    inline constexpr size_t MaxCrlFetch = size_t(64) << 20;

    // A GET (or, with a body, a POST of application/ocsp-request) of an
    // http:// URL over a connection of its own, its response's body when
    // the status is 200; ETIMEDOUT at the deadline, body_too_large past the
    // limit, unsupported_scheme for another scheme
    SGCL_API async::task<expected<vector<byte>, io::error>> http_fetch(string address, vector<byte> post, time_point deadline, size_t limit) noexcept;

    // What a check of a chain is given: everything by value (a task is lazy)
    struct RevocationCheck {
        crypto::x509::chain chain;                       // as verification built it, the leaf to a root
        vector<byte> staple;                             // the leaf's OCSP response the peer sent; empty: none
        RevocationMode mode = RevocationMode::off;
        vector<crypto::x509::revocation_list> crls;      // the program's
        bool fetch_crls = true;
        tracked_ptr<RevocationCacheState> cache;
        time_point deadline;
    };

    // What it found: the leaf's status (nullopt: not checked; unknown: no
    // source said) and where it came from — the certificates above it
    // checked too, a revoked one failing, an unknown one failing hard_fail;
    // or the failure, with the alert to send and the reason
    struct RevocationOutcome {
        bool ok = true;
        optional<crypto::x509::revocation_status> status;
        RevocationSource source = RevocationSource::none;
        AlertDescription alert = AlertDescription::internal_error;
        crypto::x509::reason reason = crypto::x509::reason::none;
        string what;
    };

    SGCL_INLINE_HOT std::string hex_of(span<const byte> b) {
        static constexpr char digits[] = "0123456789abcdef";
        std::string s;
        s.reserve(b.size() * 2);
        for (auto x : b) {
            s += digits[uint8_t(x) >> 4];
            s += digits[uint8_t(x) & 15];
        }
        return s;
    }

    // The cache's key of a certificate's OCSP status: its issuer's subject
    // and key, its serial
    inline string ocsp_cache_key(const crypto::x509::certificate& c, const crypto::x509::certificate& issuer) {
        return string("ocsp:" + hex_of(issuer.raw_subject()) + ":" + hex_of(issuer.raw_subject_public_key_info()) + ":" + hex_of(c.serial_number().as_slice()));
    }

    // A certificate named in an error's message by its subject, the other
    // side's text: its controls written as \xHH (escape_controls), so that
    // the name cannot forge a line of a log that prints the message
    SGCL_INLINE_HOT std::string describe_certificate(const crypto::x509::certificate& c) {
        return "\"" + ::sgcl::detail::escape_controls(c.subject().to_string().as_string_view()) + "\"";
    }

    // The OCSP status of a certificate from its responders (AIA): the
    // first that answers with a response that verifies; nullopt when none
    // does (unreachable, unknown, broken)
    SGCL_API async::task<optional<crypto::x509::revocation_status>> co_ocsp_online(crypto::x509::certificate c, crypto::x509::certificate issuer, tracked_ptr<RevocationCacheState> cache,
                                                                                    time_point deadline) noexcept;

    // The status of a certificate by the CRLs of its distribution points,
    // fetched (or cached by URL); nullopt when none says
    SGCL_API async::task<optional<crypto::x509::revocation_status>> co_crl_online(crypto::x509::certificate c, crypto::x509::certificate issuer, tracked_ptr<RevocationCacheState> cache,
                                                                                   time_point deadline) noexcept;

    // The status by the program's CRLs: a complete list of the
    // certificate's issuer that says, with a delta of it when there is one
    SGCL_API optional<crypto::x509::revocation_status> crl_offline(const crypto::x509::certificate& c, const crypto::x509::certificate& issuer,
                                                                 const vector<crypto::x509::revocation_list>& crls) noexcept;

    SGCL_INLINE_HOT RevocationOutcome revocation_failure(AlertDescription a, crypto::x509::reason r, const std::string& what) {
        RevocationOutcome o;
        o.ok = false;
        o.alert = a;
        o.reason = r;
        o.what = string(what);
        return o;
    }

    // The check of a chain by the policy (tls::config::revocation): each
    // certificate but the root, its issuer the next. The leaf: its staple,
    // verified (a staple that does not verify fails, whatever the policy:
    // the peer sent it); Must-Staple without one fails. Then the program's
    // CRLs; then, for soft_fail and hard_fail, OCSP online and the CRLs of
    // the distribution points (fetch_crls). Revoked fails always; a status
    // unknown fails hard_fail alone
    SGCL_API async::task<RevocationOutcome> co_check_revocation(RevocationCheck in) noexcept;

    // --- a server's staple ------------------------------------------------------

    // The OCSP response of a leaf fetched from its responders (AIA) and
    // verified under its issuer: its DER, its thisUpdate and nextUpdate;
    // nullopt when no responder gave one
    struct FetchedStaple {
        vector<byte> der;
        int64_t this_update = 0;
        int64_t next_update = 0;
    };

    SGCL_API async::task<optional<FetchedStaple>> co_fetch_staple(crypto::x509::certificate leaf, crypto::x509::certificate issuer, time_point deadline) noexcept;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

// The resolver's cache of answers (a message cache: dnsmasq's, CoreDNS's):
// an upstream's answer kept under its question, never a record of it under
// another question, so that what one upstream said of one name answers no
// other (the cache poisoning bailiwick rules exist for has no way in).
//
// An answer is kept normalized: its header with id 0, its question, its
// records without the OPT record, written again by the module's writer
// (names compressed afresh: offsets of the message as kept), each record's
// TTL clamped to [min_ttl, max_ttl] and its place remembered. Served, the
// header takes the client's id and flags, the question its case, every
// TTL the time it has been kept taken off, and the OPT record is the
// server's own.
//
// Its freshness: the least TTL of the answer and authority records; for
// NXDOMAIN and NODATA (RFC 2308 §5) the SOA's TTL and MINIMUM, the lesser,
// capped by max_negative_ttl; a negative answer without an SOA is not
// kept. A server failure is kept 5 s (RFC 9520 §3.2).
namespace sgcl::inline v1::net::detail {
    struct NsCacheEntry {
        vector<byte> message;            // normalized; id 0, no OPT
        // plain: one cached message's TTL places, a record's (the message at most 64 KB) (DESIGN 886)
        std::vector<uint16_t> ttl_at;    // where each record's TTL is in it
        // plain: one cached message's TTLs, a record's (the message at most 64 KB) (DESIGN 886)
        std::vector<uint32_t> ttls;      // their values when kept
        time_point stored;
        uint32_t ttl = 0;                // fresh for this many seconds after stored
        int rcode = 0;
        bool failure = false;            // a kept server failure (RFC 9520)
        bool cacheable = true;           // false: an answer to give once and not keep (a negative one without an SOA, TTL 0)
        uint16_t answers = 0;
        uint16_t authorities = 0;
        uint16_t additionals = 0;
        // DNSSEC validation (r2-g18's seam): 0 not validated, else DnsValidation state + 1
        uint8_t security = 0;
        uint16_t ede = dns_ede::none;
        string ede_text;
        std::atomic<bool> refreshing{false};

        // seconds since it was kept
        uint32_t age(time_point now) const noexcept {
            int64_t s = std::chrono::duration_cast<std::chrono::seconds>(now - stored).count();
            return s < 0 ? 0 : s > 0xFFFFFFFF ? 0xFFFFFFFFu : uint32_t(s);
        }

        bool fresh(time_point now) const noexcept {
            return age(now) < ttl;
        }
    };

    // The cache's bytes in all: its entries' messages, the places of their
    // TTLs, their keys and objects (ns_cache_weight). An entry weighs at
    // least NsCacheBytes / cache_size, so the cache keeps at most cache_size
    // answers too: 64 MB is the documented 100000 answers of about 670 B
    inline constexpr size_t NsCacheBytes = size_t(64) << 20;

    // What an entry weighs in the cache
    SGCL_API size_t ns_cache_weight(const string& key, const tracked_ptr<NsCacheEntry>& e) noexcept;

    struct NsCacheLimits {
        uint32_t min_ttl = 0;
        uint32_t max_ttl = 86400;
        uint32_t max_negative_ttl = 3600;
    };

    // The key of a question in the cache: the lowercased name's wire form,
    // the type, the bits that change the answer (DO, CD), a tag (DNS64's
    // own answers apart)
    SGCL_API string ns_cache_key(const DnsName& lower, uint16_t type, bool dnssec_ok, bool checking_disabled, uint8_t tag = 0);

    // An upstream's answer normalized into an entry; null when it does not
    // read (no question of its own, records that do not read); not
    // cacheable when it is not to be kept (a negative answer without an
    // SOA, TTL 0, an rcode other than NOERROR and NXDOMAIN)
    SGCL_API tracked_ptr<NsCacheEntry> ns_cache_entry(const uint8_t* m, size_t n, time_point now, const NsCacheLimits& lim);

    // A server failure kept for 5 s (RFC 9520 §3.2)
    SGCL_API tracked_ptr<NsCacheEntry> ns_cache_failure(time_point now, uint16_t ede);

    // The entry as the response to the request into buf; its size, 0 when
    // it does not fit even truncated. stale: every TTL 30 (RFC 8767 §4)
    SGCL_API size_t ns_cache_respond(const NsCacheEntry& e, const DnsRequest& q, const DnsResponseOptions& o, time_point now, bool stale, uint16_t ede, std::string_view ede_text,
                                   uint8_t* buf, size_t cap);
}

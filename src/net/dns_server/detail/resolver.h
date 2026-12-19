//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/cache.h>
#include <src/net/dns_server/detail/server.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <vector>

// The resolver of a name server (net-dns-server-resolver.md): the local
// zones of RFC 6761 and RFC 6303 answered here; an answer of the cache
// while it is fresh (prefetched in its last tenth); else the upstreams of
// the longest forward zone, or of `forward`, asked through the module's
// own resolver's transports (UDP with TCP after TC, TCP, TLS, HTTPS) in
// their order, a failed one passed over for 30 s while another answers;
// identical questions in flight share one upstream query
// (async::singleflight); a failure answered by a stale answer within
// serve_stale (RFC 8767), else SERVFAIL. DNS64 (RFC 6147) makes AAAA of A
// and a PTR under its prefix a CNAME to in-addr.arpa.
namespace sgcl::inline v1::net::detail {
    inline constexpr int64_t NsDeadFor = 30000000000;   // 30 s, in the clock's nanoseconds

    inline int64_t ns_now_nanos() noexcept {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
    }

    // The upstream for a name (lowercased): the longest forward zone's, else
    // forward's; the length of the zone's origin (0 for forward)
    SGCL_API tracked_ptr<NsUpstream> ns_upstream_for(const NsSettings& cfg, const DnsName& lower, size_t* origin_size = nullptr) noexcept;

    // What an upstream gave: its answer's bytes, or why there is none
    struct NsFetch {
        vector<byte> bytes;
        DnsStatus status = DnsStatus::timeout;
    };

    // The question asked of the upstream's servers in their order,
    // `attempts` rounds; a failed server passed over for 30 s while another
    // has not failed; this server's own addresses never asked (R-6)
    SGCL_API async::task<NsFetch> ns_ask_upstream(tracked_ptr<NsUpstream> up, DnsName qname, uint16_t qtype, bool dnssec_ok, bool checking_disabled, tracked_ptr<NsState> st,
                                                vector<endpoint> self) noexcept;

    // ------------------------------------------------------------ DNS64 (RFC 6147, RFC 6052)
    // The IPv6 address of the IPv4 address under the prefix (RFC 6052 §2.2)
    SGCL_API void ns_dns64_embed(const ip_network& prefix, const uint8_t v4[4], uint8_t out[16]) noexcept;

    // The IPv4 address under the prefix (the inverse), false when the address is not under it
    SGCL_API bool ns_dns64_extract(const ip_network& prefix, const uint8_t a[16], uint8_t v4[4]) noexcept;

    // An IPv4 address DNS64 makes no AAAA of (RFC 6147 §5.1.4, RFC 6052 §3.1 for the well-known prefix)
    SGCL_API bool ns_dns64_excluded(const uint8_t v4[4], const ip_network& prefix) noexcept;

    // Whether an answer (normalized entry) has an AAAA record DNS64 counts:
    // one outside ::ffff:0:0/96 (§5.1.4)
    SGCL_API bool ns_has_real_aaaa(const NsCacheEntry& e) noexcept;

    // The AAAA answer made of the A entry (§5.1.7: TTL the lesser of the A's
    // and the AAAA negative answer's), as a plan of records it owns
    SGCL_API bool ns_dns64_plan(const NsCacheEntry& a_entry, const NsCacheEntry& aaaa_entry, const ip_network& prefix, const DnsRequest& q, time_point now, DnsPlan& plan);

    // The IPv4 address of a name under the prefix's ip6.arpa, by its nibbles
    SGCL_API bool ns_dns64_ptr_target(const ip_network& prefix, const DnsName& lower, DnsName& target);

    // ------------------------------------------------------------ the synchronous part
    SGCL_API tracked_ptr<NsCacheEntry> ns_cache_get(NsState& st, const NsSettings& cfg, const string& key);

    struct NsJob;
    inline void ns_prefetch(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype, bool dnssec_ok, bool cd, string key);

    // A local zone's answer, or a fresh answer of the cache: written (true),
    // else the upstreams are needed (false)
    SGCL_API bool ns_resolve_now(NsQueryContext& qc, const tracked_ptr<NsState>& stp, const tracked_ptr<NsSettings>& cfgp, DnsRequest& q, uint8_t* out, size_t cap, size_t& size);

    // ------------------------------------------------------------ the asynchronous part
    // The iterative resolver (iterative.h): the answer of a name from the root
    SGCL_API async::task<NsFetch> ns_iterate(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName lower, uint16_t qtype, bool dnssec_ok, int depth, int* budget) noexcept;

    // A question's answer bytes from the upstream, DO and CD set: the validator's fetch
    SGCL_API async::task<expected<vector<byte>, io::error>> ns_fetch_bytes(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName n, uint16_t t) noexcept;

    SGCL_API async::task<tracked_ptr<NsCacheEntry>> ns_fetch(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype,
                                                           bool dnssec_ok, bool cd, string key) noexcept;

    inline void ns_prefetch(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype, bool dnssec_ok, bool cd, string key) {
        async::go([](tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype, bool dnssec_ok, bool cd, string key) -> async::task<> {
            (void)co_await st->flights.run(key, [&]() { return ns_fetch(st, cfg, up, lower, qtype, dnssec_ok, cd, key); });
        }(st, cfg, up, lower, qtype, dnssec_ok, cd, key));
    }

    // The entry of a question: the cache's while fresh, else one upstream
    // fetch shared by every query of it in flight
    SGCL_API async::task<tracked_ptr<NsCacheEntry>> ns_entry(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype,
                                                           bool dnssec_ok, bool cd) noexcept;

    // A query a task handles: its bytes, its response's buffer, its context
    struct NsJob {
        vector<byte> in;
        vector<byte> out;
        DnsRequest q;
        NsQueryContext qc;
        tracked_ptr<NsState> st;
        tracked_ptr<NsSettings> cfg;
        ip_address held;   // the address whose share of the jobs it holds a place of (ns_take_job); none when it holds none
    };

    // A job of the request's bytes (re-read into its own copy); its response
    // is kept at its own size when it is written (ns_keep)
    SGCL_API tracked_ptr<NsJob> ns_job(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const DnsRequest& q, const NsQueryContext& qc);

    // A worker's buffer of a response's most (65535 bytes and padding),
    // written and copied out between two suspensions only: 64 KB a thread,
    // not a connection or a job
    SGCL_API std::vector<uint8_t>& ns_stream_scratch();

    // The response written at p (n bytes) kept in the job at its own size; n
    SGCL_API size_t ns_keep(NsJob& j, const uint8_t* p, size_t n);

    // A place among the server's jobs in flight (NsMaxJobs), then among
    // those of the asking address (max_pending_per_address; `held` set
    // when it takes one, DESIGN 1248): false, nothing taken, and the
    // question counted as failed, when there is none
    SGCL_API bool ns_take_job(NsState& st, const NsSettings& cfg, const endpoint& from, ip_address& held);

    // The places ns_take_job took given back
    SGCL_API void ns_give_job(NsState& st, const ip_address& held) noexcept;

    // A job's places, given back when the task holding it ends
    struct NsJobSlot {
        NsState* st;
        ip_address held;

        NsJobSlot(NsState* s, const ip_address& a) noexcept
        : st(s)
        , held(a) {
        }

        NsJobSlot(const NsJobSlot&) = delete;
        NsJobSlot& operator=(const NsJobSlot&) = delete;

        // In the sweep of an abandoned frame the state may die with it,
        // its counts with it (DESIGN 675)
        ~NsJobSlot() {
            if (!sgcl::detail::dies_in_sweep(st)) {
                ns_give_job(*st, held);
            }
        }
    };

    // The resolver's answer of a job: its response's size in j->out (0: none)
    SGCL_API async::task<size_t> ns_resolve(tracked_ptr<NsJob> j) noexcept;
}

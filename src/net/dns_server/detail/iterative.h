//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// The iterative resolver (R-1; RFC 1034 §5.3.3, RFC 9156): with
// `recursive` on, a name no zone and no upstream covers is resolved from
// the root. The closest delegation the server knows (its infrastructure
// cache: a zone's servers, for their NS records' TTL) is asked, RD clear;
// a referral (NS records of a zone under the one asked and above the name,
// RFC 2181's bailiwick: glue only for names under that zone) moves the
// question down, its servers' addresses from glue or resolved themselves
// (at most 4 names a referral, 6 levels deep); an answer, an NXDOMAIN or a
// NODATA of the zone ends it; a CNAME out of the zone is followed (8 at
// most). The name is asked minimised (RFC 9156 §3: one label more than
// the zone known), whole at the last step, and whole at once when a
// minimised question fails. At most 64 questions a resolution (the NXNS
// attack's bound). The answer goes into the message cache as an
// upstream's would.
namespace sgcl::inline v1::net::detail {
    inline constexpr int NsIterMaxQueries = 64;
    inline constexpr int NsIterMaxDepth = 6;
    inline constexpr int NsIterMaxReferrals = 32;

    // IANA's root servers (root-servers.org, 2023: B's new addresses)
    inline constexpr const char* NsRootHints[] = {
        "198.41.0.4", "170.247.170.2", "192.33.4.12", "199.7.91.13", "192.203.230.10", "192.5.5.241", "192.112.36.4",
        "198.97.190.53", "192.36.148.17", "192.58.128.30", "193.0.14.129", "199.7.83.42", "202.12.27.33",
        "2001:503:ba3e::2:30", "2801:1b8:10::b", "2001:500:2::c", "2001:500:2d::d", "2001:500:a8::e", "2001:500:2f::f",
        "2001:500:12::d0d", "2001:500:1::53", "2001:7fe::53", "2001:503:c27::2:30", "2001:7fd::1", "2001:500:9f::42", "2001:dc3::35"};

    SGCL_API expected<vector<endpoint>, io::error> ns_root_hints(const vector<dns::server>& given);

    inline NsInfra& ns_infra(NsState& st) {
        return st.infra;
    }

    // What one authoritative server's response says
    struct NsIterStep {
        enum kind_t : uint8_t {
            answer,      // records of the name (or a CNAME of it), or a negative answer of the zone
            referral,    // NS of a zone further down
            fail         // anything else: the next server
        } kind = fail;
        int rcode = 0;
        DnsName zone;                        // referral: the zone delegated to
        std::vector<DnsName> ns;             // referral: its servers' names
        std::vector<endpoint> glue;          // referral: their addresses in the additional section, in bailiwick
        uint32_t ns_ttl = 0;
        bool cname_out = false;              // answer: a CNAME whose target needs another resolution
        DnsName cname_target;
    };

    SGCL_API NsIterStep ns_iter_classify(const uint8_t* m, size_t n, const DnsName& asked_lower, uint16_t qtype, const DnsName& zone);

    // One question to a zone's servers in turn: the first that answers usably
    SGCL_API async::task<NsFetch> ns_iter_ask(tracked_ptr<NsState> st, std::vector<endpoint> servers, DnsName name, uint16_t qtype, bool dnssec_ok, int& budget) noexcept;

    SGCL_API async::task<NsFetch> ns_iterate(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName lower, uint16_t qtype, bool dnssec_ok, int depth, int* budget) noexcept;

    // The addresses of a server's name, resolved from the root (its A, then its AAAA)
    SGCL_API async::task<std::vector<endpoint>> ns_iter_addresses(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName name, int depth, int* budget) noexcept;

    // Two answers made one: the first's chain (its answer section), then the
    // second's records (a CNAME's target's resolution), the second's rcode
    SGCL_API vector<byte> ns_iter_merge(const vector<byte>& first, const vector<byte>& second, const DnsName& qname, uint16_t qtype);

    SGCL_API async::task<NsFetch> ns_iterate(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName lower, uint16_t qtype, bool dnssec_ok, int depth, int* budget) noexcept;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <cstddef>
#include <cstdint>

// Response policy zones (B-2; the RPZ specification of ISC,
// draft-vixie-dnsop-dns-rpz-00, as BIND implements it): zones of the
// server named in policy_zones, applied in their order after the
// blocklist, not served as data. Triggers: QNAME (the query's name under
// the zone's origin, and wildcards "*.name"), client IP
// (prefix.reversed.rpz-client-ip) before them, response IP
// (prefix.reversed.rpz-ip, an A or AAAA of the answer) after the answer is
// made. Actions, by the records at the trigger: CNAME . NXDOMAIN, CNAME *.
// NODATA, CNAME rpz-passthru. the query let through (no later policy),
// CNAME rpz-drop. no answer, CNAME rpz-tcp-only. TC over UDP, any other
// records the answer (local data, the query's name as their owner).
namespace sgcl::inline v1::net::detail {
    enum class NsRpzAction : uint8_t {
        none,
        answered,     // the plan holds the policy's answer
        passthru,
        drop,
        tcp_only
    };

    // An address trigger's network from its owner's labels below the origin:
    // "32.1.2.0.192" (IPv4) or "128.1.zz.db8.2001" (IPv6, zz for ::)
    SGCL_API optional<ip_network> ns_rpz_network(const DnsName& owner, const DnsName& below);

    // The address triggers of a policy zone's version (made once per version)
    SGCL_API tracked_ptr<NsRpzIndex> ns_rpz_index(const NsView& v);

    SGCL_API bool ns_is_policy(const NsSettings& cfg, const DnsName& lower_origin) noexcept;

    // The policy of the trigger's node into the plan
    SGCL_API NsRpzAction ns_rpz_plan(const ZoneData& z, const DnsNode& n, const DnsRequest& q, DnsPlan& plan);

    // The client-IP and QNAME triggers of the policy zones, in order
    SGCL_API NsRpzAction ns_rpz_query(NsQueryContext& qc, const NsZoneSet& zones, const DnsRequest& q, DnsPlan& plan);

    // The response-IP triggers over a written response: an A or AAAA of
    // its answer in a policy's network; the policy's answer in its place
    SGCL_API size_t ns_rpz_response(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t size);

    // The policy zones' query triggers applied: -1 none applies (go on), 0
    // no answer, 1 the answer written into out
    SGCL_API int ns_rpz_apply(NsQueryContext& qc, const NsZoneSet& zones, DnsRequest& q, uint8_t* out, size_t cap, size_t& size);
}

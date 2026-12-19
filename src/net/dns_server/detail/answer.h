//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/zone_index.h>
#include <sgcl/net/ip.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// A query read, an answer planned, a response written.
//
// The request (DnsRequest): the header, the one question, the OPT record
// of RFC 6891 with the options the server takes (COOKIE of RFC 7873, NSID
// of RFC 5001, Padding of RFC 7830, Client Subnet of RFC 7871, TCP
// keepalive of RFC 7828), where a TSIG record starts (RFC 8945, for the
// hook of r2-g18).
//
// The plan (DnsPlan): the rcode, the flags, the records of the three
// sections as references into a zone version (or into the plan's own
// storage, for records it makes: a CNAME of a DNAME, the owner of a
// wildcard's), and an Extended DNS Error (RFC 8914). An authoritative
// answer is planned by RFC 1034 §4.3.2's algorithm with RFC 4592's
// wildcards, RFC 6672's DNAME, RFC 8020's empty non-terminals, RFC 2308's
// negative answers and, for a signed zone and a query with DO, RFC 4035
// §3.1's RRSIGs and NSEC proofs or RFC 5155 §7.2's NSEC3 proofs.
//
// The response: written from a plan into a buffer, the question echoed as
// it came (case and all, RFC 4343 and the 0x20 of resolvers), names
// compressed, cut at the payload: an RRset of the additional section that
// does not fit is left out, anything else that does not sets TC with the
// answer left empty (RFC 2181 §9), required glue included (RFC 9471).
namespace sgcl::inline v1::net::detail {
    namespace dns_opt {
        inline constexpr uint16_t nsid = 3;
        inline constexpr uint16_t ecs = 8;
        inline constexpr uint16_t cookie = 10;
        inline constexpr uint16_t keepalive = 11;
        inline constexpr uint16_t padding = 12;
        inline constexpr uint16_t ede = 15;
    }

    namespace dns_ede {
        inline constexpr uint16_t none = 0xFFFF;
        inline constexpr uint16_t other = 0;
        inline constexpr uint16_t stale_answer = 3;
        inline constexpr uint16_t dnssec_bogus = 6;
        inline constexpr uint16_t blocked = 15;
        inline constexpr uint16_t prohibited = 18;
        inline constexpr uint16_t not_authoritative = 20;
        inline constexpr uint16_t not_supported = 21;
        inline constexpr uint16_t no_reachable_authority = 22;
        inline constexpr uint16_t network_error = 23;
    }

    // The most bytes of an EDE's EXTRA-TEXT a response carries
    inline constexpr size_t DnsEdeTextMax = 200;

    // The bytes of the text an EDE carries: all of it up to DnsEdeTextMax,
    // a longer one cut where a character starts (RFC 8914 §2: EXTRA-TEXT is
    // UTF-8), never inside one; at most three bytes go back
    inline size_t dns_ede_text_size(std::string_view t) noexcept {
        if (t.size() <= DnsEdeTextMax) {
            return t.size();
        }
        size_t n = DnsEdeTextMax;
        for (int back = 0; back < 3 && (uint8_t(t[n]) & 0xC0) == 0x80; ++back) {
            --n;   // t[n] continues a character: the cut goes before its start
        }
        return n;
    }

    // The rcodes of RFC 2136 and RFC 6891 beside dns_message.h's
    namespace dns_rcode {
        inline constexpr int yx_domain = 6;
        inline constexpr int yx_rrset = 7;
        inline constexpr int nx_rrset = 8;
        inline constexpr int not_auth = 9;
        inline constexpr int not_zone = 10;
        inline constexpr int bad_vers = 16;
    }

    inline constexpr uint16_t DnsClassCh = 3;
    inline constexpr uint16_t DnsClassAny = 255;
    inline constexpr uint16_t DnsFlagAd = 0x0020;
    inline constexpr uint16_t DnsFlagCd = 0x0010;
    inline constexpr size_t DnsResponsePadBlock = 468;   // RFC 8467 §4.1

    // ------------------------------------------------------------ the request
    struct DnsRequest {
        const uint8_t* message = nullptr;
        size_t size = 0;
        DnsHeader header;
        DnsName qname;            // as it came
        DnsName lower;            // lowercased
        uint16_t qtype = 0;
        uint16_t qclass = 0;
        bool has_question = false;
        size_t question_end = 0;
        // EDNS
        bool edns = false;
        uint16_t payload = 512;   // the client's, at least 512
        uint8_t version = 0;
        bool dnssec_ok = false;
        bool cookie = false;
        uint8_t client_cookie[8] = {};
        uint8_t server_cookie[32] = {};
        uint8_t server_cookie_size = 0;
        bool nsid = false;
        bool padded = false;
        bool keepalive = false;
        bool ecs = false;
        uint16_t ecs_family = 0;
        uint8_t ecs_source = 0;
        uint8_t ecs_address[16] = {};
        size_t tsig_at = 0;       // where a TSIG record starts (0: none)
        // where it came from
        uint8_t transport = 0;    // dns::transport's value
        endpoint client;
        bool valid_cookie = false;   // a server cookie of this server's, fresh
    };

    enum class DnsParse : uint8_t {
        ok,
        drop,        // not even a header, or a response: no answer
        formerr,
        notimp,
        badvers
    };

    // The query's header, question and OPT read; what to do with it
    SGCL_API DnsParse dns_parse_request(const uint8_t* m, size_t n, DnsRequest& q) noexcept;

    // The ECS's address and network, when the query has one
    SGCL_API optional<ip_network> dns_request_subnet(const DnsRequest& q) noexcept;

    // ------------------------------------------------------------ cookies (RFC 7873, RFC 9018)
    struct DnsCookieSecrets {
        uint64_t current[2] = {};
        uint64_t previous[2] = {};
        int64_t rotated = 0;     // seconds of the module's clock when current was made
        bool has_previous = false;
    };

    // The server cookie of RFC 9018 §4: version 1, three reserved zeros, the
    // time in seconds (32 bits, serial arithmetic), SipHash-2-4 of the client
    // cookie, those 8 bytes and the client's address
    SGCL_API void dns_server_cookie(const uint8_t client[8], uint32_t now, const ip_address& addr, const uint64_t key[2], uint8_t out[16]) noexcept;

    // Whether the request's server cookie is this server's and fresh (made
    // within the last hour, at most five minutes ahead: RFC 9018 §4.3)
    SGCL_API bool dns_cookie_valid(const DnsRequest& q, uint32_t now, const DnsCookieSecrets& s) noexcept;

    // ------------------------------------------------------------ the plan
    // A record of an answer: its owner (a name in wire form) and data in the
    // zone's version (or the request, or the plan's own), which outlives the
    // plan's use; the addresses zeroed when it goes (RULES 3.5: since DESIGN
    // 920 they are into managed memory)
    struct DnsRr {
        const uint8_t* owner = nullptr;
        uint16_t type = 0;
        uint32_t ttl = 0;
        const uint8_t* rdata = nullptr;
        uint16_t size = 0;
        bool required = false;   // additional: glue a referral needs (RFC 9471)
        uint16_t rrset = 0;      // additional: records of one RRset share the number

        SGCL_INLINE_HOT ~DnsRr() {
            *(const uint8_t* volatile*)&owner = nullptr;
            *(const uint8_t* volatile*)&rdata = nullptr;
        }
    };

    struct DnsPlan {
        int rcode = 0;
        bool aa = false;
        bool ad = false;
        bool tc = false;          // truncate from the start (rate limiting's slip, IXFR over UDP)
        bool drop = false;
        bool any_udp_one = false;
        std::vector<DnsRr> answer;
        std::vector<DnsRr> authority;
        std::vector<DnsRr> additional;
        uint16_t ede = dns_ede::none;
        std::string ede_text;
        // a CNAME's target left to follow in another zone of the server
        bool chase = false;
        DnsName chase_target;
        int chased = 0;
        // the records the plan made itself, at stable addresses
        std::deque<DnsName> names;
        std::deque<DnsBytes> datas;
        uint16_t next_rrset = 1;

        SGCL_API void clear() noexcept;

        const uint8_t* own(const DnsName& n) {
            names.push_back(n);
            return names.back().bytes;
        }

        const DnsBytes* own(DnsBytes d) {
            datas.push_back(std::move(d));
            return &datas.back();
        }

        SGCL_API void add_set(const ZoneData& z, std::vector<DnsRr>& section, const uint8_t* owner, const DnsRrset& s, uint32_t ttl_cap = 0xFFFFFFFFu, bool required = false);
    };

    // ------------------------------------------------------------ DNSSEC proofs
    // The RRSIGs of the node that cover the type
    SGCL_API void dns_add_sigs(const ZoneData& z, DnsPlan& plan, std::vector<DnsRr>& section, const DnsNode& node, const uint8_t* owner, uint16_t covered, uint32_t ttl_cap = 0xFFFFFFFFu);

    SGCL_API void dns_add_set_signed(const ZoneData& z, DnsPlan& plan, std::vector<DnsRr>& section, const DnsNode& node, const uint8_t* owner, const DnsRrset& s, bool dnssec, uint32_t ttl_cap = 0xFFFFFFFFu);

    // The index of the last node at or before the name in canonical order
    SGCL_API int64_t dns_node_before(const ZoneData& z, const DnsName& name) noexcept;

    // The NSEC that covers or matches the name (RFC 4035 §3.1.3): the last
    // node with an NSEC at or before it, the last one of the zone (whose
    // next is the apex) when none
    SGCL_API void dns_add_nsec_for(const ZoneData& z, DnsPlan& plan, const DnsName& name);

    // NSEC3 of the hash that matches (equal) or covers (the last before it,
    // wrapping) the name; -1 when the chain is empty
    SGCL_API int64_t dns_nsec3_find(const ZoneData& z, const DnsName& name, bool& matches);

    SGCL_API void dns_add_nsec3_node(const ZoneData& z, DnsPlan& plan, int64_t k);

    // RFC 5155 §7.2.1: the closest encloser's NSEC3 (matching) and the
    // next closer name's (covering)
    SGCL_API void dns_nsec3_closest_encloser_proof(const ZoneData& z, DnsPlan& plan, const DnsName& qname, const DnsName& encloser);

    // ------------------------------------------------------------ additional data
    // A and AAAA of a name inside the zone (glue under a cut included)
    SGCL_API void dns_add_addresses(const ZoneData& z, DnsPlan& plan, const DnsName& target, bool required, bool dnssec);

    // The names of NS, MX and SRV data in the section's records: their
    // addresses as additional data where the zone has them
    SGCL_API void dns_additional_for(const ZoneData& z, DnsPlan& plan, const std::vector<DnsRr>& section, bool dnssec);

    // ------------------------------------------------------------ the authoritative answer
    inline uint32_t dns_negative_ttl(const ZoneData& z) noexcept {
        return z.minimum < z.soa_ttl ? z.minimum : z.soa_ttl;   // RFC 2308 §3
    }

    inline void dns_add_soa(const ZoneData& z, DnsPlan& plan, bool dnssec) {
        const DnsNode& apex = z.nodes[z.apex];
        dns_add_set_signed(z, plan, plan.authority, apex, z.name_bytes(apex), *z.soa(), dnssec, dns_negative_ttl(z));
    }

    // A referral to the delegation at node k (RFC 1034 §4.3.2 3b, RFC 4035 §3.1.4)
    SGCL_API void dns_plan_referral(const ZoneData& z, DnsPlan& plan, size_t k, bool dnssec);

    // A name's place in the zone: its labels below the origin, walked down
    struct DnsWalk {
        int64_t encloser = -1;   // the deepest existing node on the way (the closest encloser)
        int64_t cut = -1;        // the highest delegation on the way (before the name itself, or the name for a non-DS query)
        int64_t dname = -1;      // the highest DNAME strictly above the name, before any cut
        bool exact = false;
    };

    SGCL_API DnsWalk dns_walk(const ZoneData& z, const DnsName& lower, uint16_t qtype) noexcept;

    // The answer of the zone to the question (the name under the zone's
    // origin), into the plan. dnssec: the query's DO and the zone signed.
    // A CNAME or DNAME whose target is outside the zone is left in
    // plan.chase for the server to follow in its other zones
    SGCL_API void dns_plan_zone(const ZoneData& z, const DnsRequest& q, const DnsName& qname_in, DnsPlan& plan, bool tcp);

    // ------------------------------------------------------------ the response
    struct DnsResponseOptions {
        uint16_t udp_payload = DnsUdpPayload;   // the most the server sends over UDP
        bool udp = true;
        bool recursion_available = false;
        const std::string* nsid = nullptr;      // answered when asked and not empty
        bool cookie = false;                    // the server cookie made of these
        const uint64_t* cookie_key = nullptr;
        uint32_t now = 0;
        bool encrypted = false;                 // TLS, HTTPS: padded when the query was
        uint16_t keepalive_100ms = 0;           // edns-tcp-keepalive's timeout, when asked over a stream
        bool echo_ecs = false;
        uint8_t ecs_scope = 0;
    };

    // The OPT record's options into w (cookie, NSID, ECS, keepalive, EDE),
    // padding added after; the record's size with them
    SGCL_API size_t dns_opt_size(const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o) noexcept;

    SGCL_API bool dns_write_opt(DnsWriter& w, uint8_t* buf, const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o, uint16_t payload, size_t pad_to, size_t base = 0) noexcept;

    // One record of a plan into w
    inline bool dns_write_rr(DnsWriter& w, const DnsRr& rr) noexcept {
        return w.record_begin(rr.owner, rr.type, DnsClassIn, rr.ttl, true) && dns_write_rdata(w, rr.type, rr.rdata, rr.size) && w.record_end();
    }

    // The response of the plan to the request into buf (cap bytes); its
    // size, 0 when there is to be none (plan.drop, a request not read)
    SGCL_API size_t dns_write_response(const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o, uint8_t* buf, size_t cap) noexcept;

    // A response of only a header, the question and an rcode (FORMERR,
    // NOTIMP, REFUSED, BADVERS): with OPT when the query had one
    SGCL_API size_t dns_write_error(const DnsRequest& q, int rcode, const DnsResponseOptions& o, uint8_t* buf, size_t cap, uint16_t ede = dns_ede::none, std::string_view text = {}) noexcept;

    // ------------------------------------------------------------ dns::answer (sgcl/net/dns_server/query.h)
        // A response message read into an answer: its rcode (with OPT's
        // extended bits), its records, the OPT record left out
        SGCL_API dns::answer dns_answer_of(const uint8_t* m, size_t n);

        // An answer's records into the plan (owned by it); false with the
        // record and the reason
        SGCL_API bool dns_plan_of(const dns::answer& a, DnsPlan& plan, std::string& error);
}

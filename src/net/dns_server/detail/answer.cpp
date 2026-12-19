//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/answer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/siphash.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    DnsParse dns_parse_request(const uint8_t* m, size_t n, DnsRequest& q) noexcept {
        q.message = m;
        q.size = n;
        DnsReader r(m, n);
        if (!r.header(q.header) || (q.header.flags & DnsFlagResponse)) {
            return DnsParse::drop;
        }
        int opcode = q.header.opcode();
        if (opcode != 0 && opcode != 4 && opcode != 5) {
            return DnsParse::notimp;
        }
        if (q.header.questions > 1 || (q.header.questions == 0 && opcode != 0)) {
            return DnsParse::formerr;
        }
        if (q.header.questions == 1) {
            if (!r.question(q.qname, q.qtype, q.qclass)) {
                return DnsParse::formerr;
            }
            q.has_question = true;
            q.lower = q.qname;
            dns_name_lower(q.lower);
        }
        q.question_end = r.position();
        DnsReader::Record rec;
        for (size_t i = 0; i < size_t(q.header.answers) + q.header.authorities; ++i) {
            if (!r.record(rec)) {
                return DnsParse::formerr;
            }
        }
        for (size_t i = 0; i < q.header.additionals; ++i) {
            size_t at = r.position();
            if (!r.record(rec)) {
                return DnsParse::formerr;
            }
            if (rec.type == dns_type::tsig) {
                if (i + 1 != q.header.additionals) {
                    return DnsParse::formerr;   // RFC 8945 §5.1: the last record
                }
                q.tsig_at = at;
                continue;
            }
            if (rec.type != dns_type::opt) {
                continue;
            }
            if (q.edns || !rec.name.is_root()) {
                return DnsParse::formerr;   // RFC 6891 §6.1.1
            }
            q.edns = true;
            q.payload = rec.klass < 512 ? 512 : rec.klass;
            q.version = uint8_t(rec.ttl >> 16);
            q.dnssec_ok = (rec.ttl & 0x8000) != 0;
            const uint8_t* p = m + rec.rdata;
            size_t len = rec.length;
            for (size_t k = 0; k < len;) {
                if (len - k < 4) {
                    return DnsParse::formerr;
                }
                uint16_t code = dns_u16(p + k);
                size_t olen = dns_u16(p + k + 2);
                k += 4;
                if (len - k < olen) {
                    return DnsParse::formerr;
                }
                const uint8_t* v = p + k;
                switch (code) {
                    case dns_opt::cookie:
                        if (olen != 8 && (olen < 16 || olen > 40)) {
                            return DnsParse::formerr;   // RFC 7873 §5.2.2
                        }
                        q.cookie = true;
                        std::memcpy(q.client_cookie, v, 8);
                        q.server_cookie_size = uint8_t(olen - 8);
                        copy_bytes(q.server_cookie, v + 8, olen - 8);
                        break;
                    case dns_opt::nsid:
                        q.nsid = true;
                        break;
                    case dns_opt::padding:
                        q.padded = true;
                        break;
                    case dns_opt::keepalive:
                        q.keepalive = true;
                        break;
                    case dns_opt::ecs: {
                        if (olen < 4) {
                            return DnsParse::formerr;
                        }
                        uint16_t family = dns_u16(v);
                        uint8_t source = v[2];
                        size_t bytes = (size_t(source) + 7) / 8;
                        size_t max = family == 1 ? 32 : family == 2 ? 128 : 0;
                        if (max == 0 || source > max || olen - 4 != bytes || v[3] != 0) {
                            return DnsParse::formerr;   // RFC 7871 §7.1.2
                        }
                        q.ecs = true;
                        q.ecs_family = family;
                        q.ecs_source = source;
                        copy_bytes(q.ecs_address, v + 4, bytes);
                        break;
                    }
                    default:
                        break;
                }
                k += olen;
            }
            if (q.version != 0) {
                return DnsParse::badvers;
            }
        }
        if (!q.has_question && !q.cookie) {
            return DnsParse::formerr;   // RFC 7873 §5.4: no question only with a cookie
        }
        return DnsParse::ok;
    }

    optional<ip_network> dns_request_subnet(const DnsRequest& q) noexcept {
        if (!q.ecs) {
            return nullopt;
        }
        ip_address a;
        if (q.ecs_family == 1) {
            a = ip_address::v4(q.ecs_address[0], q.ecs_address[1], q.ecs_address[2], q.ecs_address[3]);
        } else {
            array<uint8_t, 16> b;
            std::memcpy(b.data(), q.ecs_address, 16);
            a = ip_address::v6(b);
        }
        return ip_network(a, q.ecs_source);
    }

    void dns_server_cookie(const uint8_t client[8], uint32_t now, const ip_address& addr, const uint64_t key[2], uint8_t out[16]) noexcept {
        uint8_t in[8 + 8 + 16];
        std::memcpy(in, client, 8);
        in[8] = 1;
        in[9] = in[10] = in[11] = 0;
        in[12] = uint8_t(now >> 24);
        in[13] = uint8_t(now >> 16);
        in[14] = uint8_t(now >> 8);
        in[15] = uint8_t(now);
        ip_address a = addr.unmap();
        auto b = a.bytes();
        size_t alen = a.is_v4() ? 4 : 16;
        copy_bytes(in + 16, a.is_v4() ? b.data() + 12 : b.data(), alen);
        uint64_t h = sgcl::hash::detail::siphash(in, 16 + alen, key[0], key[1]);
        std::memcpy(out, in + 8, 8);
        for (int i = 0; i < 8; ++i) {
            out[8 + i] = uint8_t(h >> (8 * i));   // RFC 9018 Appendix A: the hash's little-endian bytes
        }
    }

    bool dns_cookie_valid(const DnsRequest& q, uint32_t now, const DnsCookieSecrets& s) noexcept {
        if (!q.cookie || q.server_cookie_size != 16 || q.server_cookie[0] != 1) {
            return false;
        }
        uint32_t t = dns_u32(q.server_cookie + 4);
        int32_t age = int32_t(now - t);
        if (age > 3600 || age < -300) {
            return false;
        }
        uint8_t mine[16];
        dns_server_cookie(q.client_cookie, t, q.client.address(), s.current, mine);
        uint8_t diff = 0;
        for (int i = 0; i < 16; ++i) {
            diff = uint8_t(diff | (mine[i] ^ q.server_cookie[i]));
        }
        if (diff == 0) {
            return true;
        }
        if (!s.has_previous) {
            return false;
        }
        dns_server_cookie(q.client_cookie, t, q.client.address(), s.previous, mine);
        diff = 0;
        for (int i = 0; i < 16; ++i) {
            diff = uint8_t(diff | (mine[i] ^ q.server_cookie[i]));
        }
        return diff == 0;
    }

    void DnsPlan::clear() noexcept {
        rcode = 0;
        aa = ad = tc = drop = any_udp_one = false;
        answer.clear();
        authority.clear();
        additional.clear();
        ede = dns_ede::none;
        ede_text.clear();
        chase = false;
        chased = 0;
        names.clear();
        datas.clear();
        next_rrset = 1;
    }

    void DnsPlan::add_set(const ZoneData& z, std::vector<DnsRr>& section, const uint8_t* owner, const DnsRrset& s, uint32_t ttl_cap, bool required) {
        uint16_t id = next_rrset++;
        uint32_t ttl = s.ttl < ttl_cap ? s.ttl : ttl_cap;
        // the version's starts and bytes read in place, no view a record
        // (the caller holds the version; each record's address goes into
        // the plan, whose DnsRr zeroes it)
        const uint32_t* at = z.rdata_at.data() + s.first;
        const uint8_t* bytes = z.rdata.data();
        for (uint32_t k = 0; k < s.count; ++k) {
            section.emplace_back(owner, s.type, ttl, bytes + at[k], uint16_t(at[k + 1] - at[k]), required, id);   // in place: no temporary to zero
        }
    }

    void dns_add_sigs(const ZoneData& z, DnsPlan& plan, std::vector<DnsRr>& section, const DnsNode& node, const uint8_t* owner, uint16_t covered, uint32_t ttl_cap) {
        const DnsRrset* sigs = z.find(node, dns_type::rrsig);
        if (!sigs) {
            return;
        }
        uint16_t id = plan.next_rrset++;
        uint32_t ttl = sigs->ttl < ttl_cap ? sigs->ttl : ttl_cap;
        const uint32_t* at = z.rdata_at.data() + sigs->first;   // in place, as add_set
        const uint8_t* bytes = z.rdata.data();
        for (uint32_t k = 0; k < sigs->count; ++k) {
            const uint8_t* d = bytes + at[k];
            size_t n = at[k + 1] - at[k];
            if (n >= 2 && dns_u16(d) == covered) {
                section.emplace_back(owner, dns_type::rrsig, ttl, d, uint16_t(n), false, id);
            }
        }
    }

    void dns_add_set_signed(const ZoneData& z, DnsPlan& plan, std::vector<DnsRr>& section, const DnsNode& node, const uint8_t* owner, const DnsRrset& s, bool dnssec, uint32_t ttl_cap) {
        plan.add_set(z, section, owner, s, ttl_cap);
        if (dnssec) {
            dns_add_sigs(z, plan, section, node, owner, s.type, ttl_cap);
        }
    }

    int64_t dns_node_before(const ZoneData& z, const DnsName& name) noexcept {
        size_t lo = 0, hi = z.nodes.size();
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (dns_name_compare(z.name_bytes(z.nodes[mid]), name.bytes) <= 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return int64_t(lo) - 1;
    }

    void dns_add_nsec_for(const ZoneData& z, DnsPlan& plan, const DnsName& name) {
        int64_t k = dns_node_before(z, name);
        for (; k >= 0; --k) {
            if (z.find(z.nodes[size_t(k)], dns_type::nsec)) {
                break;
            }
        }
        if (k < 0) {
            for (k = int64_t(z.nodes.size()) - 1; k >= 0 && !z.find(z.nodes[size_t(k)], dns_type::nsec); --k) {
            }
            if (k < 0) {
                return;
            }
        }
        const DnsNode& n = z.nodes[size_t(k)];
        for (const auto& rr : plan.authority) {
            if (rr.type == dns_type::nsec && rr.owner == z.name_bytes(n)) {
                return;   // already there (the same NSEC covers both)
            }
        }
        dns_add_set_signed(z, plan, plan.authority, n, z.name_bytes(n), *z.find(n, dns_type::nsec), true, z.minimum < z.soa_ttl ? z.minimum : z.soa_ttl);
    }

    int64_t dns_nsec3_find(const ZoneData& z, const DnsName& name, bool& matches) {
        matches = false;
        if (z.nsec3_chain.empty()) {
            return -1;
        }
        uint8_t h[20];
        dns_nsec3_hash(name, z.nsec3_salt.data(), z.nsec3_salt.size(), z.nsec3_iterations, h);
        const DnsNsec3Link* first = z.nsec3_chain.data();
        const DnsNsec3Link* last = first + z.nsec3_chain.size();
        const DnsNsec3Link* it = std::lower_bound(first, last, h, [](const DnsNsec3Link& e, const uint8_t* k) { return dns_nsec3_before(e, k, 20); });
        if (it != last && it->size == 20 && std::memcmp(it->hash, h, 20) == 0) {
            matches = true;
            return it->node;
        }
        if (it == first) {
            return (last - 1)->node;   // before the first hash: the last covers it, wrapping
        }
        return (it - 1)->node;
    }

    void dns_add_nsec3_node(const ZoneData& z, DnsPlan& plan, int64_t k) {
        if (k < 0) {
            return;
        }
        const DnsNode& n = z.nodes[size_t(k)];
        for (const auto& rr : plan.authority) {
            if (rr.type == dns_type::nsec3 && rr.owner == z.name_bytes(n)) {
                return;
            }
        }
        if (const DnsRrset* s = z.find(n, dns_type::nsec3)) {
            dns_add_set_signed(z, plan, plan.authority, n, z.name_bytes(n), *s, true, z.minimum < z.soa_ttl ? z.minimum : z.soa_ttl);
        }
    }

    void dns_nsec3_closest_encloser_proof(const ZoneData& z, DnsPlan& plan, const DnsName& qname, const DnsName& encloser) {
        bool m = false;
        dns_add_nsec3_node(z, plan, dns_nsec3_find(z, encloser, m));
        // the next closer: qname's ancestor one label below the encloser
        DnsName next = qname, parent;
        while (next.size > encloser.size && dns_name_parent(next, parent) && parent.size > encloser.size) {
            next = parent;
        }
        if (next.size > encloser.size) {
            dns_add_nsec3_node(z, plan, dns_nsec3_find(z, next, m));
        }
    }

    void dns_add_addresses(const ZoneData& z, DnsPlan& plan, const DnsName& target, bool required, bool dnssec) {
        int64_t k = z.lookup(target);
        if (k < 0) {
            return;
        }
        const DnsNode& n = z.nodes[size_t(k)];
        for (uint16_t t : {dns_type::a, dns_type::aaaa}) {
            if (const DnsRrset* s = z.find(n, t)) {
                bool dup = false;
                for (const auto& rr : plan.additional) {
                    dup = dup || (rr.owner == z.name_bytes(n) && rr.type == t);
                }
                if (dup) {
                    continue;
                }
                plan.add_set(z, plan.additional, z.name_bytes(n), *s, 0xFFFFFFFFu, required);
                if (dnssec && !n.below_cut && !n.cut) {
                    dns_add_sigs(z, plan, plan.additional, n, z.name_bytes(n), t);
                }
            }
        }
    }

    void dns_additional_for(const ZoneData& z, DnsPlan& plan, const std::vector<DnsRr>& section, bool dnssec) {
        size_t n = section.size();
        for (size_t i = 0; i < n; ++i) {
            const DnsRr& rr = section[i];
            size_t at;
            if (rr.type == dns_type::ns) {
                at = 0;
            } else if (rr.type == dns_type::mx) {
                at = 2;
            } else if (rr.type == dns_type::srv) {
                at = 6;
            } else {
                continue;
            }
            if (rr.size <= at) {
                continue;
            }
            size_t len = dns_wire_name_size(rr.rdata + at, rr.size - at);
            if (len == 0) {
                continue;
            }
            DnsName target;
            dns_wire_name_read(rr.rdata + at, len, target);
            if (!dns_name_under(target, z.origin)) {
                continue;
            }
            dns_add_addresses(z, plan, target, false, dnssec);
        }
    }

    void dns_plan_referral(const ZoneData& z, DnsPlan& plan, size_t k, bool dnssec) {
        const DnsNode& cut = z.nodes[k];
        const uint8_t* cut_owner = z.name_bytes(cut);
        const DnsName cut_name = z.name(cut);
        plan.aa = false;
        plan.add_set(z, plan.authority, cut_owner, *z.find(cut, dns_type::ns));
        if (dnssec && z.signed_zone) {
            if (const DnsRrset* ds = z.find(cut, dns_type::ds)) {
                dns_add_set_signed(z, plan, plan.authority, cut, cut_owner, *ds, true);
            } else if (z.nsec3) {
                bool m = false;
                int64_t e = dns_nsec3_find(z, cut_name, m);
                if (m) {
                    dns_add_nsec3_node(z, plan, e);
                } else {
                    // opt-out: the closest provable encloser (RFC 5155 §7.2.7)
                    DnsName enc = cut_name, parent;
                    while (dns_name_parent(enc, parent) && dns_name_under(parent, z.origin)) {
                        dns_nsec3_find(z, parent, m);
                        if (m) {
                            dns_nsec3_closest_encloser_proof(z, plan, cut_name, parent);
                            break;
                        }
                        enc = parent;
                    }
                }
            } else if (z.nsec) {
                if (const DnsRrset* nsec = z.find(cut, dns_type::nsec)) {
                    dns_add_set_signed(z, plan, plan.authority, cut, cut_owner, *nsec, true);
                }
            }
        }
        // glue: the NS names' addresses inside the zone; under the cut they are required (RFC 9471)
        for (const DnsRdata d : z.rdata_of(*z.find(cut, dns_type::ns))) {
            size_t len = dns_wire_name_size(d.data(), d.size());
            if (len == 0) {
                continue;
            }
            DnsName target;
            dns_wire_name_read(d.data(), len, target);
            if (dns_name_under(target, z.origin)) {
                dns_add_addresses(z, plan, target, dns_name_under(target, cut_name), false);
            }
        }
    }

    DnsWalk dns_walk(const ZoneData& z, const DnsName& lower, uint16_t qtype) noexcept {
        DnsWalk w;
        // the label starts of the name, from the left
        size_t starts[128];
        size_t count = 0;
        for (size_t i = 0; lower.bytes[i] != 0 && count < 128; i += size_t(lower.bytes[i]) + 1) {
            starts[count++] = i;
        }
        size_t origin_labels = z.origin.labels();
        w.encloser = int64_t(z.apex);
        // a DNAME at the apex (RFC 6672 §2.3 allows it) redirects every name below the origin
        if (count > origin_labels && z.find(z.nodes[z.apex], dns_type::dname)) {
            w.dname = int64_t(z.apex);
            return w;
        }
        // from the label below the origin down to the name itself
        for (size_t depth = origin_labels + 1; depth <= count; ++depth) {
            size_t at = starts[count - depth];
            DnsName suffix;
            copy_bytes(suffix.bytes, lower.bytes + at, lower.size - at);
            suffix.size = uint16_t(lower.size - at);
            int64_t k = z.lookup_lower(suffix, ZoneData::hash_of(suffix));
            if (k < 0) {
                return w;
            }
            w.encloser = k;
            const DnsNode& n = z.nodes[size_t(k)];
            bool is_name = depth == count;
            if (n.cut && !(is_name && qtype == dns_type::ds)) {
                w.cut = k;
                w.exact = is_name;
                return w;
            }
            if (!is_name && z.find(n, dns_type::dname)) {
                w.dname = k;
                return w;
            }
        }
        w.exact = true;
        return w;
    }

    void dns_plan_zone(const ZoneData& z, const DnsRequest& q, const DnsName& qname_in, DnsPlan& plan, bool tcp) {
        const bool dnssec = q.dnssec_ok && z.signed_zone;
        DnsName qname = qname_in;
        DnsName lower = qname;
        dns_name_lower(lower);
        const uint8_t* owner = plan.answer.empty() ? q.qname.bytes : plan.own(qname);   // the question's own case for its own records
        plan.aa = plan.answer.empty() ? true : plan.aa;
        for (int hops = 0;; ++hops) {
            if (hops > DnsMaxHops) {
                plan.rcode = dns_rcode::server_failure;   // a loop of CNAMEs
                plan.answer.clear();
                return;
            }
            DnsWalk w = dns_walk(z, lower, q.qtype);
            if (w.cut >= 0) {
                dns_plan_referral(z, plan, size_t(w.cut), dnssec);
                return;
            }
            if (w.dname >= 0) {
                // RFC 6672 §2.3: the DNAME, then a CNAME made of it, then on to the new name
                const DnsNode& dn = z.nodes[size_t(w.dname)];
                const DnsRrset* d = z.find(dn, dns_type::dname);
                dns_add_set_signed(z, plan, plan.answer, dn, z.name_bytes(dn), *d, dnssec);
                DnsName target;
                size_t tlen = dns_wire_name_size(z.rdata_of(*d)[0].data(), z.rdata_of(*d)[0].size());
                dns_wire_name_read(z.rdata_of(*d)[0].data(), tlen, target);
                // the query name with the DNAME's owner replaced by its target
                size_t head = size_t(qname.size) - dn.name_size;
                DnsName synth;
                if (head + target.size > DnsMaxName) {
                    plan.rcode = 6;   // YXDOMAIN (RFC 6672 §2.2)
                    return;
                }
                copy_bytes(synth.bytes, qname.bytes, head);
                copy_bytes(synth.bytes + head, target.bytes, target.size);
                synth.size = uint16_t(head + target.size);
                DnsBytes cname(synth.bytes, synth.bytes + synth.size);
                const DnsBytes* stored = plan.own(std::move(cname));
                plan.answer.push_back(DnsRr{owner, dns_type::cname, d->ttl, stored->data(), uint16_t(stored->size()), false, plan.next_rrset++});
                qname = synth;
                lower = synth;
                dns_name_lower(lower);
                owner = plan.own(qname);
                if (!dns_name_under(lower, z.origin)) {
                    plan.chase = true;
                    plan.chase_target = qname;
                    return;
                }
                continue;
            }
            if (w.exact) {
                const DnsNode& n = z.nodes[size_t(w.encloser)];
                if (q.qtype == dns_type::any) {
                    // RFC 8482: one RRset over UDP (the smallest), every one over a stream
                    const DnsRrset* pick = nullptr;
                    size_t best = SIZE_MAX;
                    for (const auto& s : z.sets_of(n)) {
                        if (s.type == dns_type::rrsig) {
                            continue;
                        }
                        size_t weight = 0;
                        for (const DnsRdata d : z.rdata_of(s)) {
                            weight += d.size();
                        }
                        if (tcp) {
                            dns_add_set_signed(z, plan, plan.answer, n, owner, s, dnssec);
                        } else if (weight < best) {
                            best = weight;
                            pick = &s;
                        }
                    }
                    if (pick) {
                        dns_add_set_signed(z, plan, plan.answer, n, owner, *pick, dnssec);
                    }
                    if (!plan.answer.empty()) {
                        dns_additional_for(z, plan, plan.answer, dnssec);
                        return;
                    }
                } else if (const DnsRrset* s = z.find(n, q.qtype)) {
                    dns_add_set_signed(z, plan, plan.answer, n, owner, *s, dnssec);
                    dns_additional_for(z, plan, plan.answer, dnssec);
                    return;
                } else if (const DnsRrset* c = z.find(n, dns_type::cname); c && q.qtype != dns_type::cname) {
                    dns_add_set_signed(z, plan, plan.answer, n, owner, *c, dnssec);
                    DnsName target;
                    size_t tlen = dns_wire_name_size(z.rdata_of(*c)[0].data(), z.rdata_of(*c)[0].size());
                    dns_wire_name_read(z.rdata_of(*c)[0].data(), tlen, target);
                    qname = target;
                    lower = target;
                    dns_name_lower(lower);
                    owner = plan.own(target);
                    if (!dns_name_under(lower, z.origin)) {
                        plan.chase = true;
                        plan.chase_target = target;
                        return;
                    }
                    continue;
                }
                // NODATA (RFC 2308 §2.2), at the end of a chain too: the
                // chain in the answer section, the SOA in the authority
                dns_add_soa(z, plan, dnssec);
                if (dnssec) {
                    if (z.nsec3) {
                        bool m = false;
                        const DnsName n_name = z.name(n);
                        int64_t e = dns_nsec3_find(z, n_name, m);
                        if (m) {
                            dns_add_nsec3_node(z, plan, e);
                        } else if (q.qtype == dns_type::ds) {
                            DnsName enc = n_name, parent;
                            while (dns_name_parent(enc, parent) && dns_name_under(parent, z.origin)) {
                                dns_nsec3_find(z, parent, m);
                                if (m) {
                                    dns_nsec3_closest_encloser_proof(z, plan, n_name, parent);
                                    break;
                                }
                                enc = parent;
                            }
                        }
                    } else if (const DnsRrset* nsec = z.find(n, dns_type::nsec)) {
                        dns_add_set_signed(z, plan, plan.authority, n, z.name_bytes(n), *nsec, true, dns_negative_ttl(z));
                    } else if (z.nsec) {
                        dns_add_nsec_for(z, plan, z.name(n));   // an empty non-terminal: the NSEC that covers it
                    }
                }
                return;
            }
            // no such name: a wildcard of the closest encloser (RFC 4592 §3.3.1)
            const DnsNode& encloser = z.nodes[size_t(w.encloser)];
            const DnsName encloser_name = z.name(encloser);
            DnsName star, star_label;
            dns_name_from_text("*", star_label);
            int64_t wk = -1;
            if (dns_name_join(star_label, encloser_name, star)) {
                wk = z.lookup(star);
            }
            if (wk >= 0) {
                const DnsNode& wn = z.nodes[size_t(wk)];
                // the proof that the name itself does not exist (RFC 4035 §3.1.3.3, RFC 5155 §7.2.6)
                auto no_name_proof = [&] {
                    if (!dnssec) {
                        return;
                    }
                    if (z.nsec3) {
                        bool m = false;
                        DnsName next = lower, parent;
                        while (dns_name_parent(next, parent) && parent.size > encloser_name.size) {
                            next = parent;
                        }
                        dns_add_nsec3_node(z, plan, dns_nsec3_find(z, next, m));
                    } else {
                        dns_add_nsec_for(z, plan, lower);
                    }
                };
                if (q.qtype == dns_type::any) {
                    // the wildcard's sets as the name's own (RFC 4592 §3.3.1): RFC 8482's one over UDP, every one over a stream
                    const size_t before = plan.answer.size();
                    const DnsRrset* pick = nullptr;
                    size_t best = SIZE_MAX;
                    for (const auto& ws : z.sets_of(wn)) {
                        if (ws.type == dns_type::rrsig || ws.type == dns_type::nsec) {
                            continue;
                        }
                        size_t weight = 0;
                        for (const DnsRdata d : z.rdata_of(ws)) {
                            weight += d.size();
                        }
                        if (tcp) {
                            dns_add_set_signed(z, plan, plan.answer, wn, owner, ws, dnssec);
                        } else if (weight < best) {
                            best = weight;
                            pick = &ws;
                        }
                    }
                    if (pick) {
                        dns_add_set_signed(z, plan, plan.answer, wn, owner, *pick, dnssec);
                    }
                    if (plan.answer.size() > before) {
                        no_name_proof();
                        dns_additional_for(z, plan, plan.answer, dnssec);
                        return;
                    }
                }
                const DnsRrset* s = q.qtype == dns_type::any ? nullptr : z.find(wn, q.qtype);
                const DnsRrset* c = z.find(wn, dns_type::cname);
                if (s || (c && q.qtype != dns_type::cname)) {
                    const DnsRrset* use = s ? s : c;
                    dns_add_set_signed(z, plan, plan.answer, wn, owner, *use, dnssec);
                    no_name_proof();
                    if (s) {
                        dns_additional_for(z, plan, plan.answer, dnssec);
                        return;
                    }
                    DnsName target;
                    size_t tlen = dns_wire_name_size(z.rdata_of(*c)[0].data(), z.rdata_of(*c)[0].size());
                    dns_wire_name_read(z.rdata_of(*c)[0].data(), tlen, target);
                    qname = target;
                    lower = target;
                    dns_name_lower(lower);
                    owner = plan.own(target);
                    if (!dns_name_under(lower, z.origin)) {
                        plan.chase = true;
                        plan.chase_target = target;
                        return;
                    }
                    continue;
                }
                // the wildcard has no data of the type: NODATA (RFC 4035 §3.1.3.4, RFC 5155 §7.2.5),
                // at the end of a chain too (RFC 2308 §2.2)
                dns_add_soa(z, plan, dnssec);
                if (dnssec) {
                    if (z.nsec3) {
                        dns_nsec3_closest_encloser_proof(z, plan, lower, encloser_name);
                        bool m = false;
                        dns_add_nsec3_node(z, plan, dns_nsec3_find(z, z.name(wn), m));
                    } else {
                        dns_add_nsec_for(z, plan, lower);
                        if (const DnsRrset* nsec = z.find(wn, dns_type::nsec)) {
                            dns_add_set_signed(z, plan, plan.authority, wn, z.name_bytes(wn), *nsec, true, dns_negative_ttl(z));
                        }
                    }
                }
                return;
            }
            // NXDOMAIN (RFC 2308 §2.1); at the end of a chain the chain stays, the rcode says it
            plan.rcode = dns_rcode::name_error;
            dns_add_soa(z, plan, dnssec);
            if (dnssec) {
                if (z.nsec3) {
                    dns_nsec3_closest_encloser_proof(z, plan, lower, encloser_name);
                    bool m = false;
                    dns_add_nsec3_node(z, plan, dns_nsec3_find(z, star, m));
                } else {
                    dns_add_nsec_for(z, plan, lower);
                    dns_add_nsec_for(z, plan, star);
                }
            }
            return;
        }
    }

    size_t dns_opt_size(const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o) noexcept {
        size_t n = 11;
        if (o.cookie && q.cookie) {
            n += 4 + 8 + 16;
        }
        if (q.nsid && o.nsid && !o.nsid->empty()) {
            n += 4 + o.nsid->size();
        }
        if (o.echo_ecs && q.ecs) {
            n += 4 + 4 + (size_t(q.ecs_source) + 7) / 8;
        }
        if (q.keepalive && o.keepalive_100ms) {
            n += 6;
        }
        if (plan.ede != dns_ede::none) {
            n += 4 + 2 + dns_ede_text_size(plan.ede_text);
        }
        return n;
    }

    bool dns_write_opt(DnsWriter& w, uint8_t* buf, const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o, uint16_t payload, size_t pad_to, size_t base) noexcept {
        int ext = plan.rcode >> 4;
        uint32_t ttl = uint32_t(ext) << 24 | (q.dnssec_ok ? 0x8000u : 0u);
        if (!(w.u8(0) && w.u16(dns_type::opt) && w.u16(payload) && w.u32(ttl) && w.u16(0))) {
            return false;
        }
        size_t rdata = w.size();
        if (o.cookie && q.cookie && o.cookie_key) {
            uint8_t sc[16];
            dns_server_cookie(q.client_cookie, o.now, q.client.address(), o.cookie_key, sc);
            w.u16(dns_opt::cookie);
            w.u16(24);
            w.bytes(q.client_cookie, 8);
            w.bytes(sc, 16);
        }
        if (q.nsid && o.nsid && !o.nsid->empty()) {
            w.u16(dns_opt::nsid);
            w.u16(uint16_t(o.nsid->size()));
            w.bytes(o.nsid->data(), o.nsid->size());
        }
        if (o.echo_ecs && q.ecs) {
            size_t bytes = (size_t(q.ecs_source) + 7) / 8;
            w.u16(dns_opt::ecs);
            w.u16(uint16_t(4 + bytes));
            w.u16(q.ecs_family);
            w.u8(q.ecs_source);
            w.u8(o.ecs_scope);
            w.bytes(q.ecs_address, bytes);
        }
        if (q.keepalive && o.keepalive_100ms) {
            w.u16(dns_opt::keepalive);
            w.u16(2);
            w.u16(o.keepalive_100ms);
        }
        if (plan.ede != dns_ede::none) {
            size_t tl = dns_ede_text_size(plan.ede_text);
            w.u16(dns_opt::ede);
            w.u16(uint16_t(2 + tl));
            w.u16(plan.ede);
            w.bytes(plan.ede_text.data(), tl);
        }
        if (pad_to) {
            size_t after = base + w.size() + 4;   // the whole message's size with the option's code and length
            size_t pad = (pad_to - after % pad_to) % pad_to;
            if (!w.u16(dns_opt::padding) || !w.u16(uint16_t(pad))) {
                return false;
            }
            static const uint8_t zeros[DnsResponsePadBlock] = {};
            if (!w.bytes(zeros, pad)) {
                return false;
            }
        }
        if (!w.ok()) {
            return false;
        }
        size_t len = w.size() - rdata;
        buf[rdata - 2] = uint8_t(len >> 8);
        buf[rdata - 1] = uint8_t(len);
        return true;
    }

    size_t dns_write_response(const DnsRequest& q, const DnsPlan& plan, const DnsResponseOptions& o, uint8_t* buf, size_t cap) noexcept {
        if (plan.drop) {
            return 0;
        }
        size_t limit = cap < 65535 ? cap : 65535;   // a message's length is 16 bits, over a stream too
        uint16_t payload = o.udp_payload < 512 ? 512 : o.udp_payload;
        if (o.udp) {
            size_t client = q.edns ? q.payload : 512;
            limit = client < payload ? client : payload;
            if (limit > cap) {
                limit = cap;
            }
        }
        const size_t opt = q.edns ? dns_opt_size(q, plan, o) : 0;
        const size_t pad_to = (q.edns && q.padded && o.encrypted) ? DnsResponsePadBlock : 0;
        const size_t body_limit = limit > opt + (pad_to ? pad_to : 0) ? limit - opt - (pad_to ? pad_to : 0) : DnsHeaderSize;
        DnsWriter w(buf, limit);
        DnsHeader h;
        h.id = q.header.id;
        h.flags = uint16_t(DnsFlagResponse | (q.header.flags & (0x7800 | DnsFlagRecursionDesired | DnsFlagCd)));
        if (plan.aa) {
            h.flags |= DnsFlagAuthoritative;
        }
        if (o.recursion_available) {
            h.flags |= DnsFlagRecursionAvailable;
        }
        if (plan.ad) {
            h.flags |= DnsFlagAd;
        }
        h.flags = uint16_t(h.flags | (plan.rcode & 0xF));
        h.questions = q.has_question ? 1 : 0;
        if (!w.header(h)) {
            return 0;
        }
        if (q.has_question) {
            w.question(q.qname, q.qtype, q.qclass, false);
        }
        size_t after_question = w.size();
        bool truncated = plan.tc;
        // the answer and the authority whole, or TC
        auto section = [&](const std::vector<DnsRr>& rrs, uint16_t& count) {
            for (const auto& rr : rrs) {
                if (!dns_write_rr(w, rr) || w.size() > body_limit) {
                    return false;
                }
                ++count;
            }
            return true;
        };
        if (!truncated && !(section(plan.answer, h.answers) && section(plan.authority, h.authorities))) {
            truncated = true;
        }
        if (!truncated) {
            // the additional RRsets while they fit; required glue that does not: TC
            size_t i = 0;
            while (i < plan.additional.size()) {
                size_t j = i;
                size_t before = w.size();
                uint16_t written = 0;
                bool fits = true;
                while (j < plan.additional.size() && plan.additional[j].rrset == plan.additional[i].rrset) {
                    if (fits && (!dns_write_rr(w, plan.additional[j]) || w.size() > body_limit)) {
                        fits = false;
                    }
                    if (fits) {
                        ++written;
                    }
                    ++j;
                }
                if (!fits) {
                    w.truncate(before);
                    if (plan.additional[i].required) {
                        truncated = true;
                        break;
                    }
                } else {
                    h.additionals = uint16_t(h.additionals + written);
                }
                i = j;
            }
        }
        if (truncated) {
            w.truncate(after_question);
            h.answers = h.authorities = h.additionals = 0;
            h.flags |= DnsFlagTruncated;
        }
        if (q.edns) {
            // the OPT's room was kept out of body_limit, the padding's block too
            if (!dns_write_opt(w, buf, q, plan, o, payload, pad_to)) {
                return 0;
            }
            ++h.additionals;
        }
        w.set_header(h);
        return w.ok() ? w.size() : 0;
    }

    size_t dns_write_error(const DnsRequest& q, int rcode, const DnsResponseOptions& o, uint8_t* buf, size_t cap, uint16_t ede, std::string_view text) noexcept {
        DnsPlan plan;
        plan.rcode = rcode;
        plan.ede = ede;
        plan.ede_text = std::string(text.substr(0, dns_ede_text_size(text)));   // what is sent, no more
        return dns_write_response(q, plan, o, buf, cap);
    }

    dns::answer dns_answer_of(const uint8_t* m, size_t n) {
        dns::answer a;
        DnsReader r(m, n);
        DnsHeader h;
        if (!r.header(h)) {
            a.rcode = dns::servfail;
            return a;
        }
        int rcode = h.rcode();
        for (size_t i = 0; i < h.questions; ++i) {
            DnsName qn;
            uint16_t t = 0, c = 0;
            if (!r.question(qn, t, c)) {
                a.rcode = dns::servfail;
                return a;
            }
        }
        DnsReader::Record rec;
        DnsBytes data;
        const size_t total = size_t(h.answers) + h.authorities + h.additionals;
        for (size_t i = 0; i < total; ++i) {
            if (!r.record(rec)) {
                break;
            }
            if (rec.type == dns_type::opt) {
                rcode |= int(rec.ttl >> 24) << 4;
                continue;
            }
            if (rec.type == dns_type::tsig) {
                continue;
            }
            if (!dns_rdata_from_message(r, rec, data)) {
                data.assign(m + rec.rdata, m + rec.rdata + rec.length);
            }
            dns::record x = dns_record_of(rec.name, rec.type, rec.ttl, data.data(), data.size());
            if (i < h.answers) {
                a.answers.push_back(std::move(x));
            } else if (i < size_t(h.answers) + h.authorities) {
                a.authority.push_back(std::move(x));
            } else {
                a.additional.push_back(std::move(x));
            }
        }
        a.rcode = dns::rcode(rcode);
        return a;
    }

    bool dns_plan_of(const dns::answer& a, DnsPlan& plan, std::string& error) {
        plan.rcode = int(a.rcode) < 0 ? 0 : int(a.rcode);
        plan.drop = a.rcode == dns::drop;
        const vector<dns::record>* sections[3] = {&a.answers, &a.authority, &a.additional};
        std::vector<DnsRr>* targets[3] = {&plan.answer, &plan.authority, &plan.additional};
        for (int s = 0; s < 3; ++s) {
            for (size_t k = 0; k < sections[s]->size(); ++k) {
                const dns::record& r = (*sections[s])[k];
                DnsName owner;
                DnsBytes data;
                std::string why;
                if (!dns_record_wire(r, DnsName(), owner, data, why)) {
                    static const char* names[3] = {"answers", "authority", "additional"};
                    error = std::string(names[s]) + " " + std::to_string(k) + ": " + why;
                    return false;
                }
                const uint8_t* o = plan.own(owner);
                const DnsBytes* d = plan.own(std::move(data));
                targets[s]->push_back(DnsRr{o, uint16_t(r.type), r.ttl, d->data(), uint16_t(d->size()), false, plan.next_rrset++});
            }
        }
        return true;
    }
}

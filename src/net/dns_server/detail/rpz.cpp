//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/rpz.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/rpz.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::net::detail {
    optional<ip_network> ns_rpz_network(const DnsName& owner, const DnsName& below) {
        // the labels of owner before `below` (which ends with the trigger's label)
        std::vector<std::string> labels;
        size_t i = 0;
        size_t stop = owner.size - below.size;
        while (i < stop && owner.bytes[i] != 0) {
            labels.emplace_back(reinterpret_cast<const char*>(owner.bytes + i + 1), owner.bytes[i]);
            i += size_t(owner.bytes[i]) + 1;
        }
        if (labels.size() < 2) {
            return nullopt;
        }
        uint64_t bits = 0;
        if (!dns_number(labels[0], 128, bits)) {
            return nullopt;
        }
        std::string text;
        // IPv4: four decimal labels of at most 255; five labels of an IPv6
        // trigger ("128.1.zz.db8.2001") are read as IPv6
        bool v4 = labels.size() == 5;
        for (size_t k = 1; v4 && k < 5; ++k) {
            uint64_t octet = 0;
            v4 = dns_number(labels[k], 255, octet);
        }
        if (v4) {
            for (size_t k = 4; k >= 1; --k) {
                text += labels[k];
                if (k > 1) {
                    text += '.';
                }
            }
        } else {
            for (size_t k = labels.size() - 1; k >= 1; --k) {
                text += labels[k] == "zz" ? std::string() : labels[k];
                if (k > 1) {
                    text += ':';
                }
            }
            if (!text.empty() && text.front() == ':') {
                text.insert(text.begin(), ':');   // zz first: "::1"
            }
            if (!text.empty() && text.back() == ':' && !(text.size() >= 2 && text[text.size() - 2] == ':')) {
                text += ':';   // zz last: "2001:db8::"
            }
        }
        auto a = ip_address::parse(string(std::string_view(text)));
        if (!a || (a->is_v4() && bits > 32)) {
            return nullopt;
        }
        try {
            return ip_network(*a, int(bits));
        } catch (...) {
            return nullopt;
        }
    }

    tracked_ptr<NsRpzIndex> ns_rpz_index(const NsView& v) {
        const tracked_ptr<ZoneData>& z = ZoneAccess::data(v.zone);
        {
            std::lock_guard g(v.meta->m);
            if (v.meta->rpz && v.meta->rpz->zone == z) {
                return v.meta->rpz;
            }
        }
        tracked_ptr<NsRpzIndex> idx = make_tracked<NsRpzIndex>();
        idx->zone = z;
        DnsName client_label, ip_label, client_below, ip_below;
        dns_name_from_text("rpz-client-ip", client_label);
        dns_name_from_text("rpz-ip", ip_label);
        dns_name_join(client_label, z->origin, client_below);
        dns_name_join(ip_label, z->origin, ip_below);
        for (size_t k = 0; k < z->nodes.size(); ++k) {
            const DnsNode& n = z->nodes[k];
            if (n.empty()) {
                continue;
            }
            const DnsName name = z->name(n);
            if (dns_name_under(name, client_below) && !(name == client_below)) {
                if (auto net = ns_rpz_network(name, client_below)) {
                    idx->client_ip.insert_or_assign(*net, uint32_t(k));
                    idx->has_client_ip = true;
                }
            } else if (dns_name_under(name, ip_below) && !(name == ip_below)) {
                if (auto net = ns_rpz_network(name, ip_below)) {
                    idx->response_ip.insert_or_assign(*net, uint32_t(k));
                    idx->has_response_ip = true;
                }
            }
        }
        std::lock_guard g(v.meta->m);
        v.meta->rpz = idx;
        return idx;
    }

    bool ns_is_policy(const NsSettings& cfg, const DnsName& lower_origin) noexcept {
        for (const auto& p : cfg.policy_zones) {
            if (p == lower_origin) {
                return true;
            }
        }
        return false;
    }

    NsRpzAction ns_rpz_plan(const ZoneData& z, const DnsNode& n, const DnsRequest& q, DnsPlan& plan) {
        plan.ede = dns_ede::blocked;
        plan.ede_text = "rpz " + std::string(dns_name_string(z.origin).as_string_view());
        if (const DnsRrset* c = z.find(n, dns_type::cname)) {
            const DnsRdata d = z.rdata_of(*c)[0];
            DnsName target;
            dns_wire_name_read(d.data(), dns_wire_name_size(d.data(), d.size()), target);
            dns_name_lower(target);
            std::string t;
            dns_name_text(target, t);
            if (t == ".") {
                plan.rcode = dns_rcode::name_error;
                return NsRpzAction::answered;
            }
            if (t == "*.") {
                return NsRpzAction::answered;   // NODATA
            }
            if (t == "rpz-passthru.") {
                return NsRpzAction::passthru;
            }
            if (t == "rpz-drop.") {
                return NsRpzAction::drop;
            }
            if (t == "rpz-tcp-only.") {
                return NsRpzAction::tcp_only;
            }
            plan.add_set(z, plan.answer, q.qname.bytes, *c);   // a CNAME of local data: the client follows it
            return NsRpzAction::answered;
        }
        if (const DnsRrset* s = z.find(n, q.qtype)) {
            plan.add_set(z, plan.answer, q.qname.bytes, *s);
        } else if (q.qtype == dns_type::any) {
            for (const auto& set : z.sets_of(n)) {
                if (set.type != dns_type::rrsig && set.type != dns_type::nsec) {
                    plan.add_set(z, plan.answer, q.qname.bytes, set);
                }
            }
        }
        return NsRpzAction::answered;   // the records of the type, or NODATA
    }

    NsRpzAction ns_rpz_query(NsQueryContext& qc, const NsZoneSet& zones, const DnsRequest& q, DnsPlan& plan) {
        const NsSettings& cfg = *qc.cfg;
        for (const auto& origin : cfg.policy_zones) {
            const NsView* v = zones.exact(origin);
            if (!v || !v->zone) {
                continue;
            }
            const ZoneData& z = *ZoneAccess::data(v->zone);
            tracked_ptr<NsRpzIndex> idx = ns_rpz_index(*v);
            if (idx->has_client_ip) {
                if (const uint32_t* k = idx->client_ip.lookup(q.client.address())) {
                    return ns_rpz_plan(z, z.nodes[*k], q, plan);
                }
            }
            // QNAME: the name under the origin, then the wildcards of its ancestors
            DnsName under;
            if (dns_name_join(q.lower, z.origin, under)) {
                if (int64_t k = z.lookup(under); k >= 0 && !z.nodes[size_t(k)].empty()) {
                    return ns_rpz_plan(z, z.nodes[size_t(k)], q, plan);
                }
            }
            DnsName star_label;
            dns_name_from_text("*", star_label);
            DnsName ancestor = q.lower, parent;
            while (dns_name_parent(ancestor, parent) && !parent.is_root()) {
                DnsName wild, star;
                if (dns_name_join(star_label, parent, wild) && dns_name_join(wild, z.origin, star)) {
                    if (int64_t k = z.lookup(star); k >= 0 && !z.nodes[size_t(k)].empty()) {
                        return ns_rpz_plan(z, z.nodes[size_t(k)], q, plan);
                    }
                }
                ancestor = parent;
            }
            // the query's own name's wildcard (*.qname covers names under it, not qname itself)
        }
        return NsRpzAction::none;
    }

    size_t ns_rpz_response(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t size) {
        const NsSettings& cfg = *qc.cfg;
        if (qc.rpz_passthru || size == 0) {
            return size;
        }
        tracked_ptr<NsZoneSet> zones = qc.st->zones.load(std::memory_order_acquire);
        DnsReader r(out, size);
        DnsHeader h;
        if (!r.header(h) || h.answers == 0) {
            return size;
        }
        for (size_t i = 0; i < h.questions; ++i) {
            DnsName n;
            uint16_t t = 0, c = 0;
            if (!r.question(n, t, c)) {
                return size;
            }
        }
        std::vector<ip_address> addresses;
        DnsReader::Record rec;
        for (size_t i = 0; i < h.answers && r.record(rec); ++i) {
            const uint8_t* p = out + rec.rdata;
            if (rec.type == dns_type::a && rec.length == 4) {
                addresses.push_back(ip_address::v4(p[0], p[1], p[2], p[3]));
            } else if (rec.type == dns_type::aaaa && rec.length == 16) {
                array<uint8_t, 16> b;
                std::memcpy(b.data(), p, 16);
                addresses.push_back(ip_address::v6(b));
            }
        }
        if (addresses.empty()) {
            return size;
        }
        for (const auto& origin : cfg.policy_zones) {
            const NsView* v = zones->exact(origin);
            if (!v || !v->zone) {
                continue;
            }
            tracked_ptr<NsRpzIndex> idx = ns_rpz_index(*v);
            if (!idx->has_response_ip) {
                continue;
            }
            const ZoneData& z = *ZoneAccess::data(v->zone);
            for (const auto& a : addresses) {
                if (const uint32_t* k = idx->response_ip.lookup(a)) {
                    DnsPlan plan;
                    NsRpzAction act = ns_rpz_plan(z, z.nodes[*k], q, plan);
                    switch (act) {
                        case NsRpzAction::passthru:
                            return size;
                        case NsRpzAction::drop:
                            return 0;
                        case NsRpzAction::tcp_only:
                            if (q.transport != uint8_t(dns::transport::udp)) {
                                return size;
                            }
                            plan.tc = true;
                            break;
                        default:
                            break;
                    }
                    qc.st->counters.blocked.add();
                    return dns_write_response(q, plan, qc.options, out, cap);
                }
            }
        }
        return size;
    }

    int ns_rpz_apply(NsQueryContext& qc, const NsZoneSet& zones, DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        DnsPlan& plan = ns_scratch_plan();
        switch (ns_rpz_query(qc, zones, q, plan)) {
            case NsRpzAction::none:
                return -1;
            case NsRpzAction::passthru:
                qc.rpz_passthru = true;
                return -1;
            case NsRpzAction::drop:
                qc.st->counters.blocked.add();
                return 0;
            case NsRpzAction::tcp_only:
                if (q.transport != uint8_t(dns::transport::udp)) {
                    return -1;
                }
                plan.answer.clear();
                plan.tc = true;
                break;
            case NsRpzAction::answered:
                break;
        }
        qc.st->counters.blocked.add();
        qc.rpz_passthru = true;   // the policy's own answer is not checked again by response IP
        size = ns_after(qc, q, out, cap, dns_write_response(q, plan, qc.options, out, cap));
        qc.rpz_passthru = false;
        return size ? 1 : 0;
    }
}

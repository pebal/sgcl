//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/iterative.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/dns_server/detail/iterative.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    expected<vector<endpoint>, io::error> ns_root_hints(const vector<dns::server>& given) {
        vector<endpoint> out;
        if (given.empty()) {
            for (const char* a : NsRootHints) {
                if (auto ip = ip_address::parse(string(a))) {
                    out.push_back(endpoint(*ip, 53));
                }
            }
            return out;
        }
        for (const auto& s : given) {
            auto spec = dns_server_spec(s.address);
            if (!spec) {
                return unexpected(spec.error());
            }
            if (!spec->address.is_valid()) {
                return unexpected(net_error(errc::invalid_address, "root hints", s.address));
            }
            out.push_back(spec->address);
        }
        return out;
    }

    NsIterStep ns_iter_classify(const uint8_t* m, size_t n, const DnsName& asked_lower, uint16_t qtype, const DnsName& zone) {
        NsIterStep s;
        DnsReader r(m, n);
        DnsHeader h;
        DnsName qn;
        uint16_t qt = 0, qc = 0;
        if (!r.header(h) || h.questions != 1 || !r.question(qn, qt, qc)) {
            return s;
        }
        s.rcode = h.rcode();
        if (s.rcode != 0 && s.rcode != dns_rcode::name_error) {
            return s;   // SERVFAIL, REFUSED, NOTIMP: the next server
        }
        const bool aa = (h.flags & DnsFlagAuthoritative) != 0;
        DnsReader::Record rec;
        // the answer: the name's records, or the chain from it
        DnsName current = asked_lower;
        bool has_answer = false;
        std::vector<std::pair<DnsName, DnsName>> cnames;
        for (size_t i = 0; i < h.answers; ++i) {
            if (!r.record(rec)) {
                return s;
            }
            DnsName owner = rec.name;
            dns_name_lower(owner);
            if (rec.type == dns_type::cname && qtype != dns_type::cname) {
                DnsName target;
                if (!dns_read_name_rdata(r, rec, target)) {
                    return s;
                }
                dns_name_lower(target);
                cnames.emplace_back(owner, target);
            } else if (rec.type == qtype || qtype == dns_type::any) {
                has_answer = true;
            }
        }
        for (size_t hop = 0; hop < cnames.size(); ++hop) {
            for (const auto& [from, to] : cnames) {
                if (from == current) {
                    current = to;
                    break;
                }
            }
        }
        const size_t authority_at = r.position();
        if (s.rcode == dns_rcode::name_error || has_answer || !cnames.empty()) {
            s.kind = NsIterStep::answer;
            if (!has_answer && !cnames.empty() && s.rcode == 0) {
                s.cname_out = true;
                s.cname_target = current;
            }
            return s;
        }
        // NODATA (an SOA, AA) or a referral (NS of a zone below the one asked)
        DnsName ns_owner;
        bool soa = false;
        for (size_t i = 0; i < h.authorities; ++i) {
            if (!r.record(rec)) {
                return s;
            }
            DnsName owner = rec.name;
            dns_name_lower(owner);
            if (rec.type == dns_type::soa) {
                soa = true;
            } else if (rec.type == dns_type::ns) {
                // RFC 2181 §5.4.1: a zone strictly under the one asked, at or above the name
                if (!dns_name_under(owner, zone) || owner == zone || !dns_name_under(asked_lower, owner)) {
                    continue;
                }
                if (s.ns.empty()) {
                    ns_owner = owner;
                    s.ns_ttl = rec.ttl;
                } else if (!(owner == ns_owner)) {
                    continue;
                }
                DnsName target;
                if (dns_read_name_rdata(r, rec, target)) {
                    dns_name_lower(target);
                    s.ns.push_back(target);
                }
            }
        }
        (void)authority_at;
        if (!s.ns.empty() && !aa) {
            s.kind = NsIterStep::referral;
            s.zone = ns_owner;
            for (size_t i = 0; i < h.additionals; ++i) {
                if (!r.record(rec)) {
                    break;
                }
                DnsName owner = rec.name;
                dns_name_lower(owner);
                if (!dns_name_under(owner, ns_owner) && !dns_name_under(owner, zone)) {
                    continue;   // glue outside the bailiwick: never taken
                }
                bool listed = false;
                for (const auto& x : s.ns) {
                    listed = listed || x == owner;
                }
                if (!listed) {
                    continue;
                }
                const uint8_t* p = m + rec.rdata;
                if (rec.type == dns_type::a && rec.length == 4) {
                    s.glue.push_back(endpoint(ip_address::v4(p[0], p[1], p[2], p[3]), 53));
                } else if (rec.type == dns_type::aaaa && rec.length == 16) {
                    array<uint8_t, 16> b;
                    std::memcpy(b.data(), p, 16);
                    s.glue.push_back(endpoint(ip_address::v6(b), 53));
                }
            }
            return s;
        }
        if (soa || aa) {
            s.kind = NsIterStep::answer;   // NODATA of the zone
            return s;
        }
        return s;   // a lame answer: the next server
    }

    // rules-lint: ok a few name servers, at most 8 a step; the waits are the step's queries, each read under the resolution's deadline
    // (set_read_deadline in this file's query)
    async::task<NsFetch> ns_iter_ask(tracked_ptr<NsState> st, std::vector<endpoint> servers, DnsName name, uint16_t qtype, bool dnssec_ok, int& budget) noexcept {
        NsFetch out;
        for (size_t i = 0; i < servers.size() && i < 8; ++i) {
            if (budget-- <= 0) {
                out.status = DnsStatus::failed;
                co_return out;
            }
            DnsSettings s;
            s.keep = true;
            s.keep_referrals = true;
            s.no_recursion = true;
            s.dnssec_ok = dnssec_ok;
            s.conf = resolv_conf_cache().get();
            tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(s), st->stop.token());
            const NsExchangeHold hold(*st, ctx);   // close() cancels it at once
            DnsAnswer a = co_await dns_exchange_udp(ctx, servers[i], name, qtype, sgcl::clock::now() + std::chrono::seconds(2));
            if (a.status == DnsStatus::cancelled) {
                out.status = a.status;
                co_return out;
            }
            if (!ctx->kept.empty()) {
                // a referral is kept as `misbehaving` (no answer, no AA), and
                // so are SERVFAIL, REFUSED and NOTIMP: only a message of
                // NOERROR or NXDOMAIN ends the round, the others pass to the
                // zone's next server
                DnsReader r(reinterpret_cast<const uint8_t*>(ctx->kept.data()), ctx->kept.size());
                DnsHeader h;
                if (r.header(h) && (h.rcode() == 0 || h.rcode() == dns_rcode::name_error)) {
                    out.bytes = std::move(ctx->kept);
                    out.status = a.status;
                    co_return out;
                }
            }
        }
        out.status = DnsStatus::failed;
        co_return out;
    }

    async::task<std::vector<endpoint>> ns_iter_addresses(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName name, int depth, int* budget) noexcept {
        // rules-lint: ok a few addresses; the waits are queries each read under the resolution's deadline (set_read_deadline in this file's query)
        std::vector<endpoint> out;
        for (uint16_t t : {dns_type::a, dns_type::aaaa}) {
            // rules-lint: ok NsIterMaxDepth (6) levels: ns_iterate refuses a depth past it at its entry, every level spending the resolution's query budget; the frames are the library's, on the heap, each await a symmetric transfer, so no thread's stack grows with the chain
            NsFetch f = co_await ns_iterate(st, cfg, name, t, false, depth + 1, budget);
            if (f.bytes.empty()) {
                continue;
            }
            const uint8_t* m = reinterpret_cast<const uint8_t*>(f.bytes.data());
            DnsReader r(m, f.bytes.size());
            DnsHeader h;
            DnsName qn;
            uint16_t qt = 0, qc = 0;
            if (!r.header(h) || !r.question(qn, qt, qc)) {
                continue;
            }
            DnsReader::Record rec;
            for (size_t i = 0; i < h.answers && r.record(rec); ++i) {
                const uint8_t* p = m + rec.rdata;
                if (rec.type == dns_type::a && rec.length == 4) {
                    out.push_back(endpoint(ip_address::v4(p[0], p[1], p[2], p[3]), 53));
                } else if (rec.type == dns_type::aaaa && rec.length == 16) {
                    array<uint8_t, 16> b;
                    std::memcpy(b.data(), p, 16);
                    out.push_back(endpoint(ip_address::v6(b), 53));
                }
            }
        }
        co_return out;
    }

    vector<byte> ns_iter_merge(const vector<byte>& first, const vector<byte>& second, const DnsName& qname, uint16_t qtype) {
        std::vector<uint8_t> buf(65535);
        DnsWriter w(buf.data(), buf.size());
        const uint8_t* a = reinterpret_cast<const uint8_t*>(first.data());
        const uint8_t* b = reinterpret_cast<const uint8_t*>(second.data());
        DnsReader ra(a, first.size()), rb(b, second.size());
        DnsHeader ha, hb;
        DnsName n;
        uint16_t t = 0, c = 0;
        if (!ra.header(ha) || !ra.question(n, t, c) || !rb.header(hb) || !rb.question(n, t, c)) {
            return second;
        }
        DnsHeader h;
        h.flags = uint16_t(hb.flags & 0xF);
        h.questions = 1;
        w.header(h);
        w.question(qname, qtype, DnsClassIn, false);
        DnsReader::Record rec;
        DnsBytes data;
        for (size_t i = 0; i < ha.answers && ra.record(rec); ++i) {
            if (dns_rdata_from_message(ra, rec, data) && w.record_begin(rec.name, rec.type, rec.klass, rec.ttl, true) && dns_write_rdata(w, rec.type, data.data(), data.size()) && w.record_end()) {
                ++h.answers;
            }
        }
        for (size_t i = 0; i < size_t(hb.answers) + hb.authorities && rb.record(rec); ++i) {
            if (rec.type == dns_type::opt) {
                continue;
            }
            if (dns_rdata_from_message(rb, rec, data) && w.record_begin(rec.name, rec.type, rec.klass, rec.ttl, true) && dns_write_rdata(w, rec.type, data.data(), data.size()) && w.record_end()) {
                if (i < hb.answers) {
                    ++h.answers;
                } else {
                    ++h.authorities;
                }
            }
        }
        w.set_header(h);
        return vector<byte>(reinterpret_cast<const byte*>(buf.data()), reinterpret_cast<const byte*>(buf.data()) + w.size());
    }

    async::task<NsFetch> ns_iterate(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, DnsName lower, uint16_t qtype, bool dnssec_ok, int depth, int* budget) noexcept {
        NsFetch fail;
        fail.status = DnsStatus::failed;
        if (depth > NsIterMaxDepth || *budget <= 0) {
            co_return fail;
        }
        NsInfra& infra = ns_infra(*st);
        DnsName zone;
        // rules-lint: ok a few addresses; the waits are queries each read under the resolution's deadline (set_read_deadline in this file's query)
        std::vector<endpoint> servers;
        // DS is the parent's (RFC 4035 §3.1.4.1): the closest delegation above the name itself
        DnsName from = lower;
        if (qtype == dns_type::ds) {
            DnsName parent;
            if (dns_name_parent(lower, parent)) {
                from = parent;
            }
        }
        if (!infra.closest(from, zone, servers)) {
            zone = DnsName();
            servers.assign(cfg->roots.begin(), cfg->roots.end());
        }
        std::shuffle(servers.begin(), servers.end(), std::mt19937(uint32_t(dns_random16())));
        bool minimise = qtype != dns_type::ds;
        for (int referral = 0; referral < NsIterMaxReferrals; ++referral) {
            // RFC 9156: one label more than the zone, A asked for it, the name whole at the end
            DnsName ask = lower;
            uint16_t ask_type = qtype;
            if (minimise && lower.labels() > zone.labels() + 1) {
                size_t skip = lower.labels() - zone.labels() - 1;
                size_t at = 0;
                for (size_t k = 0; k < skip; ++k) {
                    at += size_t(lower.bytes[at]) + 1;
                }
                copy_bytes(ask.bytes, lower.bytes + at, lower.size - at);
                ask.size = uint16_t(lower.size - at);
                ask_type = dns_type::a;
            }
            NsFetch f = co_await ns_iter_ask(st, servers, ask, ask_type, dnssec_ok, *budget);
            if (f.bytes.empty()) {
                if (minimise && !(ask == lower)) {
                    minimise = false;   // a minimised question that fails: the name whole (RFC 9156 §3)
                    continue;
                }
                co_return f.status == DnsStatus::cancelled ? f : fail;
            }
            // rules-lint: ok a referral's names and glue; the waits are queries each read under the resolution's deadline (set_read_deadline in this
            // file's query)
            NsIterStep step = ns_iter_classify(reinterpret_cast<const uint8_t*>(f.bytes.data()), f.bytes.size(), ask, ask_type, zone);
            if (step.kind == NsIterStep::fail) {
                if (minimise && !(ask == lower)) {
                    minimise = false;
                    continue;
                }
                co_return fail;
            }
            if (step.kind == NsIterStep::referral) {
                // rules-lint: ok a few addresses
                std::vector<endpoint> next = step.glue;
                for (size_t k = 0; next.empty() && k < step.ns.size() && k < 4; ++k) {
                    // rules-lint: ok NsIterMaxDepth (6) levels: ns_iterate refuses a depth past it at its entry, every level spending the resolution's query budget; the frames are the library's, on the heap, each await a symmetric transfer, so no thread's stack grows with the chain
                    auto addrs = co_await ns_iter_addresses(st, cfg, step.ns[k], depth, budget);
                    next.insert(next.end(), addrs.begin(), addrs.end());
                }
                if (next.empty()) {
                    co_return fail;
                }
                infra.put(step.zone, next, step.ns_ttl);
                zone = step.zone;
                servers = next;
                std::shuffle(servers.begin(), servers.end(), std::mt19937(uint32_t(dns_random16())));
                continue;
            }
            // an answer
            if (!(ask == lower)) {
                // the minimised name exists (or not): NXDOMAIN ends it (RFC 8020), anything else goes a label down
                if (step.rcode == dns_rcode::name_error) {
                    minimise = false;   // asked whole to get the NXDOMAIN of the name itself
                    continue;
                }
                zone = ask;   // the next question one label further down, to the same servers
                continue;
            }
            if (step.cname_out) {
                // rules-lint: ok NsIterMaxDepth (6) levels: ns_iterate refuses a depth past it at its entry, every level spending the resolution's query budget; the frames are the library's, on the heap, each await a symmetric transfer, so no thread's stack grows with the chain
                NsFetch rest = co_await ns_iterate(st, cfg, step.cname_target, qtype, dnssec_ok, depth + 1, budget);
                if (rest.bytes.empty()) {
                    co_return f;   // the chain so far
                }
                rest.bytes = ns_iter_merge(f.bytes, rest.bytes, lower, qtype);
                co_return rest;
            }
            co_return f;
        }
        co_return fail;
    }
}

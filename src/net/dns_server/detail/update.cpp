//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/update.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip_set.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/update.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    auto NsUpdateRecords::rrset(const DnsName& n, uint16_t type) const -> const Rrset* {
        const Owner* o = owner(n);
        if (!o) {
            return nullptr;
        }
        auto it = o->find(type);
        return it == o->end() ? nullptr : &it->second;
    }

    bool NsUpdateRecords::has_other(const DnsName& n) const {
        const Owner* o = owner(n);
        if (!o) {
            return false;
        }
        return o->size() > o->count(dns_type::cname) + o->count(dns_type::rrsig) + o->count(dns_type::nsec);
    }

    void NsUpdateRecords::put(DnsParsedRecord r) {
        Rrset& set = owners[owner_key(r.owner)][r.type];
        std::string key = data_key(r);
        if (auto it = set.find(key); it != set.end()) {
            it->second.ttl = r.ttl;
        } else {
            set.emplace(std::move(key), std::move(r));
        }
    }

    bool NsUpdateRecords::erase_rrset(const std::string& okey, uint16_t type) {
        auto o = owners.find(okey);
        if (o == owners.end() || o->second.erase(type) == 0) {
            return false;
        }
        if (o->second.empty()) {
            owners.erase(o);
        }
        return true;
    }

    bool NsUpdateRecords::erase_record(const DnsParsedRecord& r) {
        auto o = owners.find(owner_key(r.owner));
        if (o == owners.end()) {
            return false;
        }
        auto set = o->second.find(r.type);
        if (set == o->second.end() || set->second.erase(data_key(r)) == 0) {
            return false;
        }
        if (set->second.empty()) {
            o->second.erase(set);
            if (o->second.empty()) {
                owners.erase(o);
            }
        }
        return true;
    }

    auto NsUpdateRecords::records() -> std::vector<DnsParsedRecord> {
        size_t n = 0;
        for (const auto& [okey, o] : owners) {
            for (const auto& [type, set] : o) {
                n += set.size();
            }
        }
        std::vector<DnsParsedRecord> out;
        out.reserve(n);
        for (auto& [okey, o] : owners) {
            for (auto& [type, set] : o) {
                for (auto& [dkey, r] : set) {
                    out.push_back(std::move(r));
                }
            }
        }
        owners.clear();   // the maps' nodes and keys gone before the version is built
        return out;
    }

    namespace {
        // A name's node in a version, -1 for none
        const DnsNode* ns_node(const ZoneData& z, const DnsName& n) noexcept {
            int64_t k = z.lookup(n);
            return k < 0 ? nullptr : &z.nodes[size_t(k)];
        }

        // RFC 2136 §3.2.1: the name owns a record (an empty non-terminal owns none)
        bool ns_in_use(const ZoneData& z, const DnsName& n) noexcept {
            const DnsNode* node = ns_node(z, n);
            return node && !node->empty();
        }

        const DnsRrset* ns_rrset(const ZoneData& z, const DnsName& n, uint16_t type) noexcept {
            const DnsNode* node = ns_node(z, n);
            return node ? z.find(*node, type) : nullptr;
        }

        // The record's place in its RRset of the version, by canonical data; -1 for none
        int64_t ns_record_at(const ZoneData& z, const DnsRrset& s, const DnsParsedRecord& r) {
            DnsBytes want, have;
            dns_rdata_canonical(r.type, r.rdata.data(), r.rdata.size(), want);
            const DnsRdataList data = z.rdata_of(s);
            for (size_t i = 0; i < data.size(); ++i) {
                dns_rdata_canonical(s.type, data[i].data(), data[i].size(), have);
                if (have == want) {
                    return int64_t(i);
                }
            }
            return -1;
        }
    }

    bool ns_update_refused(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        if (q.header.opcode() != 5) {
            size = dns_write_error(q, dns_rcode::not_implemented, qc.options, out, cap);
            return true;
        }
        if (!q.has_question || q.qtype != dns_type::soa) {
            size = dns_write_error(q, dns_rcode::format_error, qc.options, out, cap);
            return true;
        }
        if (!qc.cfg->update_clients.contains(q.client.address())) {
            qc.st->counters.refused.add();
            size = dns_write_error(q, dns_rcode::refused, qc.options, out, cap, dns_ede::prohibited, "UPDATE refused");
            return true;
        }
        return false;
    }

    namespace {
        // A place among the UPDATEs held (NsMaxUpdates), given back at the end
        struct NsUpdateTicket {
            NsState& st;
            bool taken;

            explicit NsUpdateTicket(NsState& s) noexcept
            : st(s), taken(s.updates.fetch_add(1, std::memory_order_acq_rel) < NsMaxUpdates) {
                if (!taken) {
                    st.updates.fetch_sub(1, std::memory_order_acq_rel);
                }
            }

            NsUpdateTicket(const NsUpdateTicket&) = delete;
            NsUpdateTicket& operator=(const NsUpdateTicket&) = delete;

            // In the sweep of an abandoned frame the state may die with
            // it, its count with it (DESIGN 675)
            ~NsUpdateTicket() {
                if (taken && !sgcl::detail::dies_in_sweep(&st)) {
                    st.updates.fetch_sub(1, std::memory_order_acq_rel);
                }
            }
        };
    }

    async::task<size_t> ns_update(tracked_ptr<NsJob> j) noexcept {
        NsState& st = *j->st;
        const NsSettings& cfg = *j->cfg;
        DnsRequest& q = j->q;
        // what needs no zone was checked as the message came (ns_handle:
        // ns_update_refused); here at most NsMaxUpdates wait, past it SERVFAIL
        // at once: the lock's queue never takes the server's jobs
        NsUpdateTicket ticket(st);
        if (!ticket.taken) {
            st.counters.failed.add();
            std::vector<uint8_t>& busy = ns_stream_scratch();
            co_return ns_keep(*j, busy.data(), dns_write_error(q, dns_rcode::server_failure, j->qc.options, busy.data(), busy.size(), dns_ede::other, "too many UPDATEs waiting"));
        }
        // one UPDATE at a time (the task waits for the one before; no worker
        // is held); nothing below waits: the response into this thread's
        // scratch, kept in the job at its own size
        auto turn = co_await st.updating.scoped_lock();
        std::vector<uint8_t>& scratch = ns_stream_scratch();
        uint8_t* out = scratch.data();
        const size_t cap = scratch.size();
        auto answer = [&](int rcode) -> size_t { return dns_write_error(q, rcode, j->qc.options, out, cap); };
        for (int attempt = 0;; ++attempt) {
            // the view and its version, under the server's lock for a moment
            dns::zone base;
            net::ip_set view_clients;
            bool view_everyone = true;
            tracked_ptr<NsZoneMeta> meta;
            {
                std::lock_guard g(st.m);
                tracked_ptr<NsZoneSet> zones = st.zones.load();
                int64_t k = zones->find(q.lower);
                const NsView* v = nullptr;
                if (k >= 0) {
                    for (const auto& view : zones->origins[size_t(k)].views) {
                        if (view.everyone ? !v : view.clients.contains(q.client.address())) {
                            v = &view;
                        }
                    }
                }
                if (!v || !v->zone) {
                    co_return ns_keep(*j, out, answer(dns_rcode::not_auth));
                }
                {
                    std::lock_guard mg(v->meta->m);
                    if (v->meta->secondary) {
                        co_return ns_keep(*j, out, answer(dns_rcode::refused));   // no forwarding to the primary (§6, optional)
                    }
                }
                base = v->zone;
                view_clients = v->clients;
                view_everyone = v->everyone;
                meta = v->meta;
            }
            const ZoneData& z = *ZoneAccess::data(base);
            DnsReader r(q.message, q.size);
            DnsHeader h;
            DnsName qn;
            uint16_t qt = 0, qcl = 0;
            r.header(h);
            r.question(qn, qt, qcl);
            // §3.2 prerequisites (the answer section), against the version's
            // index: a lookup each, nothing of the zone copied
            DnsReader::Record rec;
            DnsBytes data;
            // class IN prerequisites: each (name, type) RRset exactly the records given, compared as sets after
            std::map<std::pair<std::string, uint16_t>, std::pair<DnsName, std::set<std::string>>> value_sets;
            for (size_t i = 0; i < h.answers; ++i) {
                if (!r.record(rec)) {
                    co_return ns_keep(*j, out, answer(dns_rcode::format_error));
                }
                if (rec.ttl != 0) {
                    co_return ns_keep(*j, out, answer(dns_rcode::format_error));
                }
                if (!dns_name_under(rec.name, z.origin)) {
                    co_return ns_keep(*j, out, answer(dns_rcode::not_zone));
                }
                if (rec.klass == DnsClassAny || rec.klass == DnsClassNone) {
                    if (rec.length != 0) {
                        co_return ns_keep(*j, out, answer(dns_rcode::format_error));
                    }
                    bool any = rec.type == dns_type::any;
                    bool exists = any ? ns_in_use(z, rec.name) : ns_rrset(z, rec.name, rec.type) != nullptr;
                    if (rec.klass == DnsClassAny && !exists) {
                        co_return ns_keep(*j, out, answer(any ? dns_rcode::name_error : dns_rcode::nx_rrset));
                    }
                    if (rec.klass == DnsClassNone && exists) {
                        co_return ns_keep(*j, out, answer(any ? dns_rcode::yx_domain : dns_rcode::yx_rrset));
                    }
                } else if (rec.klass == DnsClassIn) {
                    if (!dns_rdata_from_message(r, rec, data)) {
                        co_return ns_keep(*j, out, answer(dns_rcode::format_error));
                    }
                    DnsParsedRecord p;
                    p.owner = rec.name;
                    p.type = rec.type;
                    p.rdata = data;
                    auto& entry = value_sets[{NsUpdateRecords::owner_key(p.owner), p.type}];
                    entry.first = p.owner;
                    entry.second.insert(NsUpdateRecords::data_key(p));
                } else {
                    co_return ns_keep(*j, out, answer(dns_rcode::format_error));
                }
            }
            for (const auto& [key, given] : value_sets) {
                const DnsRrset* have = ns_rrset(z, given.first, key.second);
                if (!have || have->count != given.second.size()) {
                    co_return ns_keep(*j, out, answer(dns_rcode::nx_rrset));
                }
                DnsBytes c;
                for (const DnsRdata d : z.rdata_of(*have)) {
                    dns_rdata_canonical(have->type, d.data(), d.size(), c);
                    if (!given.second.count(std::string(reinterpret_cast<const char*>(c.data()), c.size()))) {
                        co_return ns_keep(*j, out, answer(dns_rcode::nx_rrset));
                    }
                }
            }
            // §3.4.1 prescan (the authority section): every update read and
            // checked first, none kept: the passes after read them again
            // from the message (its bytes, not a parsed copy of each)
            struct Update {
                DnsParsedRecord rr;
                uint16_t klass = 0;
            };
            auto meta_type = [](uint16_t t) { return t == dns_type::any || t == dns_type::axfr || t == dns_type::ixfr || t == 253 || t == 254 || t == dns_type::opt || t == dns_type::tsig; };
            // the next update into u; 0, or the rcode that refuses the message
            auto read_update = [&](Update& u) -> int {
                if (!r.record(rec)) {
                    return dns_rcode::format_error;
                }
                if (!dns_name_under(rec.name, z.origin)) {
                    return dns_rcode::not_zone;
                }
                u.klass = rec.klass;
                u.rr.owner = rec.name;
                u.rr.type = rec.type;
                u.rr.ttl = rec.ttl;
                u.rr.rdata.clear();
                if (rec.klass == DnsClassIn) {
                    if (meta_type(rec.type) || !dns_rdata_from_message(r, rec, u.rr.rdata)) {
                        return dns_rcode::format_error;
                    }
                } else if (rec.klass == DnsClassAny) {
                    if (rec.ttl != 0 || rec.length != 0 || (meta_type(rec.type) && rec.type != dns_type::any)) {
                        return dns_rcode::format_error;
                    }
                } else if (rec.klass == DnsClassNone) {
                    if (rec.ttl != 0 || meta_type(rec.type) || !dns_rdata_from_message(r, rec, u.rr.rdata)) {
                        return dns_rcode::format_error;
                    }
                } else {
                    return dns_rcode::format_error;
                }
                return 0;
            };
            const size_t authority_at = r.position();
            Update u;
            // whether an update changes the version as it is: when none does,
            // none does applied in order either (each leaves the version as it
            // was for the next), and nothing of the zone is copied or built
            bool changes = false;
            for (size_t i = 0; i < h.authorities; ++i) {
                if (int rcode = read_update(u)) {
                    co_return ns_keep(*j, out, answer(rcode));
                }
                if (changes) {
                    continue;
                }
                const bool apex = u.rr.owner == z.origin;
                if (u.klass == DnsClassIn) {
                    if (u.rr.type == dns_type::soa) {
                        changes = apex && u.rr.rdata.size() >= 20 && ns_serial_after(dns_u32(u.rr.rdata.data() + u.rr.rdata.size() - 20), z.serial);
                        continue;
                    }
                    const bool blocked = u.rr.type == dns_type::cname ? [&] {
                        const DnsNode* node = ns_node(z, u.rr.owner);
                        if (!node) {
                            return false;
                        }
                        for (const auto& s : z.sets_of(*node)) {
                            if (s.type != dns_type::cname && s.type != dns_type::rrsig && s.type != dns_type::nsec) {
                                return true;
                            }
                        }
                        return false;
                    }() : ns_rrset(z, u.rr.owner, dns_type::cname) != nullptr;
                    if (blocked) {
                        continue;   // §3.4.2.2: a CNAME beside other data is not made
                    }
                    const DnsRrset* s = ns_rrset(z, u.rr.owner, u.rr.type);
                    const int64_t at = s ? ns_record_at(z, *s, u.rr) : -1;
                    changes = at < 0 || s->ttl != u.rr.ttl || (u.rr.type == dns_type::cname && s->count != 1);
                } else if (u.klass == DnsClassAny) {
                    const DnsNode* node = ns_node(z, u.rr.owner);
                    for (size_t k = 0; node && !changes && k < node->set_count; ++k) {
                        const uint16_t t = z.sets_of(*node)[k].type;
                        changes = (u.rr.type == dns_type::any || t == u.rr.type) && !(apex && (t == dns_type::soa || t == dns_type::ns));
                    }
                } else if (u.rr.type != dns_type::soa) {
                    const DnsRrset* s = ns_rrset(z, u.rr.owner, u.rr.type);
                    changes = s && ns_record_at(z, *s, u.rr) >= 0 && !(apex && u.rr.type == dns_type::ns && s->count <= 1);
                }
            }
            if (!changes) {
                DnsPlan plan;
                co_return ns_keep(*j, out, dns_write_response(q, plan, j->qc.options, out, cap));
            }
            // §3.4.2 the updates, in order, on the version's records by
            // owner, type and data; the server's lock not held
            NsUpdateRecords zone;
            for (const auto& n : z.nodes) {   // the version's records straight into the maps, no list of them first
                if (n.empty()) {
                    continue;
                }
                const DnsName owner = z.name(n);
                for (const auto& s : z.sets_of(n)) {
                    for (const DnsRdata d : z.rdata_of(s)) {
                        DnsParsedRecord x;
                        x.owner = owner;
                        x.type = s.type;
                        x.ttl = s.ttl;
                        x.rdata.assign(d.data(), d.data() + d.size());
                        zone.put(std::move(x));
                    }
                }
            }
            r.seek(authority_at);
            bool changed = false;
            bool soa_set = false;
            for (size_t i = 0; i < h.authorities; ++i) {
                (void)read_update(u);   // read and checked by the prescan
                const bool apex = u.rr.owner == z.origin;
                const std::string okey = NsUpdateRecords::owner_key(u.rr.owner);
                if (u.klass == DnsClassIn) {
                    if (u.rr.type == dns_type::soa) {
                        if (!apex || u.rr.rdata.size() < 20) {
                            continue;
                        }
                        uint32_t serial = dns_u32(u.rr.rdata.data() + u.rr.rdata.size() - 20);
                        if (!ns_serial_after(serial, z.serial)) {
                            continue;   // §3.4.2.2: an SOA of no newer serial is ignored
                        }
                        zone.erase_rrset(okey, dns_type::soa);
                        zone.put(u.rr);
                        soa_set = true;
                        changed = true;
                        continue;
                    }
                    const bool has_cname = zone.rrset_exists(u.rr.owner, dns_type::cname);
                    const bool has_other = zone.has_other(u.rr.owner);
                    if ((u.rr.type == dns_type::cname && has_other) || (u.rr.type != dns_type::cname && has_cname)) {
                        continue;   // §3.4.2.2: a CNAME beside other data is not made
                    }
                    if (u.rr.type == dns_type::cname) {
                        zone.erase_rrset(okey, dns_type::cname);
                    }
                    zone.put(u.rr);   // the same record again: its TTL replaced
                    changed = true;
                } else if (u.klass == DnsClassAny) {
                    const NsUpdateRecords::Owner* o = zone.owner(u.rr.owner);
                    if (!o) {
                        continue;
                    }
                    std::vector<uint16_t> types;
                    if (u.rr.type == dns_type::any) {
                        for (const auto& [t, set] : *o) {
                            types.push_back(t);
                        }
                    } else {
                        types.push_back(u.rr.type);
                    }
                    for (uint16_t t : types) {
                        if (apex && (t == dns_type::soa || t == dns_type::ns)) {
                            continue;   // the apex's SOA and NS stay
                        }
                        changed = zone.erase_rrset(okey, t) || changed;
                    }
                } else {
                    if (u.rr.type == dns_type::soa) {
                        continue;
                    }
                    if (apex && u.rr.type == dns_type::ns) {
                        const NsUpdateRecords::Rrset* ns = zone.rrset(u.rr.owner, dns_type::ns);
                        if (!ns || ns->size() <= 1) {
                            continue;   // the last NS of the apex stays
                        }
                    }
                    changed = zone.erase_record(u.rr) || changed;
                }
            }
            if (changed) {
                std::vector<DnsParsedRecord> records = zone.records();
                if (!soa_set) {
                    for (auto& x : records) {
                        if (x.type == dns_type::soa && x.rdata.size() >= 20) {
                            uint32_t serial = z.serial + 1;
                            uint8_t* p = x.rdata.data() + x.rdata.size() - 20;
                            p[0] = uint8_t(serial >> 24);
                            p[1] = uint8_t(serial >> 16);
                            p[2] = uint8_t(serial >> 8);
                            p[3] = uint8_t(serial);
                        }
                    }
                }
                tracked_ptr<ZoneData> next = make_tracked<ZoneData>();
                std::string why;
                if (!dns_build_zone(z.origin, std::move(records), *next, why, true)) {
                    cfg.report(string("UPDATE of ") + dns_name_string(z.origin) + ": " + string(std::string_view(why)));
                    co_return ns_keep(*j, out, answer(dns_rcode::server_failure));
                }
                dns::zone version = ZoneAccess::make(next);
                // published only over the version it was made of: a put_zone
                // of the program's in between makes the update start again
                bool published = false;
                {
                    std::lock_guard g(st.m);
                    tracked_ptr<NsZoneSet> zones = st.zones.load();
                    if (int64_t k = zones->find(q.lower); k >= 0) {
                        for (const auto& view : zones->origins[size_t(k)].views) {
                            if (view.meta == meta && view.zone == base) {
                                ns_publish_view(st, q.lower, view_clients, view_everyone, version, meta);
                                published = true;
                                break;
                            }
                        }
                    }
                }
                if (!published) {
                    if (attempt < 3) {
                        continue;
                    }
                    co_return ns_keep(*j, out, answer(dns_rcode::server_failure));
                }
                ns_notify_all(j->st, meta, version);
            }
            DnsPlan plan;
            co_return ns_keep(*j, out, dns_write_response(q, plan, j->qc.options, out, cap));
        }
    }
}

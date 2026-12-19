//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/resolver.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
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
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/cache.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    tracked_ptr<NsUpstream> ns_upstream_for(const NsSettings& cfg, const DnsName& lower, size_t* origin_size) noexcept {
        const NsForwardZone* best = nullptr;
        for (const auto& f : cfg.forward_zones) {
            if (dns_name_under(lower, f.origin) && (!best || f.origin.size > best->origin.size)) {
                best = &f;
            }
        }
        if (origin_size) {
            *origin_size = best ? best->origin.size : 0;
        }
        return best ? best->upstream : cfg.forward;
    }

    async::task<NsFetch> ns_ask_upstream(tracked_ptr<NsUpstream> up, DnsName qname, uint16_t qtype, bool dnssec_ok, bool checking_disabled, tracked_ptr<NsState> st,
                                                vector<endpoint> self) noexcept {
        DnsSettings s = up->settings;
        s.dnssec_ok = dnssec_ok;
        s.checking_disabled = checking_disabled;
        s.keep = true;
        if (!s.conf) {
            s.conf = resolv_conf_cache().get();
        }
        tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(s), st->stop.token());
        const NsExchangeHold hold(*st, ctx);   // close() cancels it at once
        const ResolvConf& conf = *ctx->settings.conf;
        const bool given = !ctx->settings.servers.empty();
        // rules-lint: ok one index a configured upstream
        std::vector<size_t> order;
        if (given) {
            for (size_t i = 0; i < ctx->settings.servers.size(); ++i) {
                order.push_back(i);
            }
        } else {
            for (size_t i = 0; i < conf.servers.size(); ++i) {
                bool mine = false;
                for (const auto& e : self) {
                    mine = mine || e == conf.servers[i] ||
                           (e.port() == conf.servers[i].port() && e.address().is_unspecified() && (conf.servers[i].address().is_loopback() || conf.servers[i].address().is_unspecified()));
                }
                if (!mine) {
                    order.push_back(i);
                }
            }
        }
        NsFetch out;
        if (order.empty()) {
            out.status = DnsStatus::failed;
            co_return out;
        }
        int attempts = ctx->settings.attempts > 0 ? ctx->settings.attempts : conf.attempts;
        duration timeout = ctx->settings.timeout > duration::zero() ? ctx->settings.timeout : duration(std::chrono::seconds(conf.timeout));
        for (int round = 0; round < attempts; ++round) {
            const int64_t now = ns_now_nanos();
            bool any_alive = false;
            for (size_t i : order) {
                any_alive = any_alive || i >= up->slots || up->dead_until[i].load(std::memory_order_relaxed) <= now;
            }
            for (size_t i : order) {
                if (round == 0 && any_alive && i < up->slots && up->dead_until[i].load(std::memory_order_relaxed) > now) {
                    continue;   // failed within 30 s: the others first
                }
                time_point deadline = sgcl::clock::now() + timeout;
                DnsAnswer a;
                if (given) {
                    a = co_await dns_exchange(ctx, i, qname, qtype, deadline);
                } else {
                    a = conf.tcp ? co_await dns_exchange_tcp(ctx, conf.servers[i], qname, qtype, deadline) : co_await dns_exchange_udp(ctx, conf.servers[i], qname, qtype, deadline);
                }
                switch (a.status) {
                    case DnsStatus::ok:
                    case DnsStatus::nxdomain:
                    case DnsStatus::nodata:
                        if (i < up->slots) {
                            up->dead_until[i].store(0, std::memory_order_relaxed);
                        }
                        out.bytes = std::move(ctx->kept);
                        out.status = a.status;
                        co_return out;
                    case DnsStatus::cancelled:
                        out.status = DnsStatus::cancelled;
                        co_return out;
                    default:
                        if (i < up->slots) {
                            up->dead_until[i].store(ns_now_nanos() + NsDeadFor, std::memory_order_relaxed);
                        }
                        out.status = a.status;
                }
            }
        }
        co_return out;
    }

    void ns_dns64_embed(const ip_network& prefix, const uint8_t v4[4], uint8_t out[16]) noexcept {
        auto p = prefix.address().bytes();
        const size_t at = size_t(prefix.bits()) / 8;   // 4, 5, 6, 7, 8 or 12: where the IPv4 address starts
        for (size_t i = 0; i < 16; ++i) {
            out[i] = i < at ? p[i] : 0;
        }
        size_t k = 0;
        for (size_t i = at; i < 16 && k < 4; ++i) {
            if (i == 8) {
                continue;   // bits 64-71, the u octet: zero
            }
            out[i] = v4[k++];
        }
    }

    bool ns_dns64_extract(const ip_network& prefix, const uint8_t a[16], uint8_t v4[4]) noexcept {
        auto p = prefix.address().bytes();
        int bits = prefix.bits();
        for (int b = 0; b < bits; ++b) {
            if (((a[b / 8] ^ p[size_t(b / 8)]) >> (7 - b % 8)) & 1) {
                return false;
            }
        }
        size_t at = size_t(bits) / 8;
        size_t k = 0;
        for (size_t i = at; i < 16 && k < 4; ++i) {
            if (i == 8) {
                continue;
            }
            v4[k++] = a[i];
        }
        return true;
    }

    bool ns_dns64_excluded(const uint8_t v4[4], const ip_network& prefix) noexcept {
        if (v4[0] == 0 || v4[0] == 127 || (v4[0] == 169 && v4[1] == 254) || (v4[0] == 255 && v4[1] == 255 && v4[2] == 255 && v4[3] == 255)) {
            return true;
        }
        auto p = prefix.address().bytes();
        bool wkp = prefix.bits() == 96 && p[0] == 0 && p[1] == 0x64 && p[2] == 0xff && p[3] == 0x9b;
        if (wkp) {
            if (v4[0] == 10 || (v4[0] == 172 && (v4[1] & 0xF0) == 16) || (v4[0] == 192 && v4[1] == 168) || (v4[0] == 100 && (v4[1] & 0xC0) == 64)) {
                return true;
            }
        }
        return false;
    }

    bool ns_has_real_aaaa(const NsCacheEntry& e) noexcept {
        DnsReader r(reinterpret_cast<const uint8_t*>(e.message.data()), e.message.size());
        DnsHeader h;
        DnsName n;
        uint16_t t = 0, c = 0;
        if (!r.header(h) || !r.question(n, t, c)) {
            return false;
        }
        DnsReader::Record rec;
        for (size_t i = 0; i < h.answers; ++i) {
            if (!r.record(rec)) {
                return false;
            }
            if (rec.type == dns_type::aaaa && rec.length == 16) {
                const uint8_t* a = r.data() + rec.rdata;
                bool mapped = true;
                for (int k = 0; k < 10; ++k) {
                    mapped = mapped && a[k] == 0;
                }
                mapped = mapped && a[10] == 0xff && a[11] == 0xff;
                if (!mapped) {
                    return true;
                }
            }
        }
        return false;
    }

    bool ns_dns64_plan(const NsCacheEntry& a_entry, const NsCacheEntry& aaaa_entry, const ip_network& prefix, const DnsRequest& q, time_point now, DnsPlan& plan) {
        const uint8_t* m = reinterpret_cast<const uint8_t*>(a_entry.message.data());
        DnsReader r(m, a_entry.message.size());
        DnsHeader h;
        DnsName n;
        uint16_t t = 0, c = 0;
        if (!r.header(h) || !r.question(n, t, c)) {
            return false;
        }
        uint32_t cap = 0xFFFFFFFFu;
        if (aaaa_entry.ttl > 0) {
            uint32_t age = aaaa_entry.age(now);
            cap = aaaa_entry.ttl > age ? aaaa_entry.ttl - age : 0;
        }
        uint32_t age = a_entry.age(now);
        DnsReader::Record rec;
        DnsBytes data;
        bool any = false;
        for (size_t i = 0; i < h.answers; ++i) {
            if (!r.record(rec)) {
                return false;
            }
            uint32_t ttl = rec.ttl > age ? rec.ttl - age : 0;
            if (ttl > cap) {
                ttl = cap;
            }
            if (rec.type == dns_type::a && rec.length == 4) {
                const uint8_t* v4 = m + rec.rdata;
                if (ns_dns64_excluded(v4, prefix)) {
                    continue;
                }
                DnsBytes six(16);
                ns_dns64_embed(prefix, v4, six.data());
                const DnsBytes* d = plan.own(std::move(six));
                const uint8_t* o = (rec.name == q.qname) ? q.qname.bytes : plan.own(rec.name);
                plan.answer.push_back(DnsRr{o, dns_type::aaaa, ttl, d->data(), 16, false, plan.next_rrset});
                any = true;
            } else if (rec.type == dns_type::cname) {
                if (!dns_rdata_from_message(r, rec, data)) {
                    return false;
                }
                const DnsBytes* d = plan.own(data);
                plan.answer.push_back(DnsRr{plan.own(rec.name), rec.type, ttl, d->data(), uint16_t(d->size()), false, plan.next_rrset++});
            }
        }
        ++plan.next_rrset;
        return any;
    }

    bool ns_dns64_ptr_target(const ip_network& prefix, const DnsName& lower, DnsName& target) {
        // the 32 nibbles, lowest first, then "ip6.arpa."
        uint8_t a[16] = {};
        size_t i = 0;
        for (int k = 0; k < 32; ++k) {
            if (lower.bytes[i] != 1) {
                return false;
            }
            char ch = char(lower.bytes[i + 1]);
            uint8_t v;
            if (!dns_hex_value(ch, v)) {
                return false;
            }
            int nibble = 31 - k;
            a[nibble / 2] = uint8_t(a[nibble / 2] | (nibble % 2 == 0 ? v << 4 : v));
            i += 2;
        }
        DnsName suffix;
        dns_name_from_text("ip6.arpa.", suffix);
        if (lower.size - i != suffix.size || std::memcmp(lower.bytes + i, suffix.bytes, suffix.size) != 0) {
            return false;
        }
        uint8_t v4[4];
        if (!ns_dns64_extract(prefix, a, v4)) {
            return false;
        }
        std::string text = std::to_string(v4[3]) + "." + std::to_string(v4[2]) + "." + std::to_string(v4[1]) + "." + std::to_string(v4[0]) + ".in-addr.arpa.";
        return dns_name_from_text(text, target);
    }

    tracked_ptr<NsCacheEntry> ns_cache_get(NsState& st, const NsSettings& cfg, const string& key) {
        auto c = st.cache_of(cfg.cache_size);
        if (!c) {
            return nullptr;
        }
        auto e = c->get(key);
        if (!e || !*e) {
            return nullptr;
        }
        if (st.any_flush()) {
            DnsName lower;
            copy_bytes(lower.bytes, key.data(), key.size() - 4);
            lower.size = uint16_t(key.size() - 4);
            if (st.flushed_since(lower, (*e)->stored)) {
                return nullptr;
            }
        }
        return *e;
    }

    bool ns_resolve_now(NsQueryContext& qc, const tracked_ptr<NsState>& stp, const tracked_ptr<NsSettings>& cfgp, DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        NsState& st = *stp;
        const NsSettings& cfg = *cfgp;
        size_t fz = 0;
        tracked_ptr<NsUpstream> up = ns_upstream_for(cfg, q.lower, &fz);
        if (cfg.local_zones) {
            const NsZoneSet& local = ns_local_zones();
            if (const NsView* v = local.view_for(q.lower, q.client.address())) {
                const ZoneData& z = *ZoneAccess::data(v->zone);
                if (fz == 0 || z.origin.size > fz) {
                    DnsPlan& plan = ns_scratch_plan();
                    dns_plan_zone(z, q, q.qname, plan, q.transport != uint8_t(dns::transport::udp));
                    st.counters.authoritative.add();
                    size = ns_after(qc, q, out, cap, dns_write_response(q, plan, qc.options, out, cap));
                    return true;
                }
            }
        }
        if (!up && !cfg.recursive) {
            return false;   // no upstream and no resolution from the root: the async part answers SERVFAIL
        }
        if (cfg.dns64 && q.qtype == dns_type::ptr) {
            DnsName target;
            if (ns_dns64_ptr_target(*cfg.dns64, q.lower, target)) {
                return false;   // a CNAME and the target's PTR: the async part
            }
        }
        const bool cd = (q.header.flags & DnsFlagCd) != 0;
        const bool want_do = q.dnssec_ok || cfg.validate;
        string key = ns_cache_key(q.lower, q.qtype, want_do, cd);
        tracked_ptr<NsCacheEntry> e = ns_cache_get(st, cfg, key);
        if (!e) {
            return false;
        }
        const time_point now = sgcl::clock::now();
        if (!e->fresh(now)) {
            return false;
        }
        if (cfg.dns64 && q.qtype == dns_type::aaaa && !(q.dnssec_ok && cd) && !e->failure && e->rcode == 0 && !ns_has_real_aaaa(*e)) {
            return false;   // DNS64: the A's answer is needed (cached or not, the async part)
        }
        if (e->failure) {
            st.counters.failed.add();
        } else {
            st.counters.cache_hits.add();
        }
        uint32_t age = e->age(now);
        if (cfg.prefetch && !e->failure && e->ttl >= 10 && age * 10 >= e->ttl * 9) {
            bool expected = false;
            if (e->refreshing.compare_exchange_strong(expected, true)) {
                ns_prefetch(stp, cfgp, up, q.lower, q.qtype, want_do, cd, key);
            }
        }
        size = ns_after(qc, q, out, cap, ns_cache_respond(*e, q, qc.options, now, false, e->ede, e->ede_text.as_string_view(), out, cap));
        return true;
    }

    async::task<expected<vector<byte>, io::error>> ns_fetch_bytes(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName n, uint16_t t) noexcept {
        NsFetch r;
        if (up) {
            r = co_await ns_ask_upstream(up, n, t, true, true, st, vector<endpoint>());
        } else {
            tracked_ptr<array<int, 1>> budget = make_tracked<array<int, 1>>();
            (*budget)[0] = 64;
            r = co_await ns_iterate(st, cfg, n, t, true, 0, budget->data());
        }
        if (r.bytes.empty()) {
            co_return unexpected(net_error(errc::server_failure, "dnssec fetch", dns_name_string(n)));
        }
        co_return r.bytes;
    }

    async::task<tracked_ptr<NsCacheEntry>> ns_fetch(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype,
                                                           bool dnssec_ok, bool cd, string key) noexcept {
        st->counters.forwarded.add();
        vector<endpoint> self;
        {
            std::lock_guard g(st->m);
            self = st->self;
        }
        NsFetch f;
        if (up) {
            f = co_await ns_ask_upstream(up, lower, qtype, dnssec_ok, cfg->validate ? true : cd, st, self);
        } else {
            tracked_ptr<array<int, 1>> budget = make_tracked<array<int, 1>>();
            (*budget)[0] = 64;
            f = co_await ns_iterate(st, cfg, lower, qtype, dnssec_ok, 0, budget->data());
        }
        const time_point now = sgcl::clock::now();
        tracked_ptr<NsCacheEntry> e;
        if (!f.bytes.empty()) {
            e = ns_cache_entry(reinterpret_cast<const uint8_t*>(f.bytes.data()), f.bytes.size(), now, cfg->limits);
        }
        if (!e) {
            uint16_t ede = f.status == DnsStatus::timeout || f.status == DnsStatus::failed ? dns_ede::no_reachable_authority : dns_ede::network_error;
            e = ns_cache_failure(now, ede);
            if (f.status == DnsStatus::cancelled) {
                co_return e;   // the server closing: nothing kept
            }
        } else if (cfg->validate && !cd) {
            auto hook = dns_server_hooks().validate.load(std::memory_order_acquire);
            if (!hook) {
                cfg->report("validate is on but no DNSSEC validator is installed (sgcl/net/dns.h of r2-g18)");
                e = ns_cache_failure(now, dns_ede::dnssec_bogus);
            } else {
                tracked_ptr<DnsValidateRequest> req = make_tracked<DnsValidateRequest>();
                req->qname = lower;
                req->qtype = qtype;
                req->response = f.bytes;
                req->now = int64_t(ns_wall_seconds());
                req->validator = cfg->validator;
                req->fetch = [st, cfg, up](const DnsName& n, uint16_t t) { return ns_fetch_bytes(st, cfg, up, n, t); };
                DnsValidation v = co_await hook(req);
                e->security = uint8_t(v.state + 1);
                if (v.state == DnsValidation::bogus || v.state == DnsValidation::indeterminate) {
                    tracked_ptr<NsCacheEntry> fail = ns_cache_failure(now, v.ede ? v.ede : dns_ede::dnssec_bogus);
                    fail->ede_text = v.reason;
                    e = fail;
                } else if (v.ttl_cap && e->ttl > v.ttl_cap) {
                    e->ttl = v.ttl_cap;
                }
            }
        }
        if (e->failure || e->cacheable) {
            if (auto c = st->cache_of(cfg->cache_size)) {
                if (e->failure) {
                    // a failure does not push out an answer that may still be
                    // served stale (one a flush covers may not)
                    auto old = c->get(key);
                    if (old && *old && !(*old)->failure && cfg->serve_stale > duration::zero() &&
                        !(st->any_flush() && st->flushed_since(lower, (*old)->stored))) {
                        co_return e;
                    }
                }
                c->put(key, e);
            }
        }
        co_return e;
    }

    async::task<tracked_ptr<NsCacheEntry>> ns_entry(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsUpstream> up, DnsName lower, uint16_t qtype,
                                                           bool dnssec_ok, bool cd) noexcept {
        string key = ns_cache_key(lower, qtype, dnssec_ok, cd);
        if (tracked_ptr<NsCacheEntry> e = ns_cache_get(*st, *cfg, key); e && e->fresh(sgcl::clock::now())) {
            co_return e;
        }
        co_return co_await st->flights.run(key, [st, cfg, up, lower, qtype, dnssec_ok, cd, key]() { return ns_fetch(st, cfg, up, lower, qtype, dnssec_ok, cd, key); });
    }

    size_t ns_keep(NsJob& j, const uint8_t* p, size_t n) {
        if (j.qc.tsig_key && n) {
            // a signed request's answer signed back (RFC 8945 §5.3): room for the TSIG kept beside it
            const size_t room = j.qc.tsig_key->name.size + 10 + DnsMaxName + 10 + TsigMaxMac + 6;
            j.out = vector<byte>(n + room);
            sgcl::detail::copy_bytes(j.out.data(), p, n);
            size_t size = n;
            // signed, or never sent unsigned as if it were: a key closed
            // since the request's check answered BADKEY (ns_tsig_answer)
            ns_tsig_answer(j.qc, j.q, reinterpret_cast<uint8_t*>(j.out.data()), n + room, size);
            sgcl::detail::VectorOverwrite::resize(j.out, size);
            return size;
        }
        j.out = vector<byte>(reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + n);
        return n;
    }

    bool ns_take_job(NsState& st, const NsSettings& cfg, const endpoint& from, ip_address& held) {
        if (st.jobs.fetch_add(1, std::memory_order_acq_rel) >= NsMaxJobs) {
            st.jobs.fetch_sub(1, std::memory_order_acq_rel);
            st.counters.failed.add();
            return false;
        }
        if (cfg.max_pending_per_address && cfg.max_pending_per_address < NsMaxJobs) {
            // the asking address's share, checked second: a question the
            // server's bound refuses never touches the table
            const ip_address a = from.address().unmap();
            if (a.is_v4() || a.is_v6()) {
                bool in;
                {
                    std::lock_guard g(st.jobs_m);
                    in = st.job_addresses.enter(a, cfg.max_pending_per_address);
                }
                if (!in) {
                    st.jobs.fetch_sub(1, std::memory_order_acq_rel);
                    st.counters.failed.add();
                    return false;
                }
                held = a;
            }
        }
        return true;
    }

    void ns_give_job(NsState& st, const ip_address& held) noexcept {
        if (held.is_valid()) {
            std::lock_guard g(st.jobs_m);
            st.job_addresses.leave(held);
        }
        st.jobs.fetch_sub(1, std::memory_order_acq_rel);
    }

    tracked_ptr<NsJob> ns_job(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const DnsRequest& q, const NsQueryContext& qc) {
        tracked_ptr<NsJob> j = make_tracked<NsJob>();
        j->in = vector<byte>(reinterpret_cast<const byte*>(q.message), reinterpret_cast<const byte*>(q.message) + q.size);
        j->q = q;
        j->q.message = reinterpret_cast<const uint8_t*>(j->in.data());
        j->qc = qc;
        if (j->qc.options.cookie_key) {
            j->qc.options.cookie_key = j->qc.cookie_key;   // the copy's own key: the caller's (a UDP loop's frame) is reused by its next query
        }
        j->qc.st = st.get();
        j->qc.cfg = cfg.get();
        j->st = st;
        j->cfg = cfg;
        return j;
    }

    async::task<size_t> ns_resolve(tracked_ptr<NsJob> j) noexcept {
        NsState& st = *j->st;
        const NsSettings& cfg = *j->cfg;
        DnsRequest& q = j->q;
        // the response written into this thread's scratch after the last
        // wait and kept in the job at its own size: no buffer of 64 KB held
        // while the upstream is asked
        auto keep = [&](auto write) -> size_t {
            std::vector<uint8_t>& sb = ns_stream_scratch();
            return ns_keep(*j, sb.data(), write(sb.data(), sb.size()));
        };
        tracked_ptr<NsUpstream> up = ns_upstream_for(cfg, q.lower);
        if (!up && !cfg.recursive) {
            // no upstream for the name, and no resolution from the root
            st.counters.failed.add();
            co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, dns_write_error(q, dns_rcode::server_failure, j->qc.options, out, cap, dns_ede::not_supported, "no upstream for the name")); });
        }
        const bool cd = (q.header.flags & DnsFlagCd) != 0;
        const bool want_do = q.dnssec_ok || cfg.validate;
        const time_point started = sgcl::clock::now();
        // DNS64's PTR: a CNAME to the IPv4 address's in-addr.arpa name, then its PTR
        if (cfg.dns64 && q.qtype == dns_type::ptr) {
            DnsName target;
            if (ns_dns64_ptr_target(*cfg.dns64, q.lower, target)) {
                tracked_ptr<NsUpstream> target_up = ns_upstream_for(cfg, target);
                tracked_ptr<NsCacheEntry> e = co_await ns_entry(j->st, j->cfg, target_up ? target_up : up, target, dns_type::ptr, want_do, cd);
                DnsPlan plan;
                DnsBytes cname(target.bytes, target.bytes + target.size);
                const DnsBytes* d = plan.own(std::move(cname));
                plan.answer.push_back(DnsRr{q.qname.bytes, dns_type::cname, 600, d->data(), uint16_t(d->size()), false, plan.next_rrset++});
                if (e && !e->failure) {
                    plan.rcode = e->rcode;
                    const uint8_t* m = reinterpret_cast<const uint8_t*>(e->message.data());
                    DnsReader r(m, e->message.size());
                    DnsHeader h;
                    DnsName n;
                    uint16_t t = 0, c = 0;
                    if (r.header(h) && r.question(n, t, c)) {
                        DnsReader::Record rec;
                        DnsBytes data;
                        uint32_t age = e->age(sgcl::clock::now());
                        for (size_t i = 0; i < h.answers && r.record(rec); ++i) {
                            if (dns_rdata_from_message(r, rec, data)) {
                                const DnsBytes* dd = plan.own(data);
                                plan.answer.push_back(DnsRr{plan.own(rec.name), rec.type, rec.ttl > age ? rec.ttl - age : 0, dd->data(), uint16_t(dd->size()), false, plan.next_rrset++});
                            }
                        }
                    }
                } else {
                    plan.rcode = dns_rcode::server_failure;
                }
                co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, dns_write_response(q, plan, j->qc.options, out, cap)); });
            }
        }
        tracked_ptr<NsCacheEntry> e = co_await ns_entry(j->st, j->cfg, up, q.lower, q.qtype, want_do, cd);
        const time_point now = sgcl::clock::now();
        if (e->failure) {
            // serve-stale (RFC 8767): the expired answer within the window
            if (cfg.serve_stale > duration::zero()) {
                string key = ns_cache_key(q.lower, q.qtype, want_do, cd);
                if (auto c = st.cache_of(cfg.cache_size)) {
                    // never an answer a flush covers (flush_cache), as the fresh read
                    if (auto old = c->get(key); old && *old && !(*old)->failure && !(st.any_flush() && st.flushed_since(q.lower, (*old)->stored))) {
                        const NsCacheEntry& s = **old;
                        uint32_t window = uint32_t(cfg.serve_stale.nanoseconds() / 1000000000);
                        if (s.age(now) < s.ttl + window) {
                            st.counters.stale.add();
                            co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, ns_cache_respond(s, q, j->qc.options, now, true, dns_ede::stale_answer, "", out, cap)); });
                        }
                    }
                }
            }
            st.counters.failed.add();
            co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, ns_cache_respond(*e, q, j->qc.options, now, false, e->ede, e->ede_text.as_string_view(), out, cap)); });
        }
        // DNS64: no AAAA, so AAAA made of the A records (RFC 6147 §5.1)
        if (cfg.dns64 && q.qtype == dns_type::aaaa && !(q.dnssec_ok && cd) && e->rcode == 0 && !ns_has_real_aaaa(*e)) {
            tracked_ptr<NsCacheEntry> a = co_await ns_entry(j->st, j->cfg, up, q.lower, dns_type::a, want_do, cd);
            DnsPlan plan;
            if (a && !a->failure && ns_dns64_plan(*a, *e, *cfg.dns64, q, sgcl::clock::now(), plan)) {
                co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, dns_write_response(q, plan, j->qc.options, out, cap)); });
            }
        }
        (void)started;
        co_return keep([&](uint8_t* out, size_t cap) { return ns_after(j->qc, q, out, cap, ns_cache_respond(*e, q, j->qc.options, now, false, e->ede, e->ede_text.as_string_view(), out, cap)); });
    }
}

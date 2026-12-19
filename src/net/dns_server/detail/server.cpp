//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/server.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/concurrent/cache.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/drbg.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/async/sweep_lock.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/blocklist.h>
#include <src/net/dns_server/detail/cache.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>
#include <sgcl/core/detail/thread.h>   // dies_in_sweep
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <initializer_list>
#include <iostream>
#include <memory>
#include <mutex>
#include <ostream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    DnsServerHooks& dns_server_hooks() noexcept {
        static DnsServerHooks hooks;
        return hooks;
    }

    int64_t NsZoneSet::find(const uint8_t* p, size_t size) const noexcept {
        if (slots.empty()) {
            return -1;
        }
        uint64_t h = hash_bytes(p, size);
        size_t mask = slots.size() - 1;
        for (size_t i = size_t(h) & mask;; i = (i + 1) & mask) {
            uint32_t s = slots[i];
            if (s == 0) {
                return -1;
            }
            const NsOrigin& o = origins[s - 1];
            if (hashes[s - 1] == h && o.origin.size == size && std::memcmp(o.origin.bytes, p, size) == 0) {
                return int64_t(s - 1);
            }
        }
    }

    void NsZoneSet::index() {
        size_t cap = 16;
        while (cap < origins.size() * 2) {
            cap <<= 1;
        }
        slots.assign(cap, 0);
        hashes.resize(origins.size());
        for (size_t k = 0; k < origins.size(); ++k) {
            uint64_t h = hash_bytes(origins[k].origin.bytes, origins[k].origin.size);
            hashes[k] = h;
            for (size_t i = size_t(h) & (cap - 1);; i = (i + 1) & (cap - 1)) {
                if (slots[i] == 0) {
                    slots[i] = uint32_t(k + 1);
                    break;
                }
            }
        }
    }

    auto NsZoneSet::view_for(const DnsName& lower, const ip_address& client) const noexcept -> const NsView* {
        if (origins.empty()) {
            return nullptr;
        }
        for (size_t at = 0;;) {
            int64_t k = find(lower.bytes + at, lower.size - at);
            if (k >= 0) {
                const NsOrigin& o = origins[size_t(k)];
                const NsView* everyone = nullptr;
                for (const auto& v : o.views) {
                    if (v.everyone) {
                        if (!everyone) {
                            everyone = &v;
                        }
                    } else if (v.clients.contains(client)) {
                        return &v;
                    }
                }
                if (everyone) {
                    return everyone;
                }
            }
            if (lower.bytes[at] == 0) {
                return nullptr;
            }
            at += size_t(lower.bytes[at]) + 1;
        }
    }

    auto NsZoneSet::exact(const DnsName& lower) const noexcept -> const NsView* {
        int64_t k = find(lower);
        if (k < 0) {
            return nullptr;
        }
        const NsOrigin& o = origins[size_t(k)];
        for (const auto& v : o.views) {
            if (v.everyone) {
                return &v;
            }
        }
        return o.views.empty() ? nullptr : &o.views[0];
    }

    tracked_ptr<NsZoneSet> ns_make_local_zones() {
        tracked_ptr<NsZoneSet> set = make_tracked<NsZoneSet>();
        auto add = [&](const char* origin, std::initializer_list<const char*> lines) {
            std::string text = "$ORIGIN ";
            text += origin;
            text += "\n@ 10800 SOA localhost. nobody.invalid. 1 3600 1200 604800 10800\n";
            for (const char* l : lines) {
                text += l;
                text += '\n';
            }
            auto z = dns::zone::parse(string(std::string_view(text)));
            if (!z) {
                return;
            }
            NsOrigin o;
            dns_name_from_text(origin, o.origin);
            dns_name_lower(o.origin);
            NsView v;
            v.zone = *z;
            v.meta = make_tracked<NsZoneMeta>();
            o.views.push_back(std::move(v));
            set->origins.push_back(std::move(o));
        };
        add("localhost.", {"@ 10800 A 127.0.0.1", "@ 10800 AAAA ::1", "* 10800 A 127.0.0.1", "* 10800 AAAA ::1"});
        add("invalid.", {});
        add("test.", {});
        add("onion.", {});
        add("home.arpa.", {});
        add("10.in-addr.arpa.", {});
        for (int i = 16; i <= 31; ++i) {
            std::string o = std::to_string(i) + ".172.in-addr.arpa.";
            add(o.c_str(), {});
        }
        for (int i = 64; i <= 127; ++i) {
            std::string o = std::to_string(i) + ".100.in-addr.arpa.";
            add(o.c_str(), {});
        }
        add("168.192.in-addr.arpa.", {});
        add("0.in-addr.arpa.", {});
        add("127.in-addr.arpa.", {"1.0.0 10800 PTR localhost."});
        add("254.169.in-addr.arpa.", {});
        add("2.0.192.in-addr.arpa.", {});
        add("100.51.198.in-addr.arpa.", {});
        add("113.0.203.in-addr.arpa.", {});
        add("255.255.255.255.in-addr.arpa.", {});
        add("0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.ip6.arpa.", {});
        add("1.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.0.ip6.arpa.", {"@ 10800 PTR localhost."});
        add("d.f.ip6.arpa.", {});
        add("8.e.f.ip6.arpa.", {});
        add("9.e.f.ip6.arpa.", {});
        add("a.e.f.ip6.arpa.", {});
        add("b.e.f.ip6.arpa.", {});
        add("8.b.d.0.1.0.0.2.ip6.arpa.", {});
        set->index();
        return set;
    }

    const NsZoneSet& ns_local_zones() {
        static root_ptr<NsZoneSet>* set = new root_ptr<NsZoneSet>(ns_make_local_zones());   // never destroyed
        return **set;
    }

    NsUpstream::NsUpstream(DnsSettings s)
    : settings(std::move(s)) {
        slots = settings.servers.size() > ResolvConf::MaxServers ? settings.servers.size() : ResolvConf::MaxServers;
        dead_until = std::make_unique<std::atomic<int64_t>[]>(slots);
        for (size_t i = 0; i < slots; ++i) {
            dead_until[i].store(0, std::memory_order_relaxed);
        }
    }

    void NsSettings::report(const string& what) const {
        if (on_error) {
            try {
                on_error(what);
            } catch (...) {
            }
        } else {
            std::cerr << "dns server: " << what.as_string_view() << std::endl;
        }
    }

    void NsInfra::put(const DnsName& zone, std::vector<endpoint> servers, uint32_t ttl) {
        if (servers.empty()) {
            return;
        }
        std::lock_guard g(m);
        if (zones.size() > 100000) {
            zones.clear();   // a bound, crude and rare: the next resolutions learn them again
        }
        zones[std::string(reinterpret_cast<const char*>(zone.bytes), zone.size)] = Entry{std::move(servers), sgcl::clock::now() + std::chrono::seconds(ttl ? ttl : 1)};
    }

    bool NsInfra::closest(const DnsName& lower, DnsName& zone, std::vector<endpoint>& servers) {
        std::lock_guard g(m);
        const time_point now = sgcl::clock::now();
        for (size_t at = 0;;) {
            auto it = zones.find(std::string(reinterpret_cast<const char*>(lower.bytes + at), lower.size - at));
            if (it != zones.end() && it->second.until > now) {
                copy_bytes(zone.bytes, lower.bytes + at, lower.size - at);
                zone.size = uint16_t(lower.size - at);
                servers = it->second.servers;
                return true;
            }
            if (lower.bytes[at] == 0) {
                return false;
            }
            at += size_t(lower.bytes[at]) + 1;
        }
    }

    namespace {
        // A name's key in the flushes: its labels from the root, each its
        // length byte and its bytes (the root's key empty): an ancestor's key
        // is a prefix of its descendants' ending at a label, and a name's
        // subtree is the keys that start with its key. `ends` gets where each
        // ancestor's key ends, the root's (0) first; their count returned
        size_t flush_key(const DnsName& lower, char* key, size_t& size, size_t* ends) noexcept {
            size_t starts[DnsMaxName / 2 + 1];
            size_t labels = 0;
            for (size_t at = 0; at < lower.size && lower.bytes[at] != 0; at += size_t(lower.bytes[at]) + 1) {
                starts[labels++] = at;
            }
            size = 0;
            size_t n = 0;
            ends[n++] = 0;
            for (size_t k = labels; k-- > 0;) {
                const size_t len = size_t(lower.bytes[starts[k]]) + 1;
                copy_bytes(key + size, lower.bytes + starts[k], len);
                size += len;
                ends[n++] = size;
            }
            return n;
        }

        constexpr auto FlushKept = std::chrono::hours(48);   // past every TTL the cache keeps

        // flushed_since's lookups, in a frame of their own: the key's buffers
        // cost the common answer (no flush) nothing
        SGCL_NOINLINE bool flushed_after(NsState& st, const DnsName& lower, time_point stored) noexcept {
            char key[DnsMaxName];
            size_t size = 0;
            size_t ends[DnsMaxName / 2 + 2];
            const size_t n = flush_key(lower, key, size, ends);
            std::lock_guard g(st.flush_m);
            for (size_t k = 0; k < n; ++k) {   // the name's ancestors and itself: each a lookup
                auto it = st.flushed.find(std::string_view(key, ends[k]));
                if (it != st.flushed.end() && stored <= it->second) {
                    return true;
                }
            }
            return false;
        }
    }

    bool NsState::flushed_since(const DnsName& lower, time_point stored) noexcept {
        if (stored.time_since_epoch().count() <= flush_floor.load(std::memory_order_acquire)) {
            return true;   // older than a flush dropped after 48 hours, which may have covered it
        }
        if (flushes.load(std::memory_order_acquire) == 0) {
            return false;
        }
        return flushed_after(*this, lower, stored);
    }

    void NsState::flush(const DnsName& lower, time_point now) {
        char key[DnsMaxName];
        size_t size = 0;
        size_t ends[DnsMaxName / 2 + 2];
        flush_key(lower, key, size, ends);
        const std::string_view k(key, size);
        std::lock_guard g(flush_m);
        // those past every TTL, the oldest first
        while (!flushed_order.empty() && now - flushed_order.begin()->first > FlushKept) {
            const time_point::rep at = flushed_order.begin()->first.time_since_epoch().count();
            if (at > flush_floor.load(std::memory_order_relaxed)) {
                flush_floor.store(at, std::memory_order_release);   // what it covered stays covered
            }
            flushed.erase(flushed_order.begin()->second);
            flushed_order.erase(flushed_order.begin());
        }
        // the name's own entry and its subtree's: covered by this flush
        for (auto it = flushed.lower_bound(k); it != flushed.end() && std::string_view(it->first).starts_with(k);) {
            flushed_order.erase(std::pair<time_point, std::string>(it->second, it->first));
            it = flushed.erase(it);
        }
        std::string owned(k);
        flushed_order.emplace(now, owned);
        flushed.emplace(std::move(owned), now);
        flushes.store(flushed.size(), std::memory_order_release);
    }

    NsState::NsState() {
        zones.store(make_tracked<NsZoneSet>());
        blocklist.store(make_tracked<BlocklistData>());
        uint8_t k[32];
        crypto::detail::drbg_fill(k, 32);
        for (int i = 0; i < 8; ++i) {
            cookie.current[0] = cookie.current[0] << 8 | k[i];
            cookie.current[1] = cookie.current[1] << 8 | k[8 + i];
        }
        cookie.rotated = std::chrono::duration_cast<std::chrono::seconds>(sgcl::clock::now().time_since_epoch()).count();
    }

    // The link (the node and its weak_ptr's cell) made here, before the
    // lock: under it only stores of words
    NsExchangeHold::NsExchangeHold(NsState& s, const tracked_ptr<DnsContext>& c) noexcept
    : st(s), link(make_tracked<NsExchangeLink>(c)) {
        {
            async::detail::SweepLock g(st.exchanges_m, "the name server's exchanges");
            link->next = st.exchanges;
            if (st.exchanges) {
                st.exchanges->prev = link;
            }
            st.exchanges = link;
        }
        // a stop requested before the link: ns_stop's walk came first (it
        // requests the stop, then walks under the lock taken above after it)
        if (st.stop.stop_requested()) {
            c->cancel();
        }
    }

    // Run by the sweep too, when the asking frame is abandoned (DESIGN
    // 597): a state that dies in the same sweep may be destroyed already
    // and is left alone. Every frame linked into its list holds it by a
    // tracked_ptr (ns_ask_upstream, ns_iter_ask, ns_primary_serial), so
    // each dies with it, and no live reader (ns_stop) is left to walk the
    // list (core README, The rules, 5; DESIGN 675). With the state alive,
    // a link still in its list is reachable from it, so not dying, nor are
    // its neighbours: the unlink stores words into live objects alone. A
    // link that dies in this sweep is in no live list (a stop took it out)
    NsExchangeHold::~NsExchangeHold() {
        if (sgcl::detail::dies_in_sweep(&st)) {
            return;
        }
        const tracked_ptr<NsExchangeLink> l = link.if_alive();
        if (!l) {
            return;
        }
        async::detail::SweepLock g(st.exchanges_m, "the name server's exchanges");
        if (l->taken) {
            return;   // a stop took it out and cancels it
        }
        if (l->prev) {
            l->prev->next = l->next;
        } else {
            st.exchanges = l->next;
        }
        if (l->next) {
            l->next->prev = l->prev;
        }
        l->prev.reset();
        l->next.reset();
    }

    void ns_stop(NsState& st) noexcept {
        async::detail::QuietWakes quiet;   // the server's tasks woken quietly (DESIGN 1130): noexcept, a wake where the workers cannot start queues its task
        st.stop.request_stop();
        // One exchange a turn: the first unlinked under the lock and marked
        // taken (its hold's destructor leaves the list alone then), its
        // context locked into a pointer of this frame, the cancel made after
        // the lock, so the close's wakes make their nodes with no lock held.
        // The stop reads only links, which the state keeps alive while they
        // are linked, and the context through the link's weak_ptr: null for
        // the context of an abandoned frame that a cycle found unreachable,
        // whose sweep may be destroying it on another thread now (its socket
        // closes with it); a context it locks lives at least as long as this
        // pointer. An exchange linked meanwhile is the list's head at the
        // next turn (and cancels itself, the stop requested before its
        // link's look)
        for (;;) {
            tracked_ptr<DnsContext> ctx;
            {
                async::detail::SweepLock g(st.exchanges_m, "the name server's exchanges");
                const tracked_ptr<NsExchangeLink> l = st.exchanges;
                if (!l) {
                    break;
                }
                st.exchanges = l->next;
                if (l->next) {
                    l->next->prev.reset();
                }
                l->next.reset();
                l->taken = true;
                ctx = l->ctx.lock();
            }
            if (ctx) {
                ctx->cancel();
            }
        }
    }

    void NsState::link(const tracked_ptr<NsConn>& n) noexcept {
        std::lock_guard g(m);
        n->next = connections;
        if (connections) {
            connections->prev = n;
        }
        connections = n;
        ++open_connections;
    }

    void NsState::unlink(const tracked_ptr<NsConn>& n) noexcept {
        std::lock_guard g(m);
        if (n->prev) {
            n->prev->next = n->next;
        } else if (connections == n) {
            connections = n->next;
        }
        if (n->next) {
            n->next->prev = n->prev;
        }
        n->prev = tracked_ptr<NsConn>();
        n->next = tracked_ptr<NsConn>();
        --open_connections;
        if (n->peer.is_valid()) {
            addresses.leave(n->peer);   // its address's place given back
        }
    }

    auto NsState::snapshot() noexcept -> vector<tracked_ptr<NsConn>> {
        std::lock_guard g(m);
        vector<tracked_ptr<NsConn>> all;
        for (auto n = connections; n; n = n->next) {
            all.push_back(n);
        }
        return all;
    }

    void NsState::cookie_keys(uint64_t current[2], DnsCookieSecrets* copy) noexcept {
        std::lock_guard g(cookie_m);
        int64_t now = std::chrono::duration_cast<std::chrono::seconds>(sgcl::clock::now().time_since_epoch()).count();
        if (now - cookie.rotated >= 3600) {
            cookie.previous[0] = cookie.current[0];
            cookie.previous[1] = cookie.current[1];
            cookie.has_previous = true;
            uint8_t k[16];
            crypto::detail::drbg_fill(k, 16);
            cookie.current[0] = cookie.current[1] = 0;
            for (int i = 0; i < 8; ++i) {
                cookie.current[0] = cookie.current[0] << 8 | k[i];
                cookie.current[1] = cookie.current[1] << 8 | k[8 + i];
            }
            cookie.rotated = now;
        }
        current[0] = cookie.current[0];
        current[1] = cookie.current[1];
        if (copy) {
            *copy = cookie;
        }
    }

    auto NsState::cache_of(size_t size) -> tracked_ptr<concurrent::cache<string, tracked_ptr<NsCacheEntry>>> {
        auto c = cache.load(std::memory_order_acquire);
        if (c || size == 0) {
            return c;
        }
        std::lock_guard g(m);
        c = cache.load();
        if (!c) {
            // bounded by bytes (NsCacheBytes) and, through each entry's least
            // weight, by `size` answers
            concurrent::cache<string, tracked_ptr<NsCacheEntry>>::options o;
            const size_t least = NsCacheBytes / size;
            o.weight = [least](const string& key, const tracked_ptr<NsCacheEntry>& e) -> size_t {
                const size_t w = ns_cache_weight(key, e);
                return w < least ? least : w;
            };
            c = make_tracked<concurrent::cache<string, tracked_ptr<NsCacheEntry>>>(NsCacheBytes, o);
            cache.store(c);
        }
        return c;
    }

    DnsResponseOptions ns_response_options(NsState& st, const NsSettings& cfg, DnsRequest& q, bool recursion, uint64_t key[2]) {
        DnsResponseOptions o;
        o.udp_payload = cfg.udp_payload;
        o.udp = q.transport == uint8_t(dns::transport::udp);
        o.encrypted = q.transport == uint8_t(dns::transport::tls) || q.transport == uint8_t(dns::transport::https);
        o.recursion_available = recursion;
        o.nsid = cfg.identity.empty() ? nullptr : &cfg.identity;
        if (cfg.cookies && q.cookie) {
            DnsCookieSecrets secrets;
            st.cookie_keys(key, &secrets);
            o.cookie = true;
            o.cookie_key = key;
            o.now = ns_wall_seconds();
            q.valid_cookie = dns_cookie_valid(q, o.now, secrets);
        }
        if (!o.udp) {
            uint64_t ms = uint64_t(cfg.idle_timeout.nanoseconds() / 100000000);
            o.keepalive_100ms = uint16_t(ms > 65535 ? 65535 : ms);
        }
        return o;
    }

    dns::query ns_fact(const NsSettings& cfg, const DnsRequest& q, const string& server_name, const string& path) {
        dns::query f;
        f.name = dns_name_string(q.lower);
        f.type = dns::type(q.qtype);
        f.client = q.client.address();
        f.client_subnet = dns_request_subnet(q);
        if (cfg.use_client_subnet && f.client_subnet && f.client_subnet->bits() > 0) {
            f.client = f.client_subnet->address();
        }
        f.transport = dns::transport(q.transport);
        f.recursion_desired = (q.header.flags & DnsFlagRecursionDesired) != 0;
        f.dnssec_ok = q.dnssec_ok;
        f.server_name = server_name;
        f.path = path;
        return f;
    }

    void ns_plan_deny(const decision<dns::answer>& d, DnsPlan& plan) {
        if (d.code == dns::drop) {
            plan.drop = true;
            return;
        }
        int code = d.code <= 0 || d.code > 4095 ? dns_rcode::refused : d.code;
        plan.rcode = code;
        plan.ede = code == dns_rcode::refused ? dns_ede::prohibited : dns_ede::blocked;
        plan.ede_text = std::string(d.reason.as_string_view());
        if (!d.rule.empty()) {
            plan.ede_text = plan.ede_text.empty() ? std::string(d.rule.as_string_view()) : plan.ede_text + " (" + std::string(d.rule.as_string_view()) + ")";
        }
    }

    size_t ns_after(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t size) {
        const NsSettings& cfg = *qc.cfg;
        if (!cfg.policy_zones.empty() && size != 0) {
            size = ns_rpz_response(qc, q, out, cap, size);
        }
        if (!cfg.on_answer || size == 0) {
            return size;
        }
        dns::answer a = dns_answer_of(out, size);
        decision<dns::answer> d;
        try {
            d = cfg.on_answer(*qc.fact, a);
        } catch (const std::exception& e) {
            cfg.report(string("on_answer threw: ") + e.what());
            qc.st->counters.failed.add();
            return dns_write_error(q, dns_rcode::server_failure, qc.options, out, cap);
        } catch (...) {
            cfg.report("on_answer threw");
            qc.st->counters.failed.add();
            return dns_write_error(q, dns_rcode::server_failure, qc.options, out, cap);
        }
        if (d.verdict == verdict::allow) {
            return size;
        }
        DnsPlan plan;
        if (d.verdict == verdict::deny) {
            qc.st->counters.denied.add();
            ns_plan_deny(d, plan);
            return dns_write_response(q, plan, qc.options, out, cap);
        }
        qc.st->counters.replaced.add();
        std::string why;
        if (!dns_plan_of(d.value, plan, why)) {
            cfg.report(string("on_answer: a bad record: ") + string(std::string_view(why)));
            plan.clear();
            plan.rcode = dns_rcode::server_failure;
        }
        return dns_write_response(q, plan, qc.options, out, cap);
    }

    size_t ns_chaos(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap) {
        DnsName id, host;
        dns_name_from_text("id.server.", id);
        dns_name_from_text("hostname.bind.", host);
        if ((q.lower == id || q.lower == host) && (q.qtype == dns_type::txt || q.qtype == dns_type::any) && !qc.cfg->identity.empty()) {
            DnsPlan plan;
            DnsBytes data;
            const std::string& ident = qc.cfg->identity;
            size_t n = ident.size() < 255 ? ident.size() : 255;
            data.push_back(uint8_t(n));
            data.insert(data.end(), ident.begin(), ident.begin() + std::ptrdiff_t(n));
            const DnsBytes* d = plan.own(std::move(data));
            plan.aa = true;
            plan.answer.push_back(DnsRr{q.qname.bytes, dns_type::txt, 0, d->data(), uint16_t(d->size()), false, plan.next_rrset++});
            // the record's class is the question's (CH): written by hand below
            size_t size = dns_write_response(q, plan, qc.options, out, cap);
            // the answer's class: CH, not IN
            DnsReader r(out, size);
            DnsHeader h;
            DnsName nm;
            uint16_t t = 0, c = 0;
            if (r.header(h) && r.question(nm, t, c) && h.answers == 1) {
                size_t at = r.position();
                DnsReader::Record rec;
                if (r.record(rec)) {
                    size_t klass = rec.rdata - 8;
                    out[klass] = 0;
                    out[klass + 1] = uint8_t(DnsClassCh);
                }
                (void)at;
            }
            return size;
        }
        qc.st->counters.refused.add();
        return dns_write_error(q, dns_rcode::refused, qc.options, out, cap);
    }

    void ns_plan_blocked(const BlocklistData& b, const DnsRequest& q, std::string_view line, DnsPlan& plan) {
        plan.ede = dns_ede::blocked;
        plan.ede_text.assign(line.data(), dns_ede_text_size(line));   // the bytes sent, not the whole line (a hosts line of many names)
        switch (b.action) {
            case 1:
                plan.rcode = dns_rcode::name_error;
                return;
            case 2:
                plan.rcode = dns_rcode::refused;
                return;
            default:
                break;
        }
        static const uint8_t zeros[16] = {};
        if (q.qtype == dns_type::a || q.qtype == dns_type::any) {
            plan.answer.push_back(DnsRr{q.qname.bytes, dns_type::a, b.ttl, zeros, 4, false, plan.next_rrset++});
        }
        if (q.qtype == dns_type::aaaa || q.qtype == dns_type::any) {
            plan.answer.push_back(DnsRr{q.qname.bytes, dns_type::aaaa, b.ttl, zeros, 16, false, plan.next_rrset++});
        }
    }

    DnsPlan& ns_scratch_plan() {
        static thread_local DnsPlan plan;
        plan.clear();
        return plan;
    }

    void ns_plan_authoritative(NsQueryContext& qc, const NsZoneSet& zones, const NsView& v, const DnsRequest& q, DnsPlan& plan) {
        const ZoneData& z = *ZoneAccess::data(v.zone);
        bool tcp = q.transport != uint8_t(dns::transport::udp);
        dns_plan_zone(z, q, q.qname, plan, tcp);
        while (plan.chase && plan.chased < DnsMaxHops) {
            plan.chase = false;
            ++plan.chased;
            DnsName lower = plan.chase_target;
            dns_name_lower(lower);
            const NsView* next = zones.view_for(lower, qc.fact ? qc.fact->client : q.client.address());
            if (!next || !next->zone) {
                break;   // outside the server's zones: the chain so far (the client follows it)
            }
            DnsName target = plan.chase_target;
            dns_plan_zone(*ZoneAccess::data(next->zone), q, target, plan, tcp);
        }
    }

    NsNext ns_answer(NsQueryContext& qc, DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        NsState& st = *qc.st;
        const NsSettings& cfg = *qc.cfg;
        size = 0;
        qc.recursion = ns_recursion_for(cfg, q);
        qc.options = ns_response_options(st, cfg, q, qc.recursion, qc.cookie_key);
        if (!q.has_question) {
            size = dns_write_error(q, dns_rcode::no_error, qc.options, out, cap);   // RFC 7873 §5.4: a cookie alone
            return NsNext::send;
        }
        const int opcode = q.header.opcode();
        if (opcode == 4) {
            return NsNext::update;   // NOTIFY: answered by the transfer code, synchronously there
        }
        if (opcode == 5) {
            return NsNext::update;
        }
        if (q.qclass == DnsClassCh) {
            size = ns_chaos(qc, q, out, cap);
            return NsNext::send;
        }
        if (q.qclass != DnsClassIn && q.qclass != DnsClassAny) {
            st.counters.refused.add();
            size = dns_write_error(q, dns_rcode::refused, qc.options, out, cap);
            return NsNext::send;
        }
        switch (q.qtype) {
            case dns_type::opt:
            case dns_type::tsig:
            case 249:   // TKEY
                st.counters.malformed.add();
                size = dns_write_error(q, dns_rcode::format_error, qc.options, out, cap);
                return NsNext::send;
            case 253:   // MAILB
            case 254:   // MAILA
                size = dns_write_error(q, dns_rcode::not_implemented, qc.options, out, cap);
                return NsNext::send;
            case dns_type::axfr:
            case dns_type::ixfr:
                return NsNext::transfer;
            default:
                break;
        }
        if (cfg.hooks()) {
            qc.fact = ns_fact(cfg, q, qc.server_name, qc.path);
        }
        // on_query
        if (cfg.on_query) {
            decision<dns::answer> d;
            bool threw = false;
            try {
                d = cfg.on_query(*qc.fact);
            } catch (const std::exception& e) {
                cfg.report(string("on_query threw: ") + e.what());
                threw = true;
            } catch (...) {
                cfg.report("on_query threw");
                threw = true;
            }
            if (threw) {
                st.counters.failed.add();
                size = dns_write_error(q, dns_rcode::server_failure, qc.options, out, cap);
                return NsNext::send;
            }
            if (d.verdict != verdict::allow) {
                DnsPlan& plan = ns_scratch_plan();
                if (d.verdict == verdict::deny) {
                    st.counters.denied.add();
                    ns_plan_deny(d, plan);
                } else {
                    st.counters.replaced.add();
                    std::string why;
                    if (!dns_plan_of(d.value, plan, why)) {
                        cfg.report(string("on_query: a bad record: ") + string(std::string_view(why)));
                        plan.clear();
                        plan.rcode = dns_rcode::server_failure;
                    }
                }
                if (plan.drop) {
                    return NsNext::none;
                }
                size = ns_after(qc, q, out, cap, dns_write_response(q, plan, qc.options, out, cap));
                return size ? NsNext::send : NsNext::none;
            }
        }
        // the blocklist
        {
            tracked_ptr<BlocklistData> b = st.blocklist.load(std::memory_order_acquire);
            std::string_view line;
            if (!b->entries.empty() && b->lookup(q.lower, &line) >= 0) {
                st.counters.blocked.add();
                DnsPlan& plan = ns_scratch_plan();
                ns_plan_blocked(*b, q, line, plan);
                size = ns_after(qc, q, out, cap, dns_write_response(q, plan, qc.options, out, cap));
                return size ? NsNext::send : NsNext::none;
            }
        }
        // the zones; the policy zones first (RPZ: client IP and QNAME triggers)
        tracked_ptr<NsZoneSet> zones = st.zones.load(std::memory_order_acquire);
        qc.rpz_passthru = false;
        if (!cfg.policy_zones.empty()) {
            int r = ns_rpz_apply(qc, *zones, q, out, cap, size);
            if (r >= 0) {
                return r == 0 ? NsNext::none : NsNext::send;
            }
        }
        const ip_address client = qc.fact ? qc.fact->client : (cfg.use_client_subnet && q.ecs ? dns_request_subnet(q)->address() : q.client.address());
        const NsView* v = zones->view_for(q.lower, client);
        if (v && v->zone && !cfg.policy_zones.empty()) {
            DnsName o = ZoneAccess::data(v->zone)->origin;
            dns_name_lower(o);
            if (ns_is_policy(cfg, o)) {
                v = nullptr;   // a policy zone is no data to answer from
            }
        }
        if (v) {
            if (!v->zone) {
                st.counters.failed.add();
                size = ns_after(qc, q, out, cap, dns_write_error(q, dns_rcode::server_failure, qc.options, out, cap, dns_ede::no_reachable_authority, "the zone has no data yet"));
                return size ? NsNext::send : NsNext::none;
            }
            st.counters.authoritative.add();
            DnsPlan& plan = ns_scratch_plan();
            ns_plan_authoritative(qc, *zones, *v, q, plan);
            if (cfg.use_client_subnet && q.ecs && !v->everyone) {
                qc.options.echo_ecs = true;
                qc.options.ecs_scope = q.ecs_source;
            } else if (cfg.use_client_subnet && q.ecs) {
                qc.options.echo_ecs = true;
                qc.options.ecs_scope = 0;
            }
            size = ns_after(qc, q, out, cap, dns_write_response(q, plan, qc.options, out, cap));
            return size ? NsNext::send : NsNext::none;
        }
        // not in a zone: the resolver's, for a client that gets recursion
        if (!qc.recursion || !(q.header.flags & DnsFlagRecursionDesired)) {
            st.counters.refused.add();
            bool allowed = cfg.recursion_clients.contains(q.client.address());
            size = ns_after(qc, q, out, cap,
                            dns_write_error(q, dns_rcode::refused, qc.options, out, cap, allowed ? dns_ede::not_authoritative : dns_ede::prohibited,
                                            allowed ? "not authoritative for the name, and no recursion asked or offered" : "recursion not offered to this client"));
            return size ? NsNext::send : NsNext::none;
        }
        return NsNext::resolve;
    }
}

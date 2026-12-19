//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/mdns_engine.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/mdns_engine.h>
#include <src/net/detail/mdns_message.h>
#include <src/net/socket_state.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    vector<network_interface>& mdns_default_interfaces() noexcept {
        static root_ptr<MdnsInterfacesBox>* box = new root_ptr<MdnsInterfacesBox>(make_tracked<MdnsInterfacesBox>());   // never destroyed
        return (*box)->interfaces;
    }

    constinit std::atomic<void (*)()> mdns_alloc_test_hook = {nullptr};

    constinit std::atomic<void (*)()> mdns_poke_test_hook = {nullptr};

    MdnsHub& mdns_hub() noexcept {
        static root_ptr<MdnsHub>* hub = new root_ptr<MdnsHub>(make_tracked<MdnsHub>());   // never destroyed
        return **hub;
    }

    void MdnsInbox::push(MdnsChange c) {
        if (queue_change(std::move(c))) {
            ready.try_send(true);
        }
    }

    bool MdnsInbox::queue_change(MdnsChange c) {
        std::lock_guard lock(m);
        if (closed || queue.size() >= MdnsInboxLimit) {
            return false;
        }
        queue.push_back(std::move(c));
        return true;
    }

    void MdnsPokes::fire() noexcept {
        if (empty()) {
            return;
        }
        if (auto hook = mdns_poke_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        async::detail::QuietWakes quiet;   // noexcept: a wake where the workers cannot start queues its task (rule 5 of async)
        while (_inboxes) {
            tracked_ptr<MdnsInbox> in = _inboxes;
            _inboxes = in->poke_next;
            in->poke_next = nullptr;
            (void)in->poke_owed.exchange(false, std::memory_order_acq_rel);   // after a hold that found it marked and left it to this list: its change queued before (MdnsPokes)
            in->ready.try_send(true);
        }
        while (_entries) {
            tracked_ptr<MdnsEntry> en = _entries;
            _entries = en->poke_next;
            en->poke_next = nullptr;
            (void)en->poke_owed.exchange(false, std::memory_order_acq_rel);
            en->poke.try_send(true);
        }
    }

    bool MdnsEntry::owns_name(const DnsName& n) const noexcept {
        if (n == name()) {
            return true;
        }
        if (host) {
            return false;
        }
        if (n == type) {
            return true;
        }
        for (auto& sub : subtypes) {
            if (n == sub) {
                return true;
            }
        }
        return n.size == domain.size + 23 && n == services_name();
    }

    auto MdnsEntry::services_name() const noexcept -> DnsName {
        DnsName out;
        static constexpr uint8_t head[] = {9, '_', 's', 'e', 'r', 'v', 'i', 'c', 'e', 's', 7, '_', 'd', 'n', 's', '-', 's', 'd', 4, '_', 'u', 'd', 'p'};
        if (sizeof(head) + domain.size > DnsMaxName) {
            return out;
        }
        std::memcpy(out.bytes, head, sizeof(head));
        copy_bytes(out.bytes + sizeof(head), domain.bytes, domain.size);
        out.size = uint16_t(sizeof(head) + domain.size);
        return out;
    }

    bool MdnsEngine::is_own(const uint8_t* p, size_t n) noexcept {
        uint64_t h = hash_bytes(p, n);
        time_point now = sgcl::clock::now();
        std::lock_guard lock(m);
        for (size_t i = 0; i < 64; ++i) {
            if (sent[i] == h && now - sent_at[i] < std::chrono::seconds(2)) {
                return true;
            }
        }
        return false;
    }

    bool MdnsEngine::on_link(const ip_address& from) const noexcept {
        ip_address a = from.unmap().with_zone(string());
        if (a.is_link_local() || a.is_loopback()) {
            return true;
        }
        for (auto& n : networks) {
            if (n.contains(a)) {
                return true;
            }
        }
        return false;
    }

    bool MdnsEngine::owns(const std::string& rdata, uint16_t type) const noexcept {
        if ((type != dns_type::a || rdata.size() != 4) && (type != dns_type::aaaa || rdata.size() != 16)) {
            return false;
        }
        for (auto& a : own) {
            auto b = a.bytes();
            if (type == dns_type::a && a.is_v4() && std::string_view(reinterpret_cast<const char*>(b.data() + 12), 4) == rdata) {
                return true;
            }
            if (type == dns_type::aaaa && a.is_v6() && std::string_view(reinterpret_cast<const char*>(b.data()), 16) == rdata) {
                return true;
            }
        }
        return false;
    }

    std::string_view mdns_first_label(const DnsName& n) noexcept {
        if (n.is_root()) {
            return {};
        }
        return std::string_view(reinterpret_cast<const char*>(n.bytes + 1), n.bytes[0]);
    }

    DnsName mdns_parent(const DnsName& n) noexcept {
        DnsName out;
        if (n.is_root()) {
            return out;
        }
        size_t skip = size_t(n.bytes[0]) + 1;
        copy_bytes(out.bytes, n.bytes + skip, n.size - skip);
        out.size = uint16_t(n.size - skip);
        return out;
    }

    bool mdns_is_local(const DnsName& n) noexcept {
        static const DnsName local = [] {
            DnsName d;
            dns_name_from_text("local.", d);
            return d;
        }();
        static const DnsName v4 = [] {
            DnsName d;
            dns_name_from_text("254.169.in-addr.arpa.", d);
            return d;
        }();
        auto ends = [&](const DnsName& suffix) {
            if (n.size < suffix.size) {
                return false;
            }
            DnsName tail;
            size_t at = 0;
            while (n.size - at > suffix.size) {
                at += size_t(n.bytes[at]) + 1;
            }
            if (n.size - at != suffix.size) {
                return false;
            }
            copy_bytes(tail.bytes, n.bytes + at, suffix.size);
            tail.size = suffix.size;
            return tail == suffix;
        };
        if (ends(local) || ends(v4)) {
            return true;
        }
        // fe80::/10 reversed: ...8.e.f.ip6.arpa. with the third nibble 8 to b
        static const char* const v6[] = {"8.e.f.ip6.arpa.", "9.e.f.ip6.arpa.", "a.e.f.ip6.arpa.", "b.e.f.ip6.arpa."};
        for (auto t : v6) {
            DnsName d;
            dns_name_from_text(t, d);
            if (ends(d)) {
                return true;
            }
        }
        return false;
    }

    MdnsRecord mdns_ptr(const DnsName& owner, const DnsName& target, uint32_t ttl) {
        MdnsRecord r;
        r.name = owner;
        r.type = dns_type::ptr;
        r.ttl = ttl;
        mdns_append_name(r.rdata, target);
        return r;
    }

    std::vector<MdnsRecord> mdns_entry_records(const MdnsEntry& e, const MdnsLink& link, bool unique_only) {
        std::vector<MdnsRecord> out;
        DnsName name = e.name();
        if (e.host) {
            for (auto& n : link.ifi.addresses) {
                ip_address a = n.address();
                MdnsRecord r;
                r.name = name;
                r.unique = true;
                r.ttl = MdnsHostTtl;
                auto b = a.bytes();
                if (a.is_v4()) {
                    r.type = dns_type::a;
                    r.rdata.assign(reinterpret_cast<const char*>(b.data() + 12), 4);
                } else {
                    r.type = dns_type::aaaa;
                    r.rdata.assign(reinterpret_cast<const char*>(b.data()), 16);
                }
                out.push_back(std::move(r));
            }
            return out;
        }
        MdnsRecord srv;
        srv.name = name;
        srv.type = dns_type::srv;
        srv.unique = true;
        srv.ttl = MdnsHostTtl;
        mdns_append_u16(srv.rdata, 0);
        mdns_append_u16(srv.rdata, 0);
        mdns_append_u16(srv.rdata, e.port);
        mdns_append_name(srv.rdata, e.target);
        out.push_back(std::move(srv));
        MdnsRecord txt;
        txt.name = name;
        txt.type = dns_type::txt;
        txt.unique = true;
        txt.ttl = MdnsOtherTtl;
        txt.rdata = e.txt;
        out.push_back(std::move(txt));
        if (unique_only) {
            return out;
        }
        out.push_back(mdns_ptr(e.type, name, MdnsOtherTtl));
        DnsName services;
        if (mdns_name({"_services", "_dns-sd", "_udp"}, e.domain, services)) {
            out.push_back(mdns_ptr(services, e.type, MdnsOtherTtl));
        }
        for (auto& sub : e.subtypes) {
            out.push_back(mdns_ptr(sub, name, MdnsOtherTtl));
        }
        return out;
    }

    void mdns_cache_attach(MdnsEngine& e, size_t pos) {
        const MdnsCached& c = e.cache[pos];
        e.cache_index[c.key].push_back(uint32_t(pos));
        if (!c.wanted) {
            e.cache_unwanted.insert(MdnsAge{c.received, uint32_t(pos)});
        }
    }

    void mdns_cache_detach(MdnsEngine& e, size_t pos) noexcept {
        const MdnsCached& c = e.cache[pos];
        auto bucket = e.cache_index.find(c.key);
        if (bucket != e.cache_index.end()) {
            auto& v = bucket->second;
            for (size_t i = 0; i < v.size(); ++i) {
                if (v[i] == pos) {
                    v[i] = v.back();
                    v.pop_back();
                    break;
                }
            }
            if (v.empty()) {
                e.cache_index.erase(bucket);
            }
        }
        if (!c.wanted) {
            e.cache_unwanted.erase(MdnsAge{c.received, uint32_t(pos)});
        }
    }

    void mdns_cache_remove(MdnsEngine& e, size_t pos) {
        mdns_cache_detach(e, pos);
        const size_t last = e.cache.size() - 1;
        if (pos != last) {
            mdns_cache_detach(e, last);
            e.cache[pos] = std::move(e.cache[last]);
            e.cache.pop_back();
            mdns_cache_attach(e, pos);
        } else {
            e.cache.pop_back();
        }
    }

    void mdns_cache_set_received(MdnsEngine& e, size_t pos, time_point received) {
        MdnsCached& c = e.cache[pos];
        if (!c.wanted) {
            e.cache_unwanted.erase(MdnsAge{c.received, uint32_t(pos)});
            e.cache_unwanted.insert(MdnsAge{received, uint32_t(pos)});
        }
        c.received = received;
    }

    void mdns_take(MdnsEngine& e, const MdnsMessage& msg, uint32_t interface_index, MdnsPokes& pokes) {
        time_point now = sgcl::clock::now();
        std::vector<MdnsChange> told;
        auto take = [&](const MdnsRecord& r) {
            if (r.type == dns_type::opt || r.klass != DnsClassIn) {
                return;
            }
            const uint32_t ttl = std::min(r.ttl, MdnsOtherTtl);
            const bool wanted = mdns_wanted(e, r);
            const uint64_t key = mdns_key(r);
            constexpr size_t none = SIZE_MAX;
            size_t found = none;
            size_t group = 0;
            if (auto bucket = e.cache_index.find(key); bucket != e.cache_index.end()) {
                for (uint32_t pos : bucket->second) {
                    MdnsCached& c = e.cache[pos];
                    if (c.r.type != r.type || c.r.klass != r.klass || !(c.r.name == r.name)) {
                        continue;   // another name of the same key
                    }
                    ++group;
                    if (c.r.rdata == r.rdata) {
                        found = pos;
                    } else if (r.unique && now - c.received > std::chrono::seconds(1) && c.expires > now + std::chrono::seconds(1)) {
                        c.expires = now + std::chrono::seconds(1);   // §10.2: the others of the name, type and class, older than a second, go
                    }
                }
            }
            if (found != none) {
                if (wanted) {
                    mdns_cache_set_wanted(e, found, true);
                }
                MdnsCached& c = e.cache[found];
                if (ttl == 0) {
                    c.expires = std::min(c.expires, now + std::chrono::seconds(1));   // §10.1: a goodbye, a second later
                } else {
                    c.r.ttl = ttl;
                    c.r.unique = r.unique;
                    c.expires = now + std::chrono::seconds(ttl);
                    c.refreshed = 0;
                    mdns_cache_set_received(e, found, now);
                }
                return;
            }
            if (ttl == 0 || group >= MdnsGroupLimit || (!wanted && !e.passive)) {
                return;
            }
            const size_t unwanted = e.cache_unwanted.size();
            const bool room = e.cache.size() < MdnsCacheLimit && (wanted || unwanted < MdnsUnwantedLimit);
            if (!room && unwanted == 0) {
                return;   // full of records questions want
            }
            MdnsCached c;
            c.r = r;
            c.r.ttl = ttl;
            c.interface_index = interface_index;
            c.received = now;
            c.expires = now + std::chrono::seconds(ttl);
            c.wanted = wanted;
            c.key = key;
            if (room) {
                mdns_cache_add(e, c);
            } else {
                mdns_cache_replace(e, e.cache_unwanted.begin()->position, c);   // the oldest no question wants, silently
            }
            if (!wanted) {
                return;   // no inbox wants it either
            }
            MdnsChange ch;
            ch.added = true;
            ch.record = c.r;
            ch.interface_index = interface_index;
            told.push_back(std::move(ch));
        };
        // each record made whole one at a time, as it is taken
        for (auto& r : msg.answers) {
            take(msg.record(r));
        }
        for (auto& r : msg.additionals) {
            take(msg.record(r));
        }
        for (auto& ch : told) {
            for (auto& in : e.inboxes) {
                if (in->wants(ch.record) && in->queue_change(ch)) {
                    pokes.add(in);   // its reader woken after the lock (RULES 3.8)
                }
            }
        }
    }

    time_point mdns_expire(MdnsEngine& e, std::vector<MdnsQuestion>& refresh, MdnsPokes& pokes) {
        time_point now = sgcl::clock::now();
        time_point next = now + std::chrono::hours(1);
        std::vector<MdnsChange> told;
        for (size_t i = 0; i < e.cache.size();) {
            MdnsCached& c = e.cache[i];
            if (c.expires <= now) {
                MdnsChange ch;
                ch.added = false;
                ch.record = c.r;
                ch.interface_index = c.interface_index;
                told.push_back(std::move(ch));
                mdns_cache_remove(e, i);   // the last one now at i
                continue;
            }
            next = std::min(next, c.expires);
            bool wanted = false;
            for (auto& a : e.asking) {
                if ((a.type == c.r.type || a.type == dns_type::any) && a.name == c.r.name) {
                    wanted = true;
                    break;
                }
            }
            if (wanted && c.refreshed < 4 && c.r.ttl > 0) {
                // 80, 85, 90, 95% of the TTL (§5.2; the 0-2% of random spread left out)
                auto at = c.received + duration(std::chrono::milliseconds(int64_t(c.r.ttl) * (800 + 50 * c.refreshed)));
                if (at <= now) {
                    ++c.refreshed;
                    MdnsQuestion q;
                    q.name = c.r.name;
                    q.type = c.r.type;
                    bool dup = false;
                    for (auto& o : refresh) {
                        dup = dup || (o.type == q.type && o.name == q.name);
                    }
                    if (!dup) {
                        refresh.push_back(q);
                    }
                } else {
                    next = std::min(next, at);
                }
            }
            ++i;
        }
        for (auto& ch : told) {
            for (auto& in : e.inboxes) {
                if (in->wants(ch.record) && in->queue_change(ch)) {
                    pokes.add(in);   // its reader woken after the lock (RULES 3.8)
                }
            }
        }
        return next;
    }

    async::task<void> mdns_timer(tracked_ptr<MdnsEngine> e) noexcept {
        for (;;) {
            // rules-lint: ok the engine's own questions; no suspension a peer holds
            std::vector<MdnsQuestion> due;
            time_point next;
            MdnsPokes pokes;   // the readers the expiries tell, woken after the lock
            {
                std::lock_guard lock(e->m);
                if (e->stopped) {
                    co_return;
                }
                next = mdns_expire(*e, due, pokes);
                time_point now = sgcl::clock::now();
                for (auto& a : e->asking) {
                    if (a.next <= now) {
                        MdnsQuestion q;
                        q.name = a.name;
                        q.type = a.type;
                        due.push_back(q);
                        a.interval = a.interval == duration() ? duration(std::chrono::seconds(1)) : std::min(a.interval * 2, duration(std::chrono::hours(1)));
                        a.next = now + a.interval;
                    }
                    next = std::min(next, a.next);
                }
            }
            pokes.fire();
            if (!due.empty()) {
                co_await mdns_ask(e, std::move(due));
            }
            optional<bool> woken;
            co_await sgcl::async::select(e->wake.on_receive([&](optional<bool> v) { woken = v; }), sgcl::async::timeout(next, [] {}));
            if (woken && !*woken) {
                co_return;
            }
        }
    }

    bool mdns_rr_less(const MdnsRecord& a, const MdnsRecord& b) noexcept {
        if (a.klass != b.klass) {
            return a.klass < b.klass;
        }
        if (a.type != b.type) {
            return a.type < b.type;
        }
        return std::lexicographical_compare(a.rdata.begin(), a.rdata.end(), b.rdata.begin(), b.rdata.end(),
                                            [](char x, char y) { return uint8_t(x) < uint8_t(y); });
    }

    int mdns_tie_break(std::vector<MdnsRecord> ours, std::vector<MdnsRecord> theirs) noexcept {
        std::sort(ours.begin(), ours.end(), mdns_rr_less);
        std::sort(theirs.begin(), theirs.end(), mdns_rr_less);
        for (size_t i = 0; i < ours.size() && i < theirs.size(); ++i) {
            if (mdns_rr_less(ours[i], theirs[i])) {
                return -1;
            }
            if (mdns_rr_less(theirs[i], ours[i])) {
                return 1;
            }
        }
        return ours.size() == theirs.size() ? 0 : ours.size() < theirs.size() ? -1 : 1;
    }

    void mdns_check_entries(MdnsEngine& e, const MdnsMessage& msg, size_t link, MdnsPokes& pokes) {
        for (auto& en : e.entries) {
            if (en->state == MdnsEntry::State::withdrawn) {
                continue;
            }
            DnsName name = en->name();
            bool named = false;
            for (auto* section : {&msg.answers, &msg.additionals, &msg.authorities}) {
                for (auto& r : *section) {
                    named = named || msg.owned_by(r, name);
                }
            }
            if (!named) {
                continue;   // nothing of its name: its records not even made
            }
            auto ours = mdns_entry_records(*en, e.links[link], true);
            if (msg.is_response()) {
                auto check = [&](const MdnsRecord& r) {
                    if (!(r.name == name) || r.ttl == 0) {
                        return;
                    }
                    for (auto& o : ours) {
                        if (o.type == r.type && o.klass == r.klass) {
                            bool mine = false;
                            for (auto& x : ours) {
                                mine = mine || (x.type == r.type && x.rdata == r.rdata);
                            }
                            if (!mine && !e.owns(r.rdata, r.type)) {
                                en->conflict = true;
                                pokes.add(en);   // its task woken after the lock (RULES 3.8)
                            }
                            return;
                        }
                    }
                };
                for (auto& r : msg.answers) {
                    if (msg.owned_by(r, name)) {
                        check(msg.record(r));
                    }
                }
                for (auto& r : msg.additionals) {
                    if (msg.owned_by(r, name)) {
                        check(msg.record(r));
                    }
                }
            } else if (en->state == MdnsEntry::State::probing && !msg.authorities.empty()) {
                std::vector<MdnsRecord> theirs;
                for (auto& r : msg.authorities) {
                    if (msg.owned_by(r, name)) {
                        theirs.push_back(msg.record(r));
                    }
                }
                if (!theirs.empty() && mdns_tie_break(ours, theirs) < 0) {
                    en->lost = true;
                    pokes.add(en);
                }
            }
        }
    }

    std::vector<MdnsRecord> mdns_additionals(MdnsEngine& e, size_t link, const std::vector<MdnsRecord>& answers) {
        std::vector<MdnsRecord> out;
        auto have = [&](const MdnsRecord& r) {
            for (auto& a : answers) {
                if (a.same(r)) {
                    return true;
                }
            }
            for (auto& a : out) {
                if (a.same(r)) {
                    return true;
                }
            }
            return false;
        };
        auto add_name = [&](const DnsName& n, uint16_t only) {
            for (auto& en : e.entries) {
                if (en->state != MdnsEntry::State::announced || !(en->name() == n)) {
                    continue;
                }
                for (auto& r : mdns_entry_records(*en, e.links[link], true)) {
                    if ((only == 0 || r.type == only || (only == dns_type::a && r.type == dns_type::aaaa)) && !have(r)) {
                        out.push_back(r);
                    }
                }
            }
        };
        for (auto& a : answers) {
            DnsName target;
            if (a.type == dns_type::ptr && mdns_rdata_name(a.rdata, 0, target)) {
                add_name(target, 0);
                for (auto& en : e.entries) {
                    if (!en->host && en->state == MdnsEntry::State::announced && en->name() == target) {
                        add_name(en->target, dns_type::a);
                    }
                }
            } else if (a.type == dns_type::srv && mdns_rdata_name(a.rdata, 6, target)) {
                add_name(target, dns_type::a);
            } else if (a.type == dns_type::a || a.type == dns_type::aaaa) {
                add_name(a.name, dns_type::a);   // §6.2: the host's addresses of the other family with them
            }
        }
        return out;
    }

    MdnsReply mdns_reply(MdnsEngine& e, size_t link, const MdnsMessage& msg, bool legacy) {
        MdnsReply out;
        out.unicast = legacy;
        // Our records the questions ask for, each once, in the order first
        // asked, with the QU bit of the question that asked first. A record
        // asked for again adds nothing (one chosen is not given twice, one
        // known stays known), so a query of hundreds of questions naming
        // one record weighs that record once (review net-io M1). An entry's
        // records are made once per call, when a question first names it
        struct Own {
            bool made = false;
            std::vector<MdnsRecord> records;
            std::vector<uint8_t> asked;
        };
        struct Asked {
            const MdnsRecord* r;
            bool unicast;
            bool known;
        };
        std::vector<Own> own;
        std::vector<Asked> asked;
        for (auto& qa : msg.questions) {
            if (qa.klass != DnsClassIn && qa.klass != 255) {
                continue;
            }
            const MdnsQuestion q = msg.question(qa);
            for (size_t i = 0; i < e.entries.size(); ++i) {
                const MdnsEntry& en = *e.entries[i];
                if (en.state != MdnsEntry::State::announced || !en.owns_name(q.name)) {
                    continue;
                }
                if (own.empty()) {
                    own.resize(e.entries.size());
                }
                Own& o = own[i];
                if (!o.made) {
                    o.records = mdns_entry_records(en, e.links[link], false);
                    o.asked.assign(o.records.size(), 0);
                    o.made = true;
                }
                for (size_t j = 0; j < o.records.size(); ++j) {
                    const MdnsRecord& r = o.records[j];
                    if (o.asked[j] || !(q.type == r.type || q.type == dns_type::any) || !(r.name == q.name)) {
                        continue;
                    }
                    o.asked[j] = 1;
                    asked.push_back(Asked{&r, q.unicast, false});
                }
            }
        }
        if (asked.empty()) {
            return out;
        }
        // §7.1: the known answers, each read once (only one that some asked
        // record's type, class and TTL let count), against the asked records
        DnsName name;
        std::string rdata;
        for (auto& k : msg.answers) {
            bool read = false;
            for (auto& a : asked) {
                if (a.known || k.type != a.r->type || k.klass != a.r->klass || k.ttl < a.r->ttl / 2) {
                    continue;
                }
                if (!read) {
                    name = msg.name(k);
                    msg.rdata(k, rdata);
                    read = true;
                }
                a.known = rdata == a.r->rdata && name == a.r->name;
            }
        }
        for (auto& a : asked) {
            if (a.known) {
                continue;
            }
            bool dup = false;
            for (auto& x : out.answers) {
                dup = dup || x.same(*a.r);
            }
            if (!dup) {
                out.shared = out.shared || !a.r->unique;
                out.unicast = out.unicast || a.unicast;
                out.answers.push_back(*a.r);
            }
        }
        if (!out.answers.empty()) {
            out.additionals = mdns_additionals(e, link, out.answers);
        }
        return out;
    }

    void mdns_rate_limit(MdnsEngine& e, size_t link, std::vector<MdnsRecord>& records, duration gap, time_point now) noexcept {
        std::erase_if(e.multicast, [&](const MdnsMulticast& m) { return now - m.at >= std::chrono::seconds(1); });
        std::erase_if(records, [&](const MdnsRecord& r) {
            for (auto& m : e.multicast) {
                if (m.link == link && now - m.at < gap && m.r.same(r)) {
                    return true;
                }
            }
            return false;
        });
    }

    void mdns_note_multicast(MdnsEngine& e, size_t link, const std::vector<MdnsRecord>& records, time_point now) {
        std::erase_if(e.multicast, [&](const MdnsMulticast& m) { return now - m.at >= std::chrono::seconds(1); });
        for (auto& r : records) {
            bool noted = false;
            for (auto& m : e.multicast) {
                if (m.link == link && m.r.same(r)) {
                    m.at = now;
                    noted = true;
                    break;
                }
            }
            if (!noted) {
                MdnsMulticast m;
                m.link = link;
                m.r = r;
                m.at = now;
                e.multicast.push_back(std::move(m));
            }
        }
    }

    vector<vector<byte>> mdns_reply_messages(const MdnsMessage& msg, const MdnsReply& reply, bool legacy, size_t* additionals_put) {
        std::vector<MdnsQuestion> echo;
        if (legacy) {
            echo.reserve(msg.questions.size());
            for (auto& qa : msg.questions) {
                MdnsQuestion q = msg.question(qa);
                q.unicast = false;
                echo.push_back(q);
            }
        }
        return mdns_pack(legacy ? msg.header.id : 0, DnsFlagResponse | DnsFlagAuthoritative, echo, reply.answers, 0, reply.additionals, legacy, additionals_put);
    }

    size_t mdns_reply_fit(const MdnsMessage& msg, const MdnsReply& reply, bool legacy) {
        std::vector<MdnsQuestion> echo;
        if (legacy) {
            echo.reserve(msg.questions.size());
            for (auto& qa : msg.questions) {
                MdnsQuestion q = msg.question(qa);
                q.unicast = false;
                echo.push_back(q);
            }
        }
        return mdns_pack_each(legacy ? msg.header.id : 0, DnsFlagResponse | DnsFlagAuthoritative, echo, reply.answers, 0, reply.additionals, legacy,
                              [](const uint8_t*, size_t) {});
    }

    async::task<void> mdns_send_later(tracked_ptr<MdnsEngine> e, size_t link, vector<vector<byte>> messages, duration wait) noexcept {
        co_await sgcl::async::sleep(wait);
        for (auto& m : messages) {
            co_await mdns_send(e, link, m, endpoint());
        }
    }

    // rules-lint: ok one datagram; the suspensions are sends to a UDP socket, which no peer holds open
    async::task<void> mdns_respond(tracked_ptr<MdnsEngine> e, size_t link, MdnsMessage msg, endpoint from, bool doubtful) noexcept {
        bool legacy = from.port() != MdnsPort;
        // rules-lint: ok a datagram's answer; the suspensions are sends to a UDP socket, which no peer holds open
        MdnsReply reply;
        {
            std::lock_guard lock(e->m);
            reply = mdns_reply(*e, link, msg, legacy);
            if (reply.unicast && !legacy && !reply.answers.empty()) {
                // a QU question of this machine: its port 5353 is every responder's
                // and querier's here (the system's among them), and a unicast
                // datagram to it reaches one of them alone; multicast reaches all
                ip_address a = from.address().unmap().with_zone(string());
                bool here = a.is_loopback();
                for (auto& o : e->own) {
                    here = here || o == a;
                }
                reply.unicast = !here;
            }
            if (doubtful && reply.unicast && !reply.answers.empty()) {
                time_point now = sgcl::clock::now();
                std::erase_if(e->unicast_replies, [&](const MdnsUnicastReply& u) { return now - u.at >= std::chrono::seconds(1); });
                ip_address a = from.address().unmap();
                bool answered = e->unicast_replies.size() >= MdnsUnicastReplyLimit;
                for (auto& u : e->unicast_replies) {
                    answered = answered || u.to == a;
                }
                if (answered) {
                    reply.answers.clear();
                } else {
                    e->unicast_replies.push_back(MdnsUnicastReply{a, now});
                }
            }
            if (!reply.unicast && !reply.answers.empty()) {
                time_point now = sgcl::clock::now();
                duration gap = msg.authorities.empty() ? duration(std::chrono::seconds(1)) : duration(std::chrono::milliseconds(250));
                mdns_rate_limit(*e, link, reply.answers, gap, now);
                if (!reply.answers.empty()) {
                    mdns_rate_limit(*e, link, reply.additionals, gap, now);
                    // the additional records that fit counted here, so
                    // that only they are noted as multicast: one left out
                    // (§6) goes out the next time it is asked for. The
                    // messages are made after the lock (managed memory: the
                    // engine's lock is one a sweep's destructor takes,
                    // mdns_lock_with_room) from the same records, which
                    // packs the same ones (mdns_pack_each)
                    reply.additionals.resize(mdns_reply_fit(msg, reply, legacy));
                    mdns_note_multicast(*e, link, reply.answers, now);
                    mdns_note_multicast(*e, link, reply.additionals, now);
                    reply.shared = false;
                    for (auto& r : reply.answers) {
                        reply.shared = reply.shared || !r.unique;
                    }
                }
            }
        }
        if (reply.answers.empty()) {
            co_return;
        }
        mdns_alloc_hook();
        vector<vector<byte>> messages = mdns_reply_messages(msg, reply, legacy);
        if (reply.shared && !reply.unicast) {
            // §6: a shared record waits, so that the answers of many
            // responders spread; the wait a task of its own, so that the
            // reader goes on meanwhile
            async::go(mdns_send_later(e, link, messages, mdns_random_ms(20, 120)));
            co_return;
        }
        for (auto& m : messages) {
            co_await mdns_send(e, link, m, reply.unicast ? from : endpoint());
        }
    }

    async::task<void> mdns_handle(tracked_ptr<MdnsEngine> e, size_t link, const uint8_t* p, size_t n, endpoint from, int ttl, ip_address to) noexcept {
        if (e->is_own(p, n) || !e->on_link(from.address())) {
            co_return;
        }
        // rules-lint: ok one datagram; the suspensions are sends to a UDP socket, which no peer holds open
        MdnsMessage msg;
        if (!mdns_read(p, n, msg)) {
            co_return;
        }
        if (msg.header.rcode() != 0) {
            co_return;   // §18.11: a message with an rcode is silently ignored
        }
        uint32_t interface_index = e->links[link].ifi.index;
        bool ask = false;
        const bool of_link = ttl == -1 || ttl == 255;   // §11: sent with a TTL of 255, one with less came through a router, whatever its source says
        MdnsPokes pokes;   // the readers and entries the message tells, woken after the lock
        {
            std::lock_guard lock(e->m);
            if (e->stopped) {
                co_return;
            }
            if (msg.is_response()) {
                if (from.port() != MdnsPort) {
                    co_return;   // §6: a response from another port than 5353 is silently ignored
                }
                if (!of_link) {
                    co_return;
                }
                mdns_take(*e, msg, interface_index, pokes);
            } else {
                if (!of_link && to.is_valid() && !to.is_multicast() && !from.address().unmap().is_loopback()) {
                    co_return;   // §5.5: a unicast query from off the link
                }
                ask = !msg.questions.empty() && !e->entries.empty();
            }
            if (of_link) {
                mdns_check_entries(*e, msg, link, pokes);
            }
        }
        pokes.fire();   // nothing returns between the two calls that fill it and here
        if (ask) {
            co_await mdns_respond(e, link, std::move(msg), from, !of_link && !to.is_valid());
        }
    }

    async::task<void> mdns_read_link(tracked_ptr<MdnsEngine> e, size_t link) noexcept {
        vector<byte> buf(MdnsMaxMessage);
        for (;;) {
            auto d = co_await e->links[link].s.async_receive_from(buf.as_slice());
            if (!d) {
                if (e->links[link].s.is_closed()) {
                    co_return;
                }
                continue;   // an error of one datagram (ICMP of a unicast sent): the next
            }
            if (d->truncated) {
                continue;
            }
            co_await mdns_handle(e, link, reinterpret_cast<const uint8_t*>(buf.data()), d->size, d->from, d->ttl, d->to);
        }
    }

    vector<network_interface> mdns_choose(const MdnsSettings& s) {
        vector<network_interface> out;
        const vector<network_interface>& given = s.interfaces.empty() ? mdns_default_interfaces() : s.interfaces;
        if (!given.empty()) {
            for (auto& i : given) {
                out.push_back(i);
            }
            return out;
        }
        auto all = list_interfaces();
        if (!all) {
            return out;
        }
        vector<network_interface> loop;
        for (auto& i : *all) {
            if (!i.up || !i.multicast || i.addresses.empty()) {
                continue;
            }
            (i.loopback ? loop : out).push_back(i);
        }
        return out.empty() ? loop : out;
    }

    expected<tracked_ptr<MdnsEngine>, io::error> mdns_open(const MdnsSettings& s) {
        tracked_ptr<MdnsEngine> e = make_tracked<MdnsEngine>();
        optional<io::error> first;
        for (auto& ifi : mdns_choose(s)) {
            bool has4 = false, has6 = false;
            for (auto& n : ifi.addresses) {
                (n.address().is_v4() ? has4 : has6) = true;
                e->own.push_back(n.address());
                e->networks.push_back(n);
            }
            for (int fam = 0; fam < 2; ++fam) {
                bool v6 = fam == 1;
                if ((v6 && (!s.v6 || !has6)) || (!v6 && (!s.v4 || !has4))) {
                    continue;
                }
                std::string group = v6 ? "[ff02::fb%" + std::string(ifi.name.as_string_view()) + "]:5353" : "224.0.0.251:5353";
                auto sock = udp::listen_multicast(string(std::string_view(group)), ifi);
                if (!sock) {
                    if (!first) {
                        first = sock.error();
                    }
                    continue;
                }
                (void)sock->set_multicast_ttl(255);
                (void)UdpAccess::impl(*sock).set_unicast_ttl(255);   // §11: the unicast answers too
                (void)sock->set_multicast_loopback(true);
                MdnsLink l;
                l.s = *sock;
                l.ifi = ifi;
                l.v6 = v6;
                l.group = v6 ? endpoint(ip_address(string(std::string_view("ff02::fb%" + std::string(ifi.name.as_string_view())))), MdnsPort) : endpoint(ip_address::v4(224, 0, 0, 251), MdnsPort);
                e->links.push_back(std::move(l));
            }
        }
        if (e->links.empty()) {
            return fail(first ? *first : system_error(EADDRNOTAVAIL, "mdns", string()));
        }
        return e;
    }

    optional<io::error> mdns_run(const tracked_ptr<MdnsEngine>& e) noexcept {
        optional<std::error_code> refused;
        auto start = [&](async::task<void> t) {
            try {
                async::go(std::move(t));
            } catch (const std::system_error& x) {   // queued all the same (rule 5 of async): the walk goes on
                if (!refused) {
                    refused = x.code();
                }
            }
        };
        for (size_t i = 0; i < e->links.size(); ++i) {
            start(mdns_read_link(e, i));
        }
        start(mdns_timer(e));
        if (!refused) {
            return nullopt;
        }
        mdns_stop(*e);   // none of it runs: the readers find their sockets closed, the timer the stop
        return io::error(*refused, "mdns", string());
    }

    expected<tracked_ptr<MdnsEngine>, io::error> mdns_start(const MdnsSettings& s) {
        auto e = mdns_open(s);
        if (!e) {
            return e;
        }
        if (auto refused = mdns_run(*e)) {
            return unexpected(*refused);
        }
        return e;
    }

    async::task<void> mdns_send_entry(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en, MdnsSend kind, bool unicast) noexcept {
        for (size_t i = 0; i < e->links.size(); ++i) {
            // rules-lint: ok the engine's own records; the suspensions are sends to a UDP socket, which no peer holds open
            std::vector<MdnsRecord> records;
            MdnsQuestion q;
            {
                std::lock_guard lock(e->m);
                if (e->stopped) {
                    co_return;
                }
                records = mdns_entry_records(*en, e->links[i], kind == MdnsSend::probe);
                if (kind == MdnsSend::probe) {
                    q.name = en->name();
                    q.type = dns_type::any;
                    q.unicast = unicast;
                } else if (kind == MdnsSend::goodbye) {
                    for (auto& r : records) {
                        r.ttl = 0;
                    }
                } else {
                    mdns_note_multicast(*e, i, records, sgcl::clock::now());   // §6: an announcement is a multicast of its records
                }
            }
            // the messages made after the lock: managed memory, and the
            // engine's lock is one a sweep's destructor takes
            // (mdns_lock_with_room); the records were read under it
            mdns_alloc_hook();
            vector<vector<byte>> messages = kind == MdnsSend::probe ? mdns_pack(0, 0, {q}, records, 1, {}, false)
                                                                     : mdns_pack(0, DnsFlagResponse | DnsFlagAuthoritative, {}, records, 0, {}, false);
            for (auto& m : messages) {
                co_await mdns_send(e, i, m, endpoint());
            }
        }
    }

    async::task<bool> mdns_entry_wait(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en, duration d) noexcept {
        optional<bool> v;
        co_await sgcl::async::select(en->poke.on_receive([&](optional<bool> x) { v = x; }), sgcl::async::timeout(d, [] {}));
        std::lock_guard lock(e->m);
        co_return !e->stopped && en->state != MdnsEntry::State::withdrawn;
    }

    async::task<void> mdns_run_entry(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en) noexcept {
        bool first = true;
        for (;;) {
            {
                std::lock_guard lock(e->m);
                if (e->stopped || en->state == MdnsEntry::State::withdrawn) {
                    break;
                }
                en->state = MdnsEntry::State::probing;
                en->conflict = false;
                en->lost = false;
            }
            duration delay = mdns_random_ms(0, 250);   // §8.1
            {
                std::lock_guard lock(e->m);
                time_point now = sgcl::clock::now();
                if (now - en->since > std::chrono::seconds(10)) {
                    en->since = now;
                    en->failures = 0;
                }
                if (en->failures >= 15) {
                    delay = std::chrono::seconds(5);   // §8.1: fifteen conflicts in ten seconds
                }
            }
            if (!co_await mdns_entry_wait(e, en, delay)) {
                break;
            }
            bool conflict = false, lost = false;
            for (int i = 0; i < 3 && !conflict && !lost; ++i) {
                co_await mdns_send_entry(e, en, MdnsSend::probe, i == 0 && first);
                time_point until = sgcl::clock::now() + std::chrono::milliseconds(250);
                for (;;) {
                    duration left = until - sgcl::clock::now();
                    if (left <= duration::zero()) {
                        break;
                    }
                    if (!co_await mdns_entry_wait(e, en, left)) {
                        co_return;
                    }
                    std::lock_guard lock(e->m);
                    if (en->conflict || en->lost) {
                        conflict = en->conflict;
                        lost = en->lost;
                        break;
                    }
                }
            }
            first = false;
            if (conflict) {
                std::lock_guard lock(e->m);
                en->rename();
                ++en->failures;
                continue;
            }
            if (lost) {
                if (!co_await mdns_entry_wait(e, en, std::chrono::seconds(1))) {   // §8.2: the loser probes again a second later
                    break;
                }
                continue;
            }
            {
                std::lock_guard lock(e->m);
                en->state = MdnsEntry::State::announced;
                en->conflict = false;
            }
            en->settled.try_send(true);
            co_await mdns_send_entry(e, en, MdnsSend::announce, false);   // §8.3: twice, a second apart
            bool again = false;
            if (!co_await mdns_entry_wait(e, en, std::chrono::seconds(1))) {
                break;
            }
            {
                std::lock_guard lock(e->m);
                again = en->conflict;
            }
            if (!again) {
                co_await mdns_send_entry(e, en, MdnsSend::announce, false);
            }
            // defended: until a conflict, the withdrawal or the stop
            while (!again) {
                if (!co_await mdns_entry_wait(e, en, std::chrono::hours(1))) {
                    co_return;
                }
                std::lock_guard lock(e->m);
                again = en->conflict;
            }
        }
        en->settled.try_send(false);
    }

    void mdns_add_entry(const tracked_ptr<MdnsEngine>& e, const tracked_ptr<MdnsEntry>& en) {
        {
            auto lock = mdns_lock_with_room(*e, e->entries);
            en->since = sgcl::clock::now();
            e->entries.push_back(en);   // into the room: nothing allocated under the lock
        }
        async::go(mdns_run_entry(e, en));
    }

    async::task<void> mdns_withdraw(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en) noexcept {
        bool announced;
        {
            std::lock_guard lock(e->m);
            announced = en->state == MdnsEntry::State::announced;
            en->state = MdnsEntry::State::withdrawn;
        }
        en->poke.try_send(true);
        if (announced) {
            co_await mdns_send_entry(e, en, MdnsSend::goodbye, false);
        }
        std::lock_guard lock(e->m);
        for (size_t i = 0; i < e->entries.size(); ++i) {
            if (e->entries[i] == en) {
                e->entries.erase(e->entries.begin() + ptrdiff_t(i));
                break;
            }
        }
    }

    async::task<DnsAnswer> mdns_resolve(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype) noexcept {
        if (ctx->settings.deadline != time_point() && sgcl::clock::now() >= ctx->settings.deadline) {
            co_return dns_outcome(DnsStatus::timeout);   // the lookup's own end: nothing asked past it, as of a server
        }
        MdnsSettings s;
        auto e = mdns_acquire(s);
        if (!e) {
            DnsAnswer a = dns_outcome(DnsStatus::failed);
            a.error = e.error();
            co_return a;
        }
        duration wait = ctx->settings.timeout > duration::zero() ? ctx->settings.timeout : MdnsLookupTime;
        time_point until = sgcl::clock::now() + wait;
        if (ctx->settings.deadline != time_point() && ctx->settings.deadline < until) {
            until = ctx->settings.deadline;   // the whole lookup's end (DnsSettings::deadline)
        }
        // rules-lint: ok the program's names, held for the call it awaits
        std::vector<MdnsAsk> questions;
        questions.push_back(MdnsAsk{qname, qtype});
        bool shared = qtype == dns_type::ptr;
        auto got = co_await mdns_query(*e, questions, false, until,
                                       [shared](const std::vector<MdnsCached>& c) { return !shared && !c.empty(); }, ctx->stop);
        mdns_release(*e);
        DnsAnswer out;
        out.end = qname;
        if (ctx->stop.stop_requested()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        for (auto& c : got) {
            bool dup = false;
            for (auto& o : got) {
                if (&o == &c) {
                    break;
                }
                dup = dup || o.r.same(c.r);
            }
            DnsRecordData d;
            if (!dup && c.r.type == qtype && mdns_record_data(c.r, d)) {
                out.records.push_back(std::move(d));
            }
        }
        out.status = out.records.empty() ? DnsStatus::nxdomain : DnsStatus::ok;
        co_return out;
    }
}

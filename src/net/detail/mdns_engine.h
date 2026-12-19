//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/mdns_message.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/socket.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <initializer_list>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unistd.h>
#include <utility>
#include <vector>

// Multicast DNS (RFC 6762): the engine under net::mdns and net::dns_sd.
//
// An engine is a socket per interface and family, each bound to the port
// 5353 of its family's wildcard with SO_REUSEADDR and SO_REUSEPORT (so
// that the system's responder, mDNSResponder on macOS or Avahi, keeps its
// own socket at the port beside it) and joined to 224.0.0.251 or ff02::fb
// on its interface alone, which is also the one it sends by, with a TTL
// (hop limit) of 255 (§11) and the multicast loopback on, so that the
// other programs of the machine hear it. A task per socket reads what
// comes; a message the engine sent itself, looped back, is known by its
// bytes and dropped. A message whose source is not on one of the engine's
// links is dropped (§11), as is one of another opcode or an rcode (§18),
// and a response that came with an IP TTL other than 255 (§11: it passed
// a router, whatever its source says); a probe that came so is answered,
// but its records do not count against the entries. The engine's unicast
// goes out with a TTL of 255 too.
//
// The querier (§5): questions asked once (a lookup) or again and again (a
// browse: the first after 20-120 ms, the next a second later, then each
// interval twice the last, up to an hour, §5.2), the answers the cache
// holds and the querier believes past half their TTL listed in the query
// so that responders leave them out (known-answer suppression, §7.1), a
// record asked again at 80, 85, 90 and 95% of its TTL while a question
// wants it (§5.2), the cache (§10): records as they came, a goodbye (TTL
// 0) or a cache-flush (§10.2) of the records of a name and type older
// than a second making them expire a second later, an expired record
// removed and told. What the cache gains and loses goes to the inboxes of
// the questions it answers. The cache of the shared engine of lookups
// and browses keeps what passes on the link too (§10: a responder
// multicasts a record at most once a second, §6, so that a querier that
// heard it a moment ago asks in vain): of the records no question wants
// it takes new ones in place of the oldest once MdnsUnwantedLimit are
// held, never at the cost of one a question wants, and the records of a
// question let go give way like them; a responder's own engine keeps
// only what a question wants (none: it asks nothing). At most
// MdnsGroupLimit of a name and type and MdnsCacheLimit in all, each
// believed for at most MdnsOtherTtl (75 minutes) whatever its TTL says;
// an inbox holds at most MdnsInboxLimit changes not yet taken.
//
// The responder (§6, §8, §9): the records of entries (a host's addresses,
// a service of DNS-SD: SRV, TXT, its PTRs) probed for (three queries for
// the names 250 ms apart, the proposed records in the authority section,
// the first QU; a response with a conflicting record or a simultaneous
// probe that wins the tie-break of §8.2 is a conflict), renamed on a
// conflict ("name (2)", a host "name-2"; after 15 conflicts in ten
// seconds a wait of five seconds, §8.1), announced twice a second apart
// (§8.3), answered (the records of a question, less its known answers;
// those of a name owned uniquely at once, shared ones after 20-120 ms
// (§6); the PTR's SRV, TXT and addresses, the SRV's addresses in the
// additional section, as DNS-SD §12 asks; a question with QU, or from a
// port other than 5353 (legacy unicast, §6.7: the id and question echoed,
// TTLs of 10 s at most, no cache-flush bit), answered by unicast; a record
// multicast on a link at most once a second, once in 250 ms in an answer
// to a probe, §6), and a conflict after the announcement taken back to
// probing (§9). Its
// addresses on an interface are that interface's. A goodbye (the records
// with TTL 0) goes out when an entry is withdrawn and when the engine
// stops.
//
// Interfaces chosen at the start; one that comes up later is not joined.
namespace sgcl::inline v1::net::detail {
    // What the cache and an inbox hold at most (§10 sets no bound; a host
    // on the link answering with thousands of records would otherwise grow
    // them without end, and each record taken is a pass over the cache):
    // the records of one name and type (a browse of a busy type finds
    // hundreds of instances, not thousands), the records in all, the
    // changes an inbox keeps for a reader that does not take them; and of
    // the records in all, those no question wants (what the shared engine
    // heard on the link: a flood of them takes no room a question needs)
    inline constexpr size_t MdnsGroupLimit = 256;
    inline constexpr size_t MdnsCacheLimit = 4096;
    inline constexpr size_t MdnsInboxLimit = 4096;
    inline constexpr size_t MdnsUnwantedLimit = 1024;
    inline constexpr size_t MdnsUnicastReplyLimit = 256;   // the addresses answered by unicast to doubtful queries within a second

    // A question of a lookup or a browse: a name and a type
    struct MdnsAsk {
        DnsName name;
        uint16_t type = 0;
    };

    // The interfaces and families of an engine
    struct MdnsSettings {
        vector<network_interface> interfaces;   // empty: every interface up, multicast, with an address (loopback only when there is no other)
        bool v4 = true;
        bool v6 = true;
    };

    struct MdnsLink {
        udp::socket s;
        network_interface ifi;
        bool v6 = false;
        endpoint group;
    };

    // A record of the cache: as it came, when, and when it ends
    struct MdnsCached {
        MdnsRecord r;
        uint32_t interface_index = 0;
        time_point received;
        time_point expires;
        int refreshed = 0;      // the refresh queries sent of the four (§5.2)
        bool wanted = false;    // a question wanted it when it came or since; else it gives way first
        uint64_t key = 0;       // mdns_key of r: the cache's index
    };

    // A unicast reply to a query whose TTL says it may have passed a
    // router and whose destination is not known (mdns_respond)
    struct MdnsUnicastReply {
        ip_address to;
        time_point at;
    };

    // A record no question wants, by when it came: the oldest first, the
    // one to give way (MdnsEngine::cache_unwanted)
    struct MdnsAge {
        time_point received;
        uint32_t position = 0;  // in MdnsEngine::cache

        bool operator<(const MdnsAge& o) const noexcept {
            return received < o.received || (received == o.received && position < o.position);
        }
    };

    // A record's name, its letters folded (RFC 4343), and its type through
    // the per-process keyed hash: the key of the cache's index, so that a
    // record of a message finds its name and type without a pass over the
    // cache, and which names share a key is not known outside the process
    inline uint64_t mdns_key(const MdnsRecord& r) noexcept {
        uint8_t folded[DnsMaxName + 2];
        const size_t n = r.name.size;
        for (size_t i = 0; i < n; ++i) {
            const uint8_t x = r.name.bytes[i];
            folded[i] = uint8_t(x | (uint8_t(x - 'A') < 26 ? 0x20 : 0));
        }
        folded[n] = uint8_t(r.type >> 8);
        folded[n + 1] = uint8_t(r.type);
        return hash_bytes(folded, n + 2);
    }

    // What the cache gained or lost, for an inbox
    struct MdnsChange {
        bool added = false;
        MdnsRecord record;
        uint32_t interface_index = 0;
    };

    // The questions of a lookup or a browse, and what came for them
    struct MdnsInbox {
        SGCL_INLINE_HOT MdnsInbox() noexcept
        : ready(1) {
        }

        std::vector<MdnsAsk> questions;   // plain: the questions of one browse or lookup, the program's (DESIGN 886)
        std::mutex m;
        std::deque<MdnsChange> queue;   // plain: the changes not yet taken by the program, at most MdnsInboxLimit (DESIGN 886)
        bool closed = false;
        async::detail::ChannelState<bool> ready;
        std::atomic<bool> poke_owed = {false};   // on a hold's list of pokes (MdnsPokes): set under the engine's lock, cleared by the list's owner after it
        tracked_ptr<MdnsInbox> poke_next;        // that list's next, written by the hold that links it and by the owner that pokes it, never at once

        bool wants(const MdnsRecord& r) const noexcept {
            for (auto& [name, type] : questions) {
                if ((type == r.type || type == dns_type::any) && name == r.name) {
                    return true;
                }
            }
            return false;
        }

        // A change for the reader; dropped when MdnsInboxLimit wait
        // already (a browser not read: what comes past them is lost, and
        // the cache answers a resolve all the same)
        SGCL_API void push(MdnsChange c);

        // push's first half, for a caller that holds the engine's lock: the
        // change queued (plain memory under the inbox's own lock), true
        // when it was; the reader's wake is the caller's, after the
        // engine's lock (MdnsPokes)
        SGCL_API bool queue_change(MdnsChange c);

        optional<MdnsChange> pop() {
            std::lock_guard lock(m);
            if (queue.empty()) {
                return nullopt;
            }
            MdnsChange c = std::move(queue.front());
            queue.pop_front();
            return c;
        }

        void close() {
            {
                std::lock_guard lock(m);
                closed = true;
            }
            ready.try_send(false);
        }

        bool is_closed() {
            std::lock_guard lock(m);
            return closed;
        }
    };

    // A question asked again and again (§5.2)
    struct MdnsAsking {
        DnsName name;
        uint16_t type = 0;
        time_point next;
        duration interval = {};
        int users = 0;
    };

    // One name the responder owns: a host's addresses, or a service
    struct MdnsEntry {
        enum class State : uint8_t {
            probing,
            announced,
            withdrawn
        };

        SGCL_INLINE_HOT MdnsEntry() noexcept
        : poke(1)
        , settled(1) {
        }

        bool host = false;
        // plain: a name (the label as asked) (DESIGN 886)
        std::string base;                       // the label as asked
        // plain: a name (the label as it is now) (DESIGN 886)
        std::string label;                      // as it is now: after renames, "name (2)", "host-2"
        int number = 1;
        DnsName type;                           // a service's "_http._tcp.local." (root for a host)
        DnsName domain;                         // "local."
        DnsName target;                         // a service's host
        uint16_t port = 0;
        // plain: the TXT rdata, one record's (at most 64 KB) (DESIGN 886)
        std::string txt;                        // the TXT rdata
        // plain: the service's subtypes, the program's (DESIGN 886)
        std::vector<DnsName> subtypes;          // "_printer._sub._http._tcp.local."
        State state = State::probing;
        bool conflict = false;                  // seen by the reader: rename
        bool lost = false;                      // a simultaneous probe won: probe again in a second
        int failures = 0;                       // conflicts since `since`
        time_point since;
        async::detail::ChannelState<bool> poke;     // wakes the entry's task
        async::detail::ChannelState<bool> settled;  // the first probing done
        std::atomic<bool> poke_owed = {false};      // on a hold's list of pokes (MdnsPokes), as an inbox's
        tracked_ptr<MdnsEntry> poke_next;           // that list's next

        // The entry's own name: the label before the type (a service's
        // instance) or the domain (a host)
        DnsName name() const noexcept {
            DnsName out;
            size_t len = label.size();
            const DnsName& rest = host ? domain : type;
            if (len == 0 || len > DnsMaxLabel || len + 1 + rest.size > DnsMaxName) {
                return out;
            }
            out.bytes[0] = uint8_t(len);
            copy_bytes(out.bytes + 1, label.data(), len);
            copy_bytes(out.bytes + 1 + len, rest.bytes, rest.size);
            out.size = uint16_t(1 + len + rest.size);
            return out;
        }

        // Whether a name is one the entry's records are owned by: its own,
        // a service's type, its subtypes, _services._dns-sd._udp of its
        // domain; compared before the records are made
        SGCL_API bool owns_name(const DnsName& n) const noexcept;

        SGCL_API DnsName services_name() const noexcept;

        // The next name after a conflict (§9): "name (2)", "name (3)", or
        // for a host "name-2"
        void rename() {
            ++number;
            std::string suffix = host ? "-" + std::to_string(number) : " (" + std::to_string(number) + ")";
            std::string b = base;
            if (b.size() + suffix.size() > DnsMaxLabel) {
                b.resize(DnsMaxLabel - suffix.size());
            }
            label = b + suffix;
        }
    };

    // A test's hook, called where a hold's pokes are sent, after the
    // engine's lock (tests/net/mdns.cpp: a collection whose sweep runs a
    // browser's or a responder's destructor, which takes the engine's
    // lock). The library's (mdns_engine.cpp)
    SGCL_API extern constinit std::atomic<void (*)()> mdns_poke_test_hook;

    // The wakes a hold of the engine's lock owes: the inboxes it queued a
    // change into, the entries it told of a conflict or a lost probe. A
    // send into a channel may make managed memory (a receiver put back on
    // the waiters' list, a node of their queue; a wake from a thread that
    // is no worker, a node of the scheduler's queue), and the engine's lock
    // is taken by destructors the sweep runs (~BrowserState,
    // ~ResponderState), so no send is made under it (RULES 3.8, DESIGN 684,
    // 1509): the hold links what it owes into a list through the inboxes
    // and entries themselves (words stored, nothing made), and fire() sends
    // after the lock. One that is on another hold's list already is left
    // there: that list's owner sends after this hold's change is queued
    // (its clear of the mark, an exchange, comes after this hold's), and
    // the reader takes every change queued. On a frame or a stack, fired
    // by its owner after the lock on every way out of the hold that filled
    // it, before any suspension (an inbox left marked would never be
    // linked, and so never woken, again)
    class MdnsPokes {
    public:
        MdnsPokes() noexcept = default;
        MdnsPokes(const MdnsPokes&) = delete;
        MdnsPokes& operator=(const MdnsPokes&) = delete;

        // Under the engine's lock
        void add(const tracked_ptr<MdnsInbox>& in) noexcept {
            if (!in->poke_owed.exchange(true, std::memory_order_acq_rel)) {
                in->poke_next = _inboxes;
                _inboxes = in;
            }
        }

        void add(const tracked_ptr<MdnsEntry>& en) noexcept {
            if (!en->poke_owed.exchange(true, std::memory_order_acq_rel)) {
                en->poke_next = _entries;
                _entries = en;
            }
        }

        bool empty() const noexcept {
            return !_inboxes && !_entries;
        }

        // After the engine's lock: every inbox's reader and every entry's
        // task woken, quietly (rule 5 of async: a wake that cannot start the
        // workers queues the task for their next start)
        SGCL_API void fire() noexcept;

    private:
        tracked_ptr<MdnsInbox> _inboxes;
        tracked_ptr<MdnsEntry> _entries;
    };

    // A record the responder multicast on a link, and when (§6)
    struct MdnsMulticast {
        size_t link = 0;
        MdnsRecord r;
        time_point at;
    };

    class MdnsEngine {
    public:
        SGCL_INLINE_HOT MdnsEngine() noexcept
        : wake(1) {
        }

        std::mutex m;
        vector<MdnsLink> links;                     // made at the start, closed at the stop
        // plain: the links' interface addresses, a few (DESIGN 886)
        std::vector<ip_address> own;                // the addresses of every link's interface
        // plain: the links' networks, a few (DESIGN 886)
        std::vector<ip_network> networks;           // and their networks, for the source check
        std::vector<MdnsCached> cache;   // plain: the records cached, at most MdnsCacheLimit (4096) (DESIGN 886)
        // the cache's index, kept by the mdns_cache_* functions alone: the
        // positions of the records of a key (mdns_key: a name and type, a
        // few names that share it), and the records no question wants, the
        // oldest first; so that a record taken costs its group, not a pass
        // over the cache
        std::unordered_map<uint64_t, std::vector<uint32_t>> cache_index;   // plain: the cache's index, at most MdnsCacheLimit records under it (DESIGN 886)
        std::set<MdnsAge> cache_unwanted;   // plain: the cache's records no question wants, at most MdnsCacheLimit (DESIGN 886)
        vector<tracked_ptr<MdnsInbox>> inboxes;
        std::vector<MdnsAsking> asking;   // plain: the program's questions being asked (DESIGN 886)
        vector<tracked_ptr<MdnsEntry>> entries;
        // plain: the responder's own records multicast within the last second (DESIGN 886)
        std::vector<MdnsMulticast> multicast;       // the responder's records multicast within the last second
        // plain: the addresses answered by unicast within the last second, at most MdnsUnicastReplyLimit (DESIGN 886)
        std::vector<MdnsUnicastReply> unicast_replies;   // the addresses answered by unicast within the last second, to a doubtful query
        uint64_t sent[64] = {};                     // the hashes of what it sent lately
        time_point sent_at[64] = {};
        size_t sent_next = 0;
        bool stopped = false;
        bool passive = false;                       // the shared engine (mdns_acquire): it caches what no question wants too
        int users = 0;                              // a shared engine's lookups and browses: under the hub's lock (MdnsHub::m)
        string key;                                 // a shared engine's settings (mdns_key), set before the hub holds it
        tracked_ptr<MdnsEngine> hub_next;           // the hub's next engine (MdnsHub::first): under the hub's lock
        async::detail::ChannelState<bool> wake;     // the timer task, woken for a new question

        // Its own message looped back, by its bytes, within two seconds
        SGCL_API bool is_own(const uint8_t* p, size_t n) noexcept;

        void note_sent(const uint8_t* p, size_t n) noexcept {
            uint64_t h = hash_bytes(p, n);
            std::lock_guard lock(m);
            sent[sent_next] = h;
            sent_at[sent_next] = sgcl::clock::now();
            sent_next = (sent_next + 1) % 64;
        }

        SGCL_API bool on_link(const ip_address& from) const noexcept;

        SGCL_API bool owns(const std::string& rdata, uint16_t type) const noexcept;
    };

    // A test's hook, called where an engine, a vector's room or a message
    // of the engine is made, with no lock of the hub or of the engine held
    // (tests/net/mdns.cpp: a collection whose sweep runs a browser's
    // destructor, as an allocation at the memory ceiling forces one). The
    // library's (mdns_engine.cpp)
    SGCL_API extern constinit std::atomic<void (*)()> mdns_alloc_test_hook;

    SGCL_INLINE_HOT void mdns_alloc_hook() {
        if (auto hook = mdns_alloc_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
    }

    // The engine's lock, held, with room for one more element of a vector
    // it guards (the inboxes, the entries). The engine's lock is taken by
    // destructors the collector's sweep runs (~BrowserState through
    // mdns_unsubscribe and mdns_stop, ~ResponderState through mdns_stop), so
    // no managed memory is allocated under it (RULES 3.8, DESIGN 684): a
    // full vector's larger buffer is made with the lock let go, and under
    // the next hold the elements are copied into its reserved room (words
    // stored, nothing allocated) and the buffers swapped; the hold that
    // finds the vector grown meanwhile by another thread looks again. No
    // send into a channel under it either: a hold's wakes go after it
    // (MdnsPokes)
    template<class T>
    std::unique_lock<std::mutex> mdns_lock_with_room(MdnsEngine& e, vector<T>& v) {
        vector<T> grown;
        std::unique_lock lock(e.m);
        while (v.size() == v.capacity()) {
            if (grown.capacity() > v.size()) {
                for (auto& x : v) {
                    // rules-lint: ok grown's room was made with the lock let go of and holds every element (grown.capacity() > v.size()): the push_back allocates nothing
                    grown.push_back(x);
                }
                v.swap(grown);   // the old buffer let go of with `grown`, which allocates nothing
                break;
            }
            const size_t need = v.size() < 4 ? 4 : v.size() * 2;
            lock.unlock();
            mdns_alloc_hook();
            vector<T> made;
            made.reserve(need);
            grown.swap(made);
            lock.lock();
        }
        return lock;
    }

    SGCL_INLINE_HOT duration mdns_ms(uint32_t ms) noexcept {
        return std::chrono::milliseconds(ms);
    }

    SGCL_INLINE_HOT duration mdns_random_ms(uint32_t from, uint32_t to) noexcept {
        return mdns_ms(from + dns_random_upto(to - from));
    }

    // A name of labels: each a label given, then the rest
    inline bool mdns_name(std::initializer_list<std::string_view> labels, const DnsName& rest, DnsName& out) noexcept {
        size_t w = 0;
        for (auto l : labels) {
            if (l.empty() || l.size() > DnsMaxLabel || w + 1 + l.size() + rest.size > DnsMaxName) {
                return false;
            }
            out.bytes[w] = uint8_t(l.size());
            copy_bytes(out.bytes + w + 1, l.data(), l.size());
            w += 1 + l.size();
        }
        if (w + rest.size > DnsMaxName) {
            return false;
        }
        copy_bytes(out.bytes + w, rest.bytes, rest.size);
        out.size = uint16_t(w + rest.size);
        return true;
    }

    // The first label of a name, and the name after it
    SGCL_API std::string_view mdns_first_label(const DnsName& n) noexcept;

    SGCL_API DnsName mdns_parent(const DnsName& n) noexcept;

    // Whether a name ends with "local." (RFC 6762 §3), or lies under a
    // reverse zone of link-local addresses (§4: 254.169.in-addr.arpa.,
    // the ip6.arpa. of fe80::/10)
    SGCL_API bool mdns_is_local(const DnsName& n) noexcept;

    // --- the responder's records ----------------------------------------------

    SGCL_API MdnsRecord mdns_ptr(const DnsName& owner, const DnsName& target, uint32_t ttl);

    // An entry's records on a link: a host's addresses (that interface's),
    // a service's SRV and TXT (unique) and PTRs (shared); `unique_only`
    // for a probe
    SGCL_API std::vector<MdnsRecord> mdns_entry_records(const MdnsEntry& e, const MdnsLink& link, bool unique_only);

    // --- sending --------------------------------------------------------------

    // A message sent on a link, to its group or to one address; the bytes
    // noted, to be known when they loop back
    inline async::task<void> mdns_send(tracked_ptr<MdnsEngine> e, size_t link, vector<byte> message, endpoint to) noexcept {
        if (message.empty() || link >= e->links.size()) {
            co_return;
        }
        e->note_sent(reinterpret_cast<const uint8_t*>(message.data()), message.size());
        const MdnsLink& l = e->links[link];
        (void)co_await l.s.async_send_to(message, to.is_valid() ? to : l.group);   // a link gone: the next send says so again, nothing to do
    }

    inline vector<byte> mdns_bytes(const uint8_t* p, size_t n) {
        vector<byte> v(n);
        copy_bytes(v.data(), p, n);
        return v;
    }

    // Records into messages under the size limit, as many as fit in each:
    // `questions` in the first alone (a probe's, a query's), the records
    // into answers or (a probe) authorities; each message handed to `sink`
    // (its bytes on this frame's buffer), and the count of the additional
    // records that fit, the first of them in order, returned. The same
    // input makes the same messages: a count taken under the engine's lock
    // (a sink that keeps nothing, no managed memory) and the messages made
    // after it agree (mdns_respond)
    template<class Sink>
    size_t mdns_pack_each(uint16_t id, uint16_t flags, const std::vector<MdnsQuestion>& questions, const std::vector<MdnsRecord>& records,
                          int section, const std::vector<MdnsRecord>& additionals, bool legacy, Sink&& sink) {
        uint8_t buf[MdnsSendLimit];
        size_t next = 0, next_add = 0;
        bool first = true;
        while (first || next < records.size()) {
            MdnsWriter w(buf, sizeof(buf), id, flags);
            if (first || legacy) {
                for (auto& q : questions) {
                    w.question(q.name, q.type, q.unicast);
                }
            }
            size_t put = 0;
            while (next < records.size()) {
                const MdnsRecord& r = records[next];
                uint32_t ttl = legacy && r.ttl > MdnsLegacyTtl ? MdnsLegacyTtl : r.ttl;
                if (!w.record(section, r, ttl, r.unique && !legacy && flags & DnsFlagResponse)) {
                    break;
                }
                ++next;
                ++put;
            }
            if (put == 0 && next < records.size() && !(first && !questions.empty())) {
                ++next;   // a record larger than a message: left out
                continue;
            }
            while (next == records.size() && next_add < additionals.size()) {
                const MdnsRecord& r = additionals[next_add];
                uint32_t ttl = legacy && r.ttl > MdnsLegacyTtl ? MdnsLegacyTtl : r.ttl;
                if (!w.record(2, r, ttl, r.unique && !legacy)) {
                    break;   // the rest of the additional records: optional, left out (§6)
                }
                ++next_add;
            }
            size_t n = w.finish();
            if (n && !w.empty()) {
                sink(static_cast<const uint8_t*>(buf), n);
            }
            first = false;
        }
        return next_add;   // the first of them, in order: the rest did not fit
    }

    inline vector<vector<byte>> mdns_pack(uint16_t id, uint16_t flags, const std::vector<MdnsQuestion>& questions, const std::vector<MdnsRecord>& records,
                                               int section, const std::vector<MdnsRecord>& additionals, bool legacy, size_t* additionals_put = nullptr) {
        vector<vector<byte>> out;
        size_t put = mdns_pack_each(id, flags, questions, records, section, additionals, legacy, [&out](const uint8_t* p, size_t n) {
            out.push_back(mdns_bytes(p, n));
        });
        if (additionals_put) {
            *additionals_put = put;
        }
        return out;
    }

    // --- the querier ----------------------------------------------------------

    // The cache's records of a question, believed past `fraction` of their
    // TTL (the known answers of a query: half, §7.1)
    inline std::vector<MdnsRecord> mdns_known(MdnsEngine& e, const DnsName& name, uint16_t type, double fraction) {
        std::vector<MdnsRecord> out;
        time_point now = sgcl::clock::now();
        for (auto& c : e.cache) {
            if ((c.r.type == type || type == dns_type::any) && c.r.name == name && c.expires > now) {
                double left = std::chrono::duration<double>(c.expires - now).count();
                if (left >= double(c.r.ttl) * fraction) {
                    MdnsRecord r = c.r;
                    r.ttl = uint32_t(left);
                    out.push_back(std::move(r));
                }
            }
        }
        return out;
    }

    // Queries of questions on every link, with their known answers
    // rules-lint: ok the program's questions, held for the call it awaits
    inline async::task<void> mdns_ask(tracked_ptr<MdnsEngine> e, std::vector<MdnsQuestion> questions) noexcept {
        // rules-lint: ok the engine's own cache records; the waits end at the query's deadline (mdns options' timeout, 2 s when zero;
        // sgcl/net/mdns.h)
        std::vector<MdnsRecord> known;
        {
            std::lock_guard lock(e->m);
            for (auto& q : questions) {
                auto k = mdns_known(*e, q.name, q.type, 0.5);
                known.insert(known.end(), k.begin(), k.end());
            }
        }
        for (auto& k : known) {
            k.unique = false;   // a known answer carries no cache-flush bit
        }
        auto messages = mdns_pack(0, 0, questions, known, 0, {}, false);
        for (size_t i = 0; i < e->links.size(); ++i) {
            for (auto& m : messages) {
                co_await mdns_send(e, i, m, endpoint());
            }
        }
    }

    // --- the cache's index: every change of MdnsEngine::cache through these,
    // the engine's lock held --------------------------------------------------

    SGCL_API void mdns_cache_attach(MdnsEngine& e, size_t pos);

    SGCL_API void mdns_cache_detach(MdnsEngine& e, size_t pos) noexcept;

    inline void mdns_cache_add(MdnsEngine& e, MdnsCached c) {
        e.cache.push_back(std::move(c));
        mdns_cache_attach(e, e.cache.size() - 1);
    }

    inline void mdns_cache_replace(MdnsEngine& e, size_t pos, MdnsCached c) {
        mdns_cache_detach(e, pos);
        e.cache[pos] = std::move(c);
        mdns_cache_attach(e, pos);
    }

    // The record at pos out, the last one moved into its place
    SGCL_API void mdns_cache_remove(MdnsEngine& e, size_t pos);

    inline void mdns_cache_set_wanted(MdnsEngine& e, size_t pos, bool wanted) {
        MdnsCached& c = e.cache[pos];
        if (c.wanted == wanted) {
            return;
        }
        c.wanted = wanted;
        if (wanted) {
            e.cache_unwanted.erase(MdnsAge{c.received, uint32_t(pos)});
        } else {
            e.cache_unwanted.insert(MdnsAge{c.received, uint32_t(pos)});
        }
    }

    SGCL_API void mdns_cache_set_received(MdnsEngine& e, size_t pos, time_point received);

    // Whether a question of the engine wants a record: an inbox's (a
    // lookup's, a browse's) or one asked again and again
    inline bool mdns_wanted(const MdnsEngine& e, const MdnsRecord& r) noexcept {
        for (auto& in : e.inboxes) {
            if (in->wants(r)) {
                return true;
            }
        }
        for (auto& a : e.asking) {
            if ((a.type == r.type || a.type == dns_type::any) && a.name == r.name) {
                return true;
            }
        }
        return false;
    }

    // A response's records into the cache (§10): each new one told to the
    // inboxes that want it, a goodbye or a cache-flush making the records
    // it ends expire a second later. A record past MdnsGroupLimit of its
    // name and type is left out; one no question wants is taken only by
    // the shared engine, while fewer than MdnsUnwantedLimit of them are
    // held, else in place of the oldest of them; past MdnsCacheLimit in
    // all a record takes the place of the oldest no question wants, and
    // is left out when a question wants every record held. A TTL past
    // MdnsOtherTtl is taken as that. A record costs its group through the
    // cache's index (the flush, the record found, the group counted), and
    // the oldest no question wants is the first of cache_unwanted
    // The lock held: the inboxes' wakes go into `pokes`, which its owner
    // fires after the lock
    SGCL_API void mdns_take(MdnsEngine& e, const MdnsMessage& msg, uint32_t interface_index, MdnsPokes& pokes);

    // The cache's expired records out, told; the next point something is
    // due: an expiry, a refresh of a record a question wants, a question.
    // The lock held: the inboxes' wakes go into `pokes`
    SGCL_API time_point mdns_expire(MdnsEngine& e, std::vector<MdnsQuestion>& refresh, MdnsPokes& pokes);

    // The timer task: questions asked when due, refreshes, expiries
    SGCL_API async::task<void> mdns_timer(tracked_ptr<MdnsEngine> e) noexcept;

    // --- the responder --------------------------------------------------------

    SGCL_API bool mdns_rr_less(const MdnsRecord& a, const MdnsRecord& b) noexcept;

    // §8.2: the records of the two probes sorted and compared in turn; the
    // first difference decides, and of two that agree as far as the
    // shorter goes the longer wins. Negative: ours lose
    SGCL_API int mdns_tie_break(std::vector<MdnsRecord> ours, std::vector<MdnsRecord> theirs) noexcept;

    // What a message says to the entries: a response's record of a name
    // the responder owns uniquely, its type and class, with other rdata
    // (and not one of the machine's own addresses), is a conflict (§9); a
    // probe of such a name whose records win the tie-break makes a probing
    // entry probe again a second later (§8.2). The lock held: the entries'
    // pokes go into `pokes`
    SGCL_API void mdns_check_entries(MdnsEngine& e, const MdnsMessage& msg, size_t link, MdnsPokes& pokes);

    // The additional records of answers (DNS-SD §12): a PTR's SRV, TXT and
    // the SRV's addresses, an SRV's addresses; none already among the
    // answers
    SGCL_API std::vector<MdnsRecord> mdns_additionals(MdnsEngine& e, size_t link, const std::vector<MdnsRecord>& answers);

    // What a query is answered with: the announced records of its
    // questions less its known answers, their additional records, whether
    // by unicast (a question with QU that is answered, or legacy) and
    // whether a shared record is among them. Each of our records a
    // question asks for is weighed once, however many questions ask for
    // it, and each known answer is read once: the work is the questions
    // and the known answers times our records, never questions times
    // known answers (review net-io M1). The engine's lock held
    struct MdnsReply {
        std::vector<MdnsRecord> answers;
        std::vector<MdnsRecord> additionals;
        bool unicast = false;
        bool shared = false;
    };

    SGCL_API MdnsReply mdns_reply(MdnsEngine& e, size_t link, const MdnsMessage& msg, bool legacy);

    // §6: a record multicast on a link at most once a second; in an
    // answer to a probe (a query with records in its authority section)
    // once in 250 ms. The records of a reply multicast sooner than `gap`
    // left out; the log of what went out pruned of what is a second old.
    // The engine's lock held
    SGCL_API void mdns_rate_limit(MdnsEngine& e, size_t link, std::vector<MdnsRecord>& records, duration gap, time_point now) noexcept;

    // The records multicast on a link now, noted for mdns_rate_limit. The
    // log holds only the responder's own records, a second's worth: pruned
    // here too, so that announcements on a link no query comes from (a
    // service renamed, published again with other records) do not grow it
    SGCL_API void mdns_note_multicast(MdnsEngine& e, size_t link, const std::vector<MdnsRecord>& records, time_point now);

    // The messages of a reply: legacy ones with the query's id and
    // questions, TTLs of 10 s at most and no cache-flush bit (§6.7); the
    // additional records that fit counted into `additionals_put`
    SGCL_API vector<vector<byte>> mdns_reply_messages(const MdnsMessage& msg, const MdnsReply& reply, bool legacy, size_t* additionals_put = nullptr);

    // How many of a reply's additional records its messages hold (the
    // first of them, in order), counted without making the messages: no
    // managed memory, so under the engine's lock (mdns_respond)
    SGCL_API size_t mdns_reply_fit(const MdnsMessage& msg, const MdnsReply& reply, bool legacy);

    // Messages sent to a link's group after a wait
    SGCL_API async::task<void> mdns_send_later(tracked_ptr<MdnsEngine> e, size_t link, vector<vector<byte>> messages, duration wait) noexcept;

    // A query answered from the announced entries: at once, by the reader
    // of the link, when nothing waits. A multicast reply leaves out what
    // went out on the link less than a second ago (§6). A `doubtful` query
    // (a TTL other than 255, its destination not known: mdns_handle) is
    // answered by unicast to an address at most once a second, and to at
    // most MdnsUnicastReplyLimit addresses a second: a host off the link
    // that sends queries in a third party's name cannot make this one
    // answer that party again and again (§5.5)
    SGCL_API async::task<void> mdns_respond(tracked_ptr<MdnsEngine> e, size_t link, MdnsMessage msg, endpoint from, bool doubtful = false) noexcept;

    // A message that came on a link: the querier's cache, the responder's
    // entries and answers. `ttl` is the IP TTL it came with (-1: the
    // socket never asked, -2: asked and not given) and `to` the address it
    // was sent to (empty: not known). A message with another TTL than 255,
    // -2 among them, may have passed a router (§11): a response is
    // dropped; a query sent to this host's unicast address is ignored
    // (§5.5; one of a loopback source, this host's own, aside), one sent
    // to the group answered (its answer goes to the link or to the asker,
    // by unicast at most once a second when its destination is not known:
    // mdns_respond) but its probe's records do not count against the
    // entries, so that a host off the link cannot keep one probing
    SGCL_API async::task<void> mdns_handle(tracked_ptr<MdnsEngine> e, size_t link, const uint8_t* p, size_t n, endpoint from, int ttl = -1, ip_address to = {}) noexcept;

    SGCL_API async::task<void> mdns_read_link(tracked_ptr<MdnsEngine> e, size_t link) noexcept;

    // --- the engine's life ----------------------------------------------------

    // The interfaces of an engine whose settings name none, when not every
    // one: set in the tests alone, which keep to the loopback. The
    // library's (mdns_engine.cpp), one per process when it is shared
    struct MdnsInterfacesBox {
        vector<network_interface> interfaces;
    };

    SGCL_API vector<network_interface>& mdns_default_interfaces() noexcept;

    // The interfaces an engine uses
    SGCL_API vector<network_interface> mdns_choose(const MdnsSettings& s);

    inline string mdns_key(const MdnsSettings& s) {
        std::string k = s.v4 ? "4" : "-";
        k += s.v6 ? "6" : "-";
        for (auto& i : s.interfaces) {
            k += '|';
            k += std::to_string(i.index);
        }
        return string(std::string_view(k));
    }

    // An engine made: its sockets on the interfaces, no task yet.
    // EADDRNOTAVAIL when no interface could be joined, the error of the
    // first that could not otherwise
    SGCL_API expected<tracked_ptr<MdnsEngine>, io::error> mdns_open(const MdnsSettings& s);

    // The engine's tasks started, every one or none: its links' readers and
    // its timer. Each async::go queues its task before it starts the
    // workers (rule 5 of async), so where their start is refused
    // (std::system_error) the walk goes on to the end, the engine is
    // stopped (its sockets closed, its queued tasks ending at the workers'
    // next start) and the first refusal is the error, with the system's
    // code (DESIGN 1145); none in a QuietWakes scope (dns_sd::browse)
    SGCL_API optional<io::error> mdns_run(const tracked_ptr<MdnsEngine>& e) noexcept;

    // An engine made and started (mdns_open, mdns_run)
    SGCL_API expected<tracked_ptr<MdnsEngine>, io::error> mdns_start(const MdnsSettings& s);

    // Stopped: the sockets closed, the timer ended, the inboxes told. The
    // inboxes taken by a swap, which allocates nothing: the engine's lock is
    // one a sweep's destructor takes (mdns_lock_with_room)
    inline void mdns_stop(MdnsEngine& e) noexcept {
        vector<tracked_ptr<MdnsInbox>> inboxes;
        {
            std::lock_guard lock(e.m);
            if (e.stopped) {
                return;
            }
            e.stopped = true;
            inboxes.swap(e.inboxes);
        }
        // the inboxes' readers and the timer's task woken quietly (DESIGN
        // 1130): noexcept, and a wake where the workers cannot start would
        // end the program at the first and leave the rest asleep; their
        // tasks are queued for the workers' next start
        async::detail::QuietWakes quiet;
        for (auto& in : inboxes) {
            in->close();
        }
        for (auto& l : e.links) {
            (void)l.s.close();
        }
        e.wake.try_send(false);
    }

    // The shared engines of lookups and browses, by their settings: a list
    // through the engines (MdnsEngine::hub_next), one engine for each set of
    // settings a program uses (a few). The hub's lock is taken by a
    // destructor the sweep runs (~BrowserState through mdns_release), so
    // nothing under it allocates managed memory (RULES 3.8, DESIGN 684): a
    // lookup, a link and an unlink store words alone, and an engine is made
    // before the lock and published under it (mdns_acquire)
    struct MdnsHub {
        std::mutex m;
        tracked_ptr<MdnsEngine> first;
    };

    // The library's (mdns_engine.cpp), one per process when it is shared:
    // a static of an inline function here would be one in the library and
    // another in each program built with this header, and an engine one
    // of them acquires would not be the other's (DESIGN 1107 F1)
    SGCL_API MdnsHub& mdns_hub() noexcept;

    // The hub's engine of these settings, one user more; null when none.
    // The hub's lock held
    inline tracked_ptr<MdnsEngine> mdns_hub_join(MdnsHub& hub, const string& key) noexcept {
        for (MdnsEngine* e = hub.first.get(); e; e = e->hub_next.get()) {
            if (e->key == key) {
                ++e->users;
                return tracked_ptr<MdnsEngine>(e);
            }
        }
        return tracked_ptr<MdnsEngine>();
    }

    // One user less; the last takes the engine out of the hub (words stored,
    // nothing allocated) and stops it
    inline void mdns_release(const tracked_ptr<MdnsEngine>& e) noexcept {
        MdnsHub& hub = mdns_hub();
        {
            std::lock_guard lock(hub.m);
            if (--e->users > 0) {
                return;
            }
            tracked_ptr<MdnsEngine>* link = &hub.first;
            while (*link && link->get() != e.get()) {
                link = &(*link)->hub_next;
            }
            if (*link) {
                *link = e->hub_next;
            }
            e->hub_next = nullptr;
        }
        mdns_stop(*e);
    }

    // The engine of the settings: the hub's, or one made, started and
    // published. Made and started before the hub's lock (RULES 3.8, DESIGN
    // 684); when another thread published one of the same settings
    // meanwhile, that one is taken and the one made is stopped (its tasks
    // end at their next step). A start of its tasks refused leaves nothing
    // in the hub (mdns_run)
    inline expected<tracked_ptr<MdnsEngine>, io::error> mdns_acquire(const MdnsSettings& s) {
        MdnsHub& hub = mdns_hub();
        string key = mdns_key(s);
        {
            std::lock_guard lock(hub.m);
            if (auto e = mdns_hub_join(hub, key)) {
                return e;
            }
        }
        auto made = mdns_open(s);
        if (!made) {
            return made;
        }
        mdns_alloc_hook();
        tracked_ptr<MdnsEngine> e = *made;
        e->key = key;
        e->users = 1;
        e->passive = true;   // the lookups' and browses' engine: what passes on the link cached too; its tasks not started yet
        if (auto refused = mdns_run(e)) {
            return unexpected(*refused);
        }
        tracked_ptr<MdnsEngine> other;
        {
            std::lock_guard lock(hub.m);
            other = mdns_hub_join(hub, key);
            if (!other) {
                e->hub_next = hub.first;
                hub.first = e;
            }
        }
        if (other) {
            mdns_stop(*e);   // the loser, published by nobody
            return other;
        }
        return e;
    }

    // An inbox for questions, kept by the engine until let go; with
    // `continuous` the questions asked again and again
    inline tracked_ptr<MdnsInbox> mdns_subscribe(MdnsEngine& e, std::vector<MdnsAsk> questions, bool continuous) {
        tracked_ptr<MdnsInbox> in = make_tracked<MdnsInbox>();
        in->questions = std::move(questions);
        auto lock = mdns_lock_with_room(e, e.inboxes);
        e.inboxes.push_back(in);   // into the room: nothing allocated under the lock
        for (size_t i = 0; i < e.cache.size(); ++i) {
            if (!e.cache[i].wanted && in->wants(e.cache[i].r)) {
                mdns_cache_set_wanted(e, i, true);   // what the cache heard before: kept now, not given way
            }
        }
        if (continuous) {
            for (auto& [name, type] : in->questions) {
                bool found = false;
                for (auto& a : e.asking) {
                    if (a.type == type && a.name == name) {
                        ++a.users;
                        found = true;
                    }
                }
                if (!found) {
                    MdnsAsking a;
                    a.name = name;
                    a.type = type;
                    a.users = 1;
                    a.next = sgcl::clock::now() + mdns_random_ms(20, 120);   // §5.2
                    e.asking.push_back(a);
                }
            }
            lock.unlock();
            e.wake.try_send(true);   // after the lock: a wake from a thread not a worker queues its task on a node made then
        }
        return in;
    }

    inline void mdns_unsubscribe(MdnsEngine& e, const tracked_ptr<MdnsInbox>& in, bool continuous) {
        {
            std::lock_guard lock(e.m);
            for (size_t i = 0; i < e.inboxes.size(); ++i) {
                if (e.inboxes[i] == in) {
                    e.inboxes.erase(e.inboxes.begin() + ptrdiff_t(i));
                    break;
                }
            }
            if (continuous) {
                for (auto& [name, type] : in->questions) {
                    for (size_t i = 0; i < e.asking.size(); ++i) {
                        if (e.asking[i].type == type && e.asking[i].name == name && --e.asking[i].users == 0) {
                            e.asking.erase(e.asking.begin() + ptrdiff_t(i));
                            break;
                        }
                    }
                }
            }
            // what this inbox wanted is kept only while another question
            // wants it: else it gives way first again, so that the records
            // of questions long over never fill the cache against new ones
            for (size_t i = 0; i < e.cache.size(); ++i) {
                if (e.cache[i].wanted && in->wants(e.cache[i].r)) {
                    mdns_cache_set_wanted(e, i, mdns_wanted(e, e.cache[i].r));
                }
            }
        }
        in->close();
    }

    // The cache's records of a question now
    inline std::vector<MdnsCached> mdns_cached(MdnsEngine& e, const DnsName& name, uint16_t type) {
        std::vector<MdnsCached> out;
        time_point now = sgcl::clock::now();
        std::lock_guard lock(e.m);
        for (auto& c : e.cache) {
            if ((c.r.type == type || type == dns_type::any) && c.r.name == name && c.expires > now) {
                out.push_back(c);
            }
        }
        return out;
    }

    // A one-shot query (§5.1, §5.3): answered from the cache when it holds
    // the records; else asked (QU first when `unicast`, §5.4), and asked
    // again a second and three seconds later, until `enough` says the
    // records that came suffice or the deadline passes. Its records
    // rules-lint: ok the program's questions, held for the call it awaits
    inline async::task<std::vector<MdnsCached>> mdns_query(tracked_ptr<MdnsEngine> e, std::vector<MdnsAsk> questions, bool unicast,
                                                           time_point deadline, function<bool(const std::vector<MdnsCached>&)> enough, async::stop_token stop) noexcept {
        auto gather = [&]() {
            std::vector<MdnsCached> all;
            for (auto& [name, type] : questions) {
                auto c = mdns_cached(*e, name, type);
                all.insert(all.end(), c.begin(), c.end());
            }
            return all;
        };
        // rules-lint: ok answers gathered within the query's time; the waits end at the query's deadline (mdns options' timeout, 2 s when zero;
        // sgcl/net/mdns.h)
        auto got = gather();
        if (!got.empty() && enough(got)) {
            co_return got;
        }
        tracked_ptr<MdnsInbox> in = mdns_subscribe(*e, questions, false);
        time_point start = sgcl::clock::now();
        int sent = 0;
        static constexpr int again_ms[] = {0, 1000, 3000};
        for (;;) {
            time_point now = sgcl::clock::now();
            if (sent < 3 && now >= start + mdns_ms(again_ms[sent])) {
                // rules-lint: ok the program's questions, held for the call it awaits
                std::vector<MdnsQuestion> qs;
                for (auto& [name, type] : questions) {
                    MdnsQuestion q;
                    q.name = name;
                    q.type = type;
                    q.unicast = unicast && sent == 0;
                    qs.push_back(q);
                }
                ++sent;
                co_await mdns_ask(e, std::move(qs));
                continue;
            }
            time_point wake = sent < 3 ? std::min(deadline, start + mdns_ms(again_ms[sent])) : deadline;
            if (now >= deadline) {
                break;
            }
            optional<bool> v;
            bool stopped = false, timed_out = false;
            if (stop.stop_possible()) {
                co_await sgcl::async::select(in->ready.on_receive([&](optional<bool> x) { v = x; }), sgcl::async::timeout(wake, [&] { timed_out = true; }),
                                             stop.on_stop([&] { stopped = true; }));
            } else {
                co_await sgcl::async::select(in->ready.on_receive([&](optional<bool> x) { v = x; }), sgcl::async::timeout(wake, [&] { timed_out = true; }));
            }
            if (stopped || (v && !*v) || in->is_closed()) {
                break;
            }
            while (in->pop()) {
            }
            got = gather();
            if (!got.empty() && enough(got)) {
                break;
            }
        }
        // gathered while the question still wants them: let go first, the
        // shared engine's records of it could give way before they are read
        got = gather();
        mdns_unsubscribe(*e, in, false);
        co_return got;
    }

    // --- an entry's life: probed, announced, defended -------------------------

    // The records of an entry on every link, sent in messages of a kind:
    // a probe (the question ANY of its name, the first QU, its unique
    // records as authorities), an announcement (a response of all its
    // records), a goodbye (the same with TTL 0)
    enum class MdnsSend : uint8_t {
        probe,
        announce,
        goodbye
    };

    SGCL_API async::task<void> mdns_send_entry(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en, MdnsSend kind, bool unicast) noexcept;

    // A wait of `d`, or less when the entry is poked; false when the
    // engine stopped meanwhile
    SGCL_API async::task<bool> mdns_entry_wait(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en, duration d) noexcept;

    // Probed until it holds its name (renamed on each conflict), announced,
    // then defended: a conflict takes it back to probing (§9). Ends when
    // the entry is withdrawn or the engine stops
    SGCL_API async::task<void> mdns_run_entry(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en) noexcept;

    // An entry added to a responder's engine and its task started
    SGCL_API void mdns_add_entry(const tracked_ptr<MdnsEngine>& e, const tracked_ptr<MdnsEntry>& en);

    // Withdrawn: its goodbye sent when it was announced, out of the engine
    SGCL_API async::task<void> mdns_withdraw(tracked_ptr<MdnsEngine> e, tracked_ptr<MdnsEntry> en) noexcept;

    // A cached record as the resolver's answer takes it
    inline bool mdns_record_data(const MdnsRecord& r, DnsRecordData& d) {
        switch (r.type) {
            case dns_type::a:
            case dns_type::aaaa:
                copy_bytes(d.address, r.rdata.data(), r.rdata.size());
                d.address_size = uint8_t(r.rdata.size());
                return true;
            case dns_type::ptr:
            case dns_type::cname:
            case dns_type::ns: {
                DnsName n;
                if (!mdns_rdata_name(r.rdata, 0, n)) {
                    return false;
                }
                d.name = dns_name_string(n);
                return true;
            }
            case dns_type::srv: {
                DnsName n;
                if (r.rdata.size() < 7 || !mdns_rdata_name(r.rdata, 6, n)) {
                    return false;
                }
                auto u16 = [&](size_t i) { return uint16_t(uint16_t(uint8_t(r.rdata[i])) << 8 | uint8_t(r.rdata[i + 1])); };
                d.first = u16(0);
                d.second = u16(2);
                d.third = u16(4);
                d.name = dns_name_string(n);
                return true;
            }
            case dns_type::txt: {
                std::vector<std::string> strings;
                if (!mdns_txt_strings(r.rdata, strings)) {
                    return false;
                }
                std::string joined;
                for (auto& s : strings) {
                    joined += s;
                }
                d.text = string(std::string_view(joined));
                return true;
            }
            default:
                return false;
        }
    }

    // A lookup of the stub resolver under .local, by multicast DNS: the
    // records of the name and type, each once (an address seen on two
    // interfaces once), NXDOMAIN when none came before the deadline (the
    // timeout of the options, else MdnsLookupTime; the settings' deadline
    // when it comes sooner, a timeout when it has passed before anything
    // is asked). A record of a unique
    // type ends the wait at its first answer; a PTR waits to the end
    inline constexpr duration MdnsLookupTime = std::chrono::seconds(2);

    SGCL_API async::task<DnsAnswer> mdns_resolve(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype) noexcept;
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/cache.h>
#include <src/net/dns_server/detail/blocklist.h>
#include <sgcl/net/dns_server/blocklist.h>
#include <sgcl/net/dns_server/query.h>
#include <sgcl/net/dns_server/zone.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip_set.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/tsig.h>
#include <src/net/detail/place_table.h>
#include <sgcl/net/ip.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/singleflight.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/concurrent/cache.h>
#include <sgcl/concurrent/counter.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/function.h>
#include <src/net/dns_server/detail/master_file.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

// The name server's state and the path of a query through it (the order
// of net-dns-server.md §2): the request read, CHAOS, on_query, the
// blocklist, the zones (by the longest origin and the client's view), and
// for a name of none, the resolver: local zones, the cache, the upstreams
// (an asynchronous step the faces run as a task of its own); then
// on_answer; the response written.
//
// What a query reads is a snapshot: the zones' set and the blocklist are
// published as whole objects (copy on write under the server's lock, an
// atomic load to read), the settings were fixed when serve() was called.
namespace sgcl::inline v1::net::detail {
    // ------------------------------------------------------------ the r2-g18 seams (net-dns-server-resolver.md §6, -zones.md §8)
    struct DnsValidateRequest {
        DnsName qname;
        uint16_t qtype = 0;
        vector<byte> response;                     // the upstream's answer, DO and CD set
        // a question through the server's own cache and upstreams (DNSKEY, DS of the chain), DO and CD set
        function<async::task<expected<vector<byte>, io::error>>(const DnsName&, uint16_t)> fetch;
        int64_t now = 0;                           // seconds since 1970 (RRSIG validity)
        tracked_ptr<const void> validator;         // the state of the server's dns::validator; null: the process's
    };

    struct DnsValidation {
        enum state_t : uint8_t {
            secure,
            insecure,
            bogus,
            indeterminate
        } state = insecure;
        uint16_t ede = 0;                          // RFC 8914's code for bogus and indeterminate
        string reason;                             // EXTRA-TEXT
        uint32_t ttl_cap = 0;                      // not kept past it (RRSIG's original TTL, expiry); 0: none
    };

    // One signed exchange (a request and its answers, or a transfer)
    struct TsigContext {
        const void* key = nullptr;                 // the dns::tsig_key's state that verified the request
        uint8_t request_mac[64] = {};
        uint8_t request_mac_size = 0;
        uint32_t messages_since_signed = 0;        // RFC 8945 §5.3.1: a transfer's unsigned messages so far
        uint16_t error = 0;                        // 0, or BADSIG 16, BADKEY 17, BADTIME 18, BADTRUNC 22 to answer with
    };

    struct DnsServerHooks {
        std::atomic<async::task<DnsValidation> (*)(tracked_ptr<DnsValidateRequest>)> validate{nullptr};
        // An incoming message with a TSIG record (the last of its additional section): verified against
        // the keys, the TSIG record removed from the view the server reads (size made smaller); false:
        // ctx.error says which error to answer
        std::atomic<bool (*)(const uint8_t* message, size_t& size, const vector<tracked_ptr<const void>>& keys, int64_t now, TsigContext& ctx)> tsig_verify{nullptr};
        // An outgoing message of a signed exchange: its TSIG record appended (size grows; false: no room)
        std::atomic<bool (*)(uint8_t* message, size_t& size, size_t capacity, int64_t now, TsigContext& ctx)> tsig_sign{nullptr};
    };

    SGCL_API DnsServerHooks& dns_server_hooks() noexcept;

    // The validator of the hook (src/net/dnssec.cpp): the request's response validated with its fetch, the state
    // of the server's dns::validator (or the process's); installed by a name_server with `validate` on
    SGCL_API async::task<DnsValidation> dns_server_validate(tracked_ptr<DnsValidateRequest> req) noexcept;

    // ------------------------------------------------------------ zones and views
    // What stays of a zone (an origin and its clients) across its versions:
    // the secondaries to notify, the journal of IXFR, a secondary's state
    struct NsSecondary;

    // A policy zone's triggers by address (RPZ: rpz-client-ip, rpz-ip), made
    // once per version (rpz.h)
    struct NsRpzIndex {
        tracked_ptr<ZoneData> zone;                // the version it was made of
        // plain: the policy zone's client-ip triggers, an entry a trigger of the zone (net::prefix_map, a value the program keeps in any memory) (DESIGN 886)
        net::prefix_map<uint32_t> client_ip;       // the trigger's node
        net::prefix_map<uint32_t> response_ip;   // plain: the policy zone's response-ip triggers, an entry a trigger of the zone (net::prefix_map, a value the program keeps in any memory) (DESIGN 886)
        bool has_client_ip = false;
        bool has_response_ip = false;
    };

    struct NsZoneMeta {
        struct Diff {
            uint32_t from = 0;
            uint32_t to = 0;
            std::vector<DnsParsedRecord> removed;   // the old SOA first
            std::vector<DnsParsedRecord> added;     // the new SOA first
            size_t weight = 0;
        };

        std::mutex m;
        vector<dns::server> notify;
        std::deque<Diff> journal;   // plain: the zone's change journal, at most NsJournalMax (64) changes (DESIGN 886)
        size_t journal_weight = 0;
        tracked_ptr<NsSecondary> secondary;        // a secondary zone's: its primaries, timers, file
        uint64_t notify_round = 0;                 // a newer serial supersedes a pending notify
        tracked_ptr<NsRpzIndex> rpz;               // a policy zone's address triggers, of its current version
    };

    struct NsView {
        dns::zone zone;                            // empty: a secondary without data yet, or expired
        net::ip_set clients;
        bool everyone = true;
        tracked_ptr<NsZoneMeta> meta;
    };

    struct NsOrigin {
        DnsName origin;                            // lowercased
        vector<NsView> views;
    };

    // The zones of a server at one moment: never changed once published
    struct NsZoneSet {
        vector<NsOrigin> origins;
        // plain: the zones' index, two words a zone the server serves (DESIGN 886)
        std::vector<uint32_t> slots;               // origin + 1 by the hash of its lowercased name
        std::vector<uint64_t> hashes;   // plain: the zones' hashes, a word a zone the server serves (DESIGN 886)

        int64_t find(const DnsName& lower) const noexcept {
            return find(lower.bytes, lower.size);
        }

        SGCL_API int64_t find(const uint8_t* p, size_t size) const noexcept;

        SGCL_API void index();

        // The view of the longest origin that holds the name (lowercased) and
        // whose clients hold the client; null for none
        SGCL_API const NsView* view_for(const DnsName& lower, const ip_address& client) const noexcept;

        // The view of exactly this origin (lowercased) for everyone, else the first
        SGCL_API const NsView* exact(const DnsName& lower) const noexcept;
    };

    // ------------------------------------------------------------ the local zones (RFC 6761, 6303, 7686, 7793, 8375)
    SGCL_API tracked_ptr<NsZoneSet> ns_make_local_zones();

    SGCL_API const NsZoneSet& ns_local_zones();

    // ------------------------------------------------------------ upstreams
    struct NsUpstream {
        DnsSettings settings;
        // plain: a time a configured upstream server (DESIGN 886)
        std::unique_ptr<std::atomic<int64_t>[]> dead_until;   // per server: the clock's nanoseconds
        size_t slots = 0;

        SGCL_API explicit NsUpstream(DnsSettings s);
    };

    struct NsForwardZone {
        DnsName origin;                            // lowercased
        tracked_ptr<NsUpstream> upstream;
    };

    // ------------------------------------------------------------ the settings of a serve()
    struct NsSettings {
        tracked_ptr<NsUpstream> forward;           // null: no recursion but the forward zones'
        vector<NsForwardZone> forward_zones;
        net::ip_set recursion_clients;   // plain: the program's networks allowed recursion, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
        bool recursive = false;                    // R-1: from the root
        NsCacheLimits limits;
        size_t cache_size = 100000;                // the cache's capacity when the first serve() makes it; 0: none
        duration serve_stale = duration::zero();
        bool prefetch = true;
        optional<ip_network> dns64;
        bool local_zones = true;
        function<decision<dns::answer>(const dns::query&)> on_query;
        function<decision<dns::answer>(const dns::query&, const dns::answer&)> on_answer;
        bool use_client_subnet = false;
        vector<DnsName> policy_zones;              // lowercased origins
        net::ip_set transfer_clients;   // plain: the program's networks allowed transfers, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
        net::ip_set update_clients;   // plain: the program's networks allowed updates, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
        uint16_t udp_payload = DnsUdpPayload;
        uint32_t rate_limit = 0;
        size_t max_connections = 1000;
        size_t max_connections_per_address = 100;   // zero: none
        size_t max_pending_per_address = 100;       // a peer address's share of NsMaxJobs (DESIGN 1248); zero: none
        duration idle_timeout = std::chrono::seconds(10);
        std::string identity;   // plain: a name (the server's identity) (DESIGN 886)
        bool cookies = true;
        bool validate = false;                     // name_server::validate
        tracked_ptr<const void> validator;         // name_server::validator's state (DnssecValidatorState); null: the process's
        vector<tracked_ptr<TsigKeyState>> update_keys;     // name_server::update_keys
        vector<tracked_ptr<TsigKeyState>> transfer_keys;   // name_server::transfer_keys
        function<void(const string&)> on_error;
        vector<endpoint> roots;                    // recursive: the root servers asked first
        optional<io::error> invalid;               // the fields did not read: every serve returns it

        SGCL_API void report(const string& what) const;

        bool hooks() const noexcept {
            return (bool)on_query || (bool)on_answer;
        }
    };

    // ------------------------------------------------------------ counters
    struct NsCounters {
        concurrent::counter queries, udp, tcp, tls, https, authoritative, cache_hits, forwarded, stale, blocked, denied, replaced, refused, failed, malformed,
            rate_limited, transfers;
    };

    // ------------------------------------------------------------ response rate limiting (faces.h)
    // A fixed table of buckets (NsRrlSlots, 2 MB, made at the first limited
    // response): a bucket by the keyed hash of its client network, name and
    // rcode, looked for in a window of NsRrlProbe slots; a new key takes an
    // empty slot of the window or the one used longest ago. Its memory never
    // grows, whatever sources a flood spoofs, and nothing is swept: a flood of
    // random keys evicts buckets (a client evicted starts with a full burst
    // again), which is the price of a bound (BIND's table is fixed too)
    inline constexpr size_t NsRrlSlots = 65536;
    inline constexpr size_t NsRrlProbe = 4;

    struct NsRrl {
        struct Bucket {
            uint64_t key = 0;      // 0: empty
            double tokens = 0;
            int64_t last = 0;      // nanoseconds of the clock
            uint32_t slips = 0;
        };

        std::mutex m;
        std::vector<Bucket> slots;
    };

    // The infrastructure cache: a zone's servers (their addresses) until a time
    struct NsInfra {
        struct Entry {
            std::vector<endpoint> servers;
            time_point until;
        };

        std::mutex m;
        std::unordered_map<std::string, Entry, sgcl::detail::KeyedHash, std::equal_to<>> zones;   // by the lowercased wire name (a peer's names: the keyed hash)

        SGCL_API void put(const DnsName& zone, std::vector<endpoint> servers, uint32_t ttl);

        // The closest zone at or above the name with servers known
        SGCL_API bool closest(const DnsName& lower, DnsName& zone, std::vector<endpoint>& servers);
    };

    // ------------------------------------------------------------ the server's state
    struct NsSocketEntry {
        udp::socket u;
        net::listener l;
    };

    struct NsConn {
        net::connection c;
        ip_address peer;                           // the address it holds a place of (max_connections_per_address); none (is_valid() false) when it holds none
        std::atomic<int> state{0};                 // 0 active, 1 idle (waiting for a query), 2 closed
        tracked_ptr<NsConn> prev, next;
    };

    // The jobs a server keeps in flight at once (a question waiting on its
    // upstreams or the root, a transfer, an UPDATE): about 4 KB each (the
    // question's copy, its request and context, an exchange's buffer of 2 KB)
    // until the upstream answers or times out, so 4 MB at most; past it a
    // question is answered SERVFAIL at once (EDE 22) and counted as failed.
    // A thousand, as BIND's recursive-clients defaults
    inline constexpr size_t NsMaxJobs = 1000;

    // The authorised DNS UPDATEs a server holds at once, the one building its
    // version and those waiting for it (one at a time, each O(zone)): past it
    // an UPDATE is answered SERVFAIL at once (EDE 0), so that even clients
    // allowed to update hold no more than this of the NsMaxJobs; a refused
    // UPDATE never waits (ns_update_refused, before the job)
    inline constexpr size_t NsMaxUpdates = 16;

    // An upstream exchange in flight, as the server's stop sees it: a node of
    // NsState::exchanges, reachable from the state while linked, so that a
    // stop on any thread reads only what the state keeps alive. The context
    // by a weak_ptr: a stop never keeps an exchange's context alive, and
    // lock() answers null for one a cycle found unreachable (the clearing
    // runs before the sweep: never a context the sweep destroys, on any
    // thread). Links, taken: under NsState::exchanges_m
    struct NsExchangeLink {
        explicit NsExchangeLink(const tracked_ptr<DnsContext>& c) noexcept
        : ctx(c) {
        }

        weak_ptr<DnsContext> ctx;
        tracked_ptr<NsExchangeLink> prev, next;
        bool taken = false;   // taken out of the list by a stop (ns_stop), which cancels it
    };

    struct NsState {
        std::mutex m;
        atomic<tracked_ptr<NsZoneSet>> zones;
        atomic<tracked_ptr<BlocklistData>> blocklist;
        atomic<tracked_ptr<concurrent::cache<string, tracked_ptr<NsCacheEntry>>>> cache;
        async::singleflight flights;
        NsCounters counters;
        // cookies (RFC 9018): the secret now and the one before, rotated hourly
        std::mutex cookie_m;
        DnsCookieSecrets cookie;
        // what serves: the sockets and listeners, the stream connections
        vector<udp::socket> sockets;
        vector<net::listener> listeners;
        tracked_ptr<NsConn> connections;
        size_t open_connections = 0;
        // The places of each peer address (max_connections_per_address,
        // DESIGN 1102; the mail servers' table of DESIGN 1044), under m: a
        // row per address with a stream connection linked, dropped with
        // its last (unlink); at most the connections linked, so at most
        // max_connections rows when it is not zero (zero: none, bounded by
        // the open connections alone; a connection either check refuses
        // takes no row), nothing of a peer that left
        net::detail::PlaceTable<ip_address> addresses;   // plain: a row lives while its address holds a connection, freed with the last, never left to the sweep (PlaceTable)
        vector<endpoint> self;                     // the addresses served on (R-6: never one's own upstream)
        std::atomic<bool> shutting_down{false};
        std::atomic<bool> closed{false};
        async::stop_source stop;                   // the upstream queries, transfers and timers of the server
        async::detail::WaitGroupState running;
        NsRrl rrl;   // plain: the rate limiter's buckets, NsRrlSlots (65536), a fixed table (DESIGN 886)
        // plain: the iterative resolver's delegations, at most 100 000 zones (NsInfra::put) (DESIGN 886)
        NsInfra infra;                             // the iterative resolver's delegations (iterative.h)
        // flush_cache(name): the newest flush of each name, by its key (its
        // labels from the root, each its length and bytes, so that a name's
        // ancestors are the prefixes of its key and its subtree one range of
        // keys), and the same in the order of time; a name a newer flush of
        // its own or of an ancestor covers is dropped, and so is one older
        // than 48 hours, its time kept as flush_floor. A cached answer looks
        // up each ancestor of its name: O(labels × log n), whatever the
        // number of flushes (DESIGN 1014)
        std::mutex flush_m;
        // plain: at most one entry a name flushed within 48 hours, the program's calls (DESIGN 886, 1014;
        // DnsComplexity_Tests.AFlushKeepsOneEntryAName)
        std::map<std::string, time_point, std::less<>> flushed;
        // plain: the same entries, by time (DESIGN 1014; DnsComplexity_Tests.AFlushKeepsOneEntryAName)
        std::set<std::pair<time_point, std::string>> flushed_order;
        std::atomic<size_t> flushes{0};
        // The newest time of a flush dropped after 48 hours (its rep; the
        // least rep: none): every answer stored at or before it counts as
        // flushed. A cache may keep an answer longer than 48 hours (a max_ttl
        // above it, serve_stale's window), and the dropped flush may have
        // covered it: such old answers are asked again, never given flushed
        std::atomic<time_point::rep> flush_floor{std::numeric_limits<time_point::rep>::min()};
        std::atomic<size_t> jobs{0};               // questions waiting on an upstream, transfers and updates in flight (NsMaxJobs)
        // The jobs of each peer address (max_pending_per_address, DESIGN
        // 1248), under jobs_m alone: a row while its address holds a job,
        // dropped with the last, so at most NsMaxJobs rows. ~NsJobSlot,
        // which the sweep may run, takes jobs_m: nothing under it allocates
        // managed memory (RULES 3.8), the rows are plain
        std::mutex jobs_m;
        net::detail::PlaceTable<ip_address> job_addresses;   // plain: a row lives while its address holds a job, freed with the last, never left to the sweep (PlaceTable)
        async::mutex updating;                     // one DNS UPDATE at a time (its task waits, no worker does)
        std::atomic<size_t> updates{0};            // UPDATEs building or waiting for updating (NsMaxUpdates)
        // the upstream exchanges in flight (NsExchangeLink, held by an
        // NsExchangeHold), which the stop (close) cancels at once: their
        // sockets closed. ~NsExchangeHold, which the sweep runs, takes the
        // lock, so nothing under it allocates managed memory (RULES 3.8):
        // a hold makes its link before the lock, a stop takes the exchanges
        // out one at a time and cancels each after the lock (ns_stop)
        std::mutex exchanges_m;
        tracked_ptr<NsExchangeLink> exchanges;

        // Whether a flush covers an answer of the name (lowercased) stored at
        // `stored`: false at once when there was never a flush
        SGCL_API bool flushed_since(const DnsName& lower, time_point stored) noexcept;

        // Whether there was a flush at all: two loads, the cache's reads'
        // gate before they look up the name
        bool any_flush() const noexcept {
            return flushes.load(std::memory_order_relaxed) != 0 ||
                   flush_floor.load(std::memory_order_relaxed) != std::numeric_limits<time_point::rep>::min();
        }

        // A flush of the name (lowercased) at now: its entry the newest, its
        // subtree's dropped, those past 48 hours dropped
        SGCL_API void flush(const DnsName& lower, time_point now);
        // what close() also closes: the HTTP servers of the serve_https
        // calls running, each until its serve ends (under m)
        struct Closer {
            uint64_t id = 0;
            function<void()> close;
        };
        vector<Closer> closers;
        uint64_t next_closer = 0;

        SGCL_API NsState();

        SGCL_API void link(const tracked_ptr<NsConn>& n) noexcept;

        SGCL_API void unlink(const tracked_ptr<NsConn>& n) noexcept;

        SGCL_API vector<tracked_ptr<NsConn>> snapshot() noexcept;

        // The cookie key of now, rotated once an hour (the previous one kept)
        SGCL_API void cookie_keys(uint64_t current[2], DnsCookieSecrets* copy = nullptr) noexcept;

        SGCL_API tracked_ptr<concurrent::cache<string, tracked_ptr<NsCacheEntry>>> cache_of(size_t size);
    };

    // An upstream exchange's place among those the server's stop cancels, a
    // local of the frame of the task that asks: its link (two managed
    // objects, the node and its weak_ptr's cell, made before the lock) in
    // NsState::exchanges for the hold's life, the exchange cancelled at once
    // when the stop came first. The frame holds the state by a tracked_ptr
    struct NsExchangeHold {
        NsState& st;
        tracked_ptr<NsExchangeLink> link;

        SGCL_API NsExchangeHold(NsState& s, const tracked_ptr<DnsContext>& c) noexcept;
        NsExchangeHold(const NsExchangeHold&) = delete;
        NsExchangeHold& operator=(const NsExchangeHold&) = delete;
        SGCL_API ~NsExchangeHold();
    };

    // The server's stop (close): the stop requested, then every upstream
    // exchange in flight cancelled (its socket closed: the task asking it
    // ends at once, not at the exchange's timeout). Each is taken out of the
    // list under the lock, its context locked from the link's weak_ptr (null
    // for one of a frame the collector found unreachable), and cancelled
    // after the lock: a close wakes its waiters, and a wake from a thread
    // that is no worker allocates (RULES 3.8, DESIGN 1233)
    SGCL_API void ns_stop(NsState& st) noexcept;

    // seconds of the wall clock, 32 bits (cookies' time, RFC 9018)
    inline uint32_t ns_wall_seconds() noexcept {
#if SGCL_SIMULATION
        return uint32_t(sim::detail::wall_now_ns() / 1000000000);   // the run's wall clock
#else
        return uint32_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
#endif
    }

    // ------------------------------------------------------------ the response's options
    SGCL_API DnsResponseOptions ns_response_options(NsState& st, const NsSettings& cfg, DnsRequest& q, bool recursion, uint64_t key[2]);

    // Whether the client gets recursion
    inline bool ns_recursion_for(const NsSettings& cfg, const DnsRequest& q) noexcept {
        return (cfg.forward || !cfg.forward_zones.empty() || cfg.recursive) && cfg.recursion_clients.contains(q.client.address());
    }

    // ------------------------------------------------------------ the hooks' fact
    SGCL_API dns::query ns_fact(const NsSettings& cfg, const DnsRequest& q, const string& server_name, const string& path);

    // A decision's deny as a plan: the code (0: REFUSED), the EDE (18 for
    // REFUSED, 15 otherwise) with the reason
    SGCL_API void ns_plan_deny(const decision<dns::answer>& d, DnsPlan& plan);

    // ------------------------------------------------------------ a query's handling
    enum class NsNext : uint8_t {
        send,        // the response is in the buffer
        none,        // no response (drop)
        resolve,     // the resolver must ask upstream: a task of its own
        transfer,    // AXFR or IXFR over a stream: a task of its own
        update       // DNS UPDATE (RFC 2136): a task of its own
    };

    struct NsQueryContext {
        const NsSettings* cfg = nullptr;
        NsState* st = nullptr;
        string server_name;          // DoT, DoH
        string path;                 // DoH
        optional<dns::query> fact;   // made when a hook is set
        uint64_t cookie_key[2] = {};
        DnsResponseOptions options;
        bool recursion = false;
        bool rpz_passthru = false;   // a policy let the query through: no later policy (response IP)
        // TSIG (RFC 8945): the key a request was signed by and its MAC, so that the answers are signed back
        tracked_ptr<TsigKeyState> tsig_key;
        uint8_t tsig_mac[TsigMaxMac] = {};
        uint8_t tsig_mac_size = 0;
        uint16_t tsig_id = 0;        // the request's original id
    };

    struct NsZoneSet;
    enum class NsRpzAction : uint8_t;
    SGCL_API size_t ns_rpz_response(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t size);
    SGCL_API NsRpzAction ns_rpz_query(NsQueryContext& qc, const NsZoneSet& zones, const DnsRequest& q, DnsPlan& plan);
    SGCL_API bool ns_is_policy(const NsSettings& cfg, const DnsName& lower_origin) noexcept;
    SGCL_API int ns_rpz_apply(NsQueryContext& qc, const NsZoneSet& zones, DnsRequest& q, uint8_t* out, size_t cap, size_t& size);

    // on_answer over a written response: allow keeps it, deny and replace
    // write another; the size of what is to be sent (0: none)
    SGCL_API size_t ns_after(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t size);

    // CHAOS (RFC 4892): id.server and hostname.bind answer the identity;
    // version.bind and everything else REFUSED
    SGCL_API size_t ns_chaos(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap);

    // A blocked name's answer by the list's action
    SGCL_API void ns_plan_blocked(const BlocklistData& b, const DnsRequest& q, std::string_view line, DnsPlan& plan);

    // A thread's scratch plan: cleared, reused, its storage kept (no wait
    // between its clear and the response written)
    SGCL_API DnsPlan& ns_scratch_plan();

    // The authoritative answer of a view, CNAME chains followed into the
    // server's other zones (8 at most, RFC 1034 §3.6.2's loop bound)
    SGCL_API void ns_plan_authoritative(NsQueryContext& qc, const NsZoneSet& zones, const NsView& v, const DnsRequest& q, DnsPlan& plan);

    // The question's synchronous handling: the response written (send), none,
    // or the asynchronous step it needs. q's transport, client, cookies set
    SGCL_API NsNext ns_answer(NsQueryContext& qc, DnsRequest& q, uint8_t* out, size_t cap, size_t& size);
}

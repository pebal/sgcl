//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns_server/blocklist.h>
#include <sgcl/net/dns_server/query.h>
#include <sgcl/net/dns_server/zone.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/family.h>
#include <sgcl/net/mixin/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net {
    namespace detail {
        struct NsState;      // src/net/dns_server/detail/server.h (the library's alone)
        struct NsSettings;   // src/net/dns_server/detail/server.h
    }

    // A DNS server (RFC 1034, RFC 1035): authoritative for the zones put
    // into it, a caching resolver for the rest when it has upstreams (or
    // resolves from the root), its answers decided by the program's hooks, a
    // blocklist and policy zones first. Served over UDP and TCP (RFC 7766),
    // TLS (RFC 7858) and HTTPS (RFC 8484), all faces sharing the zones, the
    // cache and the counters. Its state (zones, cache, counters, what it
    // serves) is shared by copies; the fields are each copy's own, read when
    // a serve() is called; zones and the blocklist change at any time, and a
    // query sees the old or the new, never a mixture
    class dns::name_server
    : public mixin::server<dns::name_server> {
    public:
        using families = sgcl::families<net::family::server>;

        // serve(listener), serve_tls and shutdown: the mixin's forms for a
        // thread, the async form waited for (mixin::server)
        using mixin::server<dns::name_server>::serve;

        // A zone's place in the server: the clients it is answered to (a
        // view; empty: everyone), the secondaries told of each new serial
        struct zone_options {
            net::ip_set clients;
            vector<dns::server> notify;
        };

        // A secondary zone: its primaries in order (TCP, or TLS: XoT), the
        // file it is kept in between runs, its clients and secondaries as a
        // zone's; catalog: the zone is a catalog (RFC 9432) whose members
        // become secondaries of the same primaries
        struct secondary_options {
            vector<dns::server> primaries;
            string file;
            net::ip_set clients;
            vector<dns::server> notify;
            bool catalog = false;
            optional<dns::tsig_key> key;   // the transfers in and the SOA checks signed with it, every message of the answers
                                           // verified (RFC 8945 §5.3.1), the primaries' NOTIFY required signed by it
        };

        // What the server has done since it was made
        struct statistics {
            uint64_t queries = 0;
            uint64_t udp = 0;
            uint64_t tcp = 0;
            uint64_t tls = 0;
            uint64_t https = 0;
            uint64_t authoritative = 0;
            uint64_t cache_hits = 0;
            uint64_t forwarded = 0;
            uint64_t stale = 0;
            uint64_t blocked = 0;
            uint64_t denied = 0;
            uint64_t replaced = 0;
            uint64_t refused = 0;
            uint64_t failed = 0;
            uint64_t malformed = 0;
            uint64_t rate_limited = 0;
            uint64_t transfers = 0;
            size_t cache_entries = 0;
        };

        SGCL_API name_server();

        name_server(const name_server&) = default;
        name_server& operator=(const name_server&) = default;

        // ---------------------------------------------------------------- zones
        // The zone answered from now on, to everyone (or its view's clients),
        // in place of the one of its origin (and clients) the server had: its
        // diff kept for IXFR, its notify list told of a new serial
        SGCL_API void put_zone(const dns::zone& z) const;

        SGCL_API void put_zone(const dns::zone& z, const zone_options& o) const;

        // The zone transferred from a primary and kept fresh by its SOA's
        // timers and the primaries' NOTIFY: the first transfer's result; the
        // zone stays configured either way (SERVFAIL until it has data)
        // `put_secondary(...)` on this thread, `co_await async_put_secondary(...)` in a task
        expected<void, io::error> put_secondary(const string& origin, const secondary_options& o) const {
            return async_put_secondary(origin, o).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_put_secondary(string origin, secondary_options o) const noexcept;

        // Every view of the origin, primary or secondary; false when none
        SGCL_API bool erase_zone(string_view origin) const;

        // The version of the origin every client sees (else its first view's)
        SGCL_API optional<dns::zone> find_zone(string_view origin) const;

        // Every zone and view with data, by origin
        SGCL_API vector<dns::zone> zones() const;

        // ---------------------------------------------------------------- blocklist
        // The blocklist in use from the next query; the old one's queries finish with it
        SGCL_API void set_blocklist(const dns::blocklist& b) const;

        // ---------------------------------------------------------------- serving
        // UDP and TCP on one address (":53", "127.0.0.1:5353"), until
        // shutdown() or close(): then net::errc::server_closed
        // `serve(...)` on this thread, `co_await async_serve(...)` in a task
        expected<void, io::error> serve(const string& address = ":53") const {
            return async_serve(address).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve(const string& address = ":53") const noexcept;

        // The queries of a UDP socket the program bound
        expected<void, io::error> serve(const net::udp::socket& u) const {
            return async_serve(u).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve(const net::udp::socket& u) const;

        // The connections of a listener the program made: TCP, or TLS from
        // the first byte (then DNS over TLS)
        // `serve(...)` on this thread (mixin::server), `co_await async_serve(...)` in a task
        SGCL_API async::task<expected<void, io::error>> async_serve(const net::listener& l) const;

        // DNS over TLS (RFC 7858) on the address (":853"); "dot" added to the
        // config's ALPN list (RFC 9103 needs it for zone transfers)
        // `serve_tls(...)` on this thread (mixin::server), `co_await async_serve_tls(...)` in a task
        SGCL_API async::task<expected<void, io::error>> async_serve_tls(const string& address, const net::tls::config& c) const noexcept;

        // DNS over HTTPS (RFC 8484) on the address (":443"), at /dns-query,
        // HTTP/2 and HTTP/1.1 by ALPN, through an http::server of its own;
        // fields that do not read (an empty tsig key among them) are its
        // error before anything listens, as every serve's
        // `serve_https(...)` on this thread, `co_await async_serve_https(...)` in a task
        expected<void, io::error> serve_https(const string& address, const net::tls::config& c) const {
            return async_serve_https(address, c).wait();
        }

        SGCL_API async::task<expected<void, io::error>> async_serve_https(const string& address, const net::tls::config& c) const noexcept;

        // DoH as a handler of the program's own http::server:
        // srv.route("/dns-query", ns.doh()). GET with ?dns=, POST of
        // application/dns-message, and the JSON form (?name=&type=). Fields
        // that do not read (an empty tsig key among them): std::invalid_argument
        // at the call, "sgcl::net::dns::name_server::doh: " and the serve's error
        SGCL_API http::handler doh() const;

        // Gracefully: the listeners and sockets closed, the stream connections
        // after the answers in flight; returns when they have
        // `shutdown()` on this thread (mixin::server), `co_await async_shutdown()` in a task
        SGCL_API async::task<> async_shutdown() const noexcept;

        // At once: every socket and connection closed, the transfers,
        // secondaries' timers and upstream queries stopped
        SGCL_API void close() const;

        // ---------------------------------------------------------------- cache
        // Every answer the cache holds
        SGCL_API void flush_cache() const;

        // The answers of the name and of every name under it
        SGCL_API void flush_cache(string_view name) const;

        // ---------------------------------------------------------------- counters
        SGCL_API statistics stats() const noexcept;

        // The same server
        SGCL_INLINE_HOT friend bool operator==(const name_server& a, const name_server& b) noexcept {
            return a._s == b._s;
        }

        // ---------------------------------------------------------------- fields, read when a serve() is called
        // The resolver
        optional<dns::options> forward;                       // recursion through these upstreams (servers empty: resolv.conf's); nullopt: none but forward_zones'
        map<string, dns::options> forward_zones;              // a domain's own upstreams: "corp.internal." -> {.servers = {"10.0.0.53"}}
        bool recursive = false;                               // from the root (RFC 1034 §5.3.3) for the names no zone and no upstream covers
        vector<dns::server> root_hints;                       // recursive: the root's servers; empty: IANA's
        net::ip_set recursion_clients = _private_networks();  // who may ask for recursion; the others REFUSED (EDE 18)
        size_t cache_size = 100000;                           // answers the cache keeps (fixed by the first serve()), within 64 MB in all; 0: no cache
        duration min_ttl = duration::zero();                  // a cached answer's TTL raised to it
        duration max_ttl = 24 * hour;                         // ... lowered to it
        duration max_negative_ttl = hour;                     // NXDOMAIN and NODATA kept at most this (RFC 2308 §5)
        duration serve_stale = duration::zero();              // RFC 8767: an expired answer given this long after its TTL when the upstreams fail
        bool prefetch = true;                                 // an answer asked in the last tenth of its TTL refreshed in the background
        optional<ip_network> dns64;                           // RFC 6147: AAAA made from A under this prefix (RFC 6052; "64:ff9b::/96")
        bool local_zones = true;                              // RFC 6761, 6303, 7686, 7793, 8375 names answered here, never sent upstream
        // The rules
        function<decision<dns::answer>(const dns::query&)> on_query;
        function<decision<dns::answer>(const dns::query&, const dns::answer&)> on_answer;
        bool use_client_subnet = false;                       // views and hooks see the EDNS Client Subnet's address (RFC 7871)
        vector<string> policy_zones;                          // RPZ: origins of zones of this server applied as policy, in order
        // Zone transfers and updates
        net::ip_set transfer_clients;                         // may AXFR/IXFR every zone; empty: only a zone's notify list
        net::ip_set update_clients;                           // may send DNS UPDATE (RFC 2136) to the primary zones; empty: none
        vector<dns::tsig_key> transfer_keys;                  // a transfer (AXFR, IXFR) must be signed by one of them (RFC 8945), its messages
                                                              // signed back; empty: transfer_clients' rules alone
        vector<dns::tsig_key> update_keys;                    // an UPDATE must be signed by one of them, its answer signed back; empty: none needed
        // DNSSEC (RFC 4035 §5): the upstreams' answers validated, a bogus or indeterminate one answered SERVFAIL with its
        // EDE (RFC 8914), a secure one kept no longer than its signatures allow; the upstreams must pass DNSSEC records
        bool validate = false;
        optional<dns::validator> validator;                   // the anchors and the keys' cache; none: the process's (the root's anchors)
        // Protocol and limits
        uint16_t udp_payload = 1232;                          // the most this server sends over UDP (RFC 6891, DNS Flag Day 2020)
        uint32_t rate_limit = 0;                              // responses a second to one client network (/24, /56) over UDP; 0: none
        size_t max_connections = 1000;                        // TCP and TLS connections at once, and DoH's of each serve_https; zero: none
        duration idle_timeout = 10 * second;                  // a stream connection without a query (RFC 7766 §6.2.3)
        string identity;                                      // NSID (RFC 5001) and CH TXT id.server/hostname.bind; empty: none
        bool cookies = true;                                  // DNS Cookies (RFC 7873, RFC 9018)
        function<void(const string&)> on_error;               // a hook's exception, a bad record of a hook, a transfer's failure; stderr by default
        // The TCP and TLS connections one peer address holds at once (the
        // connection's remote address without its port; an IPv4-mapped
        // one as its IPv4 address): one past them is closed at once, as one
        // past max_connections, checked after it; zero: none. A resolver
        // reuses its connections (RFC 7766 §6.2) and needs few; behind a
        // proxy every connection comes from the proxy's address, through
        // a listener of proxy_protocol::listen from the client's
        size_t max_connections_per_address = 100;
        // The questions one peer address keeps waiting at once on the
        // server's upstreams or the root (and its transfers and UPDATEs in
        // flight), a share of the server's 1000: one past them is answered
        // SERVFAIL at once (EDE 22), as one past the server's 1000. The
        // address as max_connections_per_address reads it, over UDP, TCP,
        // TLS and DoH alike (a DoH request's after real_ip where the
        // program mounts it); a Unix socket's peer counts in none. Zero:
        // none. What it does not catch: a question over UDP counts for its
        // source address before anything verifies the source (no valid
        // server cookie is required), so a peer forging another address
        // spends that address's share; every client behind one forwarding
        // resolver or NAT shares one address's places; an IPv6 client with
        // many addresses (its /64) gets a share for each. Lifting these
        // would take a verified source before the count (TCP, or cookies
        // required) and a share by network
        size_t max_pending_per_address = 100;

    private:
        SGCL_API static net::ip_set _private_networks();

        // The fields as a serve()'s settings; one that does not read keeps
        // its error inside (every serve returns it)
        SGCL_API tracked_ptr<detail::NsSettings> _settings_or_error() const;

        tracked_ptr<detail::NsState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::dns::name_server) == 656);
    static_assert(alignof(sgcl::net::dns::name_server) == 8);
    static_assert(sizeof(sgcl::net::dns::name_server::zone_options) == 72);
    static_assert(alignof(sgcl::net::dns::name_server::zone_options) == 8);
    static_assert(sizeof(sgcl::net::dns::name_server::secondary_options) == 128);
    static_assert(alignof(sgcl::net::dns::name_server::secondary_options) == 8);
    static_assert(sizeof(sgcl::net::dns::name_server::statistics) == 144);
    static_assert(alignof(sgcl::net::dns::name_server::statistics) == 8);
}
#endif
// ABI layout end

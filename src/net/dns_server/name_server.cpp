//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/dns_server/name_server.h (DESIGN 570/571: the compiled library)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dns_server/name_server.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/blocklist.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/dns_server/detail/iterative.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/detail/bind.h>
#include <src/async/wake_walk.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net {
    namespace {
        // The fields as a serve()'s settings; an upstream's options that do
        // not read: the error
        expected<tracked_ptr<detail::NsSettings>, io::error> settings_of(const dns::name_server& n) {
            tracked_ptr<detail::NsSettings> cfg = make_tracked<detail::NsSettings>();
            if (n.forward) {
                auto s = detail::DnsAccess::settings(*n.forward);
                if (!s) {
                    return unexpected(s.error());
                }
                cfg->forward = make_tracked<detail::NsUpstream>(std::move(*s));
            }
            for (const auto& [zone_name, o] : n.forward_zones) {
                detail::NsForwardZone f;
                if (!detail::dns_name_from_text(zone_name.as_string_view(), f.origin)) {
                    return unexpected(detail::net_error(errc::invalid_address, "dns serve", zone_name));
                }
                detail::dns_name_lower(f.origin);
                auto s = detail::DnsAccess::settings(o);
                if (!s) {
                    return unexpected(s.error());
                }
                f.upstream = make_tracked<detail::NsUpstream>(std::move(*s));
                cfg->forward_zones.push_back(std::move(f));
            }
            cfg->recursive = n.recursive;
            if (n.recursive) {
                auto hints = detail::ns_root_hints(n.root_hints);
                if (!hints) {
                    return unexpected(hints.error());
                }
                cfg->roots = *hints;
            }
            cfg->recursion_clients = n.recursion_clients;
            cfg->cache_size = n.cache_size;
            auto secs = [](duration d) -> uint32_t {
                int64_t s = d.nanoseconds() / 1000000000;
                return s <= 0 ? 0u : s > 0xFFFFFFFF ? 0xFFFFFFFFu : uint32_t(s);
            };
            cfg->limits.min_ttl = secs(n.min_ttl);
            cfg->limits.max_ttl = secs(n.max_ttl);
            cfg->limits.max_negative_ttl = secs(n.max_negative_ttl);
            cfg->serve_stale = n.serve_stale;
            cfg->prefetch = n.prefetch;
            // the program's value, never the bytes of an absent one: an
            // optional of a trivially copyable type copies its whole storage,
            // and an absent value's storage in the program's object holds
            // what the memory held before (a stack's dead words), which the
            // collector reads here as a pointer word until the offset holds
            // data: it kept the program's object whose address lay there for
            // as long as the serve ran (net::dns::name_server's drop rows,
            // unoptimized: DESIGN 1664). cfg's own dns64 starts absent, its
            // storage what the slot held before make_tracked made the
            // settings (which leaves an optional's payload unwritten): zeros
            // on a page the type took from the heap, which is zeroed for a
            // type with pointer words, or the bytes of an earlier settings'
            // dns64, an address a program gave a serve and this function
            // wrote; never a program's stack or object
            if (n.dns64) {
                cfg->dns64.emplace(*n.dns64);
            }
            cfg->local_zones = n.local_zones;
            cfg->on_query = n.on_query;
            cfg->on_answer = n.on_answer;
            cfg->use_client_subnet = n.use_client_subnet;
            for (const auto& p : n.policy_zones) {
                detail::DnsName name;
                if (!detail::dns_name_from_text(p.as_string_view(), name)) {
                    return unexpected(detail::net_error(errc::invalid_address, "dns serve", p));
                }
                detail::dns_name_lower(name);
                cfg->policy_zones.push_back(name);
            }
            cfg->transfer_clients = n.transfer_clients;
            // an empty key is the program's mistake, never a key skipped:
            // the serve's error, as a field that does not read
            for (const auto& k : n.update_keys) {
                if (!k) {
                    return unexpected(detail::system_error(EINVAL, "dns serve", string("an empty tsig key in update_keys")));
                }
                cfg->update_keys.push_back(detail::DnsAccess::key_state(k));
            }
            for (const auto& k : n.transfer_keys) {
                if (!k) {
                    return unexpected(detail::system_error(EINVAL, "dns serve", string("an empty tsig key in transfer_keys")));
                }
                cfg->transfer_keys.push_back(detail::DnsAccess::key_state(k));
            }
            cfg->validate = n.validate;
            if (n.validate) {
                cfg->validator = nullptr;
                if (n.validator) {
                    cfg->validator = detail::DnsAccess::validator_state(*n.validator);
                }
                detail::dns_server_hooks().validate.store(&detail::dns_server_validate, std::memory_order_release);   // the validator (src/net/dnssec.cpp)
            }
            cfg->update_clients = n.update_clients;
            cfg->udp_payload = n.udp_payload < 512 ? 512 : n.udp_payload;
            cfg->rate_limit = n.rate_limit;
            cfg->max_connections = n.max_connections;   // zero: none, as every server of net reads it (DESIGN 1144)
            cfg->max_connections_per_address = n.max_connections_per_address;
            cfg->max_pending_per_address = n.max_pending_per_address;
            cfg->idle_timeout = n.idle_timeout > duration::zero() ? n.idle_timeout : duration(10 * second);
            // written into cfg's own string, never a temporary moved in:
            // a std::string made from a few characters writes them, the
            // terminator and the size, and its other inline bytes keep what
            // the stack held (dead words, which a move copies whole into the
            // settings, where the collector read them as pointer words and
            // kept the program's objects they named, in an optimized build
            // too: DESIGN 1664). cfg's string, made empty, holds zeros there
            cfg->identity.assign(n.identity.as_string_view());
            cfg->cookies = n.cookies;
            cfg->on_error = n.on_error;
            return cfg;
        }

        // The listeners and sockets closed, the secondaries stopped; `cancel`
        // (close): the upstream questions and transfers stopped too, where a
        // graceful shutdown lets the answers in flight finish
        void close_all(detail::NsState& st, bool cancel) {
            st.shutting_down.store(true);
            if (cancel) {
                detail::ns_stop(st);   // the upstream questions in flight ended at once
            }
            vector<udp::socket> sockets;
            vector<net::listener> listeners;
            vector<detail::NsState::Closer> closers;
            {
                std::lock_guard g(st.m);
                sockets = st.sockets;
                listeners = st.listeners;
                closers = st.closers;
            }
            // Everything closed and every secondary stopped, then the first
            // error rethrown (DESIGN 1119, 1130): a wake that cannot start
            // the workers has queued its task, and what comes after it is
            // closed here or by nobody
            async::detail::WakeWalk walk;
            for (auto& u : sockets) {
                walk([&u] { (void)u.close(); });
            }
            for (auto& l : listeners) {
                walk([&l] { (void)l.close(); });
            }
            for (auto& c : closers) {
                walk([&c] { c.close(); });
            }
            walk([&st] { detail::ns_stop_secondaries(st); });
            walk.rethrow();
        }

        async::task<> co_shutdown(tracked_ptr<detail::NsState> st) noexcept {
            close_all(*st, false);
            // each stream's wait for its next query ended (a read deadline of
            // now): its reader writes the answers in flight, then closes it
            for (auto& n : st->snapshot()) {
                n->c.set_read_deadline(sgcl::clock::now());
            }
            co_await st->running;
        }

        async::task<expected<void, io::error>> co_serve_address(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, string address) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            co_return co_await detail::ns_serve_address(st, cfg, address);
        }

        async::task<expected<void, io::error>> co_serve_udp(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, udp::socket u) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            co_return co_await detail::ns_serve_udp(st, cfg, u);
        }

        async::task<expected<void, io::error>> co_serve_listener(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, net::listener l) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            co_return co_await detail::ns_serve_listener(st, cfg, l, uint8_t(dns::transport::tcp));
        }

        async::task<expected<void, io::error>> co_serve_tls(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, string address, net::tls::config c) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            bool dot = false;
            for (const auto& p : c.alpn) {
                dot = dot || p == "dot";
            }
            if (!dot) {
                c.alpn.push_back(string("dot"));
            }
            auto l = co_await tls::async_listen(address, c);
            if (!l) {
                co_return unexpected(l.error());
            }
            co_return co_await detail::ns_serve_listener(st, cfg, *l, uint8_t(dns::transport::tls));
        }

        async::task<expected<void, io::error>> co_put_secondary(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, string origin,
                                                                // rules-lint: ok the program's configuration, held for the call it awaits
                                                                dns::name_server::secondary_options o) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            if (o.key && !*o.key) {
                // an empty key is never an unsigned transfer: refused before anything is sent
                co_return unexpected(detail::system_error(EINVAL, "dns put_secondary", string("an empty tsig key")));
            }
            co_return co_await detail::ns_put_secondary(st, cfg, origin, o.primaries, o.file, o.clients, o.notify, o.catalog,
                                                        o.key ? detail::DnsAccess::key_state(*o.key) : tracked_ptr<detail::TsigKeyState>());
        }

        // The DoH handler over the server's state and settings
        http::handler doh_of(const tracked_ptr<detail::NsState>& s, const tracked_ptr<detail::NsSettings>& cfg) {
            return http::handler([s, cfg](http::request req, http::response_writer w) -> async::task<> {
                return detail::ns_doh(s, cfg, std::move(req), std::move(w));
            });
        }

        // DoH on an http::server of its own: settings that do not read are
        // the serve's error before anything is made, as every serve's; its
        // closer kept while the serve runs, so that close() and shutdown()
        // end it, and dropped when the serve ends, with the server it holds
        // (a serve after the server's shutdown ends at once, as the other
        // serves do)
        async::task<expected<void, io::error>> co_serve_https(tracked_ptr<detail::NsState> st, tracked_ptr<detail::NsSettings> cfg, string address,
                                                              net::tls::config c) noexcept {
            if (cfg->invalid) {
                co_return unexpected(*cfg->invalid);
            }
            http::server h;
            // bounded by the name server's fields, as its TCP and TLS faces
            // are (DESIGN 1144): the connections of this serve at once and
            // one peer address's share of them, counted by the HTTP server
            // for this serve, apart from the TCP and TLS connections' table
            h.max_connections = cfg->max_connections;
            h.max_connections_per_address = cfg->max_connections_per_address;
            h.route("/dns-query", doh_of(st, cfg));
            uint64_t id = 0;
            {
                std::lock_guard g(st->m);
                id = st->next_closer++;
                st->closers.push_back({id, [h] { h.close(); }});
            }
            if (st->shutting_down.load()) {
                h.close();
            }
            auto r = co_await h.async_serve_tls(address, c);
            {
                std::lock_guard g(st->m);
                auto& v = st->closers;
                for (size_t k = 0; k < v.size(); ++k) {
                    if (v[k].id == id) {
                        v.erase(v.begin() + std::ptrdiff_t(k));
                        break;
                    }
                }
            }
            co_return r;
        }

        bool lower_name(std::string_view name, detail::DnsName& out) noexcept {
            if (!detail::dns_name_from_text(name, out)) {
                return false;
            }
            detail::dns_name_lower(out);
            return true;
        }
    }

    dns::name_server::name_server()
    : _s(make_tracked<detail::NsState>()) {
    }

    net::ip_set dns::name_server::_private_networks() {
        return net::ip_set(string("127.0.0.0/8, ::1/128, 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16, 100.64.0.0/10, fc00::/7, fe80::/10"));
    }

    tracked_ptr<detail::NsSettings> dns::name_server::_settings_or_error() const {
        auto s = settings_of(*this);
        if (s) {
            return *s;
        }
        tracked_ptr<detail::NsSettings> bad = make_tracked<detail::NsSettings>();
        bad->invalid = s.error();
        return bad;
    }

    void dns::name_server::put_zone(const dns::zone& z) const {
        put_zone(z, zone_options());
    }

    void dns::name_server::put_zone(const dns::zone& z, const zone_options& o) const {
        // an empty zone: std::invalid_argument at the call (RULES 4 "Errors"), nothing changed
        const detail::ZoneData& data = *io::detail::kept(detail::ZoneAccess::data(z), "net::dns::name_server::put_zone", "zone");
        detail::DnsName lower = data.origin;
        detail::dns_name_lower(lower);
        const bool everyone = o.clients.networks().empty();
        tracked_ptr<detail::NsZoneMeta> meta;
        // the zone published and its notify list told whatever a wake
        // throws, then the first error rethrown (DESIGN 1119, 1130)
        async::detail::WakeWalk walk;
        {
            std::lock_guard g(_s->m);
            tracked_ptr<detail::NsZoneSet> zones = _s->zones.load();
            if (int64_t k = zones->find(lower); k >= 0) {
                for (const auto& v : zones->origins[size_t(k)].views) {
                    if (v.everyone == everyone && (everyone || v.clients == o.clients)) {
                        meta = v.meta;
                    }
                }
            }
            if (!meta) {
                meta = make_tracked<detail::NsZoneMeta>();
            } else {
                std::lock_guard mg(meta->m);
                if (meta->secondary) {
                    meta->secondary->stopped.store(true);   // a secondary of the origin replaced by a zone of the program's
                    walk([&meta] { meta->secondary->poke.try_send(true); });
                    meta->secondary = nullptr;
                }
            }
            {
                std::lock_guard mg(meta->m);
                meta->notify = o.notify;
            }
            detail::ns_publish_view(*_s, lower, o.clients, everyone, z, meta);
        }
        walk([&] { detail::ns_notify_all(_s, meta, z); });
        walk.rethrow();
    }

    async::task<expected<void, io::error>> dns::name_server::async_put_secondary(string origin, secondary_options o) const noexcept {
        return co_put_secondary(_s, _settings_or_error(), std::move(origin), std::move(o));
    }

    bool dns::name_server::erase_zone(string_view origin) const {
        detail::DnsName lower;
        if (!lower_name(origin, lower)) {
            return false;
        }
        return detail::ns_erase_origin(*_s, lower);
    }

    optional<dns::zone> dns::name_server::find_zone(string_view origin) const {
        detail::DnsName lower;
        if (!lower_name(origin, lower)) {
            return nullopt;
        }
        tracked_ptr<detail::NsZoneSet> zones = _s->zones.load();
        const detail::NsView* v = zones->exact(lower);
        if (!v || !v->zone) {
            return nullopt;
        }
        return v->zone;
    }

    vector<dns::zone> dns::name_server::zones() const {
        tracked_ptr<detail::NsZoneSet> zones = _s->zones.load();
        vector<dns::zone> out;
        for (const auto& o : zones->origins) {
            for (const auto& v : o.views) {
                if (v.zone) {
                    out.push_back(v.zone);
                }
            }
        }
        return out;
    }

    void dns::name_server::set_blocklist(const dns::blocklist& b) const {
        _s->blocklist.store(detail::BlocklistAccess::data(b));
    }

    async::task<expected<void, io::error>> dns::name_server::async_serve(const string& address) const noexcept {
        return co_serve_address(_s, _settings_or_error(), address);
    }

    async::task<expected<void, io::error>> dns::name_server::async_serve(const net::udp::socket& u) const {
        io::detail::held(u, "net::udp::socket");   // an empty socket: its logic_error at the call, before a task (DESIGN 1100)
        return co_serve_udp(_s, _settings_or_error(), u);
    }

    async::task<expected<void, io::error>> dns::name_server::async_serve(const net::listener& l) const {
        io::detail::held(l, "net::listener");   // an empty listener: its logic_error at the call, before a task (DESIGN 1100)
        return co_serve_listener(_s, _settings_or_error(), l);
    }

    async::task<expected<void, io::error>> dns::name_server::async_serve_tls(const string& address, const net::tls::config& c) const noexcept {
        return co_serve_tls(_s, _settings_or_error(), address, c);
    }

    async::task<expected<void, io::error>> dns::name_server::async_serve_https(const string& address, const net::tls::config& c) const noexcept {
        return co_serve_https(_s, _settings_or_error(), address, c);
    }

    http::handler dns::name_server::doh() const {
        tracked_ptr<detail::NsSettings> cfg = _settings_or_error();
        if (cfg->invalid) {
            // no error channel: a field that does not read (an empty tsig key
            // among them) is the program's mistake, known before the call
            // (RULES 4 "Errors"); the handler never runs on blank settings
            const string text = cfg->invalid->message();
            std::string what = "sgcl::net::dns::name_server::doh: ";
            what.append(text.as_string_view());
            throw std::invalid_argument(what);
        }
        return doh_of(_s, cfg);
    }

    async::task<> dns::name_server::async_shutdown() const noexcept {
        return co_shutdown(_s);
    }

    void dns::name_server::close() const {
        _s->closed.store(true);
        // The listeners, sockets and secondaries, then every served
        // connection closed, and the first error thrown after them all
        // (DESIGN 1130): close_all's walk finishes before it throws, and the
        // connections after it are closed here or by nobody (a connection's
        // close wakes its reader quietly, Descriptor::_wake_waits: one step
        // each all the same, as the walk's other closes)
        async::detail::WakeWalk walk;
        walk([this] { close_all(*_s, true); });
        for (auto& n : _s->snapshot()) {
            walk([&n] { (void)n->c.close(); });
        }
        walk.rethrow();
    }

    void dns::name_server::flush_cache() const {
        if (auto c = _s->cache.load()) {
            c->clear();
        }
    }

    void dns::name_server::flush_cache(string_view name) const {
        detail::DnsName lower;
        if (!lower_name(name, lower)) {
            return;
        }
        _s->flush(lower, sgcl::clock::now());
    }

    dns::name_server::statistics dns::name_server::stats() const noexcept {
        const detail::NsCounters& c = _s->counters;
        statistics s;
        s.queries = uint64_t(c.queries.value());
        s.udp = uint64_t(c.udp.value());
        s.tcp = uint64_t(c.tcp.value());
        s.tls = uint64_t(c.tls.value());
        s.https = uint64_t(c.https.value());
        s.authoritative = uint64_t(c.authoritative.value());
        s.cache_hits = uint64_t(c.cache_hits.value());
        s.forwarded = uint64_t(c.forwarded.value());
        s.stale = uint64_t(c.stale.value());
        s.blocked = uint64_t(c.blocked.value());
        s.denied = uint64_t(c.denied.value());
        s.replaced = uint64_t(c.replaced.value());
        s.refused = uint64_t(c.refused.value());
        s.failed = uint64_t(c.failed.value());
        s.malformed = uint64_t(c.malformed.value());
        s.rate_limited = uint64_t(c.rate_limited.value());
        s.transfers = uint64_t(c.transfers.value());
        if (auto cache = _s->cache.load()) {
            s.cache_entries = cache->size();
        }
        return s;
    }
}

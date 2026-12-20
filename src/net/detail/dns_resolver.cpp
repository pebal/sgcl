//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/dns_resolver.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/resolv_conf.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::detail {
    bool DnsContext::hold(const connection& c) noexcept {
        std::lock_guard lock(m);
        if (stopped) {
            return false;
        }
        tcp = c;
        return true;
    }

    void DnsContext::keep_answer(const uint8_t* p, size_t n, DnsStatus st) noexcept {
        if (settings.keep && (st == DnsStatus::ok || st == DnsStatus::nxdomain || st == DnsStatus::nodata || (settings.keep_referrals && st == DnsStatus::misbehaving))) {
            kept = vector<byte>(reinterpret_cast<const byte*>(p), reinterpret_cast<const byte*>(p) + n);
        }
    }

    void DnsContext::let_go() noexcept {
        std::lock_guard lock(m);
        if (udp_socket) {
            (void)udp_socket.close();
            udp_socket = udp::socket();
        }
        if (tcp) {
            (void)tcp.close();
            tcp = connection();
        }
    }

    DnsAnswer dns_socket_failure(DnsContext& ctx, const io::error& e) noexcept {
        if (e.is_timeout()) {
            return dns_outcome(DnsStatus::timeout);
        }
        if (ctx.is_stopped() || e.code() == std::errc::operation_canceled) {
            return dns_outcome(DnsStatus::cancelled);
        }
        DnsAnswer a = dns_outcome(DnsStatus::failed);
        a.error = e;
        return a;
    }

    async::task<DnsAnswer> dns_exchange_tcp(tracked_ptr<DnsContext> ctx, endpoint server, DnsName qname, uint16_t qtype, time_point deadline) noexcept {
        if (ctx->is_stopped()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        vector<endpoint> one;
        one.push_back(server);
        auto c = co_await dial_race(std::move(one), ctx->stop, deadline, AttemptDelay, DialOne(_co_dial_tcp), string("dns"));
        if (!c) {
            co_return dns_socket_failure(*ctx, c.error());
        }
        if (!ctx->hold(*c)) {
            (void)c->close();
            co_return dns_outcome(DnsStatus::cancelled);
        }
        c->set_deadline(deadline);
        uint16_t id = dns_random16();
        uint8_t* q = ctx->query();
        size_t n = dns_write_query(q + 2, DnsContext::QuerySize - 2, id, qname, qtype, true, 0, ctx->settings.dnssec_ok, ctx->settings.checking_disabled, !ctx->settings.no_recursion);
        q[0] = uint8_t(n >> 8);
        q[1] = uint8_t(n);
        auto w = co_await c->async_write(slice<const byte>(ctx, reinterpret_cast<const byte*>(q), n + 2));
        if (!w) {
            ctx->let_go();
            co_return dns_socket_failure(*ctx, w.error());
        }
        uint8_t* a = ctx->answer();
        auto r = co_await c->async_read_full(slice<byte>(ctx, reinterpret_cast<byte*>(a), 2));
        if (!r) {
            ctx->let_go();
            co_return dns_socket_failure(*ctx, r.error());
        }
        if (*r != 2) {
            ctx->let_go();
            co_return dns_outcome(DnsStatus::misbehaving);   // closed before the answer: read_full's 0 at the end of the stream
        }
        size_t len = size_t(a[0]) << 8 | a[1];
        DnsAnswer out;
        out.status = DnsStatus::misbehaving;
        if (len <= DnsContext::AnswerSize) {
            r = co_await c->async_read_full(slice<byte>(ctx, reinterpret_cast<byte*>(a), len));
            if (r && *r == len) {
                ctx->keep_answer(a, len, dns_read_answer(a, len, id, qname, qtype, true, out));
            }
        } else {
            vector<byte> big(len);
            r = co_await c->async_read_full(big.as_slice());
            if (r && *r == len) {
                ctx->keep_answer(reinterpret_cast<const uint8_t*>(big.data()), len, dns_read_answer(reinterpret_cast<const uint8_t*>(big.data()), len, id, qname, qtype, true, out));
            }
        }
        ctx->let_go();
        if (!r) {
            co_return dns_socket_failure(*ctx, r.error());
        }
        if (out.status == DnsStatus::foreign || out.status == DnsStatus::truncated) {
            out.status = DnsStatus::misbehaving;   // over TCP the one answer is the answer: one not to the query is a fault
        }
        co_return out;
    }

    async::task<DnsAnswer> dns_exchange_udp(tracked_ptr<DnsContext> ctx, endpoint server, DnsName qname, uint16_t qtype, time_point deadline) noexcept {
        if (ctx->is_stopped()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        auto s = connect_udp_to(server, string());
        if (!s) {
            co_return dns_socket_failure(*ctx, s.error());
        }
        if (!ctx->hold(*s)) {
            (void)s->close();
            co_return dns_outcome(DnsStatus::cancelled);
        }
        uint16_t id = dns_random16();
        uint8_t* q = ctx->query();
        size_t n = dns_write_query(q, DnsContext::QuerySize, id, qname, qtype, true, 0, ctx->settings.dnssec_ok, ctx->settings.checking_disabled, !ctx->settings.no_recursion);
        auto w = co_await s->async_send(slice<const byte>(ctx, reinterpret_cast<const byte*>(q), n));
        if (!w) {
            ctx->let_go();
            co_return dns_socket_failure(*ctx, w.error());
        }
        s->set_read_deadline(deadline);
        DnsAnswer out;
        bool truncated = false;
        for (;;) {
            auto d = co_await s->async_receive_from(slice<byte>(ctx, ctx->buffer.data() + DnsContext::QuerySize, DnsContext::AnswerSize));
            if (!d) {
                ctx->let_go();
                co_return dns_socket_failure(*ctx, d.error());
            }
            if (d->truncated) {
                truncated = true;
                break;
            }
            auto st = dns_read_answer(ctx->answer(), d->size, id, qname, qtype, false, out);
            if (st == DnsStatus::foreign) {
                continue;
            }
            ctx->keep_answer(ctx->answer(), d->size, st);
            truncated = st == DnsStatus::truncated;
            break;
        }
        ctx->let_go();
        if (truncated) {
            co_return co_await dns_exchange_tcp(ctx, server, qname, qtype, deadline);
        }
        co_return out;
    }

#if defined(SGCL_WEAK_OVERRIDE)
    // no transport unless dns_tls.cpp / doh.cpp are linked (dns_resolver.h)
    [[gnu::weak]] constinit DnsSecureExchange dns_tls_exchange = nullptr;
    [[gnu::weak]] constinit DnsSecureExchange dns_https_exchange = nullptr;

    DnsHooks& dns_hooks() noexcept {
        static DnsHooks hooks{dns_tls_exchange, dns_https_exchange};
        return hooks;
    }
#else
    DnsHooks& dns_hooks() noexcept {
        static DnsHooks hooks;
        return hooks;
    }
#endif

    async::task<DnsAnswer> dns_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept {
        const DnsServerSpec& spec = ctx->settings.servers[i];
        switch (spec.transport) {
            case DnsTransport::udp:
                co_return co_await dns_exchange_udp(ctx, spec.address, qname, qtype, deadline);
            case DnsTransport::tcp:
                co_return co_await dns_exchange_tcp(ctx, spec.address, qname, qtype, deadline);
            case DnsTransport::tls:
                if (auto f = dns_hooks().tls.load(std::memory_order_acquire)) {
                    co_return co_await f(ctx, i, qname, qtype, deadline);
                }
                co_return dns_unsupported();
            case DnsTransport::https:
                if (auto f = dns_hooks().https.load(std::memory_order_acquire)) {
                    co_return co_await f(ctx, i, qname, qtype, deadline);
                }
                co_return dns_unsupported();
        }
        co_return dns_unsupported();
    }

    async::task<DnsAnswer> dns_ask(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype, size_t start) noexcept {
        const ResolvConf& conf = *ctx->settings.conf;
        bool given = !ctx->settings.servers.empty();
        size_t n = given ? ctx->settings.servers.size() : conf.servers.size();
        int attempts = ctx->settings.attempts > 0 ? ctx->settings.attempts : conf.attempts;
        duration timeout = ctx->settings.timeout > duration::zero() ? ctx->settings.timeout : duration(std::chrono::seconds(conf.timeout));
        DnsAnswer last = dns_outcome(DnsStatus::timeout);
        const time_point end = ctx->settings.deadline;
        for (int round = 0; round < attempts; ++round) {
            for (size_t i = 0; i < n; ++i) {
                time_point now = sgcl::clock::now();
                time_point deadline = now + timeout;
                if (end != time_point()) {
                    if (now >= end) {
                        co_return dns_outcome(DnsStatus::timeout);   // the lookup's own end: no server asked past it
                    }
                    deadline = std::min(deadline, end);
                }
                DnsAnswer a;
                if (given) {
                    a = co_await dns_exchange(ctx, i, qname, qtype, deadline);
                } else {
                    endpoint server = conf.servers[(start + i) % n];
                    a = conf.tcp ? co_await dns_exchange_tcp(ctx, server, qname, qtype, deadline)
                                 : co_await dns_exchange_udp(ctx, server, qname, qtype, deadline);
                }
                switch (a.status) {
                    case DnsStatus::ok:
                    case DnsStatus::nxdomain:
                    case DnsStatus::nodata:
                    case DnsStatus::cancelled:
                        co_return a;
                    default:
                        last = std::move(a);
                }
            }
        }
        co_return last;
    }

    async::task<DnsAnswer> dns_resolve_name(tracked_ptr<DnsContext> ctx, DnsName qname, uint16_t qtype, bool canonical, size_t start) noexcept {
        DnsName current = qname;
        int budget = DnsMaxHops;
        int chased = 0;
        uint8_t worst = 0;            // DNSSEC: the least secure of the answers chased (dns::security's order)
        string worst_reason;
        for (;;) {
            DnsAnswer a = co_await dns_ask(ctx, current, qtype, start);
            if (ctx->settings.validator && (a.status == DnsStatus::ok || a.status == DnsStatus::nodata || a.status == DnsStatus::nxdomain)) {
                co_await dns_validate_answer(ctx, a);
                if (a.status == DnsStatus::bogus || a.status == DnsStatus::failed) {
                    co_return a;
                }
                if (a.security > worst) {
                    worst = a.security;
                    worst_reason = a.security_reason;
                }
                a.security = worst;
                a.security_reason = worst_reason;
            }
            if (a.status == DnsStatus::nodata && a.hops > 0 && a.hops < budget) {
                budget -= a.hops;
                chased += a.hops;
                current = a.end;
                continue;
            }
            if (a.status == DnsStatus::nodata && a.hops > 0) {
                a.status = DnsStatus::misbehaving;   // the bound reached
            }
            chased += a.hops;
            if (canonical && (a.status == DnsStatus::nodata || (a.status == DnsStatus::nxdomain && chased > 0))) {
                a.status = DnsStatus::ok;
            }
            a.hops = chased;
            co_return a;
        }
    }

    async::task<DnsAnswer> dns_resolve(tracked_ptr<DnsContext> ctx, string name, uint16_t qtype, bool canonical) noexcept {
        DnsName given;
        DnsNameText info;
        if (!dns_name_from_text(name.as_string_view(), given, &info)) {
            co_return dns_outcome(DnsStatus::invalid);
        }
        if (mdns_is_local(given)) {
            if (!ctx->settings.multicast) {
                co_return dns_outcome(DnsStatus::nxdomain);   // not asked of the link (DnsSettings::multicast)
            }
            DnsAnswer a = co_await mdns_resolve(ctx, given, qtype);
            if (ctx->settings.validator) {
                a.security = uint8_t(dns::security::insecure);   // multicast DNS (RFC 6762) has no DNSSEC to validate
                a.security_reason = "multicast DNS";
            }
            co_return a;
        }
        const ResolvConf& conf = *ctx->settings.conf;
        size_t start = 0;
        if (conf.rotate && ctx->settings.servers.empty() && conf.servers.size() > 1) {
            static std::atomic<size_t> next{0};
            start = next.fetch_add(1, std::memory_order_relaxed) % conf.servers.size();
        }
        DnsSearchOrder order = dns_search_order(info, conf);
        optional<DnsAnswer> as_given, first;
        for (size_t i = 0; i < order.count; ++i) {
            DnsName candidate;
            if (order.order[i] < 0) {
                candidate = given;
            } else {
                DnsName domain;
                if (!dns_name_from_text(conf.search[size_t(order.order[i])], domain) || !dns_name_join(given, domain, candidate)) {
                    continue;
                }
            }
            DnsAnswer a = co_await dns_resolve_name(ctx, candidate, qtype, canonical, start);
            if (a.status == DnsStatus::ok || a.status == DnsStatus::cancelled) {
                co_return a;
            }
            if (order.order[i] < 0) {
                as_given = std::move(a);
            } else if (!first) {
                first = std::move(a);
            }
        }
        if (as_given) {
            co_return std::move(*as_given);
        }
        co_return first ? std::move(*first) : dns_outcome(DnsStatus::invalid);
    }
}

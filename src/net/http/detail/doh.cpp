//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/doh.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/http/detail/doh.h>
#include <src/net/detail/url_text.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::detail {
    auto DohPool::client(const DnsSettings& s, const DnsServerSpec& spec) noexcept -> http::client {
        string key = s.roots_pem + "|" + spec.name;
        std::lock_guard lock(m);
        auto it = clients.find(key);
        if (it != clients.end()) {
            return it->second;
        }
        http::client c;
        c.timeout = std::chrono::seconds(60);   // the bound of an exchange a query gave up on
        c.connect_timeout = std::chrono::seconds(30);
        if (!s.roots_pem.empty()) {
            c.tls.roots = crypto::x509::certificate_pool::from_pem(s.roots_pem);
        }
        c.tls.server_name = spec.name;
        clients.insert_or_assign(key, c);
        return c;
    }

    async::task<void> doh_send(http::client c, http::request req, tracked_ptr<DohWait> w) noexcept {
        auto r = co_await c.async_send(req);
        if (!r) {
            w->error = r.error();
            w->done.try_send(true);
            co_return;
        }
        if (r->status() < 200 || r->status() > 299 || !doh_is_message(r->header("Content-Type"))) {
            w->misbehaving = true;
            w->done.try_send(true);   // the verdict at once: the lookup does not wait for the body
            // the body dropped, about DohDrainMax of it, for the connection to
            // be kept for the next; past that the exchange is given up (a
            // server answering 500 with gigabytes gets nothing gathered)
            tracked_ptr<array<std::byte, 4096>> scratch = make_tracked<array<std::byte, 4096>>();
            io::reader body = r->body();
            size_t dropped = 0;
            for (;;) {
                auto n = co_await body.async_read(slice<byte>(scratch, scratch->data(), scratch->size()));   // the block its owner (DESIGN 827)
                if (!n || *n == 0) {
                    break;
                }
                dropped += *n;
                if (dropped > DohDrainMax) {
                    r->close();
                    break;
                }
            }
            co_return;
        }
        // the answer's room: its Content-Length and a byte (a body longer
        // than that shows), else DohFirstRoom; doubled when full, up to
        // DohMaxAnswer and a byte, where an answer longer is misbehaving
        const auto length = r->content_length();
        sgcl::detail::VectorOverwrite::resize(w->answer, length && *length <= DohMaxAnswer ? size_t(*length) + 1 : DohFirstRoom);
        io::reader body = r->body();
        size_t got = 0;
        for (;;) {
            if (got == w->answer.size()) {
                sgcl::detail::VectorOverwrite::resize(w->answer, std::min(2 * got, DohMaxAnswer + 1));
            }
            auto n = co_await body.async_read(w->answer.as_slice(got, w->answer.size() - got));
            if (!n) {
                w->error = io::error(n.error().code(), "lookup", net::detail::url_in_message(req.url()));
                break;
            }
            if (*n == 0) {
                break;
            }
            got += *n;
            if (got > DohMaxAnswer) {
                w->misbehaving = true;
                break;
            }
        }
        w->size = got;
        w->done.try_send(true);
    }

    DnsAnswer doh_answer(const DohWait& w, const DnsName& qname, uint16_t qtype) noexcept {
        if (w.misbehaving || w.size > DohMaxAnswer || w.size > w.answer.size()) {
            return dns_outcome(DnsStatus::misbehaving);
        }
        DnsAnswer out;
        dns_read_answer(reinterpret_cast<const uint8_t*>(w.answer.data()), w.size, 0, qname, qtype, true, out);
        if (out.status == DnsStatus::foreign || out.status == DnsStatus::truncated) {
            out.status = DnsStatus::misbehaving;
        }
        return out;
    }

    async::task<DnsAnswer> doh_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept {
        if (ctx->is_stopped()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        const DnsServerSpec& spec = ctx->settings.servers[i];
        vector<byte> query(DnsContext::QuerySize);
        size_t n = dns_write_query(reinterpret_cast<uint8_t*>(query.data()), query.size(), 0, qname, qtype, true, DnsQueryPadBlock, ctx->settings.dnssec_ok, ctx->settings.checking_disabled, !ctx->settings.no_recursion);
        query.resize(n);
        http::client c = doh_pool().client(ctx->settings, spec);
        auto req = [&]() -> http::request {
            if (ctx->settings.https_get) {
                std::string url(spec.host.as_string_view());
                url += url.find('?') == std::string::npos ? "?dns=" : "&dns=";
                url += encoding::base64::raw_url.encode(static_cast<const vector<byte>&>(query).as_slice()).as_string_view();
                http::request r("GET", string(std::string_view(url)));
                r.set_header("Accept", "application/dns-message");
                return r;
            }
            http::request r("POST", spec.host);
            r.set_header("Content-Type", "application/dns-message");
            r.set_header("Accept", "application/dns-message");
            r.set_body(std::move(query));
            return r;
        }();
        tracked_ptr<DohWait> w = make_tracked<DohWait>();
        sgcl::async::go(doh_send(c, req, w));
        optional<bool> got;
        bool timed_out = false, stopped = false;
        if (ctx->stop.stop_possible()) {
            co_await sgcl::async::select(w->done.on_receive([&](optional<bool> v) { got = v; }),
                                         sgcl::async::timeout(deadline, [&] { timed_out = true; }),
                                         ctx->stop.on_stop([&] { stopped = true; }));
        } else {
            co_await sgcl::async::select(w->done.on_receive([&](optional<bool> v) { got = v; }),
                                         sgcl::async::timeout(deadline, [&] { timed_out = true; }));
        }
        if (stopped) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        if (timed_out || !got) {
            co_return dns_outcome(DnsStatus::timeout);
        }
        if (w->error) {
            co_return dns_socket_failure(*ctx, *w->error);
        }
        DnsAnswer a = doh_answer(*w, qname, qtype);
        if (!w->misbehaving && w->size <= DohMaxAnswer && w->size <= w->answer.size()) {
            ctx->keep_answer(reinterpret_cast<const uint8_t*>(w->answer.data()), w->size, a.status);
        }
        co_return a;
    }
}

namespace sgcl::inline v1::net::detail {
    // The transport installed at run time: on Windows (no
    // SGCL_WEAK_OVERRIDE) http/client.h calls it as it is included (its inline
    // variable)
    bool install_dns_https() noexcept {
        dns_hooks().https.store(&doh_exchange, std::memory_order_release);
        return true;
    }

#if defined(SGCL_WEAK_OVERRIDE)
    // The transport as a constant of the link (net/detail/dns_resolver.h):
    // this strong definition replaces the resolver's weak null one;
    // dns_https_installed is the anchor http/client.h's dns_https_link points
    // at, which links this source in; no initializer at start
    constinit DnsSecureExchange dns_https_exchange = &doh_exchange;
    constinit const bool dns_https_installed = true;
#endif
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/dns_tls.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/tls/error.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dns_tls.h>

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::detail {
    std::atomic<uint16_t>& dot_clear_port() noexcept {
        static constinit std::atomic<uint16_t> port{53};
        return port;
    }

    auto DotConn::enter(const tracked_ptr<DotWait>& w) noexcept -> optional<uint16_t> {
        std::lock_guard lock(m);
        if (dead) {
            return nullopt;
        }
        for (;;) {
            uint16_t id = dns_random16();
            if (waiting.find(id) == waiting.end()) {
                waiting.insert_or_assign(id, w);
                used = sgcl::clock::now();
                return id;
            }
        }
    }

    auto DotPool::slot(const string& key) noexcept -> tracked_ptr<DotSlot> {
        std::lock_guard lock(m);
        auto it = slots.find(key);
        if (it != slots.end()) {
            return it->second;
        }
        tracked_ptr<DotSlot> s = make_tracked<DotSlot>();
        slots.insert_or_assign(key, s);
        return s;
    }

    string dot_key(const DnsSettings& s, const DnsServerSpec& spec) noexcept {
        std::string k;
        sgcl::detail::append_key_part(k, spec.host.as_string_view());
        sgcl::detail::append_key_part(k, std::to_string(spec.port));
        sgcl::detail::append_key_part(k, spec.name.as_string_view());
        sgcl::detail::append_key_part(k, std::to_string(spec.pins.size()));
        for (auto& p : spec.pins) {
            sgcl::detail::append_key_part(k, std::string_view(reinterpret_cast<const char*>(p.data()), p.size()));
        }
        sgcl::detail::append_key_part(k, s.opportunistic ? "opportunistic" : "strict");
        if (s.roots_pem.empty()) {
            sgcl::detail::append_key_part(k, "system");
        } else {
            const auto digest = crypto::sha256::of(span<const byte>(reinterpret_cast<const byte*>(s.roots_pem.data()), s.roots_pem.size()));
            sgcl::detail::append_key_part(k, std::string_view(reinterpret_cast<const char*>(digest.data()), digest.size()));
        }
        return string(std::string_view(k));
    }

    async::task<DotRead> dot_read_one(tracked_ptr<DotConn> conn, tracked_ptr<array<byte, 2>> head) noexcept {
        size_t got = 0;
        while (got < 2) {
            auto r = co_await conn->c.async_read(slice<byte>(head, head->data() + got, 2 - got));
            if (!r) {
                co_return got == 0 && r.error().is_timeout() ? DotRead::timeout : DotRead::failed;
            }
            if (*r == 0) {
                co_return DotRead::failed;   // the end of the stream
            }
            got += *r;
        }
        size_t len = size_t((*head)[0]) << 8 | size_t((*head)[1]);
        if (len < DnsHeaderSize) {
            co_return DotRead::failed;   // no message: the stream cannot be trusted past it
        }
        vector<byte> answer(len);
        auto r = co_await conn->c.async_read_full(answer.as_slice());
        if (!r || *r != len) {
            co_return DotRead::failed;
        }
        uint16_t id = uint16_t(uint16_t(answer[0]) << 8 | uint16_t(answer[1]));
        if (tracked_ptr<DotWait> w = conn->take(id)) {
            w->answer = std::move(answer);
            w->done.try_send(true);
        }   // an answer nobody waits for (its query gave up): dropped
        co_return DotRead::frame;
    }

    async::task<void> dot_read(tracked_ptr<DotConn> conn) noexcept {
        tracked_ptr<array<byte, 2>> head = make_tracked<array<byte, 2>>();
        while (co_await dot_read_one(conn, head) == DotRead::frame) {
        }
        conn->fail();
    }

    async::task<void> dot_idle(tracked_ptr<DotConn> conn) noexcept {
        for (;;) {
            co_await sgcl::async::sleep(DotIdle);
            if (conn->close_if_idle()) {
                co_return;
            }
        }
    }

    tls::config dot_config(const DnsSettings& s, const DnsServerSpec& spec, duration handshake, const tls::session_cache& sessions) noexcept {
        tls::config c;
        c.server_name = spec.name.empty() ? spec.host : spec.name;
        c.alpn = {string("dot")};
        c.session_cache = sessions;
        c.insecure_skip_verify = s.opportunistic || !spec.pins.empty();
        if (!s.roots_pem.empty()) {
            c.roots = crypto::x509::certificate_pool::from_pem(s.roots_pem);
        }
        if (handshake > duration::zero()) {
            c.handshake_timeout = handshake;
        }
        return c;
    }

    bool dot_pin_matches(const crypto::x509::certificate& cert, const DnsServerSpec& spec) noexcept {
        auto digest = crypto::sha256::of(cert.raw_subject_public_key_info());
        for (auto& pin : spec.pins) {
            uint8_t diff = 0;
            for (size_t i = 0; i < 32; ++i) {
                diff = uint8_t(diff | (uint8_t(digest[i]) ^ pin[i]));
            }
            if (diff == 0) {
                return true;
            }
        }
        return false;
    }

    bool dot_pinned(const net::connection& c, const DnsSettings& s, const DnsServerSpec& spec) {
        auto st = tls::state_of(c);
        if (!st || st->peer_certificates.empty()) {
            return false;
        }
        const crypto::x509::chain& sent = st->peer_certificates;
        if (dot_pin_matches(sent[0], spec)) {
            return true;
        }
        crypto::x509::verify_options o;
        if (!s.roots_pem.empty()) {
            o.roots = crypto::x509::certificate_pool::from_pem(s.roots_pem);
        }
        for (size_t i = 1; i < sent.size(); ++i) {
            o.intermediates.add(sent[i]);
        }
        const string name = spec.name.empty() ? spec.host : spec.name;
        // an address is verified by its bytes, a name by the DNS names (as
        // the handshake verifies); only a text of digits and dots, or one
        // with a colon, is parsed as an address
        const auto v = name.as_string_view();
        const bool numeric = v.find(':') != std::string_view::npos || (!v.empty() && v.find_first_not_of("0123456789.") == std::string_view::npos);
        array<uint8_t, 16> address{};
        vector<byte> ip_bytes;
        bool by_address = false;
        if (numeric) {
            if (auto ip = ip_address::parse(name)) {
                address = ip->bytes();
                const bool v4 = ip->is_v4();
                // the field keeps its bytes with their owner (DESIGN 838 pt 2, 827): a
                // copy of the address's 4 or 16, alive until the verification ends
                const byte* at = reinterpret_cast<const byte*>(address.data()) + (v4 ? 12 : 0);
                ip_bytes = vector<byte>(at, at + (v4 ? 4 : 16));
                o.ip = ip_bytes.as_slice();
                by_address = true;
            }
        }
        if (!by_address) {
            o.dns_name = name;
        }
        auto verified = sent[0].verify(o);
        if (!verified) {
            return false;
        }
        for (size_t i = 1; i < verified->size(); ++i) {
            if (dot_pin_matches((*verified)[i], spec)) {
                return true;
            }
        }
        return false;
    }

    async::task<DotDial> dot_connection(tracked_ptr<DnsContext> ctx, size_t i, time_point deadline) noexcept {
        const DnsServerSpec& spec = ctx->settings.servers[i];
        tracked_ptr<DotSlot> slot = dot_pool().slot(dot_key(ctx->settings, spec));
        auto live = [&]() -> tracked_ptr<DotConn> {
            std::lock_guard lock(slot->m);
            if (slot->conn && slot->conn->alive()) {
                return slot->conn;
            }
            return nullptr;
        };
        DotDial out;
        if ((out.conn = live())) {
            co_return out;
        }
        auto guard = co_await slot->connecting.scoped_lock();
        if ((out.conn = live())) {
            co_return out;
        }
        duration left = deadline - sgcl::clock::now();
        if (left <= duration::zero()) {
            out.error = system_error(ETIMEDOUT, "lookup", spec.host);
            out.unreachable = true;
            co_return out;
        }
        // rules-lint: ok the program's server name, held for the call it awaits
        std::string address(spec.host.as_string_view());
        if (address.find(':') != std::string::npos) {
            address = "[" + address + "]";
        }
        address += ':';
        address += std::to_string(spec.port);
        auto c = co_await tls::async_connect(string(std::string_view(address)), dot_config(ctx->settings, spec, left, slot->sessions));
        if (!c) {
            out.error = c.error();
            out.unreachable = c.error().code().category() != tls::category();
            co_return out;
        }
        if (!spec.pins.empty() && !ctx->settings.opportunistic && !dot_pinned(*c, ctx->settings, spec)) {
            (void)c->close();
            out.error = io::error(tls::make_error_code(tls::alert::bad_certificate), "lookup", string(std::string_view(address)));
            co_return out;
        }
        tracked_ptr<DotConn> conn = make_tracked<DotConn>();
        conn->c = *c;
        conn->used = sgcl::clock::now();
        {
            std::lock_guard lock(slot->m);
            slot->conn = conn;
        }
        sgcl::async::go(dot_idle(conn));
        out.conn = conn;
        co_return out;
    }

    async::task<DnsAnswer> dot_exchange(tracked_ptr<DnsContext> ctx, size_t i, DnsName qname, uint16_t qtype, time_point deadline) noexcept {
        if (ctx->is_stopped()) {
            co_return dns_outcome(DnsStatus::cancelled);
        }
        const DnsServerSpec& spec = ctx->settings.servers[i];
        for (int round = 0; round < 2; ++round) {
            DotDial d = co_await dot_connection(ctx, i, deadline);
            if (!d.conn) {
                if (d.unreachable && ctx->settings.opportunistic && spec.address.is_valid()) {
                    co_return co_await dns_exchange_udp(ctx, endpoint(spec.address.address(), dot_clear_port().load(std::memory_order_relaxed)), qname, qtype, deadline);   // RFC 8310 §5: clear text
                }
                co_return dns_socket_failure(*ctx, *d.error);
            }
            tracked_ptr<DotWait> w = make_tracked<DotWait>();
            auto id = d.conn->enter(w);
            if (!id) {
                continue;   // failed meanwhile: a new one
            }
            vector<byte> query(DnsContext::QuerySize);
            uint8_t* q = reinterpret_cast<uint8_t*>(query.data());
            size_t n = dns_write_query(q + 2, DnsContext::QuerySize - 2, *id, qname, qtype, true, DnsQueryPadBlock, ctx->settings.dnssec_ok, ctx->settings.checking_disabled, !ctx->settings.no_recursion);
            q[0] = uint8_t(n >> 8);
            q[1] = uint8_t(n);
            bool written;
            {
                auto guard = co_await d.conn->writing.scoped_lock();
                written = (bool)co_await d.conn->c.async_write(static_cast<const vector<byte>&>(query).as_slice().first(n + 2));
            }
            if (!written) {
                d.conn->leave(*id);
                d.conn->fail();
                continue;
            }
            // its answer: handed over by the reader of the moment, or read by
            // itself once it holds the reader's role
            optional<bool> got;
            bool timed_out = false, stopped = false;
            tracked_ptr<array<byte, 2>> head;
            while (!got && !timed_out && !stopped) {
                bool lead = false;
                if (auto token = d.conn->role.try_receive()) {
                    lead = true;   // nobody reads: the role at once, no wait to arm
                } else if (ctx->stop.stop_possible()) {
                    co_await sgcl::async::select(w->done.on_receive([&](optional<bool> v) { got = v ? v : optional<bool>(false); }),
                                                 d.conn->role.on_receive([&](optional<bool>) { lead = true; }),
                                                 sgcl::async::timeout(deadline, [&] { timed_out = true; }),
                                                 ctx->stop.on_stop([&] { stopped = true; }));
                } else {
                    co_await sgcl::async::select(w->done.on_receive([&](optional<bool> v) { got = v ? v : optional<bool>(false); }),
                                                 d.conn->role.on_receive([&](optional<bool>) { lead = true; }),
                                                 sgcl::async::timeout(deadline, [&] { timed_out = true; }));
                }
                if (!lead) {
                    continue;
                }
                if (!head) {
                    head = make_tracked<array<byte, 2>>();
                }
                d.conn->c.set_read_deadline(deadline);
                for (;;) {
                    if (auto v = w->done.try_receive()) {
                        got = *v;   // handed over just before the role came, or read now
                        break;
                    }
                    DotRead r = co_await dot_read_one(d.conn, head);
                    if (r == DotRead::timeout) {
                        timed_out = true;
                        break;
                    }
                    if (r == DotRead::failed) {
                        d.conn->fail();   // the queries in flight told, this one among them
                    }
                }
                d.conn->role.try_send(true);   // the role to the next query waiting
            }
            if (timed_out || stopped) {
                d.conn->leave(*id);
                co_return dns_outcome(stopped ? DnsStatus::cancelled : DnsStatus::timeout);
            }
            if (!*got) {
                if (round == 0) {
                    continue;   // the connection failed under the query: once more on a new one
                }
                DnsAnswer a = dns_outcome(DnsStatus::failed);
                a.error = net_error(errc::server_misbehaving, "lookup", spec.host);
                co_return a;
            }
            DnsAnswer out;
            ctx->keep_answer(reinterpret_cast<const uint8_t*>(w->answer.data()), w->answer.size(),
                             dns_read_answer(reinterpret_cast<const uint8_t*>(w->answer.data()), w->answer.size(), *id, qname, qtype, true, out));
            if (out.status == DnsStatus::foreign || out.status == DnsStatus::truncated) {
                out.status = DnsStatus::misbehaving;   // its id, another question: a fault, as over TCP
            }
            co_return out;
        }
        DnsAnswer a = dns_outcome(DnsStatus::failed);
        a.error = net_error(errc::server_misbehaving, "lookup", spec.host);
        co_return a;
    }
}

namespace sgcl::inline v1::net::detail {
    // The transport installed at run time: on Windows (no
    // SGCL_WEAK_OVERRIDE) tls.h calls it as it is included (its inline
    // variable)
    bool install_dns_tls() noexcept {
        dns_hooks().tls.store(&dot_exchange, std::memory_order_release);
        return true;
    }

#if defined(SGCL_WEAK_OVERRIDE)
    // The transport as a constant of the link (dns_resolver.h): this strong
    // definition replaces the resolver's weak null one. dns_tls_installed is
    // the anchor tls.h's dns_tls_link points at, which links this source in;
    // both constant initialized, no initializer at start
    constinit DnsSecureExchange dns_tls_exchange = &dot_exchange;
    constinit const bool dns_tls_installed = true;
#endif
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/faces.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/select.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/faces.h>
#include <sgcl/core/detail/checked.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/update.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    NsRrlVerdict ns_rrl(NsRrl& rrl, uint32_t rate, const ip_address& client, const DnsName& lower, int rcode) {
        ip_address a = client.unmap();
        auto b = a.bytes();
        uint64_t key[4] = {};
        if (a.is_v4()) {
            key[0] = uint64_t(b[12]) << 16 | uint64_t(b[13]) << 8 | b[14];   // /24
        } else {
            for (int i = 0; i < 7; ++i) {
                key[0] = key[0] << 8 | b[size_t(i)];   // /56
            }
            key[0] |= uint64_t(1) << 63;
        }
        key[1] = hash_bytes(lower.bytes, lower.size);
        key[2] = uint64_t(rcode);
        const uint64_t k = hash_bytes(key, sizeof key) | 1;   // never 0, the empty slot's
        const int64_t now = ns_now_nanos();
        std::lock_guard g(rrl.m);
        if (rrl.slots.empty()) {
            rrl.slots.resize(NsRrlSlots);
        }
        NsRrl::Bucket* found = nullptr;
        NsRrl::Bucket* victim = nullptr;
        for (size_t p = 0; p < NsRrlProbe; ++p) {
            NsRrl::Bucket& s = rrl.slots[(size_t(k) + p) & (NsRrlSlots - 1)];
            if (s.key == k) {
                found = &s;
                break;
            }
            // the slot a new key takes: an empty one first, else the one used longest ago
            const bool better = !victim || (victim->key != 0 && (s.key == 0 || s.last < victim->last));
            if (better) {
                victim = &s;
            }
        }
        const bool fresh = !found;
        NsRrl::Bucket& bk = found ? *found : *victim;
        if (fresh) {
            bk = NsRrl::Bucket();
            bk.key = k;
            bk.tokens = double(rate) * 2;
            bk.last = now;
        }
        bk.tokens += double(now - bk.last) / 1e9 * rate;
        if (bk.tokens > double(rate) * 2) {
            bk.tokens = double(rate) * 2;
        }
        bk.last = now;
        if (bk.tokens >= 1) {
            bk.tokens -= 1;
            return NsRrlVerdict::send;
        }
        return (++bk.slips % 2 == 0) ? NsRrlVerdict::slip : NsRrlVerdict::drop;
    }

    bool ns_tsig_refused(NsQueryContext& qc, NsNext next, DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        const NsSettings& cfg = *qc.cfg;
        if (next == NsNext::update && q.header.opcode() == 4) {
            return false;   // NOTIFY: its TSIG is the zone's secondary key's, checked by ns_notify_in
        }
        const vector<tracked_ptr<TsigKeyState>>* wanted = next == NsNext::update ? &cfg.update_keys : next == NsNext::transfer ? &cfg.transfer_keys : nullptr;
        if (!q.tsig_at) {
            if (wanted && !wanted->empty()) {
                qc.st->counters.refused.add();
                size = dns_write_error(q, dns_rcode::refused, qc.options, out, cap, dns_ede::prohibited, "a TSIG key is required");
                return true;
            }
            return false;
        }
        TsigRecord t;
        tracked_ptr<TsigKeyState> key;
        const int64_t now = int64_t(ns_wall_seconds());
        const TsigServerCheck c = tsig_server_check(q.message, q.size, cfg.update_keys, cfg.transfer_keys, now, t, key);
        switch (c) {
            case TsigServerCheck::none:
                return false;
            case TsigServerCheck::formerr:
                size = dns_write_error(q, dns_rcode::format_error, qc.options, out, cap);
                return true;
            case TsigServerCheck::badkey:
            case TsigServerCheck::badsig:
                // §5.3.2: NOTAUTH, an unsigned TSIG naming the error
                size = dns_write_error(q, dns_rcode::not_auth, qc.options, out, cap);
                if (size) {
                    (void)tsig_unsigned_error(out, size, cap, t.key, t.algorithm, t.original_id, c == TsigServerCheck::badkey ? tsig_error::badkey : tsig_error::badsig,
                                              uint64_t(now));
                }
                return true;
            case TsigServerCheck::badtime: {
                // §5.2.3: signed by the key, the request's MAC first (it verified), this server's time in Other Data
                size = dns_write_error(q, dns_rcode::not_auth, qc.options, out, cap);
                if (size) {
                    uint8_t other[6];
                    for (int i = 0; i < 6; ++i) {
                        other[i] = uint8_t(uint64_t(now) >> (40 - 8 * i));
                    }
                    TsigVariables v;
                    v.time_signed = t.time_signed;   // the client's time: so that it verifies the error (§5.2.3)
                    v.fudge = t.fudge;
                    v.error = tsig_error::badtime;
                    v.other = other;
                    v.other_size = 6;
                    (void)tsig_sign(out, size, cap, *key, t.original_id, v, t.mac, t.mac_size, false, nullptr);
                }
                return true;
            }
            case TsigServerCheck::ok:
                break;
        }
        qc.tsig_key = key;
        sgcl::detail::copy_bytes(qc.tsig_mac, t.mac, t.mac_size);
        qc.tsig_mac_size = uint8_t(t.mac_size);
        qc.tsig_id = t.original_id;
        // the TSIG out of the view the server reads (the last record of the message, §5.2)
        q.size = t.start;
        if (q.header.additionals) {
            --q.header.additionals;
        }
        q.tsig_at = 0;
        // the key must be one of the operation's own (an update key does not transfer, nor the other way)
        if (wanted && !wanted->empty()) {
            bool listed = false;
            for (const auto& k : *wanted) {
                listed = listed || k == key;
            }
            if (!listed) {
                qc.st->counters.refused.add();
                size = dns_write_error(q, dns_rcode::refused, qc.options, out, cap, dns_ede::prohibited, "the TSIG key is not one of this operation's");
                ns_tsig_answer(qc, q, out, cap, size);
                return true;
            }
        }
        return false;
    }

    bool ns_tsig_sign(const NsQueryContext& qc, uint8_t* out, size_t cap, size_t& size) noexcept {
        if (!qc.tsig_key || size < DnsHeaderSize) {
            return false;
        }
        TsigVariables v;
        v.time_signed = uint64_t(ns_wall_seconds());
        return tsig_sign(out, size, cap, *qc.tsig_key, qc.tsig_id, v, qc.tsig_mac, qc.tsig_mac_size, false, nullptr);
    }

    constinit std::atomic<void (*)(size_t)> ns_tsig_sign_test_hook = {nullptr};

    namespace {
        void ns_tsig_hook(size_t i) {
            if (auto hook = ns_tsig_sign_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(i);
            }
        }

        // The answer to a signed request whose key closed since its check
        // (§5.2.1, §5.3.2): NOTAUTH with an unsigned TSIG of error BADKEY
        // in out, and the close reported (the server's side of the closed
        // key, as the client's answers io::errc::closed, DESIGN 1101)
        void ns_tsig_closed(const NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
            const TsigKeyState& k = *qc.tsig_key;
            size = dns_write_error(q, dns_rcode::not_auth, qc.options, out, cap);
            if (size && !tsig_unsigned_error(out, size, cap, k.name, tsig_algorithm_name(k.algorithm), qc.tsig_id, tsig_error::badkey, uint64_t(ns_wall_seconds()))) {
                size = 0;   // no room for the TSIG: nothing sent rather than a NOTAUTH without it
            }
            qc.cfg->report(io::error(io::errc::closed, "dns tsig", string(k.name_text) + ": a response to a request it signed answered BADKEY").message());
        }
    }

    void ns_tsig_answer(const NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t& size) {
        if (!qc.tsig_key || size < DnsHeaderSize) {
            return;
        }
        ns_tsig_hook(0);
        if (!ns_tsig_sign(qc, out, cap, size) && qc.tsig_key->closed()) {
            ns_tsig_closed(qc, q, out, cap, size);
        }
    }

    void ns_tsig_sign_messages(const NsQueryContext& qc, const DnsRequest& q, vector<vector<byte>>& messages) {
        if (!qc.tsig_key) {
            return;
        }
        uint8_t prior[TsigMaxMac];
        size_t prior_size = qc.tsig_mac_size;
        sgcl::detail::copy_bytes(prior, qc.tsig_mac, prior_size);
        const size_t room = qc.tsig_key->name.size + 10 + DnsMaxName + 10 + TsigMaxMac + 6;
        for (size_t i = 0; i < messages.size(); ++i) {
            vector<byte>& framed = messages[i];
            if (framed.size() < 2 + DnsHeaderSize) {
                continue;
            }
            vector<byte> signed_msg(framed.size() + room);
            sgcl::detail::copy_bytes(signed_msg.data(), framed.data(), framed.size());
            uint8_t* m = reinterpret_cast<uint8_t*>(signed_msg.data()) + 2;
            size_t size = framed.size() - 2;
            TsigVariables v;
            v.time_signed = uint64_t(ns_wall_seconds());
            uint8_t mac[TsigMaxMac];
            ns_tsig_hook(i);
            if (!tsig_sign(m, size, size + room, *qc.tsig_key, qc.tsig_id, v, prior, prior_size, false, mac, i > 0)) {
                if (qc.tsig_key->closed()) {
                    // this message and the rest never sent unsigned: one
                    // NOTAUTH (BADKEY) in their place ends the transfer
                    vector<byte> error(2 + q.size + DnsHeaderSize + room);
                    size_t n = 0;
                    ns_tsig_closed(qc, q, reinterpret_cast<uint8_t*>(error.data()) + 2, error.size() - 2, n);
                    messages.resize(i);
                    if (n) {
                        error[0] = byte(n >> 8);
                        error[1] = byte(n);
                        sgcl::detail::VectorOverwrite::resize(error, n + 2);
                        messages.push_back(std::move(error));
                    }
                    return;
                }
                continue;
            }
            prior_size = tsig_hash_size(qc.tsig_key->algorithm);
            sgcl::detail::copy_bytes(prior, mac, prior_size);
            m[-2] = uint8_t(size >> 8);
            m[-1] = uint8_t(size);
            sgcl::detail::VectorOverwrite::resize(signed_msg, size + 2);
            framed = std::move(signed_msg);
        }
    }

    NsNext ns_handle(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const NsFaceInfo& face, const uint8_t* in, size_t n, uint8_t* out, size_t cap,
                            size_t& size, NsQueryContext& qc, DnsRequest& q) {
        size = 0;
        qc.st = st.get();
        qc.cfg = cfg.get();
        qc.fact.reset();
        qc.server_name = face.server_name;
        qc.path = face.path;
        st->counters.queries.add();
        switch (face.transport) {
            case 0: st->counters.udp.add(); break;
            case 1: st->counters.tcp.add(); break;
            case 2: st->counters.tls.add(); break;
            default: st->counters.https.add(); break;
        }
        q = DnsRequest();
        q.transport = face.transport;
        q.client = face.client;
        DnsParse p = dns_parse_request(in, n, q);
        if (p == DnsParse::drop) {
            st->counters.malformed.add();
            return NsNext::none;
        }
        if (p != DnsParse::ok) {
            qc.options = ns_response_options(*st, *cfg, q, false, qc.cookie_key);
            int rcode = p == DnsParse::formerr ? dns_rcode::format_error : p == DnsParse::notimp ? dns_rcode::not_implemented : dns_rcode::bad_vers;
            if (p == DnsParse::formerr) {
                st->counters.malformed.add();
            }
            size = dns_write_error(q, rcode, qc.options, out, cap);
            return size ? NsNext::send : NsNext::none;
        }
        NsNext next = ns_answer(qc, q, out, cap, size);
        if (next != NsNext::send && next != NsNext::none && ns_tsig_refused(qc, next, q, out, cap, size)) {
            return NsNext::send;
        }
        if (next == NsNext::resolve && ns_resolve_now(qc, st, cfg, q, out, cap, size)) {
            return size ? NsNext::send : NsNext::none;
        }
        if (next == NsNext::update && q.header.opcode() == 4) {
            size = ns_notify_in(qc, q, out, cap);
            return NsNext::send;
        }
        if (next == NsNext::update) {
            // DNS UPDATE (RFC 2136, Z-4): what refuses it without the zone
            // answered here, before a job is taken or the UPDATE lock waited
            // for; ns_update (update.h) for the rest
            if (ns_update_refused(qc, q, out, cap, size)) {
                ns_tsig_answer(qc, q, out, cap, size);
                return NsNext::send;
            }
            return NsNext::update;
        }
        return next;
    }

    async::task<> ns_udp_job(tracked_ptr<NsJob> j, udp::socket u, endpoint to, NsNext next) noexcept {
        NsJobSlot slot(j->st.get(), j->held);   // taken by the loop (ns_take_job), given back at the end
        size_t size = 0;
        if (next == NsNext::resolve) {
            size = co_await ns_resolve(j);
        } else if (next == NsNext::update) {
            size = co_await ns_update(j);
        }
        if (size) {
            (void)co_await u.async_send_to(j->out.as_slice(0, size), to);
        }
    }

    async::task<expected<void, io::error>> ns_serve_udp(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, udp::socket u) noexcept {
        {
            std::lock_guard g(st->m);
            st->sockets.push_back(u);
            st->self.push_back(u.local_endpoint());
        }
        if (st->shutting_down.load()) {
            (void)u.close();
        }
        // a datagram's largest (65535) and a response up to it: one pair a socket
        vector<byte> inbuf(65536);
        vector<byte> outbuf(65536);
        NsRrl& rrl = st->rrl;
        NsQueryContext qc;
        DnsRequest q;
        for (;;) {
            auto d = co_await u.async_receive_from(inbuf.as_slice());
            if (!d) {
                if (st->shutting_down.load()) {
                    co_return unexpected(net_error(errc::server_closed, "dns serve", u.local_endpoint().to_string()));
                }
                if (u.is_closed()) {
                    co_return unexpected(d.error());
                }
                continue;   // an ICMP error of a client gone, reported on the next receive
            }
            if (d->truncated) {
                st->counters.malformed.add();
                continue;
            }
            NsFaceInfo face;
            face.transport = uint8_t(dns::transport::udp);
            face.client = d->from;
            uint8_t* out = reinterpret_cast<uint8_t*>(outbuf.data());
            size_t size = 0;
            NsNext next = ns_handle(st, cfg, face, reinterpret_cast<const uint8_t*>(inbuf.data()), d->size, out, outbuf.size(), size, qc, q);
            if (next == NsNext::transfer) {
                auto messages = ns_transfer_messages(qc, q, false, false);
                if (!messages.empty() && messages[0].size() > 2) {
                    size = messages[0].size() - 2;
                    copy_bytes(out, messages[0].data() + 2, size);
                    next = NsNext::send;
                } else {
                    next = NsNext::none;
                }
            }
            if (next == NsNext::resolve || next == NsNext::update) {
                ip_address held;
                if (ns_take_job(*st, *cfg, d->from, held)) {
                    tracked_ptr<NsJob> j = ns_job(st, cfg, q, qc);
                    j->held = held;
                    async::go(ns_udp_job(j, u, d->from, next));
                    continue;
                }
                size = ns_busy(qc, q, out, outbuf.size());   // NsMaxJobs in flight: SERVFAIL at once
                next = NsNext::send;
            }
            if (next != NsNext::send || size == 0) {
                continue;
            }
            if (cfg->rate_limit && !q.valid_cookie) {
                switch (ns_rrl(rrl, cfg->rate_limit, d->from.address(), q.lower, out[3] & 0xF)) {
                    case NsRrlVerdict::send:
                        break;
                    case NsRrlVerdict::slip: {
                        st->counters.rate_limited.add();
                        DnsPlan plan;
                        plan.tc = true;
                        size = dns_write_response(q, plan, qc.options, out, outbuf.size());
                        break;
                    }
                    case NsRrlVerdict::drop:
                        st->counters.rate_limited.add();
                        size = 0;
                        break;
                }
                if (size == 0) {
                    continue;
                }
            }
            (void)co_await u.async_send_to(static_cast<const vector<byte>&>(outbuf).as_slice(0, size), d->from);
        }
    }

    async::task<bool> ns_stream_write(tracked_ptr<NsStream> s, vector<vector<byte>> messages) noexcept {
        auto guard = co_await s->writing.scoped_lock();
        for (const auto& m : messages) {
            if (!co_await s->c.async_write(m.as_slice())) {
                s->dead.store(true);
                co_return false;
            }
        }
        co_return true;
    }

    async::task<bool> ns_stream_write_one(tracked_ptr<NsStream> s, vector<byte> message) noexcept {
        auto guard = co_await s->writing.scoped_lock();
        if (!co_await s->c.async_write(message.as_slice())) {
            s->dead.store(true);
            co_return false;
        }
        co_return true;
    }

    std::vector<uint8_t>& ns_stream_scratch() {
        static thread_local std::vector<uint8_t> scratch(65535 + DnsResponsePadBlock);
        return scratch;
    }

    size_t ns_busy(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap) {
        return dns_write_error(q, dns_rcode::server_failure, qc.options, out, cap, dns_ede::no_reachable_authority, "too many questions in flight");
    }

    vector<byte> ns_framed(const uint8_t* p, size_t n) {
        vector<byte> m(n + 2);
        m[0] = byte(n >> 8);
        m[1] = byte(n);
        copy_bytes(m.data() + 2, p, n);
        return m;
    }

    async::task<> ns_stream_job(tracked_ptr<NsStream> s, tracked_ptr<NsJob> j, NsNext next, bool xot) noexcept {
        {
        NsJobSlot slot(j->st.get(), j->held);   // taken by the reader (ns_take_job), given back before the reader may go on
        if (next == NsNext::transfer) {
            auto messages = ns_transfer_messages(j->qc, j->q, true, xot);
            ns_tsig_sign_messages(j->qc, j->q, messages);
            if (!messages.empty()) {
                (void)co_await ns_stream_write(s, std::move(messages));
            }
        } else {
            size_t size = next == NsNext::resolve ? co_await ns_resolve(j) : co_await ns_update(j);
            if (size) {
                (void)co_await ns_stream_write_one(s, ns_framed(reinterpret_cast<const uint8_t*>(j->out.data()), size));
            }
        }
        }
        s->in_flight.fetch_sub(1);
        s->room.try_send(true);
        s->jobs.done();
    }

    async::task<> ns_serve_stream(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsConn> node, uint8_t transport) noexcept {
        tracked_ptr<NsStream> s = make_tracked<NsStream>();
        s->c = node->c;
        NsFaceInfo face;
        face.transport = transport;
        face.client = s->c.remote_endpoint();
        if (transport == uint8_t(dns::transport::tls)) {
            if (auto tls_state = tls::state_of(s->c)) {
                face.server_name = tls_state->server_name;
                face.xot = tls_state->alpn == "dot";
            }
        }
        tracked_ptr<array<byte, 2>> head = make_tracked<array<byte, 2>>();
        NsQueryContext qc;
        DnsRequest q;
        for (;;) {
            if (st->shutting_down.load() || s->dead.load()) {
                break;
            }
            while (s->in_flight.load() >= NsStreamInFlight) {
                co_await async::select(s->room.on_receive([](optional<bool>) {}));
            }
            node->state.store(1);   // between queries
            s->c.set_read_deadline(s->in_flight.load() == 0 ? sgcl::clock::now() + cfg->idle_timeout : time_point());
            // a graceful shutdown ends the wait for the next query by the
            // read deadline (after it set shutting_down): the flag read after
            // this deadline is set, so either the shutdown's deadline comes
            // later and wins, or the flag is seen here; the answers in flight
            // are written before the connection closes (s->jobs below)
            if (st->shutting_down.load()) {
                break;
            }
            auto r = co_await s->c.async_read_full(slice<byte>(head, head->data(), 2));
            int idle = 1;
            if (!node->state.compare_exchange_strong(idle, 0)) {
                break;   // closed by shutdown meanwhile
            }
            if (!r || *r != 2) {
                break;
            }
            size_t len = size_t((*head)[0]) << 8 | size_t((*head)[1]);
            if (len < DnsHeaderSize) {
                break;   // RFC 7766: no message: the stream cannot be trusted past it
            }
            // the message grows with the bytes that came (IngressReserve, a
            // slack of 512 B, then doubling up to the length): a peer that
            // declares 65535 bytes and sends none holds 512 B, not 64 KB
            const sgcl::detail::IngressReserve reserve{.declared = len, .arrived = 0, .slack = NsStreamSlack};
            vector<byte> msg;
            size_t got = 0;
            bool whole = true;
            s->c.set_read_deadline(sgcl::clock::now() + cfg->idle_timeout);
            if (st->shutting_down.load()) {
                break;   // as above: the shutdown's deadline or its flag
            }
            while (got < len) {
                if (got == msg.size()) {
                    sgcl::detail::VectorOverwrite::resize(msg, got == 0 ? reserve.initial() : reserve.next(got));
                }
                auto rr = co_await s->c.async_read(msg.as_slice(got, msg.size() - got));
                if (!rr || *rr == 0) {
                    whole = false;
                    break;
                }
                got += *rr;
            }
            if (!whole) {
                break;
            }
            size_t size = 0;
            // the response written into the worker's scratch buffer and
            // framed into a message of its own size before anything waits:
            // a connection holds no 64 KB of its own while it is idle
            std::vector<uint8_t>& out = ns_stream_scratch();
            NsNext next = ns_handle(st, cfg, face, reinterpret_cast<const uint8_t*>(msg.data()), len, out.data(), out.size(), size, qc, q);
            if (next == NsNext::send && size) {
                if (!co_await ns_stream_write_one(s, ns_framed(out.data(), size))) {
                    break;
                }
                continue;
            }
            if (next == NsNext::resolve || next == NsNext::transfer || next == NsNext::update) {
                ip_address held;
                if (!ns_take_job(*st, *cfg, face.client, held)) {
                    std::vector<uint8_t>& busy = ns_stream_scratch();   // NsMaxJobs or the address's share in flight: SERVFAIL at once
                    if (!co_await ns_stream_write_one(s, ns_framed(busy.data(), ns_busy(qc, q, busy.data(), busy.size())))) {
                        break;
                    }
                    continue;
                }
                tracked_ptr<NsJob> j = ns_job(st, cfg, q, qc);
                j->held = held;
                s->in_flight.fetch_add(1);
                s->jobs.add();
                async::go(ns_stream_job(s, j, next, face.xot));
            }
        }
        co_await s->jobs;   // the answers in flight written before the close
        (void)co_await s->c.async_close();
        node->state.store(2);
        st->unlink(node);
        st->running.done();
    }

    async::task<expected<void, io::error>> ns_serve_listener(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, net::listener l, uint8_t transport) noexcept {
        {
            std::lock_guard g(st->m);
            st->listeners.push_back(l);
            st->self.push_back(l.local_endpoint());
        }
        if (st->shutting_down.load()) {
            (void)l.close();
        }
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c) {
                if (st->shutting_down.load()) {
                    co_return unexpected(net_error(errc::server_closed, "dns serve", l.local_endpoint().to_string()));
                }
                if (!async::detail::runtime_exiting()) {
                    cfg->report(string("accept: ") + c.error().message());
                }
                co_return unexpected(c.error());
            }
            // past the limit, or past the share of the peer's address
            // (max_connections_per_address, DESIGN 1102; checked second: a
            // connection max_connections refuses never touches the table):
            // closed at once. A connection without an IP address counts in
            // no address; an IPv4-mapped one counts as its IPv4 address. The
            // place is given back by unlink, at the connection's end
            const ip_address a = cfg->max_connections_per_address ? c->remote_endpoint().address().unmap() : ip_address();
            ip_address peer;   // the address this connection holds a place of; none when it holds none
            bool refused;
            {
                std::lock_guard g(st->m);
                refused = cfg->max_connections && st->open_connections >= cfg->max_connections;   // zero: none
                if (!refused && (a.is_v4() || a.is_v6())) {
                    if (st->addresses.enter(a, cfg->max_connections_per_address)) {
                        peer = a;
                    } else {
                        refused = true;
                    }
                }
            }
            if (refused) {
                (void)c->close();
                continue;
            }
            tracked_ptr<NsConn> node = make_tracked<NsConn>();
            node->c = *c;
            node->peer = peer;
            st->link(node);
            st->running.add();
            uint8_t t = tls::state_of(*c) ? uint8_t(dns::transport::tls) : transport;
            async::go(ns_serve_stream(st, cfg, node, t));
        }
    }

    async::task<expected<void, io::error>> ns_serve_address(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, string address) noexcept {
        auto u = co_await udp::async_bind(address);
        if (!u) {
            co_return unexpected(u.error());
        }
        string tcp_address = u->local_endpoint().to_string();
        auto l = co_await tcp::async_listen(tcp_address);
        if (!l) {
            (void)u->close();
            co_return unexpected(l.error());
        }
        auto udp_task = async::spawn(ns_serve_udp(st, cfg, *u));
        auto r = co_await ns_serve_listener(st, cfg, *l, uint8_t(dns::transport::tcp));
        (void)u->close();
        auto ru = co_await udp_task;
        if (!r) {
            co_return r;
        }
        co_return ru;
    }

    bool ns_is_dns_message(std::string_view v) noexcept {
        if (auto semi = v.find(';'); semi != std::string_view::npos) {
            v = v.substr(0, semi);
        }
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
            v.remove_suffix(1);
        }
        return dns_ascii_iequal(v, "application/dns-message");
    }

    bool ns_base64url(std::string_view s, DnsBytes& out) {
        std::string t(s);
        for (auto& c : t) {
            if (c == '-') {
                c = '+';
            } else if (c == '_') {
                c = '/';
            }
        }
        while (!t.empty() && t.back() == '=') {
            t.pop_back();
        }
        while (t.size() % 4 != 0) {
            t += '=';
        }
        return dns_base64_decode(t, out);
    }

    optional<uint32_t> ns_response_max_age(const uint8_t* m, size_t n) noexcept {
        DnsReader r(m, n);
        DnsHeader h;
        if (!r.header(h)) {
            return nullopt;
        }
        int rcode = h.rcode();
        if (rcode != 0 && rcode != dns_rcode::name_error) {
            return nullopt;
        }
        for (size_t i = 0; i < h.questions; ++i) {
            DnsName qn;
            uint16_t t = 0, c = 0;
            if (!r.question(qn, t, c)) {
                return nullopt;
            }
        }
        uint32_t least = 0xFFFFFFFFu;
        DnsReader::Record rec;
        bool negative = rcode == dns_rcode::name_error || h.answers == 0;
        for (size_t i = 0; i < size_t(h.answers) + h.authorities; ++i) {
            if (!r.record(rec)) {
                return nullopt;
            }
            if (negative ? (i >= h.answers && rec.type == dns_type::soa) : i < h.answers) {
                uint32_t ttl = rec.ttl;
                if (negative && rec.length >= 20) {
                    uint32_t minimum = dns_u32(m + rec.rdata + rec.length - 4);
                    ttl = ttl < minimum ? ttl : minimum;
                }
                least = ttl < least ? ttl : least;
            }
        }
        if (least == 0xFFFFFFFFu) {
            return nullopt;
        }
        return least;
    }

    void ns_json_string(std::string_view s, std::string& out) {
        out += '"';
        for (char c : s) {
            unsigned char u = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\') {
                out += '\\';
                out += c;
            } else if (u < 0x20) {
                char e[8];
                std::snprintf(e, sizeof e, "\\u%04x", unsigned(u));
                out += e;
            } else {
                out += c;
            }
        }
        out += '"';
    }

    std::string ns_response_json(const uint8_t* m, size_t n) {
        DnsReader r(m, n);
        DnsHeader h;
        std::string out = "{";
        if (!r.header(h)) {
            return "{\"Status\":2}";
        }
        int rcode = h.rcode();
        auto flag = [&](const char* name, bool v) {
            out += '"';
            out += name;
            out += v ? "\":true," : "\":false,";
        };
        std::string sections;
        out += "\"Status\":";
        size_t status_at = out.size();
        flag("TC", h.flags & DnsFlagTruncated);
        flag("RD", h.flags & DnsFlagRecursionDesired);
        flag("RA", h.flags & DnsFlagRecursionAvailable);
        flag("AD", h.flags & DnsFlagAd);
        flag("CD", h.flags & DnsFlagCd);
        out += "\"Question\":[";
        for (size_t i = 0; i < h.questions; ++i) {
            DnsName qn;
            uint16_t t = 0, c = 0;
            if (!r.question(qn, t, c)) {
                break;
            }
            if (i) {
                out += ',';
            }
            out += "{\"name\":";
            ns_json_string(std::string_view(dns_name_string(qn).as_string_view()), out);
            out += ",\"type\":" + std::to_string(t) + "}";
        }
        out += ']';
        DnsReader::Record rec;
        DnsBytes data;
        const char* names[3] = {"Answer", "Authority", "Additional"};
        size_t counts[3] = {h.answers, h.authorities, h.additionals};
        for (int sct = 0; sct < 3; ++sct) {
            bool open = false;
            for (size_t i = 0; i < counts[sct]; ++i) {
                if (!r.record(rec)) {
                    break;
                }
                if (rec.type == dns_type::opt) {
                    rcode |= int(rec.ttl >> 24) << 4;
                    continue;
                }
                std::string text;
                if (!dns_rdata_from_message(r, rec, data) || !dns_rdata_to_text(rec.type, data.data(), data.size(), text)) {
                    continue;
                }
                out += open ? "," : (std::string(",\"") + names[sct] + "\":[");
                open = true;
                out += "{\"name\":";
                ns_json_string(std::string_view(dns_name_string(rec.name).as_string_view()), out);
                out += ",\"type\":" + std::to_string(rec.type) + ",\"TTL\":" + std::to_string(rec.ttl) + ",\"data\":";
                ns_json_string(text, out);
                out += '}';
            }
            if (open) {
                out += ']';
            }
        }
        out.insert(status_at, std::to_string(rcode) + ",");
        out += '}';
        return out;
    }

    bool ns_json_query(const http::request& req, DnsBytes& out) {
        std::string name(req.query("name").as_string_view());
        if (name.empty()) {
            return false;
        }
        if (name.back() != '.') {
            name += '.';
        }
        DnsName n;
        if (!dns_name_from_text(name, n)) {
            return false;
        }
        uint16_t type = dns_type::a;
        std::string t(req.query("type").as_string_view());
        if (!t.empty()) {
            uint64_t v = 0;
            if (dns_number(t, 65535, v)) {
                type = uint16_t(v);
            } else if (auto ty = dns_type_from_text(t)) {
                type = *ty;
            } else {
                return false;
            }
        }
        auto truthy = [](const string& v) { return v == "1" || v == "true"; };
        out.resize(DnsMaxName + 64);
        size_t size = dns_write_query(out.data(), out.size(), 0, n, type, true, 0, truthy(req.query("do")), truthy(req.query("cd")));
        out.resize(size);
        return size > 0;
    }

    async::task<> ns_doh(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, http::request req, http::response_writer w) noexcept {
        // rules-lint: ok a query of at most 65 535 bytes, filled after the body's read and given back before the one suspension past
        // it (the resolution), its bytes then the job's managed copy (DESIGN 1423)
        DnsBytes query;
        string method = req.method();
        bool json = false;
        if (method == "GET" && !req.query("name").empty()) {
            json = true;   // E-1: the JSON form
            if (!ns_json_query(req, query)) {
                w.error(400);
                co_return;
            }
        } else if (method == "GET") {
            string dns = req.query("dns");
            if (dns.empty() || !ns_base64url(dns.as_string_view(), query)) {
                w.error(400);
                co_return;
            }
        } else if (method == "POST") {
            string type = req.header("Content-Type");
            if (!ns_is_dns_message(type.as_string_view())) {
                w.error(415);
                co_return;
            }
            auto body = co_await req.async_bytes();
            if (!body) {
                w.error(400);
                co_return;
            }
            if (body->size() > 65535) {
                w.error(413);
                co_return;
            }
            query.assign(reinterpret_cast<const uint8_t*>(body->data()), reinterpret_cast<const uint8_t*>(body->data()) + body->size());
        } else {
            w.set_header("Allow", "GET, POST");
            w.error(405);
            co_return;
        }
        if (query.size() < DnsHeaderSize) {
            w.error(400);
            co_return;
        }
        NsFaceInfo face;
        face.transport = uint8_t(dns::transport::https);
        face.client = req.remote_endpoint();
        face.server_name = req.url().hostname();   // the name alone, without the port
        face.path = req.url().path();
        tracked_ptr<NsJob> j = make_tracked<NsJob>();
        j->st = st;
        j->cfg = cfg;
        size_t size = 0;
        // an answer at once is written into the worker's scratch and kept at
        // its own size: no buffer of 64 KB per request
        std::vector<uint8_t>& sb = ns_stream_scratch();
        NsNext next = ns_handle(st, cfg, face, query.data(), query.size(), sb.data(), sb.size(), size, j->qc, j->q);
        if (next == NsNext::none) {
            w.error(400);   // a message that is no query
            co_return;
        }
        if (next == NsNext::send) {
            ns_keep(*j, sb.data(), size);
        } else if (ip_address held; !ns_take_job(*st, *cfg, face.client, held)) {
            size = ns_keep(*j, sb.data(), ns_busy(j->qc, j->q, sb.data(), sb.size()));   // NsMaxJobs or the address's share in flight: SERVFAIL at once
        } else {
            NsJobSlot slot(st.get(), held);
            j->in = vector<byte>(reinterpret_cast<const byte*>(query.data()), reinterpret_cast<const byte*>(query.data()) + query.size());
            DnsBytes().swap(query);   // the job's copy reads on: the query not held across the resolution (DESIGN 1423)
            j->q.message = reinterpret_cast<const uint8_t*>(j->in.data());
            j->qc.st = st.get();
            j->qc.cfg = cfg.get();
            if (next == NsNext::transfer) {
                auto messages = ns_transfer_messages(j->qc, j->q, false, false);   // DoH carries one message: as over UDP
                ns_tsig_sign_messages(j->qc, j->q, messages);
                size = 0;
                if (!messages.empty() && messages[0].size() > 2) {
                    // kept as ns_tsig_sign_messages left it (signed, or its
                    // BADKEY answer): never through ns_keep, which would sign
                    // a signed message again, a second TSIG (DESIGN 1144)
                    size = messages[0].size() - 2;
                    j->out = vector<byte>(messages[0].begin() + 2, messages[0].end());
                }
            } else {
                size = next == NsNext::resolve ? co_await ns_resolve(j) : co_await ns_update(j);
            }
        }
        if (size == 0) {
            w.error(400);
            co_return;
        }
        const uint8_t* resp = reinterpret_cast<const uint8_t*>(j->out.data());
        if (json) {
            w.set_header("Content-Type", "application/dns-json");
            if (auto age = ns_response_max_age(resp, size)) {
                w.set_header("Cache-Control", string::concat("max-age=", std::to_string(*age)));
            }
            w.write(string(std::string_view(ns_response_json(resp, size))));
            co_return;
        }
        w.set_header("Content-Type", "application/dns-message");
        if (auto age = ns_response_max_age(resp, size)) {
            w.set_header("Cache-Control", string::concat("max-age=", std::to_string(*age)));
        } else {
            w.set_header("Cache-Control", "no-store");
        }
        w.write(j->out.as_slice(0, size));
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/nats/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/nats/types.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/core/detail/counted_memory.h>

#include <sgcl/net/nats/client.h>
#include <sgcl/crypto/random.h>
#include <src/encoding/detail/kind_values.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/url.h>
#include <src/net/detail/payload.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/url_text.h>
#include <sgcl/async/select.h>
#include <sgcl/net/nats/error.h>
#include <sgcl/encoding/json.h>
#include <src/net/nats/detail/protocol.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/ingress_string.h>
#include <src/net/connection_state.h>
#include <src/net/nats/client_state.h>
#include <src/net/detail/lent.h>
#include <src/async/wake_walk.h>
#include <atomic>
#include <mutex>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::nats {
    namespace detail {
        namespace {
            // A JSON string's characters (RFC 8259 §7): '"' and '\\' escaped,
            // a control as \u00XX, every other byte (UTF-8 included) as it is
            size_t json_escaped_size(std::string_view s) noexcept {
                size_t n = 0;
                for (unsigned char c : s) {
                    n += c == '"' || c == '\\' ? 2 : c < 0x20 ? 6 : 1;
                }
                return n;
            }

            byte* json_escape_into(byte* at, std::string_view s) noexcept {
                static constexpr char hex[] = "0123456789abcdef";
                for (unsigned char c : s) {
                    if (c == '"' || c == '\\') {
                        *at++ = byte('\\');
                        *at++ = byte(c);
                    } else if (c < 0x20) {
                        const char u[6] = {'\\', 'u', '0', '0', hex[c >> 4], hex[c & 15]};
                        std::memcpy(at, u, 6);
                        at += 6;
                    } else {
                        *at++ = byte(c);
                    }
                }
                return at;
            }

            byte* put(byte* at, std::string_view s) noexcept {
                sgcl::detail::copy_bytes(at, s.data(), s.size());
                return at + s.size();
            }
        }

        // The CONNECT line (the document's compact text with the secrets'
        // fields, "pass" and "auth_token", appended before its closing
        // brace, then PING) in a wiping buffer of the caller, sized once:
        // the secrets are read here and land in no managed document
        crypto::secret_bytes connect_line(std::string_view document, optional<std::string_view> pass, optional<std::string_view> auth_token) noexcept {
            const std::string_view head = "CONNECT ", pass_key = ",\"pass\":\"", token_key = ",\"auth_token\":\"", tail = "}\r\nPING\r\n";
            const std::string_view body = document.substr(0, document.size() - 1);   // json::to_string of an object ends with '}'
            size_t n = head.size() + body.size() + tail.size();
            if (pass) {
                n += pass_key.size() + json_escaped_size(*pass) + 1;
            }
            if (auth_token) {
                n += token_key.size() + json_escaped_size(*auth_token) + 1;
            }
            crypto::secret_bytes out(n);
            byte* at = out.as_span().data();
            at = put(at, head);
            at = put(at, body);
            if (pass) {
                at = put(at, pass_key);
                at = json_escape_into(at, *pass);
                *at++ = byte('"');
            }
            if (auth_token) {
                at = put(at, token_key);
                at = json_escape_into(at, *auth_token);
                *at++ = byte('"');
            }
            put(at, tail);
            return out;
        }

        io::error nats_ended(NatsState& s) {
            std::lock_guard g(s.lock);
            return s.end ? *s.end : io::error(io::errc::closed, "nats", s.server);
        }

        void nats_end(NatsState& s, const io::error& e) {
            map<int64_t, tracked_ptr<NatsSubState>> subs;
            map<string, tracked_ptr<NatsRequest>> requests;
            vector<tracked_ptr<async::promise<bool>>> pongs;
            {
                std::lock_guard g(s.lock);
                if (!s.end) {
                    s.end = e;
                }
                subs = std::move(s.subs);
                s.subs = map<int64_t, tracked_ptr<NatsSubState>>();
                requests = std::move(s.requests);
                s.requests = map<string, tracked_ptr<NatsRequest>>();
                pongs = std::move(s.pongs);
                s.pongs = vector<tracked_ptr<async::promise<bool>>>();
                // nothing is written after the end (nats_send refuses under
                // this lock once end is set): what waited for the flusher
                // given back now, not with the state's sweep (DESIGN 1413)
                sgcl::detail::CountedString().swap(s.outbox);
            }
            if (s.closed.exchange(true)) {
                return;
            }
            // Every waiter woken, then the first error rethrown (DESIGN 1119,
            // 1130): a wake that cannot start the workers (close() on a
            // program thread) has queued its task, and the waiters after it
            // are off the state, so they are woken here or never
            async::detail::WakeWalk walk;
            for (auto& [sid, sub] : subs) {
                if (!sub->end) {
                    sub->end = e;
                }
                walk([&sub] { sub->incoming.close(); });   // what came before stays receivable
            }
            for (auto& [t, r] : requests) {
                walk([&r] { r->done.set_value(false); });
            }
            for (auto& p : pongs) {
                walk([&p] { p->set_value(false); });
            }
            vector<tracked_ptr<async::promise<bool>>> room;
            {
                std::lock_guard g(s.lock);
                room = std::move(s.room);
                s.room = vector<tracked_ptr<async::promise<bool>>>();
            }
            for (auto& p : room) {
                walk([&p] { p->set_value(false); });
            }
            walk([&s] { s.stopped.close(); });
            walk([&s] { s.doorbell.close(); });
            (void)s.conn.close();
            walk.rethrow();
        }

        // The rest of a write the socket took a part of, over the bytes of
        // the caller's frame, written to its end: true when it was, false
        // when the write failed and ended the state. The caller awaits it
        // before its bytes go (the frame holds them until the rest is done:
        // the lent write's contract, RULES 3.9, DESIGN 825 point 2); it is
        // never left to run on its own
        async::task<bool> nats_finish(tracked_ptr<NatsState> s, async::task<expected<size_t, io::error>> rest) noexcept {
            auto w = co_await std::move(rest);
            if (!w) {
                nats_end(*s, net::detail::fail(w).error());
                co_return false;
            }
            if (s->timeout > duration::zero()) {
                s->conn.set_write_deadline(time_point());   // the deadline of this write alone (nats_send)
            }
            bool more;
            {
                std::lock_guard g(s->lock);
                more = !s->outbox.empty();
                if (!more) {
                    s->flushing = false;
                }
            }
            if (more) {
                (void)s->doorbell.try_send(true);
            }
            co_return true;
        }

        // `bytes` written, or appended to the outbox for the flusher: the
        // promise of room when the outbox is past its limit (null otherwise),
        // or the error. `rest` is set when the socket took a part of the
        // bytes where they lie: the caller, whose frame holds them, awaits it
        // (nats_finish) before they go
        expected<tracked_ptr<async::promise<bool>>, io::error> nats_send(const tracked_ptr<NatsState>& sp, std::string_view bytes, bool buffered,
                                                                         optional<async::task<bool>>& rest) {
            NatsState& s = *sp;
            tracked_ptr<async::promise<bool>> wait;
            bool ring = false;
            {
                std::lock_guard g(s.lock);
                if (s.end) {
                    return unexpected(*s.end);
                }
                if (s.flushing || buffered) {
                    s.outbox.append(bytes.data(), bytes.size());
                    ring = !s.flushing;
                    s.flushing = true;
                    if (s.outbox.size() > NatsOutboxLimit) {
                        wait = make_tracked<async::promise<bool>>();
                        s.room.push_back(wait);
                    }
                    if (!ring) {
                        return wait;   // behind the write in progress
                    }
                } else {
                    s.flushing = true;   // this caller writes
                }
            }
            if (ring) {
                (void)s.doorbell.try_send(true);
                return wait;
            }
            // No deadline for the part the socket takes at once: a write
            // deadline is given only to a write that waits, and taken back
            // when it ends (nats_finish), as amqp's (DESIGN 1048, 1427). A
            // deadline's change wakes the descriptor's waits of both
            // directions, so one moved on every write woke the reader, which
            // waits for the next message, once a write: a wait, an EAGAIN
            // read and a wait again on every request and every reply
            auto st = net::detail::ConnectionAccess::impl(s.conn).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
            if (st.rest) {
                if (s.timeout > duration::zero()) {
                    s.conn.set_write_deadline(sgcl::clock::now() + s.timeout);   // before the rest starts: it is lazy
                }
                rest.emplace(nats_finish(sp, std::move(*st.rest)));   // the socket took a part: the rest, awaited by the caller
                return wait;
            }
            if (!st.done) {
                auto e = net::detail::fail(st.done).error();
                nats_end(s, e);
                return unexpected(e);
            }
            bool more;
            {
                std::lock_guard g(s.lock);
                more = !s.outbox.empty();
                if (!more) {
                    s.flushing = false;
                }
            }
            if (more) {
                (void)s.doorbell.try_send(true);   // what others appended meanwhile: the flusher's
            }
            return wait;
        }

        // rules-lint: ok the frames of the program's call (or the reader's PONG, 6 bytes), held for the write it awaits
        async::task<expected<void, io::error>> nats_write(tracked_ptr<NatsState> s, std::string bytes, bool buffered) noexcept {
            optional<async::task<bool>> rest;
            auto r = nats_send(s, bytes, buffered, rest);
            if (rest && !co_await std::move(*rest)) {   // the bytes this frame holds written to their end
                co_return unexpected(nats_ended(*s));
            }
            if (!r) {
                co_return unexpected(r.error());
            }
            if (*r && !co_await **r) {
                co_return unexpected(nats_ended(*s));
            }
            co_return expected<void, io::error>();
        }

        async::task<> nats_flusher(tracked_ptr<NatsState> s) noexcept {
            sgcl::detail::CountedString out;   // the outbox's other block (client_state.h), given back as the flusher ends
            for (;;) {
                auto rung = co_await s->doorbell.receive();
                if (!rung) {
                    co_return;
                }
                for (;;) {
                    vector<tracked_ptr<async::promise<bool>>> room;
                    {
                        std::lock_guard g(s->lock);
                        if (s->end) {
                            // the connection ended (nats_end gave the outbox
                            // back): no block of ours put into it again
                            sgcl::detail::CountedString().swap(s->outbox);
                            co_return;
                        }
                        out.clear();
                        out.swap(s->outbox);
                        if (out.empty()) {
                            s->flushing = false;
                        }
                        room = std::move(s->room);
                        s->room = vector<tracked_ptr<async::promise<bool>>>();
                    }
                    for (auto& p : room) {
                        p->set_value(true);
                    }
                    if (out.empty()) {
                        break;
                    }
                    auto st = net::detail::ConnectionAccess::impl(s->conn).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()));
                    expected<size_t, io::error> w = std::move(st.done);
                    if (st.rest) {
                        // a deadline for the write that waits alone, as nats_send gives it
                        bool timed = s->timeout > duration::zero();
                        if (timed) {
                            s->conn.set_write_deadline(sgcl::clock::now() + s->timeout);
                        }
                        w = co_await std::move(*st.rest);
                        if (timed && w) {
                            s->conn.set_write_deadline(time_point());
                        }
                    }
                    if (!w) {
                        // the block given back before the end wakes anyone:
                        // nothing of the connection's output outlives its end
                        // (DESIGN 1413)
                        sgcl::detail::CountedString().swap(out);
                        nats_end(*s, net::detail::fail(w).error());
                        co_return;
                    }
                    if (out.capacity() > (size_t(1) << 20)) {
                        sgcl::detail::CountedString().swap(out);   // a burst's buffer not kept
                    }
                }
            }
        }

        io::error nats_server_error(std::string_view text) {
            if (text.size() >= 2 && text.front() == '\'' && text.back() == '\'') {
                text = text.substr(1, text.size() - 2);
            }
            auto has = [&](std::string_view w) {
                for (size_t i = 0; i + w.size() <= text.size(); ++i) {
                    bool same = true;
                    for (size_t k = 0; k < w.size() && same; ++k) {
                        char a = text[i + k], b = w[k];
                        same = (a | 0x20) == (b | 0x20);
                    }
                    if (same) {
                        return true;
                    }
                }
                return false;
            };
            errc e = errc::server_error;
            if (has("authorization violation") || has("authentication timeout") || has("authentication expired") || has("authentication revoked")) {
                e = errc::authorization_violation;
            } else if (has("permissions violation")) {
                e = errc::permissions_violation;
            } else if (has("maximum payload")) {
                e = errc::max_payload;
            } else if (has("slow consumer")) {
                e = errc::slow_consumer;
            } else if (has("invalid subject")) {
                e = errc::invalid_subject;
            }
            return nats_error(e, "nats", string(text));
        }

        void nats_deliver(NatsState& s, int64_t sid, message m) {
            tracked_ptr<NatsRequest> req;
            tracked_ptr<NatsSubState> sub;
            bool last = false;
            {
                std::lock_guard g(s.lock);
                if (sid == s.inbox_sid) {
                    std::string_view subj = m.subject.as_string_view();
                    if (subj.size() > s.inbox.size()) {
                        auto it = s.requests.find(string(subj.substr(s.inbox.size())));
                        if (it != s.requests.end()) {
                            req = it->second;
                            s.requests.erase(it);   // its deadline taken off by its own task (_co_request), not here
                        }
                    }
                } else {
                    auto it = s.subs.find(sid);
                    if (it != s.subs.end()) {
                        sub = it->second;
                        ++sub->delivered;
                        if (sub->max && sub->delivered >= sub->max) {
                            s.subs.erase(it);
                            last = true;
                        }
                    }
                }
            }
            if (req) {
                req->reply = std::move(m);
                req->done.set_value(true);
                return;
            }
            if (sub) {
                if (!sub->incoming.try_send(std::move(m))) {
                    sub->dropped.fetch_add(1, std::memory_order_relaxed);   // a slow consumer: the message dropped, as NATS's clients do
                }
                if (last) {
                    sub->end = io::error(io::errc::closed, "nats subscription", sub->subject);
                    sub->incoming.close();
                }
            }
        }

        async::task<> nats_read_loop(tracked_ptr<NatsState> s, sgcl::detail::CountedString buf) noexcept {   // the server's units: counted (RULES 3.6 e, DESIGN 1433)
            io::error end(io::errc::closed, "nats", s->server);
            auto& impl = net::detail::ConnectionAccess::impl(s->conn);
            size_t at = 0;
            NatsFrame f;
            // a message whose data is read into its own string as it comes
            // (NatsStreamFrom): the reader's buffer never holds its data
            sgcl::detail::IngressString data;
            bool streaming = false;
            uint64_t streaming_sid = 0;
            message big;
            for (;;) {
                bool whole = false;   // a unit read at the front, in f
                if (streaming) {
                    const size_t take = std::min(buf.size() - at, data.missing());
                    if (take) {
                        data.append(buf.data() + at, take);
                        at += take;
                    }
                    if (data.missing() == 0 && buf.size() - at >= 2) {
                        if (buf[at] != '\r' || buf[at + 1] != '\n') {
                            end = nats_error(errc::malformed, "nats", string("a payload without its CRLF"));
                            break;
                        }
                        at += 2;
                        streaming = false;
                        big.data = data.finish();
                        nats_deliver(*s, int64_t(streaming_sid), std::move(big));
                        big = message();
                        continue;
                    }
                } else {
                    size_t limit;
                    {
                        std::lock_guard g(s->lock);
                        limit = s->max_payload;
                    }
                    const char* why = nullptr;
                    const std::string_view front = std::string_view(buf).substr(at);
                    long used = nats_parse(front, limit, f, why);
                    if (used < 0) {
                        end = nats_error(errc::malformed, "nats", string(why));
                        break;
                    }
                    if (used > 0) {
                        at += size_t(used);
                        whole = true;
                    }
                    // not whole: a MSG or HMSG of a large payload, its line and
                    // header block here, goes on into the message's own string
                    NatsMsgHead h;
                    if (long line = whole ? 0 : nats_msg_head(front, limit, h, why); line > 0 && h.total - h.hlen >= NatsStreamFrom && front.size() >= size_t(line) + h.hlen) {
                        big = message();
                        big.subject = string(h.subject);
                        if (!h.reply.empty()) {
                            big.reply = string(h.reply);
                        }
                        if (h.hmsg && !nats_read_headers(front.substr(size_t(line), size_t(h.hlen)), big)) {
                            end = nats_error(errc::malformed, "nats", string("an HMSG header block that does not read"));
                            break;
                        }
                        streaming_sid = h.sid;
                        at += size_t(line) + size_t(h.hlen);
                        const size_t want = size_t(h.total - h.hlen);
                        data.begin(want, std::min(buf.size() - at, want));
                        streaming = true;
                        continue;
                    }
                }
                if (!whole) {
                    sgcl::detail::consume_buffer(buf, at);   // read out: the room past BufferKeep given back
                    at = 0;
                    expected<size_t, io::error> r = size_t(0);
                    for (;;) {
                        bool slow = false;
                        auto t = impl.try_read(span<byte>(s->block->data(), s->block->size()), slow);
                        if (slow) {
                            r = co_await net::detail::async_lent_read(s->conn, span<byte>(s->block->data(), s->block->size()));
                            break;
                        }
                        if (!t) {
                            r = net::detail::fail(t);
                            break;
                        }
                        if (*t) {
                            r = **t;
                            break;
                        }
                        if (auto ready = co_await impl.raw_readable(); !ready) {
                            r = net::detail::fail(ready);
                            break;
                        }
                    }
                    if (!r) {
                        end = r.error();
                        break;
                    }
                    if (*r == 0) {
                        end = io::error(io::errc::unexpected_eof, "nats", s->server);
                        break;
                    }
                    const char* p = reinterpret_cast<const char*>(s->block->data());
                    size_t n = *r;
                    if (streaming && data.missing()) {   // the data straight into its string
                        const size_t take = std::min(n, data.missing());
                        data.append(p, take);
                        p += take;
                        n -= take;
                    }
                    buf.append(p, n);
                    continue;
                }
                switch (f.k) {
                    case NatsFrame::kind::msg:
                        nats_deliver(*s, int64_t(f.sid), std::move(f.m));
                        continue;
                    case NatsFrame::kind::ping:
                        (void)co_await nats_write(s, std::string("PONG\r\n"));
                        continue;
                    case NatsFrame::kind::pong: {
                        tracked_ptr<async::promise<bool>> p;
                        {
                            std::lock_guard g(s->lock);
                            s->pings_out = 0;
                            if (!s->pongs.empty()) {
                                p = s->pongs[0];
                                s->pongs.erase(s->pongs.begin());
                            }
                        }
                        if (p) {
                            p->set_value(true);
                        }
                        continue;
                    }
                    case NatsFrame::kind::ok:
                        continue;
                    case NatsFrame::kind::info: {
                        auto info = encoding::json::parse(string(f.text));
                        if (info) {
                            if (auto mp = encoding::detail::number_int((*info)["max_payload"]); mp && *mp > 0) {
                                std::lock_guard g(s->lock);
                                s->max_payload = nats_payload_limit(*mp);
                            }
                        }
                        continue;
                    }
                    case NatsFrame::kind::err:
                        break;
                }
                io::error e = nats_server_error(f.text);
                if (e.code() == errc::permissions_violation) {
                    // a subscription refused: its own end; a publication refused: nothing to tell
                    std::string_view text = e.path().as_string_view();
                    size_t q = text.find("Subscription to \"");
                    if (q != std::string_view::npos) {
                        std::string_view subj = text.substr(q + 17);
                        subj = subj.substr(0, subj.find('"'));
                        vector<tracked_ptr<NatsSubState>> refused;
                        {
                            std::lock_guard g(s->lock);
                            for (auto it = s->subs.begin(); it != s->subs.end();) {
                                if (it->second->subject.as_string_view() == subj) {
                                    refused.push_back(it->second);
                                    it = s->subs.erase(it);
                                } else {
                                    ++it;
                                }
                            }
                        }
                        for (auto& sub : refused) {
                            sub->end = e;
                            sub->incoming.close();
                        }
                    }
                    continue;
                }
                end = e;   // the server closes the connection after any other -ERR
                break;
            }
            nats_end(*s, end);
        }

        // One look of the request watch, over the requests in flight: those
        // past their deadlines taken off the client (the reply that comes
        // later finds nothing) and woken timed out, and the earliest
        // deadline still to come (0: none, the watch idle), which a request
        // with an earlier one rings. A look costs the requests in flight,
        // one step each, under the client's lock; the watch looks at the
        // earliest deadline it saw and when a request rings (DESIGN 1427).
        // In a frame of its own: the watch's coroutine keeps nothing of the
        // look across its wait
        SGCL_NOINLINE time_point::rep nats_request_look(NatsState& s) {
            // a look in progress: a request storing its deadline meanwhile
            // rings (it reads 0), so none the look misses waits past it
            s.watch_next.store(0, std::memory_order_seq_cst);
            const time_point::rep now = sgcl::clock::now().time_since_epoch().count();
            time_point::rep next = 0;
            vector<tracked_ptr<NatsRequest>> expired;
            {
                std::lock_guard g(s.lock);   // the requests in flight, each once: what a look costs
                for (auto& [token, req] : s.requests) {
                    const time_point::rep d = req->deadline.load(std::memory_order_seq_cst);
                    if (d == 0) {
                        continue;   // no timeout, or not written yet: it rings when it stores one
                    }
                    if (d <= now) {
                        req->timed_out = true;
                        expired.push_back(req);
                    } else if (next == 0 || d < next) {
                        next = d;
                    }
                }
                for (auto& req : expired) {
                    s.requests.erase(req->token);   // a reply that comes later finds nothing
                }
            }
            s.watch_next.store(next, std::memory_order_seq_cst);
            for (auto& r : expired) {
                r->done.set_value(false);
            }
            return next;
        }

        // The deadlines of the requests waited for with a timeout: one task
        // of the client, which sleeps until the earliest deadline it saw
        // or, with none, until a request rings it, in place of a timer armed and
        // cancelled for every request (DESIGN 1427, as amqp's methods,
        // DESIGN 1048). It ends with the client
        async::task<> nats_request_watch(tracked_ptr<NatsState> s) noexcept {
            for (;;) {
                time_point::rep next = nats_request_look(*s);
                bool ended = false;
                if (next == 0) {
                    co_await async::select(s->stopped.on_receive([&](optional<bool>) { ended = true; }), s->watch_bell.on_receive([](optional<bool>) {}));
                } else {
                    co_await async::select(s->stopped.on_receive([&](optional<bool>) { ended = true; }), s->watch_bell.on_receive([](optional<bool>) {}),
                                           async::timeout(time_point(time_point::duration(next)), [] {}));
                }
                if (ended || s->closed.load()) {
                    co_return;
                }
            }
        }

        async::task<> nats_pinger(tracked_ptr<NatsState> s) noexcept {
            for (;;) {
                bool ended = false;
                co_await async::select(s->stopped.on_receive([&](optional<bool>) { ended = true; }), async::timeout(s->ping_interval, [] {}));
                if (ended || s->closed.load()) {
                    co_return;
                }
                bool stale = false;
                {
                    std::lock_guard g(s->lock);
                    stale = ++s->pings_out > s->max_pings_out;
                }
                if (stale) {
                    nats_end(*s, nats_error(errc::server_error, "nats", string("stale connection")));
                    co_return;
                }
                if (!co_await nats_write(s, std::string("PING\r\n"))) {
                    co_return;
                }
            }
        }
    }

    auto subscription::try_receive() const -> optional<message> {
        return _state()->incoming.try_receive();
    }

    auto subscription::subject() const -> string {
        return _state()->subject;
    }

    auto subscription::queue_group() const -> string {
        return _state()->queue;
    }

    uint64_t subscription::dropped() const {
        return _state()->dropped.load(std::memory_order_relaxed);
    }

    auto subscription::_co_receive(tracked_ptr<detail::NatsSubState> s) noexcept -> async::task<expected<message, io::error>> {
        auto m = co_await s->incoming.receive();
        if (!m) {
            co_return unexpected(s->end ? *s->end : io::error(io::errc::closed, "nats subscription", s->subject));
        }
        co_return std::move(*m);
    }

    auto subscription::_co_unsubscribe(tracked_ptr<detail::NatsState> c, tracked_ptr<detail::NatsSubState> s, uint64_t max) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        bool gone = false;
        {
            std::lock_guard g(c->lock);
            auto it = c->subs.find(s->sid);
            if (it == c->subs.end()) {
                gone = true;
            } else if (max == 0 || s->delivered >= max) {
                c->subs.erase(it);
                max = 0;
            } else {
                s->max = max;
            }
        }
        if (gone) {
            co_return unexpected(s->end ? *s->end : io::error(io::errc::closed, "nats unsubscribe", s->subject));
        }
        std::string out = "UNSUB " + std::to_string(s->sid);
        if (max) {
            out += ' ';
            out += std::to_string(max);
        }
        out += "\r\n";
        auto w = co_await nats_write(c, std::move(out));
        if (max == 0) {
            s->end = io::error(io::errc::closed, "nats subscription", s->subject);
            s->incoming.close();
        }
        co_return w;
    }

    // The forms of the payload (DESIGN 1037): a family's slice made at the
    // call, a span or a text without an owner copied once into a payload of
    // its own (net/detail/payload.h); the message made at the call, before
    // the task: an asynchronous form keeps nothing of the caller's frame
    auto client::_async_publish(const string& subject, const slice<const byte>& data) const -> async::task<expected<void, io::error>> {
        return _co_publish(_state(), message(subject, data));   // an empty client: the logic_error at the call
    }

    auto client::async_publish(const string& subject, span<const byte> data) const -> async::task<expected<void, io::error>> {
        return _async_publish(subject, net::detail::payload_of(data));
    }

    auto client::async_publish(const string& subject, string_view data) const -> async::task<expected<void, io::error>> {
        return _async_publish(subject, net::detail::payload_of(std::string_view(data)));
    }

    // The synchronous forms lend the caller's bytes (DESIGN 1037 Q2): the
    // PUB is made here of them and written (buffered, as a publication is)
    // while this frame holds them, no message and no copy but the PUB's.
    // Its check and frame are _co_publish's, of the same head
    auto client::_publish_lent(const string& subject, span<const byte> data, bool buffered) const -> expected<void, io::error> {
        using namespace detail;
        const tracked_ptr<NatsState>& s = _state();   // an empty client: the logic_error at the call
        if (!nats_subject_valid(subject.as_string_view(), false)) {
            return unexpected(nats_error(errc::invalid_subject, "nats publish", subject));
        }
        message head;
        head.subject = subject;
        std::string block;
        if (auto e = _pub_check(s, head, data.size(), "nats publish", block)) {
            return unexpected(std::move(*e));
        }
        std::string out;
        out.reserve(block.size() + data.size() + subject.size() + 48);
        nats_write_pub(out, head, block, data);
        return nats_write(s, std::move(out), buffered).wait();
    }

    auto client::publish(const string& subject, span<const byte> data) const -> expected<void, io::error> {
        return _publish_lent(subject, data, true);
    }

    auto client::publish(const string& subject, string_view data) const -> expected<void, io::error> {
        return _publish_lent(subject, span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()), true);
    }

    auto client::_async_request(const string& subject, const slice<const byte>& data, duration timeout) const -> async::task<expected<message, io::error>> {
        return _co_request(_state(), message(subject, data), timeout);
    }

    auto client::async_request(const string& subject, span<const byte> data, duration timeout) const -> async::task<expected<message, io::error>> {
        return _async_request(subject, net::detail::payload_of(data), timeout);
    }

    auto client::async_request(const string& subject, string_view data, duration timeout) const -> async::task<expected<message, io::error>> {
        return _async_request(subject, net::detail::payload_of(std::string_view(data)), timeout);
    }

    auto client::_request(const string& subject, const slice<const byte>& data, duration timeout) const -> expected<message, io::error> {
        return _async_request(subject, data, timeout).wait();
    }

    auto client::request(const string& subject, span<const byte> data, duration timeout) const -> expected<message, io::error> {
        return _async_request(subject, net::detail::payload_of(data), timeout).wait();
    }

    auto client::request(const string& subject, string_view data, duration timeout) const -> expected<message, io::error> {
        return _async_request(subject, net::detail::payload_of(std::string_view(data)), timeout).wait();
    }

    auto client::_async_respond(const message& to, const slice<const byte>& data) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::NatsState>& s = _state();   // an empty client: the logic_error at the call
        if (to.reply.empty()) {
            return _co_fail(detail::nats_error(errc::invalid_subject, "nats respond", string("a message without a reply subject")));
        }
        return _co_publish(s, message(to.reply, data), false);   // a reply waited for: written at once
    }

    auto client::async_respond(const message& to, span<const byte> data) const -> async::task<expected<void, io::error>> {
        return _async_respond(to, net::detail::payload_of(data));
    }

    auto client::async_respond(const message& to, string_view data) const -> async::task<expected<void, io::error>> {
        return _async_respond(to, net::detail::payload_of(std::string_view(data)));
    }

    auto client::respond(const message& to, span<const byte> data) const -> expected<void, io::error> {
        (void)_state();   // an empty client: the logic_error at the call
        if (to.reply.empty()) {
            return unexpected(detail::nats_error(errc::invalid_subject, "nats respond", string("a message without a reply subject")));
        }
        return _publish_lent(to.reply, data, false);   // a reply waited for: written at once
    }

    auto client::respond(const message& to, string_view data) const -> expected<void, io::error> {
        return respond(to, span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
    }

    auto client::close() const -> expected<void, io::error> {
        detail::NatsState& s = *_state();
        auto r = s.conn.close();
        detail::nats_end(s, io::error(io::errc::closed, "nats", s.server));
        return r;
    }

    auto client::server_id() const -> string {
        detail::NatsState& s = *_state();
        std::lock_guard g(s.lock);
        return s.server_id;
    }

    size_t client::max_payload() const {
        detail::NatsState& s = *_state();
        std::lock_guard g(s.lock);
        return s.max_payload;
    }

    auto client::_pub_check(const tracked_ptr<detail::NatsState>& s, const message& m, size_t data_size, const char* op, std::string& block) -> optional<io::error> {
        using namespace detail;
        const bool headers = !m.headers.empty() || m.status;
        size_t limit;
        bool server_headers;
        {
            std::lock_guard g(s->lock);
            limit = s->max_payload;
            server_headers = s->headers;
        }
        if (headers && (!server_headers || !nats_header_valid(m))) {
            return nats_error(server_headers ? errc::malformed : errc::server_error, op,
                              string(server_headers ? "a header with CR, LF or a ':' in its name" : "the server takes no headers"));
        }
        if (headers) {
            nats_write_headers(block, m);
        }
        if (block.size() + data_size > limit) {
            return nats_error(errc::max_payload, op, m.subject);
        }
        return nullopt;
    }

    auto client::_co_publish(tracked_ptr<detail::NatsState> s, message m, bool buffered) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (!nats_subject_valid(m.subject.as_string_view(), false) || (!m.reply.empty() && !nats_subject_valid(m.reply.as_string_view(), false))) {
            co_return unexpected(nats_error(errc::invalid_subject, "nats publish", m.subject));
        }
        // rules-lint: ok the program's message headers, held for the call it awaits
        std::string block;
        if (auto e = _pub_check(s, m, m.data.size(), "nats publish", block)) {
            co_return unexpected(std::move(*e));
        }
        // rules-lint: ok the program's message, framed, held for the call it awaits
        std::string out;
        out.reserve(block.size() + m.data.size() + m.subject.size() + m.reply.size() + 48);
        nats_write_pub(out, m, block);
        optional<async::task<bool>> rest;
        auto r = nats_send(s, out, buffered, rest);
        if (rest && !co_await std::move(*rest)) {   // the frame of `out` written to its end
            co_return unexpected(nats_ended(*s));
        }
        if (!r) {
            co_return unexpected(r.error());
        }
        if (*r && !co_await **r) {   // the outbox past its limit: until the flusher made room
            co_return unexpected(nats_ended(*s));
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_subscribe(tracked_ptr<detail::NatsState> s, string subject, string queue) noexcept -> async::task<expected<subscription, io::error>> {
        using namespace detail;
        if (!nats_subject_valid(subject.as_string_view(), true) || (!queue.empty() && !nats_subject_valid(queue.as_string_view(), false))) {
            co_return unexpected(nats_error(errc::invalid_subject, "nats subscribe", subject));
        }
        tracked_ptr sub = make_tracked<NatsSubState>(s->queue);
        sub->subject = subject;
        sub->queue = queue;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            sub->sid = ++s->next_sid;
            s->subs[sub->sid] = sub;
        }
        std::string out = "SUB ";
        out.append(subject.as_string_view());
        if (!queue.empty()) {
            out += ' ';
            out.append(queue.as_string_view());
        }
        out += ' ';
        out += std::to_string(sub->sid);
        out += "\r\n";
        if (auto w = co_await nats_write(s, std::move(out)); !w) {
            co_return unexpected(w.error());
        }
        co_return subscription(sub, s);
    }

    auto client::_co_request(tracked_ptr<detail::NatsState> s, message m, duration timeout) noexcept -> async::task<expected<message, io::error>> {
        using namespace detail;
        // checked before the request is registered (and the inbox's SUB is counted as sent)
        if (!nats_subject_valid(m.subject.as_string_view(), false)) {
            co_return unexpected(nats_error(errc::invalid_subject, "nats request", m.subject));
        }
        // rules-lint: ok the program's message headers, held for the call it awaits
        std::string block;
        if (auto e = _pub_check(s, m, m.data.size(), "nats request", block)) {
            co_return unexpected(std::move(*e));
        }
        tracked_ptr req = make_tracked<NatsRequest>();
        bool subscribe = false;
        int64_t inbox_sid = 0;
        async::promise<bool> inbox_sent;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            if (s->inbox_sid == 0) {   // the one inbox subscription, at the first request
                s->inbox_sid = ++s->next_sid;
                subscribe = true;
            }
            inbox_sid = s->inbox_sid;
            inbox_sent = s->inbox_sent;
            req->number = ++s->next_token;
            req->token = string(std::to_string(req->number));
            s->requests[req->token] = req;
        }
        if (!subscribe && !inbox_sent.done()) {
            (void)co_await inbox_sent;   // a request at once with the first: its PUB after the SUB, or its reply is lost
        }
        std::string out;
        if (subscribe) {
            out = "SUB ";
            out.append(s->inbox.as_string_view());
            out += "* ";
            out += std::to_string(inbox_sid);
            out += "\r\n";
        }
        m.reply = string::concat(s->inbox, req->token);
        out.reserve(out.size() + block.size() + m.data.size() + m.subject.size() + m.reply.size() + 48);
        nats_write_pub(out, m, block);
        auto w = co_await nats_write(s, std::move(out));
        if (subscribe) {
            inbox_sent.set_value(bool(w));   // queued in order (or the connection's end): the others go on
        }
        if (!w) {
            co_return unexpected(w.error());
        }
        // the request's deadline, the timeout after its write, for the
        // client's watch (nats_request_watch): past it the watch takes the
        // request off the client and wakes this task, timed out. Stored,
        // then the deadline the watch sleeps until read (both seq_cst, the
        // watch's look the other side): one that comes before it, or a
        // watch idle or looking (0), rings; a reply that came already:
        // nothing to watch
        if (timeout > duration::zero() && !req->done.done()) {
            const time_point::rep d = (sgcl::clock::now() + timeout).time_since_epoch().count();
            req->deadline.store(d, std::memory_order_seq_cst);
            const time_point::rep sleeps_until = s->watch_next.load(std::memory_order_seq_cst);
            if (sleeps_until == 0 || d < sleeps_until) {
                (void)s->watch_bell.try_send(true);
            }
        }
        (void)co_await req->done;
        if (req->timed_out) {
            co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "nats request", m.subject));
        }
        if (!req->done.result()) {
            co_return unexpected(nats_ended(*s));
        }
        if (req->reply.status == 503 && req->reply.data.empty()) {
            co_return unexpected(nats_error(errc::no_responders, "nats request", m.subject));
        }
        co_return std::move(req->reply);
    }

    auto client::_co_flush(tracked_ptr<detail::NatsState> s) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        tracked_ptr p = make_tracked<async::promise<bool>>();
        optional<async::task<bool>> rest;
        {
            // the promise registered and the PING sent under one lock: the PONGs come in the order of the promises
            std::lock_guard g(s->flush_lock);
            {
                std::lock_guard g2(s->lock);
                if (s->end) {
                    co_return unexpected(*s->end);
                }
                s->pongs.push_back(p);
            }
            auto r = nats_send(s, "PING\r\n", false, rest);
            if (!r) {
                co_return unexpected(r.error());
            }
        }
        if (rest && !co_await std::move(*rest)) {   // the PING's rest, outside the lock (a literal: the state's bookkeeping, not the memory)
            co_return unexpected(nats_ended(*s));
        }
        bool late = false;
        if (s->timeout > duration::zero()) {
            co_await async::select(p->on_done([] {}), async::timeout(s->timeout, [&] { late = true; }));
        } else {
            (void)co_await *p;
        }
        if (late && !p->done()) {
            co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "nats flush", s->server));
        }
        if (!p->result()) {
            co_return unexpected(nats_ended(*s));
        }
        co_return expected<void, io::error>();
    }

    auto client::_co_drain(tracked_ptr<detail::NatsState> s) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        vector<tracked_ptr<NatsSubState>> subs;
        std::string out;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            for (auto& [sid, sub] : s->subs) {
                subs.push_back(sub);
                out += "UNSUB " + std::to_string(sid) + "\r\n";
            }
        }
        if (!out.empty()) {
            if (auto w = co_await nats_write(s, std::move(out)); !w) {
                co_return w;
            }
        }
        auto f = co_await _co_flush(s);   // the server read the UNSUBs; what it sent before is here
        {
            std::lock_guard g(s->lock);
            for (auto& sub : subs) {
                s->subs.erase(sub->sid);
            }
        }
        // Every subscription's receivers woken and the client ended, then
        // the first error rethrown (DESIGN 1119, 1130): a wake that cannot
        // start the workers (a drain awaited from an executor's task on a
        // program's thread) has queued its task, and the subscriptions after
        // it are off the client, so they are ended here or never
        async::detail::WakeWalk walk;
        for (auto& sub : subs) {
            sub->end = io::error(io::errc::closed, "nats subscription", sub->subject);
            walk([&sub] { sub->incoming.close(); });
        }
        walk([&s] { nats_end(*s, io::error(io::errc::closed, "nats", s->server)); });
        walk.rethrow();
        co_return f;
    }

    auto detail::nats_handshake_line(net::connection& c, sgcl::detail::CountedString& buf) noexcept -> async::task<expected<std::string, io::error>> {
        char block[4096];
        for (;;) {
            size_t eol = buf.find("\r\n");
            if (eol != std::string::npos) {
                std::string line(buf.data(), eol);   // returned: the caller's
                buf.erase(0, eol + 2);
                co_return line;
            }
            if (buf.size() > 64 * 1024) {
                co_return unexpected(nats_error(errc::malformed, "nats connect", string("a line past its limit")));
            }
            auto r = co_await net::detail::async_lent_read(c, span<byte>(reinterpret_cast<byte*>(block), sizeof block));
            if (!r) {
                co_return unexpected(r.error());
            }
            if (*r == 0) {
                co_return unexpected(io::error(io::errc::unexpected_eof, "nats connect", string()));
            }
            buf.append(block, *r);
        }
    }

    bool client::_tls_configured(const net::tls::config& c) {
        const net::tls::config d{};
        return !c.server_name.empty() || c.roots || !c.identities.empty() || c.groups != d.groups || c.ciphers != d.ciphers ||
               c.min_version != d.min_version || c.max_version != d.max_version || !c.alpn.empty() || c.insecure_skip_verify ||
               c.handshake_timeout != d.handshake_timeout || c.client_auth != d.client_auth || c.client_roots || c.session_cache ||
               c.session_tickets != d.session_tickets || c.ticket_lifetime != d.ticket_lifetime || c.revocation != d.revocation ||
               c.revocation_timeout != d.revocation_timeout || !c.crls.empty() || c.fetch_crls != d.fetch_crls || c.revocation_cache ||
               c.ocsp_stapling != d.ocsp_stapling || bool(c.identity_for) || !c.ech_config_list.empty() || !c.ech_keys.empty() ||
               c.ech_from_dns || !c.ech_dns.servers.empty() || c.ech_dns.timeout != d.ech_dns.timeout || c.ech_dns.attempts != d.ech_dns.attempts ||
               c.ech_dns.opportunistic != d.ech_dns.opportunistic || c.ech_dns.https_get != d.ech_dns.https_get || !c.ech_dns.roots_pem.empty() ||
               c.key_log;
    }

    async::task<expected<client, io::error>> client::_co_connect(string url, net::connection transport, options o) noexcept {
            using namespace detail;
            // rules-lint: ok the program's host, held for the call it awaits
            std::string host;
            uint16_t port = 4222;
            bool tls_scheme = false;
            if (!transport) {
                // the program's text parsed where it lies; "host:port" without
                // a scheme read as nats://, joined in wiping storage, as the
                // text may carry a user and a password (RULES 3.17)
                auto u = url.as_string_view().find("://") != std::string_view::npos
                             ? net::url::parse(url)
                             : net::url::parse(net::detail::secret_concat({"nats://", url.as_string_view()}).as_string_view());
                if (!u) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "nats", net::detail::unparsed_url_in_message(url)));
                }
                if (u->hostname().empty()) {
                    co_return unexpected(net::detail::net_error(net::errc::invalid_url, "nats", net::detail::url_in_message(*u)));
                }
                // rules-lint: ok the program's URL, held for the call it awaits
                std::string scheme(u->scheme().as_string_view());
                tls_scheme = scheme == "tls";
                if (!tls_scheme && scheme != "nats") {
                    co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "nats", net::detail::url_in_message(*u)));
                }
                // a user alone is the token: its decoding zeroed on every
                // branch, whichever the options took (RULES 3.17)
                // rules-lint: ok the program's URL's user, zeroed before the dial, held for the call it awaits
                std::string user = net::detail::url_unescape(u->username().as_string_view());
                if (o.user.empty() && o.token.empty() && !user.empty()) {
                    if (u->password().empty()) {
                        o.token = crypto::secret_text(std::string_view(user));
                    } else {
                        o.user = string(user);
                        o.password = net::detail::url_password_secret(u->password().as_string_view());
                    }
                }
                crypto::detail::secure_zero(user.data(), user.size());
                host = std::string(u->hostname().as_string_view());
                port = u->port() ? *u->port() : 4222;
                // rules-lint: ok the program's address, held for the call it awaits
                std::string address = (host.find(':') != std::string::npos ? "[" + host + "]" : host) + ":" + std::to_string(port);
                async::stop_source dial_stop;
                if (o.timeout > duration::zero()) {
                    dial_stop.stop_after(o.timeout);
                }
                if (o.stop.stop_possible()) {
                    async::go(_link_stop(o.stop, dial_stop));
                }
                auto t = co_await net::tcp::async_connect(string(address), dial_stop.token());
                dial_stop.request_stop();
                if (!t) {
                    co_return unexpected(t.error());
                }
                transport = *t;
            }
            if (o.timeout > duration::zero()) {
                transport.set_deadline(sgcl::clock::now() + o.timeout);
            }
            auto fail = [&](io::error e) -> expected<client, io::error> {
                (void)transport.close();
                return unexpected(std::move(e));
            };
            // the server's lines across the handshake's reads, then the
            // reader's: counted (RULES 3.6 e: the frame's memory; DESIGN 1433)
            sgcl::detail::CountedString buf;
            optional<encoding::json> info;
            {
                // the INFO line (up to 64 KiB of the server's) let go once
                // parsed, before the TLS handshake and the CONNECT's write
                auto first = co_await nats_handshake_line(transport, buf);
                if (!first) {
                    co_return fail(first.error());
                }
                if (first->size() < 5 || first->compare(0, 5, "INFO ") != 0) {
                    co_return fail(nats_error(errc::malformed, "nats connect", string("a server that sends no INFO")));
                }
                if (auto parsed = encoding::json::parse(string(std::string_view(*first).substr(5))); parsed && parsed->is_object()) {
                    info = std::move(*parsed);
                }
            }
            if (!info) {
                co_return fail(nats_error(errc::malformed, "nats connect", string("an INFO that does not read")));
            }
            tracked_ptr s = make_tracked<NatsState>();
            s->server_id = encoding::detail::string_or((*info)["server_id"]);
            if (auto mp = encoding::detail::number_int((*info)["max_payload"]); mp && *mp > 0) {
                s->max_payload = nats_payload_limit(*mp);
            }
            s->headers = encoding::detail::boolean_of((*info)["headers"]).value_or(false);
            bool tls_required = encoding::detail::boolean_of((*info)["tls_required"]).value_or(false);
            bool tls_available = encoding::detail::boolean_of((*info)["tls_available"]).value_or(false);
            // TLS set up in the options is TLS required by the client (Go's nats.Secure()): a cleartext
            // INFO without tls_required, which a man in the middle can write, never makes it send its
            // CONNECT (and its credentials) in clear
            const bool tls_wanted = _tls_configured(o.tls);
            if (tls_wanted && !tls_scheme && !tls_required && !tls_available) {
                co_return fail(nats_error(errc::server_error, "nats connect", string("TLS required by the client (options::tls), the server offers none")));
            }
            const bool use_tls = tls_scheme || tls_required || tls_wanted;
            if (use_tls) {
                if (!buf.empty()) {
                    co_return fail(nats_error(errc::malformed, "nats connect", string("data after INFO before TLS")));
                }
                net::tls::config tc = o.tls;
                if (tc.server_name.empty()) {
                    tc.server_name = string(host);
                }
                if (o.timeout > duration::zero()) {
                    tc.handshake_timeout = o.timeout;
                }
                transport.set_deadline(time_point());
                auto tt = co_await net::tls::async_client(transport, tc);
                if (!tt) {
                    co_return fail(tt.error());
                }
                transport = *tt;
                if (o.timeout > duration::zero()) {
                    transport.set_deadline(sgcl::clock::now() + o.timeout);
                }
            }
            // CONNECT
            using encoding::json;
            json connect = json::object({{string("verbose"), json(false)},
                                         {string("pedantic"), json(false)},
                                         {string("tls_required"), json(use_tls)},
                                         {string("lang"), json("cpp")},
                                         {string("version"), json("sgcl")},
                                         {string("protocol"), json(1.0)},
                                         {string("headers"), json(true)},
                                         {string("no_responders"), json(s->headers)}});
            if (!o.name.empty()) {
                connect = connect.set(string("name"), json(o.name));
            }
            if (!o.user.empty()) {
                connect = connect.set(string("user"), json(o.user));
            }
            if (!o.jwt.empty()) {
                connect = connect.set(string("jwt"), json(o.jwt));
            }
            string nonce = encoding::detail::string_or((*info)["nonce"]);
            if (!o.nkey_seed.empty()) {
                string pub, sig;
                const bool signed_ok = nats_sign_nonce(o.nkey_seed.as_string_view(), nonce.as_string_view(), pub, sig);
                o.nkey_seed.clear();   // read once, for the signature
                if (!signed_ok) {
                    co_return fail(nats_error(errc::authorization_violation, "nats connect", string("an nkey seed that does not read")));
                }
                connect = connect.set(string("nkey"), json(pub)).set(string("sig"), json(sig));
            }
            // the secrets' fields ("pass", "auth_token") are written straight
            // into a wiping buffer of this call after the document's text: the
            // json above, a managed document nobody zeroes, never holds them
            const string document = connect.to_string();
            crypto::secret_bytes out = connect_line(document.as_string_view(), o.user.empty() ? nullopt : optional<std::string_view>(o.password.as_string_view()),
                                                    o.token.empty() ? nullopt : optional<std::string_view>(o.token.as_string_view()));
            o.password.clear();   // the line holds the one copy left, zeroed when this call ends
            o.token.clear();
            if (auto w = co_await net::detail::async_lent_write(transport, span<const byte>(out)); !w) {
                co_return fail(w.error());
            }
            for (;;) {
                auto line = co_await nats_handshake_line(transport, buf);
                if (!line) {
                    co_return fail(line.error());
                }
                std::string_view l = *line;
                if (l == "PONG") {
                    break;
                }
                if (l.rfind("-ERR", 0) == 0) {
                    co_return fail(nats_server_error(l.substr(l.size() > 5 ? 5 : l.size())));
                }
                if (l == "+OK" || l.rfind("INFO ", 0) == 0 || l == "PING") {
                    continue;
                }
                co_return fail(nats_error(errc::malformed, "nats connect", string("an unexpected line")));
            }
            transport.set_deadline(time_point());
            s->conn = transport;
            // the reader's next read after a short one waits at once, with no try: the protocol defines no urgent
            // data, and the connection is never handed on (net/connection_state.h, the switch's limit; DESIGN 1436)
            net::detail::ConnectionAccess::impl(transport).set_wait_after_short_read(true);
            s->server = transport.remote_endpoint().to_string();
            s->timeout = o.timeout;
            s->ping_interval = o.ping_interval;
            s->max_pings_out = o.max_pings_out;
            s->queue = o.queue;
            {
                uint8_t r[12];
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), sizeof r));
                static constexpr char alphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
                std::string inbox = "_INBOX.";
                for (uint8_t b : r) {
                    inbox += alphabet[b % 62];
                }
                inbox += '.';
                s->inbox = string(inbox);
            }
            async::go(nats_read_loop(s, std::move(buf)));
            async::go(nats_flusher(s));
            async::go(nats_request_watch(s));
            if (s->ping_interval > duration::zero()) {
                async::go(nats_pinger(s));
            }
            co_return client(s);
        }
}

namespace sgcl::inline v1::net::nats {
    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        auto t = to.token();
        co_await async::select(from.on_stop([&] { to.request_stop(); }), t.on_stop([] {}));
    }
}

namespace sgcl::inline v1::net::nats {
    auto client::_co_fail(io::error e) noexcept -> async::task<expected<void, io::error>> {
        co_return unexpected(std::move(e));
    }
}

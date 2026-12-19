//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/amqp/client.h (DESIGN 570: the compiled library; tools/move_bodies.py)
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
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/amqp/error.h>
#include <sgcl/net/amqp/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/core/detail/counted_memory.h>

#include <sgcl/net/amqp/client.h>
#include <sgcl/net/url.h>
#include <src/net/detail/secret_text.h>
#include <src/net/detail/payload.h>
#include <src/net/detail/url_text.h>
#include <src/async/wake_walk.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/select.h>
#include <src/net/amqp/detail/codec.h>
#include <src/net/connection_state.h>
#include <src/net/amqp/client_state.h>
#include <src/net/detail/lent.h>
#include <atomic>
#include <mutex>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::amqp {
    namespace detail {
        io::error amqp_ended(AmqpConnState& s) {
            std::lock_guard g(s.lock);
            return s.end ? *s.end : io::error(io::errc::closed, "amqp", s.server);
        }

        void amqp_channel_end(AmqpChannelState& ch, const io::error& e) {
            tracked_ptr<AmqpRpc> rpc;
            map<string, tracked_ptr<AmqpConsumerState>> consumers;
            map<uint64_t, tracked_ptr<AmqpConfirm>> unconfirmed;
            {
                std::lock_guard g(ch.lock);
                if (!ch.end) {
                    ch.end = e;
                }
                rpc = std::move(ch.rpc);
                ch.rpc = tracked_ptr<AmqpRpc>();
                consumers = std::move(ch.consumers);
                ch.consumers = map<string, tracked_ptr<AmqpConsumerState>>();
                unconfirmed = std::move(ch.unconfirmed);
                ch.unconfirmed = map<uint64_t, tracked_ptr<AmqpConfirm>>();
                ch.unconfirmed_low = ch.next_seq;
            }
            // Every waiter woken, then the first error rethrown (DESIGN 1119,
            // 1130): a wake that cannot start the workers (a close awaited
            // from an executor's task on a program's thread) has queued its
            // task, and the waiters after it are off the channel, so they are
            // woken here or never
            async::detail::WakeWalk walk;
            if (rpc) {
                walk([&rpc] { rpc->done.set_value(false); });
            }
            for (auto& [tag, c] : consumers) {
                c->end = e;
                walk([&c] { c->incoming.close(); });
            }
            for (auto& [seq, p] : unconfirmed) {
                walk([&p] { p->done.set_value(false); });
            }
            walk([&ch] { ch.returns.close(); });
            walk.rethrow();
        }

        void amqp_end(AmqpConnState& s, const io::error& e) {
            map<uint16_t, tracked_ptr<AmqpChannelState>> channels;
            tracked_ptr<AmqpRpc> close_rpc;
            {
                std::lock_guard g(s.lock);
                if (!s.end) {
                    s.end = e;
                }
                channels = std::move(s.channels);
                s.channels = map<uint16_t, tracked_ptr<AmqpChannelState>>();
                close_rpc = std::move(s.close_rpc);
                s.close_rpc = tracked_ptr<AmqpRpc>();
                // nothing is written after the end (amqp_send refuses under
                // this lock once end is set): what waited for the flusher
                // given back now, not with the state's sweep (DESIGN 1413)
                sgcl::detail::CountedString().swap(s.outbox);
            }
            if (s.closed.exchange(true)) {
                return;
            }
            // Every channel ended and every waiter woken, then the first
            // error rethrown (DESIGN 1119, 1130): as amqp_channel_end's walk
            async::detail::WakeWalk walk;
            for (auto& [id, ch] : channels) {
                walk([&ch, &e] { amqp_channel_end(*ch, e); });
            }
            if (close_rpc) {
                walk([&close_rpc] { close_rpc->done.set_value(true); });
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
            (void)s.conn.close();   // noexcept and quiet in the connection's state (Descriptor::_wake_waits)
            walk.rethrow();
        }

        async::task<bool> amqp_finish(tracked_ptr<AmqpConnState> s, async::task<expected<size_t, io::error>> rest) noexcept {
            auto w = co_await std::move(rest);
            if (!w) {
                amqp_end(*s, net::detail::fail(w).error());
                co_return false;
            }
            if (s->timeout > duration::zero()) {
                s->conn.set_write_deadline(time_point());   // the deadline of this write alone (amqp_send)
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

        expected<tracked_ptr<async::promise<bool>>, io::error> amqp_send(const tracked_ptr<AmqpConnState>& sp, std::string_view bytes, bool buffered,
                                                                                AmqpUnderLock under_lock_fn, void* under_lock_object, optional<async::task<bool>>& rest) {
            auto under_lock = [&] { return under_lock_fn(under_lock_object); };
            AmqpConnState& s = *sp;
            tracked_ptr<async::promise<bool>> wait;
            bool ring = false;
            {
                std::lock_guard g(s.lock);
                if (s.end) {
                    return unexpected(*s.end);
                }
                if (auto e = under_lock()) {
                    return unexpected(std::move(*e));
                }
                s.wrote.store(true, std::memory_order_relaxed);
                if (s.flushing || buffered) {
                    s.outbox.append(bytes.data(), bytes.size());
                    ring = !s.flushing;
                    s.flushing = true;
                    if (s.outbox.size() > AmqpOutboxLimit) {
                        wait = make_tracked<async::promise<bool>>();
                        s.room.push_back(wait);
                    }
                    if (!ring) {
                        return wait;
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
            // when it ends (amqp_finish). A deadline's change wakes the
            // descriptor's waits of both directions, so one moved on every
            // write woke the reader, waiting for the reply, once a method
            auto st = net::detail::ConnectionAccess::impl(s.conn).start_lent_write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size()));
            if (st.rest) {
                if (s.timeout > duration::zero()) {
                    s.conn.set_write_deadline(sgcl::clock::now() + s.timeout);   // before the rest starts: it is lazy
                }
                rest.emplace(amqp_finish(sp, std::move(*st.rest)));
                return wait;
            }
            if (!st.done) {
                auto e = net::detail::fail(st.done).error();
                amqp_end(s, e);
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
                (void)s.doorbell.try_send(true);
            }
            return wait;
        }

        // rules-lint: ok the frames of the program's call (or a fixed reply of the reader's, a close-ok), held for the write it awaits
        async::task<expected<void, io::error>> amqp_write(tracked_ptr<AmqpConnState> s, std::string bytes, bool reply) noexcept {
            optional<async::task<bool>> rest;
            auto r = amqp_send(s, bytes, reply, rest);
            if (rest && !co_await std::move(*rest)) {   // the bytes this frame holds written to their end
                co_return unexpected(amqp_ended(*s));
            }
            if (!r) {
                co_return unexpected(r.error());
            }
            if (*r && !reply && !co_await **r) {
                co_return unexpected(amqp_ended(*s));
            }
            co_return expected<void, io::error>();
        }

        async::task<> amqp_flusher(tracked_ptr<AmqpConnState> s) noexcept {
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
                            // the connection ended (amqp_end gave the outbox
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
                        // a deadline for the write that waits alone, as amqp_send gives it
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
                        amqp_end(*s, net::detail::fail(w).error());
                        co_return;
                    }
                    if (out.capacity() > (size_t(1) << 20)) {
                        sgcl::detail::CountedString().swap(out);
                    }
                }
            }
        }

        io::error amqp_close_error(std::string_view args, const char* op) {
            AmqpReader r(args);
            uint16_t code = r.u16();
            std::string_view text = r.shortstr();
            if (!r.ok || code == 0) {
                return amqp_error(errc::malformed, op, string("a close that does not read"));
            }
            return amqp_error(int(code), op, string(text));
        }

        // The lowest number of a publication still waiting for its confirm
        // moved past those settled (under the channel's lock): each number
        // is passed once, so this costs a step a publication in all
        void amqp_unconfirmed_advance(AmqpChannelState& ch) {
            if (ch.unconfirmed.empty()) {
                ch.unconfirmed_low = ch.next_seq;
                return;
            }
            while (ch.unconfirmed_low < ch.next_seq && !ch.unconfirmed.contains(ch.unconfirmed_low)) {
                ++ch.unconfirmed_low;
            }
        }

        tracked_ptr<AmqpConsumerState> amqp_content_done(AmqpChannelState& ch, amqp::delivery& pending) {
            int kind = ch.content;
            ch.content = 0;
            tracked_ptr<AmqpConsumerState> wait;
            if (kind == 1) {
                tracked_ptr<AmqpConsumerState> c;
                {
                    std::lock_guard g(ch.lock);
                    auto it = ch.consumers.find(ch.current.consumer_tag);
                    if (it != ch.consumers.end()) {
                        c = it->second;
                    }
                }
                if (c && !c->incoming.try_send(std::move(ch.current)) && !c->incoming.closed()) {
                    pending = std::move(ch.current);
                    wait = c;
                }
            } else if (kind == 2) {
                tracked_ptr<AmqpRpc> rpc;
                {
                    std::lock_guard g(ch.lock);
                    rpc = std::move(ch.rpc);
                    ch.rpc = tracked_ptr<AmqpRpc>();
                }
                if (rpc) {
                    rpc->got = m::basic_get_ok;
                    rpc->content = std::move(ch.current);
                    rpc->done.set_value(true);
                }
            } else if (kind == 3) {
                (void)ch.returns.try_send(std::move(ch.current_return));   // past 1024 unread returns, dropped
            }
            ch.current = amqp::delivery();
            ch.current_return = amqp::returned();
            return wait;
        }

        bool amqp_channel_method(AmqpConnState& s, const tracked_ptr<AmqpChannelState>& ch, uint32_t method, std::string_view args, std::string& reply) {
            AmqpReader r(args);
            switch (method) {
                case m::channel_close: {
                    size_t at = amqp_method_begin(reply, ch->id, m::channel_close_ok);
                    amqp_frame_end(reply, at);
                    io::error e = amqp_close_error(args, "amqp channel");
                    {
                        std::lock_guard g(ch->lock);
                        if (ch->closing.load()) {
                            return true;   // our own close went first: the broker's answered, the channel kept until our close-ok
                        }
                        if (!ch->end) {
                            ch->end = e;   // a timeout that comes now finds the channel ended, no reply to claim
                        }
                    }
                    {
                        std::lock_guard g(s.lock);
                        if (auto it = s.channels.find(ch->id); it != s.channels.end() && it->second == ch) {
                            s.channels.erase(it);
                        }
                    }
                    amqp_channel_end(*ch, e);
                    return true;
                }
                case m::channel_flow: {
                    bool active = r.bit();
                    size_t at = amqp_method_begin(reply, ch->id, m::channel_flow_ok);
                    AmqpWriter w(reply);
                    w.bit(active);
                    w.finish();
                    amqp_frame_end(reply, at);
                    return true;
                }
                case m::basic_deliver: {
                    ch->current = amqp::delivery();
                    ch->current.consumer_tag = string(r.shortstr());
                    ch->current.delivery_tag = r.u64();
                    ch->current.redelivered = r.bit();
                    ch->current.exchange = string(r.shortstr());
                    ch->current.routing_key = string(r.shortstr());
                    ch->content = 1;
                    return r.ok;
                }
                case m::basic_get_ok: {
                    ch->current = amqp::delivery();
                    ch->current.delivery_tag = r.u64();
                    ch->current.redelivered = r.bit();
                    ch->current.exchange = string(r.shortstr());
                    ch->current.routing_key = string(r.shortstr());
                    ch->current.message_count = r.u32();
                    ch->content = 2;
                    return r.ok;
                }
                case m::basic_return: {
                    ch->current_return = amqp::returned();
                    ch->current_return.reply_code = r.u16();
                    ch->current_return.reply_text = string(r.shortstr());
                    ch->current_return.exchange = string(r.shortstr());
                    ch->current_return.routing_key = string(r.shortstr());
                    ch->content = 3;
                    return r.ok;
                }
                case m::basic_ack:
                case m::basic_nack: {
                    uint64_t tag = r.u64();
                    bool multiple = r.bit();
                    if (!r.ok) {
                        return false;
                    }
                    vector<tracked_ptr<AmqpConfirm>> settled;
                    {
                        std::lock_guard g(ch->lock);
                        if (multiple) {
                            for (auto it = ch->unconfirmed.begin(); it != ch->unconfirmed.end();) {
                                if (it->first <= tag) {
                                    settled.push_back(it->second);
                                    it = ch->unconfirmed.erase(it);
                                } else {
                                    ++it;
                                }
                            }
                        } else if (auto it = ch->unconfirmed.find(tag); it != ch->unconfirmed.end()) {
                            settled.push_back(it->second);
                            ch->unconfirmed.erase(it);
                        }
                        amqp_unconfirmed_advance(*ch);
                    }
                    for (auto& p : settled) {
                        p->done.set_value(method == m::basic_ack);
                    }
                    return true;
                }
                case m::basic_cancel: {   // the broker cancelled a consumer (its queue deleted): RabbitMQ's consumer_cancel_notify
                    string tag(r.shortstr());
                    tracked_ptr<AmqpConsumerState> c;
                    {
                        std::lock_guard g(ch->lock);
                        auto it = ch->consumers.find(tag);
                        if (it != ch->consumers.end()) {
                            c = it->second;
                            ch->consumers.erase(it);
                        }
                    }
                    if (c) {
                        c->end = amqp_error(errc::not_found, "amqp consume", string("the broker cancelled the consumer"));
                        c->incoming.close();
                    }
                    return r.ok;
                }
                default: {
                    tracked_ptr<AmqpRpc> rpc;
                    bool late = false;
                    {
                        std::lock_guard g(ch->lock);
                        late = !ch->rpc && ch->closing.load();   // a method timed out while the reader held its reply
                        if (!late && ch->rpc && (ch->rpc->want == method || ch->rpc->also == method)) {
                            rpc = std::move(ch->rpc);
                            ch->rpc = tracked_ptr<AmqpRpc>();
                            if (method == m::basic_consume_ok && rpc->consumer) {
                                AmqpReader t(args);
                                rpc->consumer->tag = string(t.shortstr());
                                ch->consumers[rpc->consumer->tag] = rpc->consumer;
                            } else if (method == m::basic_cancel_ok) {
                                AmqpReader t(args);
                                string tag(t.shortstr());
                                auto it = ch->consumers.find(tag);
                                if (it != ch->consumers.end()) {
                                    it->second->incoming.close();
                                    ch->consumers.erase(it);
                                }
                            }
                        }
                    }
                    if (late) {
                        if (method == m::channel_close_ok) {   // a timed-out close's own close-ok: the id free again
                            std::lock_guard g(s.lock);
                            if (auto it = s.channels.find(ch->id); it != s.channels.end() && it->second == ch) {
                                s.channels.erase(it);
                            }
                        }
                        return true;
                    }
                    if (!rpc) {
                        return false;   // a reply nobody asked for: the broker broke the protocol
                    }
                    rpc->got = method;
                    rpc->args.assign(args.data(), args.size());
                    rpc->done.set_value(true);
                    return true;
                }
            }
        }

        namespace {
            // A body frame whose payload has not all arrived, read straight
            // into its message when it is one the reader takes: its channel
            // open and not closing, a content begun (deliver, get-ok, return,
            // its header read) and the frame within the body's declared size.
            // Anything else is gathered whole in the reader's buffer and
            // judged there, as before
            tracked_ptr<AmqpChannelState> amqp_direct_body(AmqpConnState& s, uint16_t chan, uint32_t size) {
                tracked_ptr<AmqpChannelState> ch;
                {
                    std::lock_guard g(s.lock);
                    auto it = s.channels.find(chan);
                    if (it == s.channels.end()) {
                        return ch;
                    }
                    ch = it->second;
                }
                if (ch->closing.load() || ch->content == 0 || ch->body_size == 0 || ch->body.size() + size > ch->body_size) {
                    return tracked_ptr<AmqpChannelState>();
                }
                return ch;
            }
        }

        async::task<> amqp_read_loop(tracked_ptr<AmqpConnState> s, sgcl::detail::CountedString buf) noexcept {   // the server's frames: counted (RULES 3.6 e, DESIGN 1433)
            io::error end(io::errc::closed, "amqp", s->server);
            auto& impl = net::detail::ConnectionAccess::impl(s->conn);
            size_t at = 0;
            amqp::delivery pending;
            duration silence = s->heartbeat ? std::chrono::seconds(s->heartbeat * 2) : duration::zero();
            // A body frame read straight into its message (amqp_direct_body):
            // its channel, the payload's bytes still to come (then its end
            // octet, from buf)
            tracked_ptr<AmqpChannelState> body_ch;
            size_t body_left = 0;
            bool to_body = false;   // the next read goes into body_ch's room, not the block
            // where the read goes, made again from its owner at each try (no
            // view of managed memory kept across a wait)
            auto into = [&]() -> span<byte> {
                if (!to_body) {
                    return span<byte>(s->block->data(), s->block->size());
                }
                size_t n = body_left;
                char* room = body_ch->body.room(n);   // grown as append grows it: never past what arrived and IngressReserve
                return span<byte>(reinterpret_cast<byte*>(room), n < body_left ? n : body_left);
            };
            for (;;) {
                uint8_t type = 0;
                uint16_t chan = 0;
                uint32_t size = 0;
                int f = 0;
                bool more = false;   // the bytes in buf end before what comes next: a read
                to_body = false;
                if (body_ch) {
                    if (body_left) {
                        to_body = true;
                        more = true;
                    } else if (buf.size() == at) {
                        more = true;   // the frame's end octet still to come
                    } else {
                        if (uint8_t(buf[at]) != FrameEnd) {
                            end = amqp_error(errc::frame_error, "amqp", string("a frame without its end octet"));
                            break;
                        }
                        ++at;
                        tracked_ptr<AmqpChannelState> ch = std::move(body_ch);
                        body_ch = tracked_ptr<AmqpChannelState>();
                        if (ch->closing.load()) {   // timed out meanwhile: the content forgotten, as a closing channel's frames are
                            ch->content = 0;
                            ch->body_size = 0;
                            ch->body.reset();
                            continue;
                        }
                        if (ch->body.size() == ch->body_size) {
                            (ch->content == 3 ? ch->current_return.body : ch->current.body) = ch->body.finish();   // no copy: the body's own string
                            ch->body_size = 0;
                            if (auto full = amqp_content_done(*ch, pending)) {
                                (void)co_await full->incoming.send(std::move(pending));   // the consumer's queue full: the reader waits
                            }
                        }
                        continue;
                    }
                } else {
                    f = amqp_frame_head(std::string_view(buf).substr(at), type, chan, size);
                    if (f > 0 && size_t(size) + 8 > s->frame_max) {   // frame_max counts the head's 7 bytes and the end octet (§4.2.3)
                        end = amqp_error(errc::frame_error, "amqp", string("a frame past frame_max"));
                        break;
                    }
                    more = f == 0 || buf.size() - at < size_t(size) + 8;
                    if (more && f > 0 && type == FrameBody) {
                        if (auto ch = amqp_direct_body(*s, chan, size)) {
                            // the payload's rest read into the body's own room,
                            // not gathered in buf and copied out
                            const size_t have = buf.size() - at - 7;
                            if (ch->body.capacity() == 0) {
                                ch->body.begin(size_t(ch->body_size), have);   // the first frame of the body
                            }
                            ch->body.append(buf.data() + at + 7, have);
                            buf.clear();
                            at = 0;
                            body_ch = std::move(ch);
                            body_left = size_t(size) - have;
                            continue;
                        }
                    }
                }
                if (more) {
                    if (at) {
                        buf.erase(0, at);
                        at = 0;
                    }
                    if (silence > duration::zero()) {
                        s->conn.set_read_deadline(sgcl::clock::now() + silence);
                    }
                    expected<size_t, io::error> r = size_t(0);
                    for (;;) {
                        bool slow = false;
                        auto t = impl.try_read(into(), slow);
                        if (slow) {
                            r = co_await net::detail::async_lent_read(s->conn, into());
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
                        end = r.error().is_timeout() ? amqp_error(errc::connection_forced, "amqp", string("missed heartbeats")) : r.error();
                        break;
                    }
                    if (*r == 0) {
                        end = io::error(io::errc::unexpected_eof, "amqp", s->server);
                        break;
                    }
                    if (!to_body) {
                        buf.append(reinterpret_cast<const char*>(s->block->data()), *r);
                    } else {
                        body_ch->body.added(*r);
                        body_left -= *r;
                    }
                    continue;
                }
                if (uint8_t(buf[at + 7 + size]) != FrameEnd) {
                    end = amqp_error(errc::frame_error, "amqp", string("a frame without its end octet"));
                    break;
                }
                std::string_view payload(buf.data() + at + 7, size);
                at += size_t(size) + 8;
                if (type == FrameHeartbeat) {
                    continue;
                }
                if (chan == 0) {
                    if (type != FrameMethod || payload.size() < 4) {
                        end = amqp_error(errc::unexpected_frame, "amqp", string("a content frame on channel 0"));
                        break;
                    }
                    uint32_t method = uint32_t(uint8_t(payload[0])) << 24 | uint32_t(uint8_t(payload[1])) << 16 | uint32_t(uint8_t(payload[2])) << 8 | uint8_t(payload[3]);
                    std::string_view args = payload.substr(4);
                    if (method == m::connection_close) {
                        // rules-lint: ok the reader's connection.close-ok, 12 bytes of its own: within the string's inline room, no block
                        std::string out;
                        size_t a = amqp_method_begin(out, 0, m::connection_close_ok);
                        amqp_frame_end(out, a);
                        (void)co_await amqp_write(s, std::move(out));
                        end = amqp_close_error(args, "amqp");
                        break;
                    }
                    if (method == m::connection_close_ok) {
                        end = io::error(io::errc::closed, "amqp", s->server);
                        break;
                    }
                    if (method == m::connection_blocked || method == m::connection_unblocked) {
                        s->blocked.store(method == m::connection_blocked);
                        continue;
                    }
                    end = amqp_error(errc::command_invalid, "amqp", string("a method out of place on channel 0"));
                    break;
                }
                tracked_ptr<AmqpChannelState> ch;
                {
                    std::lock_guard g(s->lock);
                    auto it = s->channels.find(chan);
                    if (it != s->channels.end()) {
                        ch = it->second;
                    }
                }
                if (!ch) {
                    continue;   // a channel closed here, its last frames still coming
                }
                if (ch->closing.load()) {
                    // a method timed out and channel.close went out: everything
                    // but the broker's close and close-ok is dropped (0-9-1
                    // channel.close), a content begun before is forgotten
                    ch->content = 0;
                    ch->body_size = 0;
                    ch->body.reset();
                    if (type != FrameMethod || payload.size() < 4) {
                        continue;
                    }
                    uint32_t method = uint32_t(uint8_t(payload[0])) << 24 | uint32_t(uint8_t(payload[1])) << 16 | uint32_t(uint8_t(payload[2])) << 8 | uint8_t(payload[3]);
                    if (method == m::channel_close) {   // both sides closing: the broker's close answered too
                        // rules-lint: ok the reader's channel.close-ok, 12 bytes of its own: within the string's inline room, no block (buffered: the reader never waits on the socket)
                        std::string reply;
                        size_t a = amqp_method_begin(reply, ch->id, m::channel_close_ok);
                        amqp_frame_end(reply, a);
                        (void)co_await amqp_write(s, std::move(reply), true);
                    } else if (method == m::channel_close_ok) {
                        std::lock_guard g(s->lock);
                        if (auto it = s->channels.find(chan); it != s->channels.end() && it->second == ch) {
                            s->channels.erase(it);   // the id free for the next open_channel
                        }
                    }
                    continue;
                }
                if (type == FrameMethod) {
                    if (payload.size() < 4 || ch->content != 0) {
                        end = amqp_error(errc::unexpected_frame, "amqp", string("a method where a content was due"));
                        break;
                    }
                    uint32_t method = uint32_t(uint8_t(payload[0])) << 24 | uint32_t(uint8_t(payload[1])) << 16 | uint32_t(uint8_t(payload[2])) << 8 | uint8_t(payload[3]);
                    // rules-lint: ok the reader's reply of its own (channel.close-ok 12 bytes, channel.flow-ok 13): within the string's inline room, no block (buffered: the reader never waits on the socket)
                    std::string reply;
                    if (!amqp_channel_method(*s, ch, method, payload.substr(4), reply)) {
                        end = amqp_error(errc::malformed, "amqp", string("a method that does not read, or a reply nobody asked for"));
                        break;
                    }
                    if (!reply.empty()) {
                        (void)co_await amqp_write(s, std::move(reply), true);   // the reader does not wait on a write
                    }
                    continue;
                }
                if (type == FrameHeader) {
                    AmqpReader r(payload);
                    uint16_t cls = r.u16();
                    (void)r.u16();
                    uint64_t body = r.u64();
                    amqp::properties p = r.properties();
                    if (!r.ok || cls != 60 || ch->content == 0 || ch->body_size != 0) {
                        end = amqp_error(errc::unexpected_frame, "amqp", string("a content header out of place"));
                        break;
                    }
                    if (body > s->max_body) {   // declared past the options' max_body (at most the 4 GB a string holds): refused before a byte of it is read
                        end = amqp_error(errc::content_too_large, "amqp", string("a body past options::max_body"));
                        break;
                    }
                    ch->body_size = body;
                    ch->body.reset();
                    if (ch->content == 3) {
                        ch->current_return.properties = std::move(p);
                    } else {
                        ch->current.properties = std::move(p);
                    }
                    if (body == 0) {
                        if (auto full = amqp_content_done(*ch, pending)) {
                            (void)co_await full->incoming.send(std::move(pending));   // the consumer's queue full: the reader waits
                        }
                    }
                    continue;
                }
                if (type == FrameBody) {
                    if (ch->content == 0 || ch->body_size == 0) {
                        end = amqp_error(errc::unexpected_frame, "amqp", string("a body frame out of place"));
                        break;
                    }
                    if (ch->body.size() + payload.size() > ch->body_size) {
                        end = amqp_error(errc::frame_error, "amqp", string("a body past its size"));
                        break;
                    }
                    if (ch->body.size() == 0 && payload.size() == ch->body_size) {
                        (ch->content == 3 ? ch->current_return.body : ch->current.body) = string(payload);   // one frame: no copy between
                        ch->body_size = 0;
                        if (auto full = amqp_content_done(*ch, pending)) {
                            (void)co_await full->incoming.send(std::move(pending));   // the consumer's queue full: the reader waits
                        }
                        continue;
                    }
                    if (ch->body.capacity() == 0) {
                        ch->body.begin(size_t(ch->body_size), payload.size());   // the first frame of several
                    }
                    ch->body.append(payload.data(), payload.size());
                    if (ch->body.size() == ch->body_size) {
                        (ch->content == 3 ? ch->current_return.body : ch->current.body) = ch->body.finish();   // no copy: the body's own string
                        ch->body_size = 0;
                        if (auto full = amqp_content_done(*ch, pending)) {
                            (void)co_await full->incoming.send(std::move(pending));   // the consumer's queue full: the reader waits
                        }
                    }
                    continue;
                }
                end = amqp_error(errc::frame_error, "amqp", string("a frame of an unknown type"));
                break;
            }
            amqp_end(*s, end);
        }

        async::task<> amqp_heartbeats(tracked_ptr<AmqpConnState> s) noexcept {
            duration half = std::chrono::milliseconds(int64_t(s->heartbeat) * 500);
            for (;;) {
                bool ended = false;
                co_await async::select(s->stopped.on_receive([&](optional<bool>) { ended = true; }), async::timeout(half, [] {}));
                if (ended || s->closed.load()) {
                    co_return;
                }
                if (!s->wrote.exchange(false, std::memory_order_relaxed)) {
                    // rules-lint: ok a heartbeat frame, 8 bytes: within the string's inline room, no block
                    std::string hb;
                    amqp_heartbeat(hb);
                    if (!co_await amqp_write(s, std::move(hb))) {
                        co_return;
                    }
                    s->wrote.store(false, std::memory_order_relaxed);
                }
            }
        }

        namespace {
            // A method past its deadline: taken back unless the reader (its
            // reply) or the channel's end took it first, the channel ended
            // and closing at once. The reply may still come and the channel
            // cannot tell it from the next one's, so channel.close is sent
            // and the reader drops the channel's frames until close-ok; the
            // connection and its other channels go on (net-msg 11). Claimed
            // under the lock that orders the writes, with channel.close
            // queued in the same step: a close-ok the reader sends once it
            // sees closing goes after this close, never before it. Queued
            // for the flusher (the watch never waits on a write; a failed
            // write ends the connection there). A timed-out close is only
            // claimed: its own close-ok is what the reader waits for. The
            // method's task, woken with false, answers the channel's end,
            // this ETIMEDOUT
            void amqp_rpc_expired(const tracked_ptr<AmqpConnState>& s, const tracked_ptr<AmqpChannelState>& ch, const tracked_ptr<AmqpRpc>& rpc) {
                auto e = io::error(error_code(ETIMEDOUT, std::system_category()), "amqp", s->server);
                bool claimed = false;
                auto claim = [&]() -> optional<io::error> {
                    std::lock_guard g(ch->lock);
                    if (ch->rpc != rpc || ch->end) {
                        return io::error(io::errc::closed, "amqp", s->server);   // not claimed: nothing sent
                    }
                    ch->rpc = tracked_ptr<AmqpRpc>();
                    ch->end = e;
                    ch->closing.store(true);
                    claimed = true;
                    return nullopt;
                };
                if (rpc->want == m::channel_close_ok) {
                    (void)claim();
                } else {
                    std::string close;
                    size_t at = amqp_method_begin(close, ch->id, m::channel_close);
                    AmqpWriter w(close);
                    w.u16(200);
                    w.shortstr("");
                    w.u16(0);
                    w.u16(0);
                    amqp_frame_end(close, at);
                    optional<async::task<bool>> rest;   // never set: a buffered write is the flusher's
                    (void)amqp_send(s, close, true, claim, rest);
                }
                if (claimed) {
                    amqp_channel_end(*ch, e);
                    rpc->done.set_value(false);
                }
            }

            // One look of the watch: the methods past their deadline taken
            // (amqp_rpc_expired), and the earliest deadline still to come
            // (0: none, the watch idle). The look is marked idle before it
            // reads a deadline, and a method stores its deadline before it
            // reads the mark (both seq_cst), so a method the look misses
            // finds the watch idle and rings it. In a frame of its own: the
            // watch's coroutine keeps nothing of the look across its wait
            SGCL_NOINLINE time_point::rep amqp_rpc_look(const tracked_ptr<AmqpConnState>& s) {
                s->watch_idle.store(true, std::memory_order_seq_cst);
                const time_point::rep now = sgcl::clock::now().time_since_epoch().count();
                time_point::rep next = 0;
                vector<std::pair<tracked_ptr<AmqpChannelState>, tracked_ptr<AmqpRpc>>> due;
                vector<tracked_ptr<AmqpConfirm>> expired;   // confirmed publications past their deadlines, taken off their channels
                {
                    std::lock_guard g(s->lock);   // the order of the locks: the connection's, then a channel's (amqp_send's claims)
                    ++s->looks;
                    s->look_channels += s->channels.size();
                    for (auto& [id, ch] : s->channels) {
                        std::lock_guard c(ch->lock);
                        if (ch->rpc) {
                            auto d = ch->rpc->deadline.load(std::memory_order_seq_cst);
                            // 0: its write not done yet: it rings the watch when it stores one
                            if (d != 0 && d <= now) {
                                due.push_back({ch, ch->rpc});
                            } else if (d != 0 && (next == 0 || d < next)) {
                                next = d;
                            }
                        }
                        // The publications waiting for their confirms, from
                        // the oldest: each one's deadline is the timeout
                        // after its write, so the oldest comes due first;
                        // those past it taken off (a later ack or nack finds
                        // nothing), the first still to come is the channel's
                        // next. One not written yet (no deadline) ends the
                        // look of the channel: it rings the watch when it
                        // stores its deadline, as a method does
                        while (!ch->unconfirmed.empty() && ch->unconfirmed_low < ch->next_seq) {
                            auto it = ch->unconfirmed.find(ch->unconfirmed_low);
                            if (it == ch->unconfirmed.end()) {
                                amqp_unconfirmed_advance(*ch);
                                continue;
                            }
                            auto d = it->second->deadline.load(std::memory_order_seq_cst);
                            if (d == 0) {
                                break;
                            }
                            if (d > now) {
                                if (next == 0 || d < next) {
                                    next = d;
                                }
                                break;
                            }
                            it->second->timed_out = true;
                            expired.push_back(it->second);
                            ch->unconfirmed.erase(it);
                            amqp_unconfirmed_advance(*ch);
                        }
                    }
                }
                for (auto& [ch, rpc] : due) {
                    amqp_rpc_expired(s, ch, rpc);
                }
                // woken after the locks, as the reader wakes the settled ones
                // (a wake that cannot start the workers queues its task)
                for (auto& p : expired) {
                    p->done.set_value(false);
                }
                if (next != 0) {
                    s->watch_idle.store(false, std::memory_order_seq_cst);   // a method stored meanwhile rang (it saw the mark) or read its clock after a deadline the look saw; one held up between its clock read and its store comes due late by that hold-up
                }
                return next;
            }

            // The deadlines of the methods waited for, when the connection
            // has a timeout: one task of the connection, which sleeps until
            // the earliest deadline it saw (each method's is the timeout
            // after its write, so a method that starts later comes due
            // later) or, with none, until a method rings it, in place of a
            // timer armed and cancelled for every method. It ends with the
            // connection
            async::task<> amqp_rpc_watch(tracked_ptr<AmqpConnState> s) noexcept {
                for (;;) {
                    time_point::rep next = amqp_rpc_look(s);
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
        }
    }

    auto consumer::try_receive() const -> optional<delivery> {
        const tracked_ptr<detail::AmqpConsumerState>& s = _state();   // an empty handle: logic_error here
        return s->incoming.try_receive();
    }

    auto consumer::tag() const -> string {
        const tracked_ptr<detail::AmqpConsumerState>& s = _state();   // an empty handle: logic_error here
        return s->tag;
    }

    auto consumer::_co_receive(tracked_ptr<detail::AmqpConsumerState> s) noexcept -> async::task<expected<delivery, io::error>> {
        auto d = co_await s->incoming.receive();
        if (!d) {
            co_return unexpected(s->end ? *s->end : io::error(io::errc::closed, "amqp consume", s->tag));
        }
        co_return std::move(*d);
    }

    auto channel::async_declare_exchange(string name, exchange_options o) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::exchange_declare);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(name.as_string_view());
        w.shortstr(o.type.as_string_view());
        w.bit(o.passive);
        w.bit(o.durable);
        w.bit(o.auto_delete);
        w.bit(o.internal);
        w.bit(false);
        w.table(o.arguments);
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp declare_exchange")) {
            return _refused<void>(std::move(*e));
        }
        return _co_void(ch, std::move(out), m::exchange_declare_ok, "amqp declare_exchange");
    }

    auto channel::async_delete_exchange(string name, bool if_unused) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::exchange_delete);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(name.as_string_view());
        w.bit(if_unused);
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp delete_exchange")) {
            return _refused<void>(std::move(*e));
        }
        return _co_void(ch, std::move(out), m::exchange_delete_ok, "amqp delete_exchange");
    }

    auto channel::async_declare_queue(string name, queue_options o) const -> async::task<expected<queue_info, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::queue_declare);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(name.as_string_view());
        w.bit(o.passive);
        w.bit(o.durable);
        w.bit(o.exclusive);
        w.bit(o.auto_delete);
        w.bit(false);
        w.table(o.arguments);
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp declare_queue")) {
            return _refused<queue_info>(std::move(*e));
        }
        return _co_declare_queue(ch, std::move(out));
    }

    auto channel::async_bind_queue(string queue, string exchange, string routing_key, table arguments) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::queue_bind);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.shortstr(exchange.as_string_view());
        w.shortstr(routing_key.as_string_view());
        w.bit(false);
        w.table(arguments);
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp bind_queue")) {
            return _refused<void>(std::move(*e));
        }
        return _co_void(ch, std::move(out), m::queue_bind_ok, "amqp bind_queue");
    }

    auto channel::async_unbind_queue(string queue, string exchange, string routing_key, table arguments) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::queue_unbind);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.shortstr(exchange.as_string_view());
        w.shortstr(routing_key.as_string_view());
        w.table(arguments);
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp unbind_queue")) {
            return _refused<void>(std::move(*e));
        }
        return _co_void(ch, std::move(out), m::queue_unbind_ok, "amqp unbind_queue");
    }

    auto channel::async_purge_queue(string queue) const -> async::task<expected<uint32_t, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::queue_purge);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp purge_queue")) {
            return _refused<uint32_t>(std::move(*e));
        }
        return _co_count(ch, std::move(out), m::queue_purge_ok, "amqp purge_queue");
    }

    auto channel::async_delete_queue(string queue, bool if_unused, bool if_empty) const -> async::task<expected<uint32_t, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::queue_delete);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.bit(if_unused);
        w.bit(if_empty);
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp delete_queue")) {
            return _refused<uint32_t>(std::move(*e));
        }
        return _co_count(ch, std::move(out), m::queue_delete_ok, "amqp delete_queue");
    }

    auto channel::async_qos(uint16_t prefetch_count, bool global) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_qos);
        AmqpWriter w(out);
        w.u32(0);
        w.u16(prefetch_count);
        w.bit(global);
        w.finish();
        amqp_frame_end(out, at);
        return _co_void(ch, std::move(out), m::basic_qos_ok, "amqp qos");
    }

    auto channel::async_get(string queue, bool no_ack) const -> async::task<expected<optional<delivery>, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_get);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.bit(no_ack);
        w.finish();
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp get")) {
            return _refused<optional<delivery>>(std::move(*e));
        }
        return _co_get(ch, std::move(out));
    }

    auto channel::async_ack(uint64_t delivery_tag, bool multiple) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_ack);
        AmqpWriter w(out);
        w.u64(delivery_tag);
        w.bit(multiple);
        w.finish();
        amqp_frame_end(out, at);
        return _co_send(ch, std::move(out));
    }

    auto channel::async_nack(uint64_t delivery_tag, bool multiple, bool requeue) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_nack);
        AmqpWriter w(out);
        w.u64(delivery_tag);
        w.bit(multiple);
        w.bit(requeue);
        w.finish();
        amqp_frame_end(out, at);
        return _co_send(ch, std::move(out));
    }

    auto channel::async_reject(uint64_t delivery_tag, bool requeue) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_reject);
        AmqpWriter w(out);
        w.u64(delivery_tag);
        w.bit(requeue);
        w.finish();
        amqp_frame_end(out, at);
        return _co_send(ch, std::move(out));
    }

    auto channel::try_receive_returned() const -> optional<returned> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        return ch->returns.try_receive();
    }

    uint16_t channel::id() const {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        return ch->id;
    }

    auto channel::_refusal(const detail::AmqpChannelState& ch, const detail::AmqpWriter& w, const std::string& out, size_t at, const char* op) -> optional<io::error> {
        if (w.cut()) {
            return _too_long(op);
        }
        if (out.size() - at > ch.conn->frame_max) {
            return _too_big(op);
        }
        return nullopt;
    }

    auto channel::_ended(detail::AmqpChannelState& ch) -> io::error {
        {
            std::lock_guard g(ch.lock);
            if (ch.end) {
                return *ch.end;
            }
        }
        return detail::amqp_ended(*ch.conn);
    }

    // rules-lint: ok the program's method frame, held for the call it awaits (moved into the write at its first wait after the channel's lock)
    auto channel::_rpc(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want,
                                                                               uint32_t also,
                                                                               tracked_ptr<detail::AmqpConsumerState> consumer) noexcept -> async::task<expected<tracked_ptr<detail::AmqpRpc>, io::error>> {
        using namespace detail;
        auto guard = co_await ch->rpc_lock.scoped_lock();
        tracked_ptr rpc = make_tracked<AmqpRpc>();
        rpc->want = want;
        rpc->also = also;
        rpc->consumer = consumer;
        {
            std::lock_guard g(ch->lock);
            if (ch->end) {
                co_return unexpected(*ch->end);
            }
            ch->rpc = rpc;
        }
        if (auto w = co_await amqp_write(ch->conn, std::move(out)); !w) {
            co_return unexpected(w.error());
        }
        // the method's deadline, for the connection's watch (amqp_rpc_watch):
        // past it the watch takes the method back, ends the channel and
        // wakes this task with false, the channel's end then ETIMEDOUT
        if (duration timeout = ch->conn->timeout; timeout > duration::zero()) {
            rpc->deadline.store((sgcl::clock::now() + timeout).time_since_epoch().count(), std::memory_order_seq_cst);
            if (ch->conn->watch_idle.load(std::memory_order_seq_cst)) {
                (void)ch->conn->watch_bell.try_send(true);
            }
        }
        (void)co_await rpc->done;
        if (!rpc->done.result()) {
            co_return unexpected(_ended(*ch));
        }
        co_return rpc;
    }

    auto channel::_co_void(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want, const char*) noexcept -> async::task<expected<void, io::error>> {
        auto r = co_await _rpc(ch, std::move(out), want);
        if (!r) {
            co_return unexpected(r.error());
        }
        sgcl::detail::CountedString().swap((*r)->args);   // read by nobody: given back now, not with the record's sweep (DESIGN 1413)
        co_return expected<void, io::error>();
    }

    auto channel::_co_count(tracked_ptr<detail::AmqpChannelState> ch, std::string out, uint32_t want, const char*) noexcept -> async::task<expected<uint32_t, io::error>> {
        auto r = co_await _rpc(ch, std::move(out), want);
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::AmqpReader rd((*r)->args);
        uint32_t n = rd.u32();
        const bool read = rd.ok;
        sgcl::detail::CountedString().swap((*r)->args);   // read: given back now, not with the record's sweep (DESIGN 1413)
        if (!read) {
            co_return unexpected(detail::amqp_error(errc::malformed, "amqp", string("a reply that does not read")));
        }
        co_return n;
    }

    auto channel::_co_declare_queue(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept -> async::task<expected<queue_info, io::error>> {
        auto r = co_await _rpc(ch, std::move(out), detail::m::queue_declare_ok);
        if (!r) {
            co_return unexpected(r.error());
        }
        detail::AmqpReader rd((*r)->args);
        queue_info q;
        q.name = string(rd.shortstr());
        q.messages = rd.u32();
        q.consumers = rd.u32();
        const bool read = rd.ok;
        sgcl::detail::CountedString().swap((*r)->args);   // read (the name copied into q): given back now (DESIGN 1413)
        if (!read) {
            co_return unexpected(detail::amqp_error(errc::malformed, "amqp declare_queue", string("a reply that does not read")));
        }
        co_return q;
    }

    auto channel::_co_confirm(tracked_ptr<detail::AmqpChannelState> ch) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        // rules-lint: ok confirm.select, 13 bytes of the library's: within the string's inline room, no block
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::confirm_select);
        AmqpWriter w(out);
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        auto r = co_await _rpc(ch, std::move(out), m::confirm_select_ok);
        if (!r) {
            co_return unexpected(r.error());
        }
        std::lock_guard g(ch->lock);
        ch->confirms = true;
        co_return expected<void, io::error>();
    }

    // rules-lint: ok an acknowledgement's frame (basic.ack, nack or reject), 21 bytes: within the string's inline room, no block
    auto channel::_co_send(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept -> async::task<expected<void, io::error>> {
        {
            std::lock_guard g(ch->lock);
            if (ch->end) {
                co_return unexpected(*ch->end);
            }
        }
        optional<async::task<bool>> rest;   // never set: a buffered write is copied into the outbox
        auto r = detail::amqp_send(ch->conn, out, true, rest);   // an acknowledgement: buffered beside the next ones
        if (!r) {
            co_return unexpected(r.error());
        }
        if (*r && !co_await **r) {
            co_return unexpected(detail::amqp_ended(*ch->conn));
        }
        co_return expected<void, io::error>();
    }

    auto channel::_publish_frame(const detail::AmqpChannelState& ch, const string& exchange, const string& routing_key, span<const byte> body, const properties& p,
                                 const publish_options& o, std::string& out) -> optional<io::error> {
        using namespace detail;
        // a body this client would refuse to read is refused here, before a
        // byte is written: what the library writes by default reads back
        // under the default options (DESIGN 1017, 1040)
        if (body.size() > ch.conn->max_body) {
            return amqp_error(errc::content_too_large, "amqp publish", string("a body past options::max_body"));
        }
        size_t at = amqp_method_begin(out, ch.id, m::basic_publish);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(exchange.as_string_view());
        w.shortstr(routing_key.as_string_view());
        w.bit(o.mandatory);
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        if (auto e = _refusal(ch, w, out, at, "amqp publish")) {
            return e;
        }
        switch (amqp_content(out, ch.id, p, std::string_view(reinterpret_cast<const char*>(body.data()), body.size()), ch.conn->frame_max)) {
            case AmqpContent::too_long: return _too_long("amqp publish");
            case AmqpContent::too_big: return _too_big("amqp publish");
            case AmqpContent::ok: break;
        }
        return nullopt;
    }

    auto channel::_co_publish(tracked_ptr<detail::AmqpChannelState> ch, string exchange, string routing_key, slice<const byte> body,
                              // rules-lint: ok the program's message, framed at the call, held for the call it awaits
                              properties p, publish_options o, std::string frames) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        // rules-lint: ok the program's message, framed at the call, held for the call it awaits
        std::string out = std::move(frames);   // a synchronous publication's, made of the caller's bytes at the call
        if (out.empty()) {
            if (auto e = _publish_frame(*ch, exchange, routing_key, body.as_span(), p, o, out)) {
                co_return unexpected(std::move(*e));
            }
        }
        tracked_ptr<AmqpConfirm> confirm;
        auto& s = ch->conn;
        bool confirms;
        {
            std::lock_guard g(ch->lock);
            confirms = ch->confirms;
        }
        // made before the locks (RULES 3.8: no managed allocation under a
        // lock), registered under them when the channel still confirms
        tracked_ptr<AmqpConfirm> made = confirms ? tracked_ptr<AmqpConfirm>(make_tracked<AmqpConfirm>()) : tracked_ptr<AmqpConfirm>();
        // the confirm's number given under the lock that orders the writes: numbers in the order of the
        // frames; a publication waited for is written at once, the others beside the next ones
        optional<async::task<bool>> rest;
        auto r = amqp_send(
            s, out, !confirms,
            [&]() -> optional<io::error> {
                std::lock_guard g(ch->lock);
                if (ch->end) {
                    return *ch->end;
                }
                if (ch->confirms) {
                    // numbered whenever the channel confirms, as the broker
                    // numbers it; waited for when this call saw confirms
                    // on before it (a confirm() that ended meanwhile: its
                    // ack settles nothing)
                    const uint64_t seq = ch->next_seq++;
                    if (made) {
                        confirm = made;
                        ch->unconfirmed[seq] = confirm;
                    }
                }
                return nullopt;
            },
            rest);
        if (rest && !co_await std::move(*rest)) {   // out written to its end before this frame lets it go
            co_return unexpected(amqp_ended(*s));
        }
        if (!r) {
            co_return unexpected(r.error());
        }
        if (*r && !co_await **r) {   // the outbox past its limit: until the flusher made room
            co_return unexpected(amqp_ended(*s));
        }
        if (!confirm) {
            co_return expected<void, io::error>();
        }
        // the publication's deadline, for the connection's watch
        // (amqp_rpc_watch), as a method's (_rpc): past it the watch takes
        // the publication off the channel and wakes this task, timed out
        if (duration timeout = s->timeout; timeout > duration::zero()) {
            confirm->deadline.store((sgcl::clock::now() + timeout).time_since_epoch().count(), std::memory_order_seq_cst);
            if (s->watch_idle.load(std::memory_order_seq_cst)) {
                (void)s->watch_bell.try_send(true);
            }
        }
        (void)co_await confirm->done;
        if (confirm->timed_out) {
            co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "amqp publish", s->server));
        }
        if (!confirm->done.result()) {
            {
                std::lock_guard g(ch->lock);
                if (ch->end) {
                    co_return unexpected(*ch->end);
                }
            }
            co_return unexpected(amqp_error(errc::nacked, "amqp publish", routing_key));
        }
        co_return expected<void, io::error>();
    }

    async::task<expected<consumer, io::error>> channel::_co_consume(tracked_ptr<detail::AmqpChannelState> ch, string queue, consume_options o) noexcept {
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::basic_consume);
        AmqpWriter w(out);
        w.u16(0);
        w.shortstr(queue.as_string_view());
        w.shortstr(o.tag.as_string_view());
        w.bit(false);
        w.bit(o.no_ack);
        w.bit(o.exclusive);
        w.bit(false);
        w.table(o.arguments);
        amqp_frame_end(out, at);
        if (auto e = _refusal(*ch, w, out, at, "amqp consume")) {
            co_return unexpected(std::move(*e));
        }
        tracked_ptr c = make_tracked<AmqpConsumerState>(ch->queue);
        auto r = co_await _rpc(ch, std::move(out), m::basic_consume_ok, 0, c);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return consumer(c, ch);
    }

    auto channel::_co_get(tracked_ptr<detail::AmqpChannelState> ch, std::string out) noexcept -> async::task<expected<optional<delivery>, io::error>> {
        auto r = co_await _rpc(ch, std::move(out), detail::m::basic_get_ok, detail::m::basic_get_empty);
        if (!r) {
            co_return unexpected(r.error());
        }
        if ((*r)->got == detail::m::basic_get_empty) {
            co_return optional<delivery>();
        }
        co_return optional<delivery>(std::move((*r)->content));
    }

    auto channel::_co_returned(tracked_ptr<detail::AmqpChannelState> ch) noexcept -> async::task<expected<returned, io::error>> {
        auto r = co_await ch->returns.receive();
        if (!r) {
            co_return unexpected(_ended(*ch));
        }
        co_return std::move(*r);
    }

    auto channel::_co_close(tracked_ptr<detail::AmqpChannelState> ch) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        // rules-lint: ok channel.close, 19 bytes of the library's: within the string's inline room, no block
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::channel_close);
        AmqpWriter w(out);
        w.u16(200);
        w.shortstr("");
        w.u16(0);
        w.u16(0);
        amqp_frame_end(out, at);
        auto r = co_await _rpc(ch, std::move(out), m::channel_close_ok);
        if (!ch->closing.load()) {   // a timed-out close stays registered until its close-ok (the reader erases it)
            std::lock_guard g(ch->conn->lock);
            if (auto it = ch->conn->channels.find(ch->id); it != ch->conn->channels.end() && it->second == ch) {
                ch->conn->channels.erase(it);   // this channel's id, not a later one's
            }
        }
        amqp_channel_end(*ch, io::error(io::errc::closed, "amqp channel", ch->conn->server));
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    async::task<expected<void, io::error>> consumer::async_cancel() const {
        const tracked_ptr<detail::AmqpConsumerState>& s = _state();   // an empty handle: logic_error here
        using namespace detail;
        std::string out;
        size_t at = amqp_method_begin(out, _ch->id, m::basic_cancel);
        AmqpWriter w(out);
        w.shortstr(s->tag.as_string_view());
        w.bit(false);
        w.finish();
        amqp_frame_end(out, at);
        return channel::_co_void(_ch, std::move(out), m::basic_cancel_ok, "amqp cancel");
    }

    bool client::blocked() const {
        const tracked_ptr<detail::AmqpConnState>& s = _state();   // an empty handle: logic_error here
        return s->blocked.load();
    }

    auto detail::amqp_handshake_frame(net::connection& c, sgcl::detail::CountedString& buf, uint8_t& type) noexcept -> async::task<expected<std::string, io::error>> {
        char block[4096];
        for (;;) {
            uint16_t chan = 0;
            uint32_t size = 0;
            if (buf.size() >= 4 && buf.compare(0, 4, "AMQP") == 0) {   // a broker of another version answers with its own header
                co_return unexpected(amqp_error(errc::not_implemented, "amqp connect", string("the broker speaks another version of AMQP")));
            }
            if (amqp_frame_head(buf, type, chan, size) && size > (uint32_t(1) << 24)) {
                co_return unexpected(amqp_error(errc::frame_error, "amqp connect", string("a frame past its limit")));
            }
            if (amqp_frame_head(buf, type, chan, size) && buf.size() >= size_t(size) + 8) {
                if (uint8_t(buf[7 + size]) != FrameEnd) {
                    co_return unexpected(amqp_error(errc::frame_error, "amqp connect", string("a frame without its end octet")));
                }
                std::string payload(buf.data() + 7, size);   // returned: the caller's, past this frame
                buf.erase(0, size_t(size) + 8);
                if (type == FrameHeartbeat) {
                    continue;
                }
                co_return payload;
            }
            auto r = co_await net::detail::async_lent_read(c, span<byte>(reinterpret_cast<byte*>(block), sizeof block));
            if (!r) {
                co_return unexpected(r.error());
            }
            if (*r == 0) {
                co_return unexpected(io::error(io::errc::unexpected_eof, "amqp connect", string()));
            }
            buf.append(block, *r);
        }
    }

    auto detail::amqp_handshake_method(net::connection& c, sgcl::detail::CountedString& buf, uint32_t want) noexcept -> async::task<expected<std::string, io::error>> {
        uint8_t type = 0;
        auto p = co_await amqp_handshake_frame(c, buf, type);
        if (!p) {
            co_return unexpected(p.error());
        }
        if (type != FrameMethod || p->size() < 4) {
            co_return unexpected(amqp_error(errc::unexpected_frame, "amqp connect", string("a frame out of place")));
        }
        uint32_t method = uint32_t(uint8_t((*p)[0])) << 24 | uint32_t(uint8_t((*p)[1])) << 16 | uint32_t(uint8_t((*p)[2])) << 8 | uint8_t((*p)[3]);
        if (method == m::connection_close) {
            co_return unexpected(amqp_close_error(std::string_view(*p).substr(4), "amqp connect"));
        }
        if (method != want) {
            co_return unexpected(amqp_error(errc::command_invalid, "amqp connect", string("a method out of place")));
        }
        co_return p->substr(4);
    }

    async::task<expected<client, io::error>> client::_co_connect(string url, net::connection transport, options o) noexcept {
        using namespace detail;
        auto u = net::url::parse(url.empty() ? string("amqp://localhost/") : url);
        if (!u) {
            co_return unexpected(net::detail::net_error(net::errc::invalid_url, "amqp", net::detail::unparsed_url_in_message(url)));
        }
        // rules-lint: ok the program's URL, held for the call it awaits
        std::string scheme(u->scheme().as_string_view());
        bool tls = scheme == "amqps";
        if (!tls && scheme != "amqp") {
            co_return unexpected(net::detail::net_error(net::errc::unsupported_scheme, "amqp", net::detail::url_in_message(*u)));
        }
        // the login: the options' user and password, else the URL's, guest:guest
        // when neither has a user (mqtt's order, DESIGN 1017); the password
        // in wiping storage until the login is written
        const bool url_user = !u->username().empty();
        // rules-lint: ok the program's user (its options or URL), held for the call it awaits
        std::string user = !o.user.empty() ? std::string(o.user.as_string_view())
                           : url_user      ? net::detail::url_unescape(u->username().as_string_view())
                                           : std::string("guest");
        crypto::secret_text password = !o.password.empty()           ? std::move(o.password)
                                       : !u->password().empty()      ? net::detail::url_password_secret(u->password().as_string_view())
                                       : o.user.empty() && !url_user ? crypto::secret_text("guest")
                                                                     : crypto::secret_text();
        o.password.clear();
        // rules-lint: ok the program's virtual host (at most 255 bytes), held for the call it awaits
        std::string vhost = u->path().as_string_view().size() > 1 ? net::detail::url_unescape(u->path().as_string_view().substr(1)) : std::string("/");
        if (vhost.size() > 255) {
            co_return unexpected(amqp_error(errc::syntax_error, "amqp connect", string("a vhost past 255 bytes")));
        }
        // rules-lint: ok the program's host, held for the call it awaits
        std::string host(u->hostname().as_string_view());
        net::tls::config tc = o.tls;
        if (tc.server_name.empty()) {
            tc.server_name = string(host);
        }
        if (o.timeout > duration::zero()) {
            tc.handshake_timeout = o.timeout;
        }
        if (!transport) {
            if (host.empty()) {
                co_return unexpected(net::detail::net_error(net::errc::invalid_url, "amqp", net::detail::url_in_message(*u)));
            }
            if (host.find(':') != std::string::npos) {
                host = "[" + host + "]";
            }
            // rules-lint: ok the program's address, held for the call it awaits
            std::string address = host + ":" + std::to_string(u->port() ? *u->port() : tls ? 5671 : 5672);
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
            if (tls) {
                auto tt = co_await net::tls::async_client(transport, tc);
                if (!tt) {
                    (void)transport.close();
                    co_return unexpected(tt.error());
                }
                transport = *tt;
            }
        }
        if (o.timeout > duration::zero()) {
            transport.set_deadline(sgcl::clock::now() + o.timeout);
        }
        auto fail = [&](io::error e) -> expected<client, io::error> {
            (void)transport.close();
            return unexpected(std::move(e));
        };
        // the server's frames across the handshake's reads, then the
        // reader's: counted (RULES 3.6 e: the frame's memory; DESIGN 1433)
        sgcl::detail::CountedString buf;
        if (auto w = co_await net::detail::async_lent_write(transport, span<const byte>(reinterpret_cast<const byte*>(ProtocolHeader.data()), ProtocolHeader.size())); !w) {
            co_return fail(w.error());
        }
        {
            // connection.start: the version and the mechanisms, its payload
            // (the server's properties, up to a frame of 16 MiB) let go
            // before the login's write
            auto start = co_await amqp_handshake_method(transport, buf, m::connection_start);
            if (!start) {
                co_return fail(start.error());
            }
            AmqpReader r(*start);
            uint8_t major = r.u8();
            uint8_t minor = r.u8();
            (void)r.table();
            std::string_view mechanisms = r.longstr();
            if (!r.ok || major != 0 || minor != 9) {
                co_return fail(amqp_error(errc::not_implemented, "amqp connect", string("a broker of another version")));
            }
            bool plain = false;
            for (size_t a = 0; a < mechanisms.size();) {
                size_t sp = mechanisms.find(' ', a);
                std::string_view one = mechanisms.substr(a, sp == std::string_view::npos ? std::string_view::npos : sp - a);
                plain |= one == "PLAIN";
                a = sp == std::string_view::npos ? mechanisms.size() : sp + 1;
            }
            if (!plain) {
                co_return fail(amqp_error(errc::access_refused, "amqp connect", string("the broker offers no PLAIN")));
            }
        }
        {
            table capabilities{{"publisher_confirms", field(true)}, {"consumer_cancel_notify", field(true)}, {"basic.nack", field(true)},
                               {"connection.blocked", field(true)}, {"authentication_failure_close", field(true)}};
            table props{{"product", field("sgcl")}, {"platform", field("C++")}, {"capabilities", field(capabilities)}};
            if (!o.name.empty()) {
                props.push_back({string("connection_name"), field(o.name)});
            }
            // connection.start-ok up to its response: no secret in it
            // rules-lint: ok connection.start-ok up to its response: the program's connection name and the library's properties, held for the call it awaits
            std::string head;
            amqp_method_begin(head, 0, m::connection_start_ok);
            AmqpWriter w(head);
            w.table(props);
            w.shortstr("PLAIN");
            // the frame whole in wiping storage sized once (RULES 3.17, DESIGN
            // 1017): the PLAIN response (RFC 4616, \0user\0password) written
            // straight into it, then the locale and the frame's end; lent to the
            // write this frame awaits, zeroed when the frame lets it go
            const std::string_view pw = password.as_string_view();
            const size_t response = 2 + user.size() + pw.size();
            if (response > uint64_t(UINT32_MAX)) {
                co_return fail(amqp_error(errc::syntax_error, "amqp connect", string("a login past 4 GB")));
            }
            constexpr std::string_view locale("\5en_US", 6);   // a shortstr
            crypto::secret_bytes frame(head.size() + 4 + response + locale.size() + 1);
            {
                byte* at = frame.as_span().data();
                auto put = [&at](const void* from, size_t n) {
                    sgcl::detail::copy_bytes(at, from, n);
                    at += n;
                };
                put(head.data(), head.size());
                const uint8_t length[4] = {uint8_t(response >> 24), uint8_t(response >> 16), uint8_t(response >> 8), uint8_t(response)};
                put(length, 4);
                *at++ = byte(0);
                put(user.data(), user.size());
                *at++ = byte(0);
                put(pw.data(), pw.size());
                put(locale.data(), locale.size());
                *at = byte(FrameEnd);
                const uint32_t size = uint32_t(frame.size() - 8);   // the frame's payload: all but its 7-byte header and its end octet
                byte* h = frame.as_span().data();
                h[3] = byte(size >> 24);
                h[4] = byte(size >> 16);
                h[5] = byte(size >> 8);
                h[6] = byte(size);
            }
            password.clear();
            auto wr = co_await net::detail::async_lent_write(transport, span<const byte>(frame));
            frame = crypto::secret_bytes();   // the frame carried the response: zeroed and freed now
            if (!wr) {
                co_return fail(wr.error());
            }
        }
        uint16_t channel_max = 0;
        uint32_t frame_max = 0;
        uint16_t heartbeat = 0;
        {
            // connection.tune, its payload let go before the tune-ok's write
            auto tune = co_await amqp_handshake_method(transport, buf, m::connection_tune);
            if (!tune) {
                // a broker without authentication_failure_close closes the socket on bad credentials
                if (tune.error().code() == io::errc::unexpected_eof) {
                    co_return fail(amqp_error(errc::access_refused, "amqp connect", string("the broker closed the connection at the login")));
                }
                co_return fail(tune.error());
            }
            AmqpReader r(*tune);
            channel_max = r.u16();
            frame_max = r.u32();
            heartbeat = r.u16();
            if (!r.ok) {
                co_return fail(amqp_error(errc::malformed, "amqp connect", string("a tune that does not read")));
            }
        }
        tracked_ptr s = make_tracked<AmqpConnState>();
        {
            if (frame_max != 0 && frame_max < FrameMin) {
                // below the 4096 every peer must take (0-9-1 §4.2.3): no frame of ours would fit
                co_return fail(amqp_error(errc::frame_error, "amqp connect", string("a tune's frame_max below 4096")));
            }
            auto lower = [](uint32_t a, uint32_t b) { return a == 0 ? b : b == 0 ? a : a < b ? a : b; };
            s->channel_max = uint16_t(lower(channel_max, o.channel_max));
            s->frame_max = lower(frame_max, o.frame_max < FrameMin ? FrameMin : o.frame_max);
            uint32_t want = uint32_t(o.heartbeat.milliseconds() / 1000);
            s->heartbeat = o.heartbeat == duration::zero() ? 0 : uint16_t(lower(heartbeat, want > 65535 ? 65535 : want));
            // rules-lint: ok tune-ok and connection.open, at most 300 bytes (the vhost at most 255), held for their write
            std::string out;
            size_t at = amqp_method_begin(out, 0, m::connection_tune_ok);
            AmqpWriter w(out);
            w.u16(s->channel_max);
            w.u32(s->frame_max);
            w.u16(s->heartbeat);
            amqp_frame_end(out, at);
            at = amqp_method_begin(out, 0, m::connection_open);
            AmqpWriter w2(out);
            w2.shortstr(vhost);
            w2.shortstr("");
            w2.bit(false);
            w2.finish();
            amqp_frame_end(out, at);
            if (auto wr = co_await net::detail::async_lent_write(transport, span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size())); !wr) {
                co_return fail(wr.error());
            }
        }
        auto open = co_await amqp_handshake_method(transport, buf, m::connection_open_ok);
        if (!open) {
            co_return fail(open.error());
        }
        transport.set_deadline(time_point());
        s->conn = transport;
        // the reader's next read after a short one waits at once, with no try: the protocol defines no urgent
        // data, and the connection is never handed on (net/connection_state.h, the switch's limit; DESIGN 1436)
        net::detail::ConnectionAccess::impl(transport).set_wait_after_short_read(true);
        s->server = transport.remote_endpoint().to_string();
        s->timeout = o.timeout;
        s->queue = o.queue;
        s->max_body = o.max_body == 0 || o.max_body > size_t(UINT32_MAX) ? uint64_t(UINT32_MAX) : uint64_t(o.max_body);
        async::go(amqp_read_loop(s, std::move(buf)));
        async::go(amqp_flusher(s));
        if (s->heartbeat) {
            async::go(amqp_heartbeats(s));
        }
        if (s->timeout > duration::zero()) {
            async::go(amqp_rpc_watch(s));
        }
        co_return client(s);
    }

    auto client::_co_open_channel(tracked_ptr<detail::AmqpConnState> s) noexcept -> async::task<expected<amqp::channel, io::error>> {
        using namespace detail;
        tracked_ptr ch = make_tracked<AmqpChannelState>();
        ch->conn = s;
        ch->queue = s->queue;
        {
            std::lock_guard g(s->lock);
            if (s->end) {
                co_return unexpected(*s->end);
            }
            uint16_t limit = s->channel_max ? s->channel_max : 65535;
            uint16_t id = 0;
            for (uint32_t tries = 0; tries < limit; ++tries) {
                s->next_channel = uint16_t(s->next_channel % limit + 1);
                if (s->channels.find(s->next_channel) == s->channels.end()) {
                    id = s->next_channel;
                    break;
                }
            }
            if (id == 0) {
                co_return unexpected(amqp_error(errc::channel_error, "amqp open_channel", string("every channel is open")));
            }
            ch->id = id;
            s->channels[id] = ch;
        }
        // rules-lint: ok channel.open, 13 bytes of the library's: within the string's inline room, no block
        std::string out;
        size_t at = amqp_method_begin(out, ch->id, m::channel_open);
        AmqpWriter w(out);
        w.shortstr("");
        amqp_frame_end(out, at);
        auto r = co_await channel::_rpc(ch, std::move(out), m::channel_open_ok);
        if (!r) {
            if (!ch->closing.load()) {   // a timed-out open stays registered until its close-ok (the reader erases it)
                std::lock_guard g(s->lock);
                if (auto it = s->channels.find(ch->id); it != s->channels.end() && it->second == ch) {
                    s->channels.erase(it);
                }
            }
            co_return unexpected(r.error());
        }
        co_return amqp::channel(ch);
    }

    auto client::_co_close(tracked_ptr<detail::AmqpConnState> s) noexcept -> async::task<expected<void, io::error>> {
        using namespace detail;
        if (s->closed.load()) {
            co_return unexpected(amqp_ended(*s));
        }
        tracked_ptr rpc = make_tracked<AmqpRpc>();
        {
            std::lock_guard g(s->lock);
            s->close_rpc = rpc;
        }
        // rules-lint: ok connection.close, 19 bytes of the library's: within the string's inline room, no block
        std::string out;
        size_t at = amqp_method_begin(out, 0, m::connection_close);
        AmqpWriter w(out);
        w.u16(200);
        w.shortstr("");
        w.u16(0);
        w.u16(0);
        amqp_frame_end(out, at);
        if (auto wr = co_await amqp_write(s, std::move(out)); wr) {
            if (s->timeout > duration::zero()) {
                co_await async::select(rpc->done.on_done([] {}), async::timeout(s->timeout, [] {}));
            } else {
                (void)co_await rpc->done;
            }
        }
        amqp_end(*s, io::error(io::errc::closed, "amqp", s->server));
        co_return expected<void, io::error>();
    }
}

namespace sgcl::inline v1::net::amqp {
    namespace detail {
        expected<tracked_ptr<async::promise<bool>>, io::error> amqp_send(const tracked_ptr<AmqpConnState>& sp, std::string_view bytes, bool buffered,
                                                                                optional<async::task<bool>>& rest) {
            return amqp_send(sp, bytes, buffered, [](void*) -> optional<io::error> { return nullopt; }, nullptr, rest);
        }
    }

    // The forms of the body (DESIGN 1037): a family's slice made at the
    // call, a span or a text without an owner copied once into a payload of
    // its own (net/detail/payload.h); everything the task keeps made at the
    // call, before the task: an asynchronous form keeps nothing of the
    // caller's frame
    auto channel::_async_publish(const string& exchange, const string& routing_key, const slice<const byte>& body, const properties& p,
                                 const publish_options& o) const -> async::task<expected<void, io::error>> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        return _co_publish(ch, exchange, routing_key, body, p, o);
    }

    auto channel::async_publish(const string& exchange, const string& routing_key, span<const byte> body, const properties& p,
                                const publish_options& o) const -> async::task<expected<void, io::error>> {
        return _async_publish(exchange, routing_key, net::detail::payload_of(body), p, o);
    }

    auto channel::async_publish(const string& exchange, const string& routing_key, string_view body, const properties& p,
                                const publish_options& o) const -> async::task<expected<void, io::error>> {
        return _async_publish(exchange, routing_key, net::detail::payload_of(std::string_view(body)), p, o);
    }

    // The synchronous forms lend the caller's bytes (DESIGN 1037 Q2): the
    // frames are made of them here, at the call, and the publication's
    // task, waited for, writes those frames; no copy of the body but the
    // frames' own
    auto channel::_publish_lent(const string& exchange, const string& routing_key, span<const byte> body, const properties& p,
                                const publish_options& o) const -> expected<void, io::error> {
        const tracked_ptr<detail::AmqpChannelState>& ch = _state();   // an empty handle: logic_error here
        std::string out;
        if (auto e = _publish_frame(*ch, exchange, routing_key, body, p, o, out)) {
            return unexpected(std::move(*e));
        }
        return _co_publish(ch, string(), routing_key, slice<const byte>(), properties(), o, std::move(out)).wait();   // the key names a nack (DESIGN 1022 round 1)
    }

    auto channel::publish(const string& exchange, const string& routing_key, span<const byte> body, const properties& p,
                          const publish_options& o) const -> expected<void, io::error> {
        return _publish_lent(exchange, routing_key, body, p, o);
    }

    auto channel::publish(const string& exchange, const string& routing_key, string_view body, const properties& p,
                          const publish_options& o) const -> expected<void, io::error> {
        return _publish_lent(exchange, routing_key, span<const byte>(reinterpret_cast<const byte*>(body.data()), body.size()), p, o);
    }

    auto client::_link_stop(async::stop_token from, async::stop_source to) noexcept -> async::task<void> {
        auto t = to.token();
        co_await async::select(from.on_stop([&] { to.request_stop(); }), t.on_stop([] {}));
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/websocket.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/random.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/detail/conn_lock.h>
#include <src/net/detail/write_part.h>

#include <sgcl/net/http/websocket.h>
#include <sgcl/async/select.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/detail/bind.h>
#include <src/net/http/detail/websocket.h>
#include <src/net/connection_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/websocket_state.h>
#include <src/net/detail/lent.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        constinit std::atomic<void (*)(const WsImpl&)> ws_ping_written_test_hook = {nullptr};

        // B a slice (a message's payload: the frame holds its owner) or a
        // span (a control frame's payload in the caller's frame, awaited at
        // once: lent, DESIGN 827). A secret payload (mqtt's CONNECT with its
        // password, DESIGN 1033) goes uncompressed (RFC 7692 §6: a message
        // may; no copy into the compressor's window, no length that tells
        // its bytes), and every copy this frame makes of it (the masked
        // room, the connection's scratch, the small frame's buffer) is
        // zeroed when the write ends, done or failed; any other frame pays
        // the test of the flag
        template<class B>
        async::task<expected<void, io::error>> ws_frame_out(tracked_ptr<WsImpl> s, WsOpcode op, B payload, bool data_frame, bool secret = false) noexcept {
            auto guard = co_await s->write_lock.scoped_lock();
            if (s->tcp_closed.load() || (s->close_sent.load() && op != WsOpcode::close)) {
                co_return io::detail::fail(s->ended());
            }
            if (op == WsOpcode::close) {
                if (s->close_sent.exchange(true)) {
                    co_return expected<void, io::error>();   // sent once
                }
            }
            const uint8_t* p = reinterpret_cast<const uint8_t*>(payload.data());
            size_t n = payload.size();
            bool rsv1 = false;
            if (data_frame && s->deflate && !secret) {
                s->deflate->compress(p, n, s->scratch);
                p = s->scratch.data();
                n = s->scratch.size();
                rsv1 = true;
            }
            uint32_t mask = 0;
            if (s->client) {
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(&mask), sizeof mask));
            }
            if (s->client && !rsv1 && n > WsScratchKeep) {
                // a client's large program payload: masked into a room of its own,
                // allocated without a zero fill and freed when the frame is written;
                // neither the connection nor the thread keeps it (A9: a room kept a
                // thread held the largest message sent, 4 MiB, for the thread's life)
                // rules-lint: ok the program's message, masked, held for the call it awaits
                std::unique_ptr<uint8_t[]> room(new uint8_t[n]);
                ws_mask_copy(room.get(), p, n, mask);   // one pass over the payload
                uint8_t header[14];
                size_t h = write_ws_header(header, true, false, op, n, true, mask);
                vector<net::detail::WritePart> parts;   // lent pieces: the header and the room live to the write's end
                parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(header), h)));
                parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(room.get()), n)));
                auto st = net::detail::ConnectionAccess::impl(s->c).start_write_parts(parts);
                expected<size_t, io::error> w = std::move(st.done);
                if (st.rest) {
                    w = co_await std::move(*st.rest);
                }
                if (secret) {
                    crypto::detail::secure_zero(room.get(), n);
                }
                room.reset();
                if (!w) {
                    s->fail(io::error(w.error().code(), "websocket", "write"));
                    co_return io::detail::fail(s->ended());
                }
                co_return expected<void, io::error>();
            }
            if (s->client) {
                if (p != s->scratch.data()) {
                    s->scratch.resize(n);
                    ws_mask_copy(s->scratch.data(), p, n, mask);
                    p = s->scratch.data();
                } else {
                    ws_mask(s->scratch.data(), n, mask, 0);
                }
            }
            uint8_t header[14];
            size_t h = write_ws_header(header, true, rsv1, op, n, s->client, mask);
            expected<size_t, io::error> w = size_t(0);
            if (n <= 1024) {
                // small: one buffer, one write
                // rules-lint: ok the program's message, framed, held for the call it awaits
                std::string one;
                one.reserve(h + n);   // one block: no growth leaves a part of the payload behind
                one.assign(reinterpret_cast<const char*>(header), h);
                one.append(reinterpret_cast<const char*>(p), n);
                w = co_await net::detail::async_lent_write(s->c, std::string_view(one));   // lent: the frame keeps `one` (DESIGN 827), no second copy
                if (secret) {
                    crypto::detail::secure_zero(one.data(), one.size());
                }
            } else {
                vector<net::detail::WritePart> parts;
                parts.push_back(net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(header), h)));   // lent: this frame's
                // the scratch is the connection's, under the write lock to the write's end (a
                // lent piece); the program's payload is held by its slice
                parts.push_back(p == reinterpret_cast<const uint8_t*>(payload.data()) ? net::detail::WritePart(payload)
                                                                                       : net::detail::WritePart(span<const byte>(reinterpret_cast<const byte*>(p), n)));
                auto st = net::detail::ConnectionAccess::impl(s->c).start_write_parts(parts);
                w = std::move(st.done);
                if (st.rest) {
                    w = co_await std::move(*st.rest);
                }
            }
            if (secret && p == s->scratch.data()) {
                crypto::detail::secure_zero(s->scratch.data(), n);   // the masked copy, in the connection's room
            }
            if (s->scratch.capacity() > WsScratchKeep) {
                std::vector<uint8_t>().swap(s->scratch);   // a large message's room given back once it is written
            }
            if (!w) {
                s->fail(io::error(w.error().code(), "websocket", "write"));
                co_return io::detail::fail(s->ended());
            }
            co_return expected<void, io::error>();
        }

        async::task<expected<void, io::error>> ws_write_frame(tracked_ptr<WsImpl> s, WsOpcode op, slice<const byte> payload, bool data_frame) noexcept {
            return ws_frame_out(std::move(s), op, payload, data_frame);   // the frame keeps the payload's owner
        }

        async::task<bool> ws_fill(tracked_ptr<WsImpl> s) noexcept {
            if (s->at) {
                size_t n = s->end - s->at;
                if (n) {
                    sgcl::detail::move_bytes(s->in.data(), s->in.data() + s->at, n);
                }
                s->at = 0;
                s->end = n;
            }
            s->read_begins();   // a receive waits for the peer (the keep-alive's rule)
            auto r = co_await s->c.async_read(s->in.as_slice().subslice(s->end, s->in.size() - s->end));
            s->read_ends();
            if (!r || *r == 0) {
                if (s->close_sent.load() && s->tcp_closed.load()) {
                    co_return false;
                }
                s->fail(r ? io::error(io::errc::unexpected_eof, "websocket", "read") : io::error(r.error().code(), "websocket", "read"));
                co_return false;
            }
            s->end += *r;
            if (s->end == s->in.size() && s->in.size() < WsReadBuffer) {
                // a read that filled the buffer: the next one gets twice the room (within the classes)
                vector<byte> bigger;
                VectorOverwrite::resize(bigger, std::min(2 * s->in.size() + 16, WsReadBuffer));
                sgcl::detail::copy_bytes(bigger.data(), s->in.data(), s->end);
                s->in = std::move(bigger);
            }
            co_return true;
        }

        async::task<io::error> ws_fail(tracked_ptr<WsImpl> s, uint16_t code, io::error e) noexcept {
            uint8_t payload[2] = {uint8_t(code >> 8), uint8_t(code)};
            (void)co_await ws_frame_out(s, WsOpcode::close, span<const byte>(reinterpret_cast<const byte*>(payload), 2), false);
            s->fail(e);
            co_return s->ended();
        }

        async::task<bool> ws_payload(tracked_ptr<WsImpl> s, slice<byte> dst, uint32_t mask, uint64_t offset) noexcept {
            // the bytes read already unmasked as they are copied (one pass);
            // those read into dst unmasked there
            size_t take = std::min(dst.size(), s->end - s->at);
            if (take) {
                const auto* from = reinterpret_cast<const uint8_t*>(s->in.data() + s->at);
                if (mask) {
                    const unsigned r = unsigned(offset & 3) * 8;
                    ws_mask_copy(reinterpret_cast<uint8_t*>(dst.data()), from, take, r ? (mask >> r) | (mask << (32 - r)) : mask);
                } else {
                    sgcl::detail::copy_bytes(dst.data(), from, take);
                }
                s->at += take;
            }
            // the rest straight from the connection, read by read: each
            // read's bytes are heard (the keep-alive's rule, DESIGN 1246),
            // so a peer in the middle of one large frame, which cannot
            // answer a ping inside it, is not taken for a silent one
            size_t got = take;
            while (got < dst.size()) {
                s->read_begins();
                auto r = co_await s->c.async_read(dst.subslice(got, dst.size() - got));
                s->read_ends();
                if (!r || *r == 0) {
                    s->fail(r ? io::error(io::errc::unexpected_eof, "websocket", "read") : io::error(r.error().code(), "websocket", "read"));
                    co_return false;
                }
                s->heard();
                got += *r;
            }
            if (mask && take < dst.size()) {
                ws_mask(reinterpret_cast<uint8_t*>(dst.data()) + take, dst.size() - take, mask, offset + take);
            }
            co_return true;
        }

        async::task<expected<pair<bool, vector<byte>>, io::error>> ws_receive(tracked_ptr<WsImpl> s) noexcept {
            auto guard = co_await s->read_lock.scoped_lock();
            for (;;) {
                if (s->tcp_closed.load() && s->at == s->end) {
                    co_return io::detail::fail(s->ended());
                }
                WsFrame f;
                const char* why = "";
                auto st = parse_ws_frame(reinterpret_cast<const uint8_t*>(s->in.data()) + s->at, s->end - s->at, !s->client, (bool)s->deflate, f, why);
                if (st == WsParse::more) {
                    if (!co_await ws_fill(s)) {
                        co_return io::detail::fail(s->ended());
                    }
                    continue;
                }
                if (st == WsParse::invalid) {
                    co_return io::detail::fail(co_await ws_fail(s, 1002, ws_error(net::errc::websocket_protocol, why)));
                }
                s->at += f.header;
                s->heard();
                if (f.control()) {
                    while (s->end - s->at < f.length) {
                        if (!co_await ws_fill(s)) {
                            co_return io::detail::fail(s->ended());
                        }
                    }
                    uint8_t payload[125];
                    sgcl::detail::copy_bytes(payload, s->in.data() + s->at, size_t(f.length));
                    s->at += size_t(f.length);
                    if (f.masked) {
                        ws_mask(payload, size_t(f.length), f.mask, 0);
                    }
                    if (f.opcode == WsOpcode::ping) {
                        if (!s->close_sent.load()) {
                            (void)co_await ws_frame_out(s, WsOpcode::pong, span<const byte>(reinterpret_cast<const byte*>(payload), size_t(f.length)), false);
                        }
                        continue;
                    }
                    if (f.opcode == WsOpcode::pong) {
                        continue;
                    }
                    // close (§5.5.1): its code kept, echoed, the connection closed
                    uint16_t code = 0;
                    // rules-lint: ok short: a close reason (at most 123 bytes)
                    std::string reason;
                    if (!parse_ws_close(payload, size_t(f.length), code, reason)) {
                        bool utf8 = f.length >= 2 && sendable_close_code(uint16_t((payload[0] << 8) | payload[1]));
                        co_return io::detail::fail(co_await ws_fail(s, utf8 ? 1007 : 1002, ws_error(net::errc::websocket_protocol, "an invalid close frame")));
                    }
                    {
                        std::lock_guard g(s->end_lock);
                        s->close_status = code;
                        s->close_reason = reason;
                        if (!s->failure) {
                            s->failure = net::detail::net_error(net::errc::websocket_closed, "websocket",
                                                                 string(std::to_string(code) + (reason.empty() ? std::string() : " " + reason)));
                        }
                    }
                    s->close_received.store(true);
                    if (!s->close_sent.load()) {
                        uint8_t echo[2] = {uint8_t(code >> 8), uint8_t(code)};
                        (void)co_await ws_frame_out(s, WsOpcode::close, span<const byte>(reinterpret_cast<const byte*>(echo), code == 1005 ? 0 : 2), false);
                    }
                    s->close_tcp();
                    co_return io::detail::fail(s->ended());
                }
                // a data frame (§5.4): a start only when none is under way,
                // a continuation only when one is
                if (f.opcode == WsOpcode::continuation) {
                    if (!s->assembling) {
                        co_return io::detail::fail(co_await ws_fail(s, 1002, ws_error(net::errc::websocket_protocol, "a continuation with no message")));
                    }
                    if (f.rsv1) {
                        co_return io::detail::fail(co_await ws_fail(s, 1002, ws_error(net::errc::websocket_protocol, "a continuation compressed")));
                    }
                } else {
                    if (s->assembling) {
                        co_return io::detail::fail(co_await ws_fail(s, 1002, ws_error(net::errc::websocket_protocol, "a message inside another")));
                    }
                    s->assembling = true;
                    s->assembling_binary = f.opcode == WsOpcode::binary;
                    s->assembling_compressed = f.rsv1;
                    s->message = vector<byte>();
                    s->utf8.reset();
                }
                const size_t have = s->message.size();
                if (f.length > s->max_message || have + f.length > s->max_message) {
                    co_return io::detail::fail(co_await ws_fail(s, 1009, net::detail::net_error(net::errc::body_too_large, "websocket", "message")));
                }
                if (f.length) {
                    // the frame's declared length is the peer's number: the
                    // message grows by what has come (twice it, 64 KB at
                    // least: sgcl::detail::IngressReserve), not by the
                    // length at once, so that a header declaring 32 MB and
                    // nothing after it costs 64 KB (DESIGN 540)
                    const size_t length = size_t(f.length);
                    const sgcl::detail::IngressReserve reserve{.declared = length, .arrived = s->end - s->at};
                    size_t room = reserve.initial();
                    size_t got = 0;
                    for (;;) {
                        VectorOverwrite::resize(s->message, have + room);
                        if (!co_await ws_payload(s, s->message.as_slice().subslice(have + got, room - got), f.masked ? f.mask : 0, got)) {
                            co_return io::detail::fail(s->ended());
                        }
                        got = room;
                        if (got == length) {
                            break;
                        }
                        room = reserve.next(got);
                    }
                    uint8_t* p = reinterpret_cast<uint8_t*>(s->message.data()) + have;   // unmasked by ws_payload
                    if (!s->assembling_binary && !s->assembling_compressed && !s->utf8.feed(p, size_t(f.length))) {
                        co_return io::detail::fail(co_await ws_fail(s, 1007, ws_error(net::errc::websocket_protocol, "a text message not UTF-8")));
                    }
                }
                if (!f.fin) {
                    continue;
                }
                s->assembling = false;
                vector<byte> m = std::move(s->message);
                s->message = vector<byte>();
                if (s->assembling_compressed) {
                    vector<byte> plain;
                    bool too_large = false;
                    if (!s->deflate->decompress(reinterpret_cast<const uint8_t*>(m.data()), m.size(), plain, s->max_message, too_large)) {
                        if (too_large) {
                            co_return io::detail::fail(co_await ws_fail(s, 1009, net::detail::net_error(net::errc::body_too_large, "websocket", "message")));
                        }
                        co_return io::detail::fail(co_await ws_fail(s, 1007, ws_error(net::errc::websocket_protocol, "a message not DEFLATE")));
                    }
                    m = std::move(plain);
                    if (!s->assembling_binary && !valid_utf8(reinterpret_cast<const uint8_t*>(m.data()), m.size())) {
                        co_return io::detail::fail(co_await ws_fail(s, 1007, ws_error(net::errc::websocket_protocol, "a text message not UTF-8")));
                    }
                } else if (!s->assembling_binary && !s->utf8.complete()) {
                    co_return io::detail::fail(co_await ws_fail(s, 1007, ws_error(net::errc::websocket_protocol, "a text message not UTF-8")));
                }
                co_return pair<bool, vector<byte>>(s->assembling_binary, std::move(m));
            }
        }

        async::task<expected<void, io::error>> ws_close(tracked_ptr<WsImpl> s, uint16_t code, string reason) noexcept {
            if (s->tcp_closed.load()) {
                co_return expected<void, io::error>();
            }
            // rules-lint: ok short: a close payload (at most 125 bytes)
            std::string payload;
            if (code != 1005) {
                payload += char(code >> 8);
                payload += char(code & 0xFF);
                payload += reason.as_string_view();
            }
            {
                std::lock_guard g(s->end_lock);
                if (!s->failure) {
                    s->failure = io::error(io::errc::closed, "websocket", "connection");
                }
            }
            auto sent = co_await ws_frame_out(s, WsOpcode::close, span<const byte>(reinterpret_cast<const byte*>(payload.data()), payload.size()), false);
            if (!sent || s->close_received.load()) {
                s->close_tcp();
                co_return expected<void, io::error>();
            }
            const time_point deadline = sgcl::clock::now() + WsCloseWait;
            if (s->read_lock.try_lock()) {
                net::detail::ConnLock::guard g(s->read_lock);
                s->c.set_read_deadline(deadline);
                // the peer's close awaited, what comes before it dropped
                for (;;) {
                    WsFrame f;
                    const char* why = "";
                    auto st = parse_ws_frame(reinterpret_cast<const uint8_t*>(s->in.data()) + s->at, s->end - s->at, !s->client, (bool)s->deflate, f, why);
                    if (st == WsParse::invalid) {
                        break;
                    }
                    if (st == WsParse::more) {
                        if (!co_await ws_fill(s)) {
                            break;
                        }
                        continue;
                    }
                    s->at += f.header;
                    if (f.opcode != WsOpcode::close) {
                        // dropped as it comes, the buffer's bytes first
                        uint64_t left = f.length;
                        size_t here = size_t(std::min<uint64_t>(left, s->end - s->at));
                        s->at += here;
                        left -= here;
                        // the rest read straight from the connection, over
                        // the buffer (emptied: the frame took all it held);
                        // a frame the buffer held whole leaves the bytes
                        // after it there (the peer's close among them)
                        if (left) {
                            s->at = s->end = 0;
                        }
                        bool ok = true;
                        while (left && ok) {
                            auto r = co_await s->c.async_read(s->in.as_slice().subslice(0, size_t(std::min<uint64_t>(left, s->in.size()))));
                            ok = r && *r;
                            left -= ok ? *r : 0;
                        }
                        if (!ok) {
                            break;
                        }
                        continue;
                    }
                    while (s->end - s->at < f.length) {
                        if (!co_await ws_fill(s)) {
                            break;
                        }
                    }
                    if (s->end - s->at >= f.length) {
                        uint8_t body[125];
                        sgcl::detail::copy_bytes(body, s->in.data() + s->at, size_t(f.length));
                        if (f.masked) {
                            ws_mask(body, size_t(f.length), f.mask, 0);
                        }
                        uint16_t got = 0;
                        std::string why_text;
                        if (parse_ws_close(body, size_t(f.length), got, why_text)) {
                            std::lock_guard eg(s->end_lock);
                            s->close_status = got;
                            s->close_reason = why_text;
                        }
                        s->close_received.store(true);
                    }
                    break;
                }
                s->close_tcp();
                co_return expected<void, io::error>();
            }
            // a receive under way reads the peer's close and closes
            co_await sgcl::async::select(s->done->on_receive([] {}), sgcl::async::timeout(deadline, [] {}));
            s->close_tcp();
            co_return expected<void, io::error>();
        }

        // One ping, written beside the keep-alive's clock: a write that
        // waits (a peer that does not read, this side's own long message
        // under the write lock) does not hold the next look. The state held
        // for the write alone. What the look compares is taken before the
        // write (the read a receive waits in, the time): a pong cannot come
        // before its ping is written, so a peer that answers at once is
        // heard (round 4; marks taken after the write let a pong read in
        // between count as heard before its ping); a frame heard while the
        // ping waits behind this side's message counts too. The interval
        // starts when the frame went out (ping_sent_at). A ping not written
        // leaves nothing to judge
        async::task<void> ws_ping(weak_ptr<WsImpl> w) noexcept {
            tracked_ptr<WsImpl> s = w.lock();
            if (!s) {
                co_return;
            }
            const uint64_t read = s->read_pending.load(std::memory_order_relaxed);
            const int64_t from = sgcl::clock::now().time_since_epoch().count();
            const auto sent = co_await ws_frame_out(s, WsOpcode::ping, slice<const byte>(), false);
            if (auto hook = ws_ping_written_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*s);
            }
            s->ping_sent_read.store(sent ? read : 0, std::memory_order_relaxed);
            s->ping_from.store(from, std::memory_order_relaxed);
            s->ping_sent_at.store(sgcl::clock::now().time_since_epoch().count(), std::memory_order_relaxed);
            s->ping_out.store(false, std::memory_order_release);   // after the three above: the look reads them once it sees the ping out
        }

        // The keep-alive's state between its looks, in its frame (plain)
        struct WsLook {
            time_point next;        // the next look
            bool pinged = false;    // a ping started and not yet judged
        };

        // What a look of the keep-alive found: the connection there (Live),
        // ended (Ended: closed, failed, its close sent), collected (Gone:
        // the weak pointer expired), or unreachable when a cycle looked and
        // not decided yet (NotNow: lock() null, expired() false)
        enum class WsLooked { Live, Ended, Gone, NotNow };

        // One look of the keep-alive, the state held for the look alone (a
        // plain function: nothing of it stays in the keep-alive's frame
        // across its wait, RULES 3.5): Ended or Gone when the keep-alive ends. A
        // ping on its way (ping_out) is judged at no look and no second one
        // starts; a written one is judged one interval after it went out
        // (the next look moved to then when it went out late): the
        // connection failed when the read a receive waited in as the ping
        // was started is still pending and nothing of the peer was heard
        // since it was started; then the next ping
        SGCL_NOINLINE WsLooked ws_look(const weak_ptr<WsImpl>& w, duration interval, WsLook& k) noexcept {
            tracked_ptr<WsImpl> s = w.lock();
            if (!s) {
                if (w.expired()) {
                    return WsLooked::Gone;
                }
                // a cycle found the state unreachable and has not settled
                // (DESIGN 1382): it expires, or an object that holds the
                // connection was taken back; the next look tells
                k.next = sgcl::clock::now() + interval;
                return WsLooked::NotNow;
            }
            if (s->tcp_closed.load()) {
                return WsLooked::Ended;
            }
            const time_point now = sgcl::clock::now();
            if (k.pinged) {
                if (s->ping_out.load(std::memory_order_acquire)) {
                    k.next = now + interval;   // still behind this side's writes: the peer has not got it
                    return WsLooked::Live;
                }
                const int64_t at = s->ping_sent_at.load(std::memory_order_relaxed);
                const time_point sent = time_point(time_point::duration(at));
                if (now < sent + interval) {
                    k.next = sent + interval;
                    return WsLooked::Live;
                }
                const uint64_t read = s->ping_sent_read.load(std::memory_order_relaxed);
                if (read != 0 && s->read_pending.load(std::memory_order_relaxed) == read && s->last_heard.load(std::memory_order_relaxed) < s->ping_from.load(std::memory_order_relaxed)) {
                    s->fail(io::error(error_code(ETIMEDOUT, std::system_category()), "websocket", "no answer to a ping"));
                    return WsLooked::Ended;
                }
                k.pinged = false;
            }
            if (s->close_sent.load()) {
                return WsLooked::Ended;   // the close handshake bounds the rest (WsCloseWait)
            }
            k.pinged = true;
            s->ping_out.store(true, std::memory_order_relaxed);
            {
                async::detail::QuietWakes quiet;   // noexcept: a task whose start cannot start the workers is queued for their next start (DESIGN 1130)
                async::go(ws_ping(w));
            }
            k.next = now + interval;
            return WsLooked::Live;
        }

        // A ping every interval, whether the peer was heard or not, judged
        // as ws_look says. Only a waiting receive is judged: the keep-alive
        // reads nothing itself, so a pong that came while the program ran no
        // receive lies unread and says nothing; a connection no receive
        // waits on is ended by its writes (a server's write_idle_timeout,
        // the system's) and by close(). The ping goes out by a task of its
        // own, one at a time: a ping stuck behind a peer that does not read
        // keeps no look from coming, and is the write's to end. The frame
        // holds the state by a weak_ptr and its end (`done`) apart: a
        // connection let go of without close() is collected, and the
        // keep-alive ends at its next look (DESIGN 1246, round 3)
        async::task<void> ws_keep_alive(weak_ptr<WsImpl> w, tracked_ptr<async::detail::ChannelState<void>> done, duration interval) noexcept {
            WsLook k;
            k.next = sgcl::clock::now() + interval;
            for (;;) {
                bool ended = false;
                co_await sgcl::async::select(done->on_receive([&] { ended = true; }), sgcl::async::timeout(k.next, [] {}));
                if (ended) {
                    co_return;
                }
                const WsLooked looked = ws_look(w, interval, k);
                if (looked == WsLooked::Gone) {
                    // the state collected unclosed: its end told to the
                    // stop's watch, which then ends too
                    async::detail::QuietWakes quiet;   // noexcept: the waiters woken quietly (DESIGN 1130)
                    done->close();
                    co_return;
                }
                if (looked == WsLooked::Ended) {
                    co_return;
                }
            }
        }

        // The stop: the state held by a weak_ptr while the watch waits, as
        // the keep-alive's, and by a tracked_ptr for the close it sends. A
        // connection let go of without close() is collected; its watch then
        // ends at the keep-alive's next look, which closes the end's object
        // (pings off: it waits for the stop, holding that object alone)
        async::task<void> ws_watch_stop(weak_ptr<WsImpl> w, tracked_ptr<async::detail::ChannelState<void>> done, async::stop_token stop) noexcept {
            bool stopped = false;
            co_await sgcl::async::select(done->on_receive([] {}), stop.on_stop([&] { stopped = true; }));
            if (!stopped) {
                co_return;
            }
            tracked_ptr<WsImpl> s = w.lock();
            if (s && !s->tcp_closed.load()) {
                uint8_t payload[2] = {uint8_t(1001 >> 8), uint8_t(1001 & 0xFF)};
                (void)co_await ws_frame_out(s, WsOpcode::close, span<const byte>(reinterpret_cast<const byte*>(payload), 2), false);
                s->fail(io::error(error_code(ECANCELED, std::system_category()), "websocket", "stop"));
            }
        }
    }

    auto websocket::_get() const -> const tracked_ptr<detail::WsImpl>& {
        return io::detail::held(_s, "net::http::websocket");
    }

    auto websocket::subprotocol() const -> string {
        return _get()->subprotocol;
    }

    bool websocket::compression() const {
        return (bool)_get()->deflate;
    }

    uint16_t websocket::close_status() const {
        detail::WsImpl& s = *_get();
        std::lock_guard g(s.end_lock);
        return s.close_status;
    }

    auto websocket::close_reason() const -> string {
        detail::WsImpl& s = *_get();
        std::lock_guard g(s.end_lock);
        return string(std::string_view(s.close_reason));
    }

    bool websocket::is_closed() const {
        return _get()->tcp_closed.load();
    }

    auto websocket::connection() const -> net::connection {
        return _get()->c;
    }

    namespace detail {
        auto WebSocketAccess::make(const net::connection& c, bool client, std::string_view rest, const websocket::options& o, string subprotocol,
                              const optional<WsDeflateParams>& deflate) noexcept -> websocket {
            tracked_ptr s = make_tracked<WsImpl>();
            s->c = c;
            s->client = client;
            s->max_message = o.max_message_bytes;
            s->subprotocol = subprotocol;
            if (deflate) {
                // a client's compressor resets when client_no_context_takeover, a server's when server_...
                bool out_reset = client ? deflate->client_no_context_takeover : deflate->server_no_context_takeover;
                bool in_reset = client ? deflate->server_no_context_takeover : deflate->client_no_context_takeover;
                s->deflate = std::make_unique<WsDeflate>(out_reset, in_reset);
            }
            sgcl::detail::VectorOverwrite::resize(s->in, std::max(WsReadFirst, rest.size()));
            if (!rest.empty()) {
                sgcl::detail::copy_bytes(s->in.data(), rest.data(), rest.size());
            }
            s->end = rest.size();
            s->heard();
            async::detail::QuietWakes quiet;   // noexcept: a task whose start cannot start the workers is queued for their next start (DESIGN 1130)
            if (o.ping_interval > duration::zero()) {
                async::go(ws_keep_alive(weak_ptr<WsImpl>(s), s->done, o.ping_interval));
            }
            if (o.stop.stop_possible()) {
                async::go(ws_watch_stop(weak_ptr<WsImpl>(s), s->done, o.stop));
            }
            return websocket(s);
        }

        async::task<expected<websocket, io::error>> ws_upgrade(request r, response_writer w, websocket::options o) noexcept {
            auto& impl = *RequestAccess::impl(r);
            auto refuse = [&](int status, const char* why) {
                if (status == 426) {
                    w.set_header("Sec-WebSocket-Version", "13");
                }
                w.error(status);
                return net::detail::net_error(net::errc::websocket_handshake, "websocket", string(why));
            };
            if (impl.h2) {
                // RFC 8441 (WebSocket over HTTP/2) is not served
                co_return unexpected(refuse(status::http_version_not_supported, "an HTTP/2 request (RFC 8441 is not served)"));
            }
            const char* why = "";
            if (int status = check_ws_request(impl.method.as_string_view(), impl.minor, impl.fields, why)) {
                co_return unexpected(refuse(status, why));
            }
            // rules-lint: ok the program's protocols, held for the call it awaits
            std::vector<std::string> allowed;
            for (auto& a : o.origins) {
                allowed.emplace_back(a.as_string_view());
            }
            if (!ws_origin_allowed(impl.fields, allowed)) {
                co_return unexpected(refuse(status::forbidden, "an Origin not allowed"));
            }
            string protocol;
            // rules-lint: ok the client's offered protocols (the head limit), read and let go before the first suspension (DESIGN 1423)
            auto offered = ws_tokens(impl.fields, "sec-websocket-protocol");
            for (auto& mine : o.subprotocols) {
                for (auto& theirs : offered) {
                    if (protocol.empty() && mine.as_string_view() == theirs) {
                        protocol = mine;
                    }
                }
            }
            decltype(offered)().swap(offered);   // the choice made: not held across the 101's write
            optional<WsDeflateParams> deflate;
            if (o.compression) {
                deflate = choose_ws_deflate(ws_tokens(impl.fields, "sec-websocket-extensions"));
            }
            if (auto e = invalid_field(o.headers)) {
                co_return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "websocket", *e));
            }
            // what the client sent past its upgrade head, across the 101's
            // write: counted (RULES 3.6 e, DESIGN 1423)
            sgcl::detail::CountedString rest;
            auto taken = [&] {
                std::string got;
                auto t = WriterAccess::take_over(w, got);
                rest.assign(got.begin(), got.end());
                return t;
            }();
            if (!taken) {
                co_return unexpected(taken.error());
            }
            net::connection c = *taken;
            // rules-lint: ok short: the 101 head
            std::string head = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ";
            head += ws_accept(trim_ows(*HeadersAccess::find(impl.fields, "sec-websocket-key"))).as_string_view();
            head += "\r\n";
            if (!protocol.empty()) {
                head += "Sec-WebSocket-Protocol: ";
                head += protocol.as_string_view();
                head += "\r\n";
            }
            if (deflate) {
                head += "Sec-WebSocket-Extensions: ";
                head += ws_deflate_answer(*deflate);
                head += "\r\n";
            }
            for (auto& f : HeadersAccess::fields(o.headers)) {
                head += f.first.as_string_view();
                head += ": ";
                head += f.second.as_string_view();
                head += "\r\n";
            }
            head += "\r\n";
            c.set_deadline(time_point());
            auto sent = co_await c.async_write(string(std::string_view(head)));
            if (!sent) {
                (void)c.close();
                co_return unexpected(io::error(sent.error().code(), "websocket", "101"));
            }
            co_return WebSocketAccess::make(c, false, std::string_view(rest), o, protocol, deflate);
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto websocket::_co_receive(tracked_ptr<detail::WsImpl> s) noexcept -> async::task<expected<message, io::error>> {
        auto r = co_await detail::ws_receive(s);
        if (!r) {
            co_return unexpected(r.error());
        }
        message m;
        m.binary = r->first;
        m.data = std::move(r->second);
        co_return m;
    }
}

namespace sgcl::inline v1::net::http {
    async::task<expected<void, io::error>> websocket::async_close(uint16_t code, const string& reason) const {
        const tracked_ptr<detail::WsImpl>& s = _get();
        if (!detail::sendable_close_code(code) || reason.size() > 123 || !detail::valid_utf8(reinterpret_cast<const uint8_t*>(reason.data()), reason.size())) {
            return _co_error(io::error(std::make_error_code(std::errc::invalid_argument), "websocket", "close"));
        }
        return detail::ws_close(s, code, reason);
    }

    async::task<expected<void, io::error>> websocket::_co_send(tracked_ptr<detail::WsImpl> s, string text, detail::WsOpcode op) noexcept {
        co_return co_await detail::ws_frame_out(s, op, as_bytes(text.as_slice()), true);
    }
}

namespace sgcl::inline v1::net::http {
    auto websocket::_co_error(io::error e) noexcept -> async::task<expected<void, io::error>> {
        co_return unexpected(e);
    }
}

namespace sgcl::inline v1::net::http {
    auto websocket::send(string_view text) const -> expected<void, io::error> {
        return detail::ws_frame_out(_get(), detail::WsOpcode::text, io::detail::bytes_of(text), true).wait();   // lent until the wait ends
    }

    auto websocket::async_send(const string& text) const -> async::task<expected<void, io::error>> {
        return _co_send(_get(), text, detail::WsOpcode::text);
    }

    auto websocket::send(span<const byte> data) const -> expected<void, io::error> {
        return detail::ws_frame_out(_get(), detail::WsOpcode::binary, data, true).wait();   // lent until the wait ends
    }

    auto websocket::async_send(const slice<const byte>& data) const -> async::task<expected<void, io::error>> {
        return detail::ws_frame_out(_get(), detail::WsOpcode::binary, data, true);
    }

    auto websocket::receive() const -> expected<message, io::error> {
        return async_receive().wait();
    }

    auto websocket::async_receive() const -> async::task<expected<message, io::error>> {
        return _co_receive(_get());
    }

    auto websocket::ping(span<const byte> data) const -> expected<void, io::error> {
        const tracked_ptr<detail::WsImpl>& s = _get();
        if (data.size() > 125) {
            return unexpected(io::error(std::make_error_code(std::errc::invalid_argument), "websocket", "a ping of more than 125 bytes"));
        }
        return detail::ws_frame_out(s, detail::WsOpcode::ping, data, false).wait();   // lent until the wait ends
    }

    auto websocket::close() const -> expected<void, io::error> {
        return async_close().wait();
    }

    auto websocket::close(uint16_t code, const string& reason) const -> expected<void, io::error> {
        return async_close(code, reason).wait();
    }

    auto websocket::async_close() const -> async::task<expected<void, io::error>> {
        return detail::ws_close(_get(), 1000, string());
    }

    expected<websocket, io::error> websocket::accept(const request& r, const response_writer& w) {
        return detail::ws_upgrade(r, w, options()).wait();
    }

    expected<websocket, io::error> websocket::accept(const request& r, const response_writer& w, const options& o) {
        return detail::ws_upgrade(r, w, o).wait();
    }

    async::task<expected<websocket, io::error>> websocket::async_accept(request r, response_writer w) noexcept {
        return detail::ws_upgrade(std::move(r), std::move(w), options());
    }

    async::task<expected<websocket, io::error>> websocket::async_accept(request r, response_writer w, options o) noexcept {
        return detail::ws_upgrade(std::move(r), std::move(w), std::move(o));
    }
}

namespace sgcl::inline v1::net::detail {
    // The lent message of bytes (src/net/detail/lent.h, DESIGN 827)
    async::task<expected<void, io::error>> async_lent_send(const http::websocket& w, span<const byte> data, bool secret) noexcept {
        return http::detail::ws_frame_out(http::detail::WebSocketAccess::impl(w), http::detail::WsOpcode::binary, data, true, secret);
    }
}

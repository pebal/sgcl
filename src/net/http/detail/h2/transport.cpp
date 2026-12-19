//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/transport.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/detail/scheduler_core.h>   // QuietWakes: close_now's wakes
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/h2/client_connection.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/request_check.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/http/detail/h2/transport.h>
#include <src/net/connection_state.h>
#include <src/net/http/detail/h2/wire_room.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/response_state.h>
#include <src/net/detail/lent.h>
#include <sgcl/crypto/secure_zero.h>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

namespace sgcl::inline v1::net::http::detail::h2 {
    void ClientStream::cancel_timers() noexcept {
        for (auto* t : {&deadline, &head_deadline}) {
            if (auto& x = *t) {
                x->cancelled.store(true, std::memory_order_release);
                async::detail::timer_cancelled(*x);
                x = nullptr;
            }
        }
    }

    auto ClientH2::on_response(uint32_t id, Block&& b, bool end_stream, bool informational) -> ErrorCode {
        if (informational) {
            // 100 Continue, 103 Early Hints: the final one follows; kept
            // for a request that asks (:status checked by the machine)
            auto st = _find(id);
            if (st && !b.truncated && !_fields_valid(b.fields)) {
                return _refuse_head(st, ClientStream::Fate::malformed, ErrorCode::protocol_error);   // §8.2.1: a malformed response, never accepted
            }
            if (st && ++st->interim > Max1xx) {
                // past Max1xx, as over HTTP/1.1: malformed_response, the
                // stream reset (a server streaming 1xx without end)
                return _refuse_head(st, ClientStream::Fate::malformed, ErrorCode::protocol_error);
            }
            if (st && st->wants_informational && !b.truncated) {
                int status = 0;
                http::headers fields;
                for (auto& f : HeadersAccess::fields(b.fields)) {
                    auto n = f.first.as_string_view();
                    if (n == ":status") {
                        auto v = f.second.as_string_view();
                        if (v.size() == 3 && v[0] == '1' && v[1] >= '0' && v[1] <= '9' && v[2] >= '0' && v[2] <= '9') {
                            status = 100 + (v[1] - '0') * 10 + (v[2] - '0');
                        }
                    } else if (!n.empty() && n[0] != ':') {
                        HeadersAccess::fields(fields).push_back(f);
                    }
                }
                if (status && st->informational.size() < 16) {
                    st->informational.push_back(pair<int, http::headers>(status, std::move(fields)));
                    st->headed.try_send();
                }
            }
            return ErrorCode::no_error;
        }
        auto st = _find(id);
        if (!st) {
            return ErrorCode::cancel;
        }
        if (b.truncated) {
            return _refuse_head(st, ClientStream::Fate::too_large, ErrorCode::cancel);
        }
        // §8.3.2: :status alone among the pseudo-fields, first; the
        // rest as §8.2.1 has them (a lower-case token, a value without
        // NUL, CR, LF or another control and with no space at either
        // end), none of HTTP/1.1's connection fields (§8.2.2)
        int status = 0;
        size_t regulars = 0;
        bool bad = false;
        bool regular = false;
        for (auto& f : HeadersAccess::fields(b.fields)) {
            auto n = f.first.as_string_view();
            if (n.empty()) {
                bad = true;
                break;
            }
            if (n[0] == ':') {
                if (regular || n != ":status" || status) {
                    bad = true;
                    break;
                }
                auto v = f.second.as_string_view();
                if (v.size() != 3 || v[0] < '2' || v[0] > '9' || v[1] < '0' || v[1] > '9' || v[2] < '0' || v[2] > '9') {
                    bad = true;
                    break;
                }
                status = (v[0] - '0') * 100 + (v[1] - '0') * 10 + (v[2] - '0');
                continue;
            }
            regular = true;
            ++regulars;
            if (!field_valid(n, f.second.as_string_view()) || connection_specific(n)) {
                bad = true;
                break;
            }
        }
        tracked_ptr<ResponseImpl> impl;
        if (!bad && status) {
            impl = make_tracked<ResponseImpl>();
            impl->status = status;
            impl->h2 = true;
            impl->head = b.bytes;
            auto& out = HeadersAccess::fields(impl->fields);
            out.reserve(regulars);
            for (auto& f : HeadersAccess::fields(b.fields)) {
                if (f.first.as_string_view()[0] != ':') {
                    out.push_back(f);
                }
            }
            if (HeadersAccess::find(impl->fields, "content-length")) {
                optional<uint64_t> n;
                if (!content_length(impl->fields, n)) {
                    bad = true;
                } else {
                    impl->content_length = n;
                }
            }
        }
        // a response that has no content whatever its length says (HEAD,
        // 204, 304: §8.1.1, RFC 9110 §6.4.1); any other is held to its
        // content-length: its DATA counted, the body read as one of
        // that length, and HEADERS ending the stream with a length
        // above zero malformed
        const bool bodiless = st->head_request || status == 204 || status == 304;
        if (!bad && status && !bodiless && impl->content_length) {
            st->count.declared = impl->content_length;
            bad = end_stream && *impl->content_length > 0;
        }
        if (bad || !status) {
            return _refuse_head(st, ClientStream::Fate::malformed, ErrorCode::protocol_error);
        }
        impl->body = make_tracked<Body>(tracked_ptr<StreamState>(st), 0, true, bodiless ? nullopt : impl->content_length);
        st->head = impl;
        st->fate = ClientStream::Fate::headed;
        if (end_stream) {
            _remote_end(st);
        }
        st->headed.try_send();
        return ErrorCode::no_error;
    }

    void ClientH2::on_trailers(uint32_t id, Block&& b) {
        if (auto st = _find(id)) {
            if (st->malformed) {
                return;   // reset once feed returns
            }
            if ((!st->head_request && !st->count.ended()) || (!b.truncated && !_fields_valid(b.fields))) {
                _malformed_body(st);   // the length not met by the end, or a field §8.2.1 refuses
                return;
            }
            http::headers t;
            if (!b.truncated) {
                for (auto& f : HeadersAccess::fields(b.fields)) {
                    HeadersAccess::add(t, f.first, f.second);
                }
            }
            st->end_with(std::move(t));
            st->remote_ended = true;
            _forget_if_done(st);
        }
    }

    void ClientH2::on_reset(uint32_t id, ErrorCode code) {
        if (auto st = _find(id)) {
            st->dropped = true;   // the machine gave back what the stream held: a read after this gives nothing
            st->unread_dropped = 0;   // ...the bytes a malformed body dropped among them
            _streams.erase(id);
            if (code == ErrorCode::no_error && st->remote_ended) {
                // the whole response came: the server needs no more
                // of the request (§8.1); the body stays readable
                st->window_opened();
                return;
            }
            if (st->fate == ClientStream::Fate::open) {
                st->fate = code == ErrorCode::refused_stream ? ClientStream::Fate::refused : ClientStream::Fate::reset;
            }
            if (st->expired.load()) {
                st->fate = ClientStream::Fate::timed_out;
                st->reset_by(code, timed_out_error("read"));
            } else {
                st->reset_by(code);
            }
            st->headed.try_send();
        }
    }

    void ClientH2::on_window(uint32_t id) {
        if (id == 0) {
            for (auto& [k, st] : _streams) {
                st->window_opened();
            }
        } else if (auto st = _find(id)) {
            st->window_opened();
        }
    }

    bool ClientH2::_open_secret(const tracked_ptr<ClientStream>& st, const FieldBlock& block, bool end_stream) {
        vector<byte> room;
        sgcl::detail::VectorOverwrite::resize(room, block.bound);   // every byte read is written first: the block's
        uint32_t id = 0;
        {
            std::lock_guard<std::mutex> g(_lock);
            if (_reserved) {
                --_reserved;
            }
            if (!_closed && !_drained && _m.can_open()) {
                _block.clear();
                _block.reserve(block.bound);
                _m.encoder().begin_block(_block);
                block.encode(_m.encoder(), _block);
                const size_t n = _block.size();
                if (n <= room.size()) {
                    sgcl::detail::copy_bytes(room.data(), _block.data(), n);
                    crypto::detail::secure_zero(_block.data(), n);
                    id = _m.open_stream_in_place(slice<const byte>(room.as_slice()).first(n), end_stream);
                } else {
                    assert(false && "a field block past its bound (RequestBlock's)");
                    id = _m.open_stream(reinterpret_cast<const uint8_t*>(_block.data()), n, end_stream);
                    crypto::detail::secure_zero(_block.data(), n);
                }
                give_back_room(_block);
            }
            if (id) {
                st->id = id;
                st->sent_all = end_stream;
                _streams.insert_or_assign(id, st);
                _last_active = client_clock_ns();
            }
        }
        if (!id) {
            crypto::detail::secure_zero(room.data(), room.size());   // a block encoded and not sent: none; the room's bytes are the encoding's or unwritten
        }
        _kick();
        return id != 0;
    }

    void ClientH2::_zero_secret_pieces(vector<ClientConnection<ClientH2>::OutPiece>& pieces) noexcept {
        for (auto& q : pieces) {
            if (q.secret) {
                crypto::detail::secure_zero(const_cast<byte*>(q.piece.data()), q.piece.size());   // the room is the transport's own (_open_secret), never const
            }
        }
    }

    void ClientH2::_gather() noexcept {
        const byte* bytes = reinterpret_cast<const byte*>(_send.data());
        size_t at = 0;
        for (auto& q : _send_pieces) {
            if (q.at > at) {
                _parts.push_back(net::detail::WritePart(span<const byte>(bytes + at, q.at - at)));
            }
            _parts.push_back(q.piece);
            at = q.at;
        }
        if (_send.size() > at) {
            _parts.push_back(net::detail::WritePart(span<const byte>(bytes + at, _send.size() - at)));
        }
    }

    auto ClientH2::_refuse_head(const tracked_ptr<ClientStream>& st, ClientStream::Fate fate, ErrorCode code) -> ErrorCode {
        st->fate = fate;
        st->dropped = true;
        _streams.erase(st->id);
        st->reset_by(code);
        st->headed.try_send();
        return code;
    }

    void ClientH2::_expire_head(void* p) {
        auto st = static_cast<ClientStream*>(p);
        auto* h = static_cast<ClientH2*>(st->owner.get());
        {
            std::lock_guard<std::mutex> g(h->_lock);
            if (st->fate != ClientStream::Fate::open) {
                return;
            }
        }
        st->expired.store(true);
        st->owner->reset(st->id, ErrorCode::cancel);
    }

    bool ClientH2::_tick(const weak_ptr<ClientH2>& weak) {
        tracked_ptr<ClientH2> h = weak.lock();
        if (!h || h->_pump_done.is_set()) {
            return false;
        }
        bool failed = false;
        bool idle = false;
        {
            std::lock_guard<std::mutex> g(h->_lock);
            if (h->_closed) {
                return false;
            }
            failed = !h->_m.tick(client_clock_ns());
            idle = h->_idle_timeout > duration::zero() && h->_streams.empty() && h->_reserved == 0
                && client_clock_ns() - h->_last_active > std::chrono::nanoseconds(h->_idle_timeout).count();
        }
        if (idle) {
            h->close_if_idle();
            return false;
        }
        h->_kick();
        return !failed;   // failed: GOAWAY is in the output; the server's close ends the reader
    }

    bool ClientH2::_sleeping(const weak_ptr<ClientH2>& weak, const async::event& sleep) noexcept {
        tracked_ptr<ClientH2> h = weak.lock();
        if (!h) {
            return false;
        }
        std::lock_guard<std::mutex> g(h->_lock);
        if (h->_closed) {
            return false;
        }
        h->_sleep = sleep;
        return true;
    }

    void ClientH2::close_now() noexcept {
        async::detail::QuietWakes quiet;   // its wakes start no worker: none refused in a noexcept function, none left undone in the loop (DESIGN 1347, O6)
        optional<async::event> sleeping;
        {
            std::lock_guard<std::mutex> g(_lock);
            if (!_closed) {
                _m.goaway(ErrorCode::no_error);
            }
            _closed = true;   // before the pump sees the GOAWAY: it closes the writing side after it; no reserve, no open
            for (auto& [k, st] : _streams) {
                if (st->fate == ClientStream::Fate::open) {
                    st->fate = ClientStream::Fate::closed;
                }
                st->reset_by(ErrorCode::cancel, io::error(io::errc::closed, "read", "HTTP/2 connection"));
                st->headed.try_send();
            }
            _streams.clear();
            _reserved = 0;
            sleeping.swap(_sleep);
        }
        _c.set_deadline(sgcl::clock::now());   // the reader's wait woken to its end; the pump's write of what the socket does not take at once ends
        _kick();
        _leave(false);
        if (sleeping) {
            sleeping->set();
        }
    }

    constinit std::atomic<void (*)(const Wire&)> read_room_test_hook = {nullptr};

    auto ClientH2::_read(tracked_ptr<h2::ClientH2> h) noexcept -> async::task<> {
        tracked_ptr wire = make_tracked<Wire>(h->_c);   // io's block, grown to a frame larger than it (wire_room.h)
        for (;;) {
            room_for_frame(*wire);
            auto r = co_await wire->fill();
            if (!r || *r == 0) {
                break;
            }
            expected<size_t, Error> fed = size_t(0);
            bool wiping = false;
            {
                std::lock_guard<std::mutex> g(h->_lock);
                // a secret body's stream opened: its open set the mark
                // before its HEADERS went and took this lock after, so any
                // feed with a frame of it sees the mark (DESIGN 1608)
                wiping = h->wipes.load(std::memory_order_relaxed);
                auto v = wire->view();
                fed = h->_m.feed(reinterpret_cast<const uint8_t*>(v.data()), v.size(), client_clock_ns());
                h->_last_active = client_clock_ns();
                // what the events left for the machine, in the same hold
                // of the lock: the malformed bodies' resets, then HEAD's
                // bytes given back on their streams (a stream the machine
                // let go meanwhile had them given back with it)
                for (auto& st : h->_malformed) {
                    h->_streams.erase(st->id);
                    if (st->dropped) {
                        // reset in the same feed (the peer's RST_STREAM read with
                        // the DATA that broke the length, the machine's own stream
                        // error): what it held went back then
                    } else if (h->_m.reset(st->id, ErrorCode::protocol_error)) {
                        st->dropped = true;   // the machine gave back what the stream held
                    } else if (st->unread_dropped) {
                        h->_m.consumed(st->id, st->unread_dropped);   // gone from it (both sides ended): the bytes dropped unread given back here
                    }
                    st->unread_dropped = 0;
                }
                h->_malformed.clear();
                for (auto& st : h->_head_later) {
                    if (!st->dropped && st->head_later) {
                        h->_m.consumed(st->id, st->head_later);
                    }
                    st->head_later = 0;
                }
                h->_head_later.clear();
            }
            if (wiping) [[unlikely]] {
                wire->wipe = true;   // for the connection's life: a late frame of a stream let go is zeroed too
            }
            if (fed) {
                if (wire->wipe) [[unlikely]] {
                    wire->consume_wiping(*fed);   // every frame the machine consumed, whatever stream it was of (DESIGN 1608)
                } else {
                    wire->consume(*fed);
                }
            }
            if (auto look = read_room_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                look(*wire);
            }
            bool going = false;
            {
                std::lock_guard<std::mutex> g(h->_lock);
                going = h->_going_away && !h->_left;
            }
            if (going) {
                // no new stream here: the pool forgets it, its streams go on
                function<void()> f;
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    h->_left = true;
                    f = std::move(h->_on_closed);
                    h->_on_closed = {};
                }
                if (f) {
                    f();
                }
            }
            h->_kick();
            if (!fed) {
                break;
            }
            bool finished = false;
            bool idle = false;
            {
                std::lock_guard<std::mutex> g(h->_lock);
                finished = h->_going_away && h->_streams.empty();
                idle = h->_streams.empty();
            }
            if (finished) {
                break;
            }
            if (idle) {
                room_at_rest(*wire);   // no stream: a large frame's room given back
            }
        }
        wire->let_go_room();   // the reader done: a frame's room past io's block not left to the sweep (DESIGN 1388)
        h->_leave(true);
        h->_wake.close();
        co_await h->_pump_done;
        // the reader and the writer done: the counted room the connection
        // gathered (a field block a server left unended, the output's, the
        // encoder's block, the decoder's scratch) given back now, not with
        // its state at the sweep, as the server's connection does at its end
        // (DESIGN 1388, 1412). The pump zeroed the secret pieces it took
        {
            std::lock_guard<std::mutex> g(h->_lock);
            h->_m.let_go_room();
            Bytes().swap(h->_block);
            Bytes().swap(h->_send);
        }
        (void)h->_c.close();
    }

    auto ClientH2::_pump(tracked_ptr<h2::ClientH2> h) noexcept -> async::task<> {
        bool open = true;
        while (open) {
            open = co_await h->_wake.receive();
            for (;;) {
                bool closing = false;
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    h->_m.take_output(h->_send, h->_send_pieces);
                    closing = h->_closed && h->_streams.empty();
                }
                if (h->_send.empty()) {
                    if (closing && !h->_write_closed) {
                        h->_write_closed = true;
                        (void)co_await h->_c.async_close_write();   // after our GOAWAY: the server closes, the reader ends
                    }
                    break;
                }
                expected<size_t, io::error> r;
                if (h->_send_pieces.empty()) {
                    r = co_await net::detail::async_lent_write(h->_c, span<const byte>(reinterpret_cast<const byte*>(h->_send.data()), h->_send.size()));
                } else {
                    h->_gather();
                    auto s = net::detail::ConnectionAccess::impl(h->_c).start_write_parts(h->_parts);
                    if (s.rest) {
                        r = co_await std::move(*s.rest);
                    } else {
                        r = std::move(s.done);
                    }
                    h->_parts.clear();
                    give_back_room(h->_parts, PartsKeep);
                    _zero_secret_pieces(h->_send_pieces);   // a credential's block, written or not: done with
                    h->_send_pieces.clear();
                }
                if (!r) {
                    (void)h->_c.close();   // the reader wakes and ends the streams
                    open = false;
                    break;
                }
            }
        }
        {
            // what was queued and never taken (the connection ended first):
            // a credential's block among it zeroed now, not when collected
            // (DESIGN 1033): the reader may close the connection later
            // (_closed comes with its _leave); _drained, set with the last
            // take, keeps every open after it from queueing a block nobody takes
            std::lock_guard<std::mutex> g(h->_lock);
            h->_m.take_output(h->_send, h->_send_pieces);
            h->_drained = true;
        }
        _zero_secret_pieces(h->_send_pieces);
        h->_send_pieces.clear();
        h->_send.clear();
        if (auto hook = pump_drained_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook(*h);
        }
        h->_pump_done.set();
    }

    constinit std::atomic<void (*)(ClientH2&)> pump_drained_test_hook = {nullptr};
}

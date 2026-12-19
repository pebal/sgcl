//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/http/detail/h2/serve.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/status.h>
#include <sgcl/net/url.h>
#include <src/net/detail/write_part.h>
#include <src/net/http/detail/chunks.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/request_check.h>
#include <src/net/http/detail/h2/serve.h>
#include <src/net/connection_state.h>
#include <src/net/detail/deadline.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/http/detail/h2/wire_room.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/http/detail/server_state_state.h>
#include <src/net/http/detail/wire.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>
#include <src/net/http/response_writer_state.h>
#include <src/net/detail/lent.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http::detail::h2 {
    constinit std::atomic<size_t> stream_table_high{0};

    constinit std::atomic<size_t> output_high{0};

    auto ServerH2::on_request(uint32_t id, Block&& b, bool end_stream, bool start) noexcept -> ErrorCode {
        // §8.3.1, §8.2, §8.1.1: a malformed request is the stream's
        // PROTOCOL_ERROR (request_check.h)
        RequestHead head;
        if (auto e = check_request(b.fields, end_stream, head); e != ErrorCode::no_error) {
            return e;
        }
        const RequestField* method = head.method;
        const RequestField* authority = head.authority;
        const RequestField* path = head.path;
        tracked_ptr req = make_tracked<RequestImpl>();
        req->h2 = true;
        req->received = sgcl::clock::now();
        req->head = b.bytes;
        req->method = method_name(method->second.as_string_view());
        if (path) {
            req->target = path->second;
        }
        if (authority) {
            req->host = authority->second;
        }
        // the block's fields become the request's: the pseudo-fields,
        // first of them all (check_request, §8.3), moved out in place,
        // no second list (method, path and authority read above: the
        // pointers into the list are not used past here)
        auto& fields = HeadersAccess::fields(b.fields);
        fields.erase(fields.begin(), fields.begin() + (fields.size() - head.regulars));
        req->fields = std::move(b.fields);
        auto& out = HeadersAccess::fields(req->fields);
        if (!authority) {
            for (auto& f : out) {
                if (f.first.as_string_view() == "host") {
                    req->host = f.second;
                    break;
                }
            }
        }
        req->content_length = head.content_length;
        req->remote = _remote;
        req->conn = _c;
        req->stop = _node->stop.token();
        tracked_ptr st = make_tracked<ServerStream>(id, tracked_ptr<StreamOwner>(this));
        st->req = req;
        st->count.declared = req->content_length;
        if (!end_stream) {
            req->body = make_tracked<Body>(tracked_ptr<StreamState>(st), _cfg->max_body_bytes, false, req->content_length);
            st->small_body = req->content_length && *req->content_length <= SmallBody && !HeadersAccess::count(req->fields, "expect");
        }
        // the server's read_timeout and write_timeout, per stream, from
        // its head (Go's ReadTimeout and WriteTimeout in HTTP/2); zero is
        // none, duration::max() a point never reached (saturated)
        const int64_t now = now_ns();
        if (!end_stream && _cfg->read_timeout > duration::zero()) {
            st->read_by = net::detail::deadline_after(now, _cfg->read_timeout);
        }
        if (_cfg->write_timeout > duration::zero()) {
            st->write_by = net::detail::deadline_after(now, _cfg->write_timeout);
        }
        _streams.insert_or_assign(id, st);
        if (start) {
            _turn(*st);
        }
        return ErrorCode::no_error;
    }

    void ServerH2::on_trailers(uint32_t id, Block&& b) {
        if (auto st = _find(id)) {
            if (!st->count.ended() || check_trailers(b.fields) != ErrorCode::no_error) {
                _malformed.push_back(id);
                return;
            }
            http::headers t;
            for (auto& f : HeadersAccess::fields(b.fields)) {
                if (f.first.as_string_view()[0] != ':') {
                    HeadersAccess::add(t, f.first, f.second);
                }
            }
            st->read_by = 0;
            st->end_with(std::move(t));
            _body_came(*st);
        }
    }

    void ServerH2::on_data(uint32_t id, const uint8_t* p, size_t n, bool end_stream) {
        if (auto st = _find(id)) {
            // §8.1.1: DATA past the content-length, or an end short of
            // it, is a malformed request: the stream's PROTOCOL_ERROR,
            // given after feed returns (an event does not call the machine)
            if (!st->count.data(n, end_stream)) {
                st->unread_dropped += n;   // never added to the stream: given back with it (_let_go)
                _malformed.push_back(id);
                return;
            }
            if (end_stream) {
                st->read_by = 0;
            }
            st->add(p, n, end_stream);
            if (n || end_stream) {
                _body_came(*st);
            }
        }
    }

    void ServerH2::_idle_if_empty() noexcept {
        if (_streams.empty()) {
            _node->state.store(ServerConn::idle);
            _idle_until = deadline_after(_cfg->idle_timeout);
            _c.set_read_deadline(_idle_until);
        }
    }

    void ServerH2::on_window(uint32_t id) {
        if (id == 0) {
            for (auto& [k, st] : _streams) {
                st->window_opened();
            }
        } else if (auto st = _find(id)) {
            st->window_opened();
        }
    }

    io::error ended_error(const char* op, const EndReason& why) noexcept {
        if (why.cause == EndCause::closed) {
            return io::error(io::errc::closed, op, "HTTP/2 stream");
        }
        if (why.cause == EndCause::written && why.written) {
            return *why.written;
        }
        return stream_reset_error(op, ErrorCode::cancel);
    }

    auto ServerH2::_end_reason() const noexcept -> EndReason {
        EndReason r;
        if (_closing) {
            r.cause = _end_cause;
        } else if (_s->closed.load() || _node->state.load() == ServerConn::closed) {
            r.cause = EndCause::closed;
        } else if (_written) {
            r.cause = EndCause::written;
        }
        if (r.cause == EndCause::written) {
            r.written = _written;
        }
        return r;
    }

    auto ServerH2::send_now(uint32_t id, const FieldBlock* block, bool headers_end, const BodyBuffer* data, bool end_stream) -> expected<size_t, io::error> {
        size_t taken = 0;
        bool dead = false;
        bool ended = false;
        EndReason why;
        {
            std::lock_guard<std::mutex> g(_lock);
            // not once the connection has ended (_closing): its streams are
            // reset for their handlers while the machine still has them
            // open, and nothing would write what is queued (the end of
            // serve; DESIGN 1620)
            if (_closing || _m.failed() || !_m.sendable(id)) {
                dead = true;
                ended = _closing;
                if (ended) {
                    why = _end_reason();
                }
            } else {
                if (block) {
                    // encoded only when it will go (RFC 7541 §2.2)
                    _block.clear();
                    _m.encoder().begin_block(_block);
                    block->encode(_m.encoder(), _block);
                    dead = !_m.send_headers(id, reinterpret_cast<const uint8_t*>(_block.data()), _block.size(), headers_end);
                    give_back_room(_block);
                }
                if (!dead && !(block && headers_end)) {
                    const size_t total = data ? data->size() : 0;
                    bool full = true;
                    if (data) {
                        // the bytes inside the buffer copied (they are
                        // the writer's), its blocks' in place (retire);
                        // no further than the output's mark: the rest is
                        // the writer's send_data, which waits for it
                        const size_t pending = _m.pending_output() + _in_flight;
                        size_t room = pending < OutputHighWater ? OutputHighWater - pending : 0;
                        auto small = data->small();
                        if (!small.empty()) {
                            const size_t k = std::min(small.size(), room);
                            const bool last = k == total;
                            taken = k ? _m.send_data(id, reinterpret_cast<const uint8_t*>(small.data()), k, end_stream && last) : 0;
                            room -= taken;
                            full = taken == small.size();
                        }
                        data->chunks().each([&](const slice<const byte>& s) {
                            if (!full) {
                                return;
                            }
                            const size_t want = std::min(s.size(), room);
                            const bool last = taken + want == total;
                            const size_t k = want ? _send_block_now(id, s.first(want), end_stream && last) : 0;
                            taken += k;
                            room -= k;
                            full = k == s.size();
                        });
                    }
                    if (total == 0 && end_stream) {
                        _m.send_data(id, nullptr, 0, true);
                    }
                }
                _measure();
            }
        }
        _kick();
        if (dead) {
            return unexpected(ended ? ended_error("write", why) : stream_reset_error("write", ErrorCode::cancel));
        }
        return taken;
    }

    void ServerH2::retire(BodyBuffer& body) {
        tracked_ptr<ByteChunk> first;
        tracked_ptr<ByteChunk> last;
        body.detach(first, last);
        if (!first) {
            return;
        }
        {
            std::lock_guard<std::mutex> g(_lock);
            if (_retired_last) {
                _retired_last->next = std::move(first);
            } else {
                _retired = std::move(first);
            }
            _retired_last = std::move(last);
        }
        _kick();
    }

    auto ServerH2::_send_data(tracked_ptr<h2::ServerH2> h, uint32_t id, span<const byte> data, tracked_ptr<const void> keep, bool end_stream, bool in_place) noexcept -> async::task<expected<void, io::error>> {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
        size_t at = 0;
        for (;;) {
            tracked_ptr<ServerStream> st;
            bool done = false;
            bool dead = false;
            bool ended = false;    // the connection's end (_closing)
            EndReason why;         // ...and why (_end_reason)
            bool window = false;   // stopped by the window
            bool mark = false;     // stopped by the output's mark
            uint64_t pokes = 0;    // the backlog's pokes when the stream was looked at (a reset after it ends the wait)
            {
                std::lock_guard<std::mutex> g(h->_lock);
                pokes = h->_backlog.pokes();
                st = h->_find(id);
                if (h->_closing || !st || st->was_reset() || h->_m.failed() || !h->_m.sendable(id)) {
                    dead = true;
                    ended = h->_closing;
                    if (ended) {
                        why = h->_end_reason();
                    }
                } else {
                    const size_t pending = h->_m.pending_output() + h->_in_flight;
                    const size_t room = pending < OutputHighWater ? OutputHighWater - pending : 0;
                    const size_t left = data.size() - at;
                    const size_t k = left < room ? left : room;
                    const bool last = k == left;
                    mark = k < left;
                    if (k || left == 0) {
                        size_t taken;
                        if (in_place) {
                            taken = h->_send_block_now(id, slice<const byte>(keep, data.data() + at, k), end_stream && last);   // a slice of the block's owner
                        } else {
                            taken = h->_m.send_data(id, p + at, k, end_stream && last);
                        }
                        at += taken;
                        window = taken < k;
                    }
                    h->_measure();
                    done = at == data.size() && (!end_stream || !h->_m.sendable(id));
                }
            }
            h->_kick();
            if (dead) {
                co_return unexpected(ended ? ended_error("write", why) : stream_reset_error("write", ErrorCode::cancel));
            }
            if (done) {
                co_return expected<void, io::error>();
            }
            if (window) {
                co_await st->writable.receive();
            } else if (mark && !co_await h->_backlog.wait(pokes)) {
                // the backlog closed: the writer gone after a write that
                // failed, or the end of the connection, which closes it
                // too; the reason as it stands under the lock
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    why = h->_end_reason();
                }
                co_return unexpected(ended_error("write", why));
            }
        }
    }

    auto ServerH2::serve(tracked_ptr<h2::ServerH2> h, tracked_ptr<Wire> wire) noexcept -> async::task<> {
        auto& c = h->_c;
        {
            std::lock_guard<std::mutex> g(h->_lock);
            h->_m.start(now_ns());
        }
        h->_kick();
        async::go(_pump(h));
        async::go(_ticker(weak_ptr<ServerH2>(h), _tick_period(*h->_cfg)));
        for (;;) {
            if (wire->buffered()) {
                expected<size_t, Error> r = size_t(0);
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    auto v = wire->view();
                    r = h->_m.feed(reinterpret_cast<const uint8_t*>(v.data()), v.size(), now_ns());
                    for (uint32_t id : h->_malformed) {
                        auto st = h->_find(id);
                        if (st) {
                            st->unread_dropped += st->reset_by(ErrorCode::protocol_error);
                            h->_forget_unstarted(*st);   // its handler not started: never started, its place given back
                            h->_backlog.poke();
                        }
                        h->_let_go(st, id, ErrorCode::protocol_error);
                    }
                    h->_malformed.clear();
                    // streams, before any of their handlers starts: the
                    // connection active (a reset in this feed, or the last
                    // handler's end before it, may have marked it idle), so
                    // that shutdown does not close it under a handler; one
                    // shutdown took already starts none (_closing) and ends
                    if (!h->_streams.empty()) {
                        int was = ServerConn::idle;
                        if (!h->_node->state.compare_exchange_strong(was, ServerConn::active) && was == ServerConn::closed) {
                            h->_closing = true;
                            h->_end_cause = EndCause::closed;   // shutdown took it: the server closes it
                        }
                    }
                    h->_measure();
                }
                if (r) {
                    wire->consume(*r);
                }
                h->_start_waiting();
                h->_kick();
                bool closing = false;
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    closing = h->_closing;
                }
                if (!r || closing) {
                    break;
                }
            }
            bool idle = false;
            bool taken = false;
            {
                std::lock_guard<std::mutex> g(h->_lock);
                if (h->_m.finished()) {
                    break;
                }
                idle = h->_streams.empty();
                if (idle && h->_s->shutting_down.load()) {
                    h->_m.goaway(ErrorCode::no_error);
                } else if (idle) {
                    // under the lock, as _release arms it: a stream's end
                    // between the two would otherwise be undone here. The
                    // deadline counts from the moment the connection had no
                    // stream (its first idle pass, or _idle_if_empty), never
                    // again from a frame: a peer's PINGs do not hold a
                    // connection without streams open
                    h->_node->state.store(ServerConn::idle);
                    if (h->_idle_until == time_point()) {
                        h->_idle_until = deadline_after(h->_cfg->idle_timeout);
                    }
                    c.set_read_deadline(h->_idle_until);
                } else {
                    h->_idle_until = time_point();
                    // streams again (a reset in the same feed may have
                    // marked it idle before a new request came): active,
                    // so that shutdown does not take it under a handler,
                    // unless shutdown took it already
                    int was = ServerConn::idle;
                    taken = !h->_node->state.compare_exchange_strong(was, ServerConn::active) && was == ServerConn::closed;
                    c.set_read_deadline(time_point());
                }
            }
            if (taken) {
                break;
            }
            if (idle && h->_s->shutting_down.load()) {
                h->_kick();
                break;
            }
            // the read buffer: back to io's block without streams, a
            // frame's room when one larger than it is at its front
            if (idle) {
                room_at_rest(*wire);
            }
            room_for_frame(*wire);
            // wire->fill() in this frame (Wire::try_fill, as HTTP/1.1's
            // loop): a TLS connection gives its record block back to the
            // worker that took it before the wait, not to the one that
            // resumes (DESIGN 277: no system allocation per request)
            expected<size_t, io::error> r = size_t(0);
            for (;;) {
                auto step = wire->try_fill();
                if (step.done) {
                    r = std::move(step.result);
                    break;
                }
                if (step.slow) {
                    r = co_await wire->fill();
                    break;
                }
                room_at_rest(*wire);   // nothing to read: the reader sleeps, a large frame's room given back first
                if (auto ready = co_await step.ready; !ready) {
                    r = fail(ready);
                    break;
                }
            }
            if (!r || *r == 0) {
                break;
            }
            // bytes: active again, unless shutdown took the connection
            // while idle (its streams all released while the reader waited)
            int expected = ServerConn::idle;
            if (!h->_node->state.compare_exchange_strong(expected, ServerConn::active) && expected == ServerConn::closed) {
                break;
            }
        }
        // the end: every stream still open reset for its handler, the
        // handlers awaited, what is left to send sent. _closing makes every
        // later write of a handler fail at once (send_now, send_headers,
        // _send_data): the machine still has the streams open, and a
        // handler's writes it took would pile up in an output the writer
        // no longer writes once the connection is closed, up to its mark
        // (DESIGN 1620). Why, decided once here (ended_error): io::errc::
        // closed where the server closed the connection, told by its own act
        // (close() stores closed before it closes the connections, shutdown
        // takes the node), never by the connection's state, which the
        // writer's failed write sets as well; that write's error where it
        // failed (the client gone, write_idle_timeout); the stream's reset
        // where the client ended the connection
        const bool by_server = h->_s->closed.load() || h->_node->state.load() == ServerConn::closed;
        optional<io::error> closed_why;
        if (by_server) {
            closed_why = ended_error("read", EndReason{EndCause::closed, {}});   // made before the lock (RULES 3.8)
        }
        {
            std::lock_guard<std::mutex> g(h->_lock);
            if (!h->_closing) {
                h->_end_cause = by_server ? EndCause::closed : h->_written ? EndCause::written : EndCause::reset;
            }
            h->_closing = true;
            optional<io::error> why;   // none: the reset's own error (ECONNRESET)
            if (h->_end_cause == EndCause::closed) {
                why = closed_why;
            } else if (h->_end_cause == EndCause::written) {
                why = h->_written;
            }
            for (auto& [k, st] : h->_streams) {
                st->reset_by(ErrorCode::cancel, why);
            }
        }
        h->_node->stop.request_stop();   // the requests' stop(): the connection is gone (a reverse proxy cancels its backend's request)
        h->_backlog.close();             // a handler waiting for the output to go down ends (its stream is reset)
        h->_start_waiting();             // the requests held at the mark given back (closing: none started)
        co_await h->_handlers;
        h->_wake.close();
        co_await h->_pump_done;
        // the handlers and the writer done: the plain room the connection
        // gathered (a field block a peer left unended, the output's, the
        // encoder's block) given back now, not with its state at the sweep,
        // which the collector's trigger would not hasten (DESIGN 1388)
        {
            std::lock_guard<std::mutex> g(h->_lock);
            h->_m.let_go_room();
            Bytes().swap(h->_block);
            Bytes().swap(h->_send);
            decltype(h->_malformed)().swap(h->_malformed);
        }
    }

    void ServerH2::_gather() noexcept {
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

    void ServerH2::_start_waiting() {
        const bool gone = _backlog.closed();
        if (!gone && _backlog.over()) {
            _held.store(true, std::memory_order_seq_cst);
            return;
        }
        for (;;) {
            tracked_ptr<ServerStream> st;
            {
                std::lock_guard<std::mutex> g(_lock);
                while (!_to_start.empty() && !st) {
                    const uint32_t id = _to_start.front();
                    st = _find(id);
                    if (st && !_closing && !gone && _backlog.over()) {
                        _held.store(true, std::memory_order_seq_cst);   // left in the queue: the writer starts it below the mark
                        return;
                    }
                    _to_start.pop_front();
                    if (!st || _closing || gone) {
                        // reset before its handler started, the end, or
                        // the writer gone: the place the machine gave it
                        // goes back
                        st = tracked_ptr<ServerStream>();
                        _streams.erase(id);
                        _m.release(id);
                    }
                }
                if (!st) {
                    return;
                }
                st->started = true;
                _handlers.add();
            }
            async::go(_run(tracked_ptr<ServerH2>(this), st));
        }
    }

    void ServerH2::_release(uint32_t id) {
        {
            std::lock_guard<std::mutex> g(_lock);
            _streams.erase(id);
            _m.release(id);
            _idle_if_empty();
            if (_s->shutting_down.load()) {
                _m.goaway(ErrorCode::no_error);
            }
        }
        _start_waiting();
        _kick();
    }

    auto ServerH2::_run(tracked_ptr<h2::ServerH2> h, tracked_ptr<ServerStream> st) noexcept -> async::task<> {
        const auto start = sgcl::clock::now();
        tracked_ptr<RequestImpl> req = st->req;
        tracked_ptr w = make_tracked<WriterImpl>();
        w->h2 = tracked_ptr<StreamState>(st);
        w->request = req;
        std::string_view method = req->method.as_string_view();
        w->head_request = method == "HEAD";
        auto r = RequestAccess::make(req);
        auto writer = WriterAccess::make(w);
        std::string_view host_text = req->host.empty() ? std::string_view() : req->host.as_string_view();
        std::string_view target = req->target.empty() ? std::string_view() : req->target.as_string_view();
        string route_path;
        std::string_view path;
        bool refused = false;
        if (method == "CONNECT") {
            writer.error(status::method_not_allowed);   // not in v1 (sketch-http2.md, 12)
            refused = true;
        } else if (auto fast = net::detail::origin_form_path(host_text.empty() ? std::string_view("localhost") : host_text, target)) {
            path = *fast;
            req->url_later = true;
        } else if (!target.empty() && (target.front() == '/' || target == "*")) {
            if (auto u = net::url::parse(string::concat("http://", host_text.empty() ? std::string_view("localhost") : host_text,
                                                        target == "*" ? std::string_view("/") : target))) {
                req->url = std::move(*u);
                route_path = req->url->path();
                path = route_path.as_string_view();
            } else {
                writer.error(status::bad_request);
                refused = true;
            }
        } else {
            writer.error(status::bad_request);
            refused = true;
        }
        if (!refused && req->content_length && h->_cfg->max_body_bytes && *req->content_length > h->_cfg->max_body_bytes) {
            writer.error(status::content_too_large);
            refused = true;
        }
        if (!refused) {
            if (h->_cfg->observe) [[unlikely]] {
                h->_cfg->observe(r);
            }
            try {
                if (auto t = run_request(*h->_cfg, *h->_s, req, r, writer, method, req->host, route_path.empty() ? slice_in(req->target, path) : route_path.as_slice())) {
                    co_await *t;
                }
            } catch (const std::exception& e) {
                handler_threw(*h->_cfg, *req, *w, writer, e.what());
            } catch (...) {
                handler_threw(*h->_cfg, *req, *w, writer, nullptr);
            }
        }
        auto& body = req->body;
        if (body && body->failed() && !w->head_sent && !w->touched) {
            writer.error(body_failure_status(*body));
        }
        if (!w->head_sent) {
            if (auto e = invalid_field(w->fields)) {
                h->_cfg->report(string("a handler of ") + req->method + " " + string(req->target) + " wrote " + *e);
                w->failed.reset();
                w->fields = http::headers();
                writer.error(status::internal_server_error);
            } else if (w->failed) {
                // a file of the body that could not be read, nothing sent yet
                h->_cfg->report(string("a handler of ") + req->method + " " + string(req->target) + " wrote a file that failed: " + w->failed->message());
                w->failed.reset();
                w->fields = http::headers();
                writer.error(status::internal_server_error);
            }
        }
        // the rest of the response: at once when the windows take it
        // (one step of the connection, no frame), a task only for what
        // waits for window (as HTTP/1.1's finish_start)
        uint64_t body_bytes = w->body_bytes();   // before the finish gives the blocks back
        expected<void, io::error> sent;
        if (auto rest = w->finish_start(sent)) {
            sent = co_await *rest;
        }
        if (w->aborted && w->head_sent) [[unlikely]] {
            // broken off at the finish (a body not its content-length): the
            // rest buffered was dropped unsent (_broken_off emptied the
            // buffer), so the access log and the hooks count what the
            // flushes handed on alone
            body_bytes = w->body_bytes();
        }
        log_access(*h->_cfg, *req, *w, body_bytes, path, "HTTP/2.0", start);   // and the end hooks
        // a request whose body did not end: RST_STREAM NO_ERROR after a
        // whole response (§8.1), CANCEL after a broken one; a response the
        // server broke off after its head (a handler that threw, a body
        // short of its content-length, a proxy's backend failed half-way)
        // INTERNAL_ERROR (§7), never END_STREAM
        const ErrorCode broken = w->aborted && w->head_sent ? ErrorCode::internal_error : ErrorCode::cancel;
        if (body && !body->done()) {
            h->reset(st->id, sent ? ErrorCode::no_error : broken);
        } else if (!sent) {
            h->reset(st->id, broken);
        }
        h->_release(st->id);
        h->_handlers.done();
    }

    auto ServerH2::_pump(tracked_ptr<h2::ServerH2> h) noexcept -> async::task<> {
        bool open = true;
        while (open) {
            open = co_await h->_wake.receive();
            for (;;) {
                bool finished = false;
                tracked_ptr<ByteChunk> giving;
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    // the write before this one is done: what is in hand now is this take
                    h->_in_flight = h->_m.pending_output();
                    h->_m.take_output(h->_send, h->_send_pieces);
                    h->_measure();
                    giving = std::move(h->_retired);
                    h->_retired = tracked_ptr<ByteChunk>();
                    h->_retired_last = tracked_ptr<ByteChunk>();
                    finished = h->_m.finished();
                }
                if (h->_held.load(std::memory_order_seq_cst) && !h->_backlog.over()) {
                    h->_held.store(false, std::memory_order_seq_cst);
                    h->_start_waiting();   // the requests held at the mark
                }
                if (!h->_send.empty()) {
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
                        h->_send_pieces.clear();
                    }
                    ByteChunks::give_back(std::move(giving));
                    if (!r) {
                        {
                            // its error, the streams' once the end comes
                            // (the client gone, write_idle_timeout)
                            std::lock_guard<std::mutex> g(h->_lock);
                            h->_written = r.error();
                        }
                        (void)h->_c.close();
                        open = false;
                        break;
                    }
                    continue;
                }
                ByteChunks::give_back(std::move(giving));
                if (finished) {
                    (void)co_await h->_c.async_close_write();   // TLS writes its close_notify: awaited (DESIGN 1234)
                }
                break;
            }
        }
        {
            std::lock_guard<std::mutex> g(h->_lock);
            h->_in_flight = 0;
        }
        h->_backlog.close();   // nothing will be written any more: whoever waits for the backlog stops
        h->_pump_done.set();
    }

    bool ServerH2::_tick(const weak_ptr<ServerH2>& weak) {
        tracked_ptr<ServerH2> h = weak.lock();
        if (!h || h->_pump_done.is_set()) {
            return false;
        }
        bool failed = false;
        {
            std::lock_guard<std::mutex> g(h->_lock);
            if (h->_closing) {
                return false;
            }
            const int64_t now = now_ns();
            failed = !h->_m.tick(now);
            const int64_t idle = h->_cfg->body_idle_timeout > duration::zero() ? h->_cfg->body_idle_timeout.nanoseconds() : 0;
            uint32_t late[32];
            ErrorCode why[32];
            bool timed_out[32] = {};
            size_t k = 0;
            for (auto& [id, st] : h->_streams) {
                if (k == std::size(late)) {
                    break;   // the rest on the next tick
                }
                const int64_t waiting = idle ? st->read_waiting_since() : 0;
                if (st->read_by && now > st->read_by) {
                    st->read_by = 0;
                    late[k] = id;
                    why[k++] = ErrorCode::cancel;
                } else if (waiting && now - waiting > idle) {
                    // the handler waited body_idle_timeout in a read
                    // with nothing come: its read fails ETIMEDOUT
                    late[k] = id;
                    timed_out[k] = true;
                    why[k++] = ErrorCode::cancel;
                } else if (st->write_by && now > st->write_by) {
                    st->write_by = 0;
                    late[k] = id;
                    why[k++] = ErrorCode::internal_error;
                }
            }
            for (size_t i = 0; i < k && !failed; ++i) {
                auto st = h->_find(late[i]);
                if (st) {
                    optional<io::error> error;
                    if (timed_out[i]) {
                        error = io::error(std::make_error_code(std::errc::timed_out), "read", "HTTP/2 stream body");
                    }
                    st->unread_dropped += st->reset_by(why[i], std::move(error));
                    h->_backlog.poke();   // a handler waiting for the output (a peer that does not read) ends at its write_timeout
                    h->_forget_unstarted(*st);   // its handler not started: never started, its place given back
                }
                h->_let_go(st, late[i], why[i]);
            }
        }
        h->_start_waiting();
        h->_kick();
        return !failed;   // failed: GOAWAY is in the output; the peer's close ends the reader
    }

    int64_t ServerH2::_tick_period(const detail::ServerSettings& cfg) noexcept {
        int64_t period = 1'000'000'000;
        for (auto t : {cfg.read_timeout, cfg.write_timeout, cfg.body_idle_timeout}) {
            if (t > duration::zero()) {
                period = std::min(period, std::max<int64_t>(10'000'000, t.nanoseconds() / 4));
            }
        }
        return period;
    }

    async::task<> serve(tracked_ptr<ServerImpl> s, tracked_ptr<detail::ServerSettings> cfg, tracked_ptr<ServerConn> node, tracked_ptr<Wire> wire) noexcept {
        tracked_ptr h = make_tracked<ServerH2>(node->c, s, cfg, node);
        co_await ServerH2::serve(h, wire);
    }
}

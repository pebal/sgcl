//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/events.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>

#include <sgcl/net/http/events.h>
#include <sgcl/async/select.h>
#include <sgcl/encoding/mime.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/events_state.h>
#include <src/net/http/detail/client_use.h>
#include <sgcl/io/detail/bind.h>
#include <src/core/detail/text_simd.h>
#include <charconv>
#include <src/net/detail/url_text.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>

namespace sgcl::inline v1::net::http {
    event_reader::event_reader(const io::reader& body, size_t max_event_bytes)
    : _s(make_tracked<detail::EventReaderState>(io::detail::kept(body, "net::http::event_reader", "reader"), max_event_bytes)) {   // an empty body refused (DESIGN 782)
    }

    event_reader::event_reader(const response& r, size_t max_event_bytes) noexcept
    : event_reader(r.body(), max_event_bytes) {
    }

    auto event_reader::next() const -> expected<optional<event>, io::error> {
        detail::EventReaderState& s = *io::detail::held(_s, "net::http::event_reader");
        for (;;) {
            if (auto e = s.pop()) {
                return e;
            }
            if (s.failure) {
                s.drained();
                return unexpected(*s.failure);
            }
            if (s.ended) {
                s.drained();
                return optional<event>();
            }
            (void)s.took(s.body.read(span<byte>(s.block->data(), s.block->size())));   // the state holds the block
        }
    }

    auto event_reader::last_event_id() const -> string {
        return io::detail::held(_s, "net::http::event_reader")->last_id;
    }

    auto event_reader::retry() const -> optional<duration> {
        return io::detail::held(_s, "net::http::event_reader")->retry;
    }

    auto event_reader::_co_next(tracked_ptr<detail::EventReaderState> s) noexcept -> async::task<expected<optional<event>, io::error>> {
        for (;;) {
            if (auto e = s->pop()) {
                co_return e;
            }
            if (s->failure) {
                s->drained();
                co_return unexpected(*s->failure);
            }
            if (s->ended) {
                s->drained();
                co_return optional<event>();
            }
            (void)s->took(co_await s->body.async_read(slice<byte>(s->block, s->block->data(), s->block->size())));
        }
    }

    namespace detail {
        void EventSourceAccess::seed(const event_reader& r, const string& id) noexcept {
            r._s->parser.set_last_id(id);
            r._s->last_id = id;
        }

        void EventSourceAccess::finish(const event_reader& r) noexcept {
            if (!r._s->ended) {
                r._s->parser.finish(r._s->ready);
                r._s->ended = true;
            }
        }

        // The source's reading ended where its work ends (close(), RULES
        // 3.6 e): the reader's parser gives its line's and its event's room
        // back, and the reader and the response are let go of. Run by the
        // one who holds the claim (users == -1): no user runs, so the
        // reader taken out under the lock is touched by nobody else
        void end_source_reading(EventSourceState& s) noexcept {
            optional<event_reader> reader;
            optional<response> current;
            {
                std::lock_guard g(s.lock);
                reader = std::move(s.reader);
                s.reader.reset();
                current = std::move(s.current);
                s.current.reset();
            }
            if (reader) {
                EventSourceAccess::finish(*reader);
            }
            if (current) {
                current->close();   // noexcept: a wake it cannot start is queued (response::close, DESIGN 1495)
            }
        }

        // The reason the source gave up, if it did (a copy, read under the
        // lock: close() may write it meanwhile)
        optional<io::error> source_done(EventSourceState& s) noexcept {
            std::lock_guard g(s.lock);
            return s.done;
        }

        // The source gives up: the first reason stays (made before the lock)
        void give_up(EventSourceState& s, io::error why) noexcept {
            std::lock_guard g(s.lock);
            if (!s.done) {
                s.done = std::move(why);
            }
        }

        // A next call takes the reader (a close() or a last call ending the
        // reading holds it for a moment, without a wait inside)
        void enter_source(EventSourceState& s) noexcept {
            int v = s.users.load(std::memory_order_seq_cst);
            for (;;) {
                if (v < 0) {
                    std::this_thread::yield();
                    v = s.users.load(std::memory_order_seq_cst);
                    continue;
                }
                if (s.users.compare_exchange_weak(v, v + 1, std::memory_order_seq_cst)) {
                    return;
                }
            }
        }

        // A user leaves (a next call, or close()): the last one after
        // close() (or after the source gave up) ends the reading
        void leave_source(EventSourceState& s) noexcept {
            if (s.users.fetch_sub(1, std::memory_order_seq_cst) == 1 && (s.closing.load(std::memory_order_seq_cst) || source_done(s))) {
                int idle = 0;
                if (s.users.compare_exchange_strong(idle, -1, std::memory_order_seq_cst)) {
                    end_source_reading(s);
                    s.users.store(0, std::memory_order_seq_cst);
                }
            }
        }
    }

    event_source::event_source(const http::client& via, const string& url, const options& o) noexcept
    : _s(make_tracked<detail::EventSourceState>()) {
        _s->cfg = detail::ClientAccess::settings(via);
        _s->client = via;
        _s->client.credentials.reset();   // the settings hold them, closed by close()
        _s->url = url;
        _s->headers = o.headers;
        _s->retry = o.retry;
        _s->max_reconnects = o.max_reconnects;
        _s->max_event_bytes = o.max_event_bytes;
        _s->stop = o.stop;
    }

    auto event_source::last_event_id() const -> string {
        detail::EventSourceState& s = *io::detail::held(_s, "net::http::event_source");
        std::lock_guard g(s.lock);
        return s.last_id;
    }

    auto event_source::retry() const -> duration {
        detail::EventSourceState& s = *io::detail::held(_s, "net::http::event_source");
        std::lock_guard g(s.lock);
        return s.retry;
    }

    void event_source::close() const {
        detail::EventSourceState& s = *io::detail::held(_s, "net::http::event_source");
        io::error closed(io::errc::closed, "events", net::detail::url_in_message(s.url));
        // close() takes part as a user: nobody ends the reading while it
        // reads the exchange, and a next() whose response comes after this
        // sees the end before it keeps that response (_open). A next() may
        // be reading the body on another thread: the response's close() is
        // safe beside it, stops that read and gives the body up once the
        // read has left; a body that has ended is not touched, its
        // connection perhaps serving another request of the client (package
        // 1412, round 4: round 3's stop_read here put a past read deadline
        // on such a connection)
        detail::enter_source(s);
        optional<response> current;
        {
            std::lock_guard g(s.lock);
            s.done = std::move(closed);
            current = s.current;
        }
        if (current) {
            current->close();   // a next() reading fails at once
        }
        // the reading ended by the last user to leave: here when no next
        // call runs (its parser's room given back now, not with the source
        // at the sweep), else by the last next() to leave
        s.closing.store(true, std::memory_order_seq_cst);
        detail::leave_source(s);
        // the client's credentials zeroed, at once or by the request copying
        // them beside this, and the pool's spaces answered with them dropped
        // (RULES 3.17, DESIGN 1101's form)
        detail::close_settings(*detail::ClientAccess::pool(s.client), *s.cfg);
    }

    auto event_source::_open(tracked_ptr<detail::EventSourceState> s) noexcept -> async::task<optional<io::error>> {
        request req("GET", s->url);
        for (auto f : s->headers) {
            req.add_header(f.first, f.second);
        }
        req.set_header("Accept", "text/event-stream");
        req.set_header("Cache-Control", "no-cache");
        // the id as a field may carry it (RFC 9110 §5.5): one with a
        // control byte (the stream's parser keeps any id but NUL) is not
        // sent, or every reconnect would fail before it goes and be
        // tried again for good; spaces at its ends are not a field's
        string last_id;
        {
            std::lock_guard g(s->lock);
            last_id = s->last_id;
        }
        const std::string_view id = detail::trim_ows(last_id.as_string_view());
        if (!id.empty() && !sgcl::detail::has_control(id, true)) {
            req.set_header("Last-Event-ID", string(id));
        }
        auto sent = detail::send_with(s->cfg, detail::ClientAccess::pool(s->client), req);
        if (!sent) {
            // closed: its credentials zeroed, nothing more sent
            co_return io::error(io::errc::closed, "events", net::detail::url_in_message(s->url));
        }
        auto r = co_await std::move(*sent);
        if (!r) {
            co_return r.error();   // a network failure: another try
        }
        if (r->status() != 200) {
            int st = r->status();
            r->close();
            detail::give_up(*s, net::detail::net_error(net::errc::http_status, "events", string::concat(net::detail::url_in_message(s->url), " (", std::to_string(st), ')')));
            co_return detail::source_done(*s);
        }
        auto type = encoding::mime::essence_of(r->header("Content-Type"));
        if (type != "text/event-stream") {
            r->close();
            detail::give_up(*s, net::detail::net_error(net::errc::malformed_response, "events", string::concat(net::detail::url_in_message(s->url), " (Content-Type ", r->header("Content-Type"), ')')));
            co_return detail::source_done(*s);
        }
        event_reader reader(*r, s->max_event_bytes);
        if (!last_id.empty()) {
            detail::EventSourceAccess::seed(reader, last_id);
        }
        // kept unless the source ended while the response was awaited: a
        // close() then took no exchange, so this one is closed here
        optional<io::error> ended;
        {
            std::lock_guard g(s->lock);
            ended = s->done;
            if (!ended) {
                s->current = *r;
                s->reader = reader;
            }
        }
        if (ended) {
            r->close();
            co_return ended;
        }
        co_return nullopt;
    }

    auto event_source::_co_next(tracked_ptr<detail::EventSourceState> s) noexcept -> async::task<expected<event, io::error>> {
        detail::enter_source(*s);
        for (;;) {
            if (auto failed = detail::source_done(*s)) {
                detail::leave_source(*s);
                co_return unexpected(std::move(*failed));
            }
            if (s->stop.stop_requested()) {
                detail::give_up(*s, io::error(error_code(ECANCELED, std::system_category()), "events", net::detail::url_in_message(s->url)));
                continue;
            }
            optional<event_reader> reader;
            {
                std::lock_guard g(s->lock);
                reader = s->reader;
            }
            if (!reader) {
                if (s->connected_once) {
                    // the reconnection time, the stop heeded
                    if (s->max_reconnects >= 0 && s->reconnects >= s->max_reconnects) {
                        detail::give_up(*s, io::error(io::errc::unexpected_eof, "events", string::concat(net::detail::url_in_message(s->url), " (no more reconnections)")));
                        continue;
                    }
                    ++s->reconnects;
                    bool stopped = false;
                    if (s->stop.stop_possible()) {
                        co_await sgcl::async::select(s->stop.on_stop([&] { stopped = true; }), sgcl::async::timeout(sgcl::clock::now() + s->retry, [] {}));
                    } else {
                        co_await sgcl::async::select(sgcl::async::timeout(sgcl::clock::now() + s->retry, [] {}));
                    }
                    if (stopped) {
                        continue;
                    }
                }
                s->connected_once = true;
                auto failed = co_await _open(s);
                if (failed) {
                    continue;   // given up or closed (done set), or another try
                }
                continue;   // the reader _open kept, taken under the lock
            }
            // the reader read on this call's copy of its handle, the lock
            // not held across the wait; nobody ends it while this call is
            // a user
            auto e = co_await reader->async_next();
            const optional<duration> stream_retry = reader->retry();
            // the last event ID string as of what the reader gave (the
            // event's id; at the end or a failure the string there), never
            // an id the reader has read ahead
            string last_id = reader->last_event_id();
            {
                std::lock_guard g(s->lock);
                if (stream_retry) {
                    s->retry = *stream_retry;
                }
                s->last_id = std::move(last_id);
            }
            if (e && *e) {
                s->reconnects = 0;
                detail::leave_source(*s);
                co_return std::move(**e);
            }
            // the stream ended, or failed: reconnect. The exchange taken
            // out under the lock, so it is closed once (close() may have
            // taken it already)
            optional<response> current;
            {
                std::lock_guard g(s->lock);
                current = std::move(s->current);
                s->current.reset();
                s->reader.reset();
            }
            if (current) {
                current->close();
            }
            if (!e && e.error().code() == net::errc::body_too_large) {
                detail::give_up(*s, e.error());
            }
        }
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool EventParser::feed(const char* p, size_t n, vector<ParsedEvent>& out) noexcept {
            size_t i = 0;
            if (!_started) {
                // the BOM, which may come cut over pieces
                while (i < n && _bom < 3) {
                    static constexpr char bom[3] = {char(0xEF), char(0xBB), char(0xBF)};
                    if (p[i] != bom[_bom]) {
                        break;
                    }
                    ++_bom;
                    ++i;
                }
                if (_bom == 3 || (i < n)) {
                    if (_bom != 3 && _bom > 0) {
                        // a partial BOM: the bytes were the stream's own
                        _line.assign("\xEF\xBB\xBF", _bom);
                    }
                    _started = true;
                } else {
                    return true;   // all of it a prefix of the BOM: wait
                }
            }
            while (i < n) {
                if (_after_cr) {
                    _after_cr = false;
                    if (p[i] == '\n') {
                        ++i;
                        continue;
                    }
                }
                // the bytes up to the next line end, at once (16 a step)
                const size_t j = size_t(sgcl::detail::text_simd::find_first_of(p + i, p + n, sgcl::detail::text_simd::small_set('\n', '\r')) - p);
                if (_line.size() + (j - i) > _limit) {
                    return false;
                }
                _line.append(p + i, j - i);
                if (j == n) {
                    break;
                }
                _after_cr = p[j] == '\r';
                i = j + 1;
                if (!_process(out)) {
                    return false;
                }
                sgcl::detail::clear_buffer(_line);   // the room of a long line past BufferKeep given back
            }
            return true;
        }

        bool EventParser::_process(vector<ParsedEvent>& out) noexcept {
            std::string_view line = _line;
            if (line.empty()) {
                // dispatch: the buffer becomes the last event ID string,
                // with data or without
                if (_id_changed) {
                    _dispatched = _id;
                    _id_changed = false;
                }
                if (_data.empty()) {
                    if (_retry) {
                        _mark(out);   // the reconnection time, at its place
                    }
                    _type.clear();
                    _retry.reset();
                    return true;
                }
                ParsedEvent e;
                e.data.assign(_data.data(), _data.size() - 1);   // at its size, the last LF dropped
                e.type = _type.empty() ? std::string("message") : std::string(_type.data(), _type.size());
                e.id = _id;
                e.retry = _retry;
                out.push_back(std::move(e));
                sgcl::detail::clear_buffer(_data);   // the room of a large event past BufferKeep given back
                sgcl::detail::clear_buffer(_type);
                _retry.reset();
                return true;
            }
            if (line.front() == ':') {
                return true;   // a comment
            }
            std::string_view field = line, value;
            auto colon = line.find(':');
            if (colon != std::string_view::npos) {
                field = line.substr(0, colon);
                value = line.substr(colon + 1);
                if (!value.empty() && value.front() == ' ') {
                    value.remove_prefix(1);
                }
            }
            if (field == "data") {
                if (_data.size() + value.size() + 1 > _limit) {
                    return false;
                }
                _data.append(value);
                _data += '\n';
            } else if (field == "event") {
                _type.assign(value);
            } else if (field == "id") {
                if (value.find('\0') == std::string_view::npos && value != _id.as_string_view()) {
                    _id = string(value);   // a new id made once; the events after it share it
                    _id_changed = true;
                }
            } else if (field == "retry") {
                bool digits = !value.empty();
                for (char c : value) {
                    digits &= c >= '0' && c <= '9';
                }
                if (digits) {
                    int64_t ms = 0;
                    auto r = std::from_chars(value.data(), value.data() + value.size(), ms);
                    _retry = r.ec == std::errc() ? ms : INT64_MAX / 1000000;   // past int64's milliseconds: as long as a duration can be
                }
            }
            return true;
        }

        void EventParser::_mark(vector<ParsedEvent>& out) noexcept {
            if (out.empty() || !out.back().marker()) {
                out.emplace_back();
            }
            ParsedEvent& m = out.back();
            m.id = _dispatched;
            if (_retry) {
                m.retry = _retry;
            }
        }

        void EventParser::finish(vector<ParsedEvent>& out) noexcept {
            if (_retry) {
                _mark(out);   // the cut block's id was never dispatched: the string as it is
            }
            // the end of the reading: the room of the line and of the event
            // given back now, not with the reader at the sweep (DESIGN 1412)
            sgcl::detail::CountedString().swap(_line);
            sgcl::detail::CountedString().swap(_data);
            sgcl::detail::CountedString().swap(_type);
            _retry.reset();
        }

        // The first CR or LF of v, sixteen bytes a step; npos when none
        std::string_view::size_type sse_line_end(std::string_view v) noexcept {
            const char* end = v.data() + v.size();
            const char* at = sgcl::detail::text_simd::find_first_of(v.data(), end, sgcl::detail::text_simd::small_set('\r', '\n'));
            return at == end ? std::string_view::npos : size_t(at - v.data());
        }

        optional<std::string> event_text(const event& e) noexcept {
            auto one_line = [](std::string_view v) { return sse_line_end(v) == std::string_view::npos; };
            if (!one_line(e.type.as_string_view()) || !one_line(e.id.as_string_view()) || e.id.as_string_view().find('\0') != std::string_view::npos) {
                return nullopt;
            }
            std::string s;
            s.reserve(e.data.size() + e.type.size() + e.id.size() + 32);
            if (!e.type.empty()) {
                s += "event: ";
                s += e.type.as_string_view();
                s += '\n';
            }
            if (!e.id.empty()) {
                s += "id: ";
                s += e.id.as_string_view();
                s += '\n';
            }
            if (e.retry) {
                int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::nanoseconds(*e.retry)).count();
                s += "retry: ";
                s += std::to_string(ms < 0 ? 0 : ms);
                s += '\n';
            }
            std::string_view d = e.data.as_string_view();
            for (;;) {
                size_t end = sse_line_end(d);
                s += "data: ";
                s += d.substr(0, end);
                s += '\n';
                if (end == std::string_view::npos) {
                    break;
                }
                d.remove_prefix(end + (d[end] == '\r' && end + 1 < d.size() && d[end + 1] == '\n' ? 2 : 1));
            }
            s += '\n';
            return s;
        }

        std::string comment_text(std::string_view text) noexcept {
            std::string s;
            for (;;) {
                size_t end = sse_line_end(text);
                s += ':';
                if (!text.empty()) {
                    s += ' ';
                }
                s += text.substr(0, end);
                s += '\n';
                if (end == std::string_view::npos) {
                    break;
                }
                text.remove_prefix(end + (text[end] == '\r' && end + 1 < text.size() && text[end + 1] == '\n' ? 2 : 1));
            }
            s += '\n';
            return s;
        }

        event to_event(ParsedEvent&& p) noexcept {
            event e;
            e.type = string(std::string_view(p.type));
            e.data = string(std::string_view(p.data));
            e.id = std::move(p.id);
            if (p.retry) {
                e.retry = duration(std::chrono::milliseconds(*p.retry));
            }
            return e;
        }
    }

    // rules-lint: ok the program's event text, held for the call it awaits
    auto event_stream::_co_write(response_writer w, std::string text) noexcept -> async::task<expected<void, io::error>> {
        w.write(std::string_view(text));
        expected<void, io::error> now;
        if (auto rest = detail::WriterAccess::flush_start(w, now)) {
            co_return co_await *rest;
        }
        co_return now;
    }
}

namespace sgcl::inline v1::net::http {
    auto event_stream::_co_error(io::error e) noexcept -> async::task<expected<void, io::error>> {
        co_return unexpected(e);
    }
}

namespace sgcl::inline v1::net::http {
    auto event_stream::send(const event& e) const -> expected<void, io::error> {
        return async_send(e).wait();
    }

    auto event_stream::send(const string& data) const -> expected<void, io::error> {
        return async_send(data).wait();
    }

    auto event_stream::comment(string_view text) const -> expected<void, io::error> {
        return async_comment(text).wait();
    }

    auto event_stream::async_comment(string_view text) const noexcept -> async::task<expected<void, io::error>> {
        return _co_write(_w, detail::comment_text(text));   // the text written into the frame's string before the task starts
    }

    auto event_reader::async_next() const -> async::task<expected<optional<event>, io::error>> {
        return _co_next(io::detail::held(_s, "net::http::event_reader"));
    }

    auto event_source::next() const -> expected<event, io::error> {
        return async_next().wait();
    }

    auto event_source::async_next() const -> async::task<expected<event, io::error>> {
        return _co_next(io::detail::held(_s, "net::http::event_source"));
    }
}

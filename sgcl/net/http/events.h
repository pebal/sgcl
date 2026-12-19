//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/net/family.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

// Server-Sent Events, the event stream of the WHATWG HTML Standard (§9.2):
// a server's stream of events over a response (event_stream: text/event-
// stream, each event flushed as it is sent, over HTTP/1.1 and HTTP/2), the
// stream read on a client (event_reader, over any body), and a client that
// reconnects as a browser's EventSource does (event_source: the stream's
// retry, Last-Event-ID).
namespace sgcl::inline v1::net::http {
    // An event: its type (the "event" field; "message" when a stream gives
    // none), its data (lines joined by LF), its id (the stream's last event
    // id when it was dispatched) and a retry, the reconnection time a
    // server sets
    struct event {
        string type;
        string data;
        string id;
        optional<duration> retry;
    };

    namespace detail {
        using namespace sgcl::detail;

        // An event as the parser dispatched it; its id the stream's last
        // event ID string at its dispatch, shared (one word, never copied
        // per event). One with an empty type is no event but a marker: the
        // reconnection time a block without data set (or a block the end
        // cut), at its place in the stream, with the last event ID string
        // there; a reader takes them in order and gives no event for it.
        // The parser appends them to the vector it is given; the reader
        // gives them in order and clears the vector once all are given,
        // keeping its room for the next block's (DESIGN 756)
        struct ParsedEvent {
            std::string type;
            std::string data;
            string id;
            optional<int64_t> retry;

            SGCL_INLINE_HOT bool marker() const noexcept {
                return type.empty();
            }
        };

        // An event's text (WHATWG HTML §9.2.6 read backwards): "event:",
        // "id:", "retry:" when set, a "data:" line for each line of the
        // data (CRLF, LF and CR all ending one), the empty line; nullopt
        // for a type or an id that would end its line, or an id with NUL
        SGCL_API optional<std::string> event_text(const event& e) noexcept;

        // A comment's lines: ": text" each
        SGCL_API std::string comment_text(std::string_view text) noexcept;

        SGCL_API event to_event(ParsedEvent&& p) noexcept;

        struct EventSourceAccess;

        struct EventReaderState;   // src/net/http/events_state.h (the library's alone)
    }

    // A server's event stream over a response (WHATWG HTML §9.2): the
    // fields of text/event-stream set on the writer, each event written
    // and flushed as it is sent, over HTTP/1.1 (chunked) and HTTP/2. A
    // handle of one word over the writer: copies are the same stream.
    // Sent from a handler that is a task, which keeps the response open
    // for as long as it sends
    class event_stream {
    public:
        // Content-Type: text/event-stream, Cache-Control: no-cache,
        // X-Accel-Buffering: no (a proxy of nginx's kind holds nothing
        // back); nothing sent yet
        SGCL_INLINE_HOT explicit event_stream(const response_writer& w) noexcept
        : _w(w) {
            _w.set_header("Content-Type", "text/event-stream");
            _w.set_header("Cache-Control", "no-cache");
            _w.set_header("X-Accel-Buffering", "no");
        }

        // An event, written and flushed; EINVAL for a type or an id with a
        // line break (or an id with NUL), nothing written
        // `send(...)` on this thread, `co_await async_send(...)` in a task
        SGCL_API expected<void, io::error> send(const event& e) const;

        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_send(const event& e) const noexcept {
            auto text = detail::event_text(e);
            if (!text) {
                return _co_error(io::error(std::make_error_code(std::errc::invalid_argument), "events", "an event's type or id"));
            }
            return _co_write(_w, std::move(*text));
        }

        // An event of data alone (the type "message")
        SGCL_API expected<void, io::error> send(const string& data) const;

        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_send(const string& data) const noexcept {
            event e;
            e.data = data;
            return async_send(e);
        }

        // A comment, which a reader drops: a heartbeat that keeps the
        // connection and the proxies on its way from closing it idle
        // `comment(...)` on this thread, `co_await async_comment(...)` in a task
        SGCL_API expected<void, io::error> comment(string_view text) const;

        SGCL_API async::task<expected<void, io::error>> async_comment(string_view text) const noexcept;

        // The head sent now, before any event: a client sees the stream
        // open
        // `flush(...)` on this thread, `co_await async_flush(...)` in a task
        SGCL_INLINE_HOT expected<void, io::error> flush() const {
            return _w.flush();
        }

        SGCL_INLINE_HOT async::task<expected<void, io::error>> async_flush() const noexcept {
            return _w.async_flush();
        }

    private:
        // The text written and flushed in this one frame: the flush begun
        // without one of its own (a task only for the rest of a write that
        // would wait), the text in the frame, no managed copy of it
        SGCL_API static async::task<expected<void, io::error>> _co_write(response_writer w, std::string text) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_error(io::error e) noexcept;

        response_writer _w;
    };

    // The events of a stream, read as they come (WHATWG HTML §9.2.6): over
    // a response's body, or any reader. next() gives the next event, nullopt
    // at the stream's end (an event cut by it is dropped). A handle of one
    // word: copies are the same reader. An event or a line past
    // max_event_bytes (1 MB by default) is net::errc::body_too_large
    class event_reader {
    public:
        using families = sgcl::families<net::family::event_stream_reader>;

        static constexpr size_t default_max_event_bytes = size_t(1) << 20;

        // No stream: operator bool is false and == compares; every other
        // operation throws std::logic_error at the call, an async form
        // before a task is made (DESIGN 1002)
        event_reader() noexcept = default;

        SGCL_API explicit event_reader(const io::reader& body, size_t max_event_bytes = event_reader::default_max_event_bytes);

        SGCL_API explicit event_reader(const response& r, size_t max_event_bytes = event_reader::default_max_event_bytes) noexcept;

        // `next(...)` on this thread, `co_await async_next(...)` in a task
        SGCL_API expected<optional<event>, io::error> next() const;

        SGCL_API async::task<expected<optional<event>, io::error>> async_next() const;

        // The stream's last event id as of the events next() gave (WHATWG
        // HTML §9.2.6: the last event ID string, set at each dispatch): the
        // id of the last one; once next() gave the end or a failure, the
        // string there, a block of an id without data after the last event
        // included (an empty id clears it); never the id of an event not
        // given yet, or of one the end cut
        SGCL_API string last_event_id() const;

        // The last reconnection time the stream set (a retry field) as of
        // the events next() gave, a block without data and one the end or a
        // failure cut included; none when it set none
        SGCL_API optional<duration> retry() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        // The same stream: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const event_reader& a, const event_reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::EventSourceAccess;

        SGCL_API static async::task<expected<optional<event>, io::error>> _co_next(tracked_ptr<detail::EventReaderState> s) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT event_reader(sgcl::detail::FromWord, const tracked_ptr<detail::EventReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::EventReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::EventReaderState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::EventReaderState> _s;
    };

    namespace detail {
        struct EventSourceAccess {
            // A reconnection's reader starts from the last event id there was
            SGCL_API static void seed(const event_reader& r, const string& id) noexcept;

            // The reading ended by its source (close()): the parser's room given back
            SGCL_API static void finish(const event_reader& r) noexcept;
        };

        struct EventSourceState;   // src/net/http/events_state.h (the library's alone)
    }

    // A client of an event stream that reconnects, as a browser's
    // EventSource does (WHATWG HTML §9.2.2-§9.2.3): a GET with Accept:
    // text/event-stream, and when the stream ends or the connection fails
    // another one after the reconnection time (the stream's retry field, or
    // options::retry), with Last-Event-ID the stream's last event id as of
    // the events it gave (last_event_id). It gives up for good, as
    // EventSource fails the connection, on a status other than
    // 200 (204 is the server's way to stop it), a Content-Type other than
    // text/event-stream, max_reconnects reconnections in a row with no
    // event, or the stop. A handle of one word: copies are the same source
    class event_source {
    public:
        using families = sgcl::families<net::family::event_stream_reader>;

        struct options {
            http::headers headers;                     // the request's fields
            duration retry = 3 * second;               // the reconnection time until the stream sets one
            int max_reconnects = -1;                   // reconnections in a row with no event; below zero: no end
            size_t max_event_bytes = event_reader::default_max_event_bytes;
            async::stop_token stop;
        };

        // No source: operator bool is false and == compares; every other
        // operation throws std::logic_error at the call, an async form
        // before a task is made (DESIGN 1002)
        event_source() noexcept = default;

        // The stream at url, through a client of default settings (the
        // environment's proxy), or through a client given (its proxy, TLS,
        // timeouts); nothing is sent before the first next
        SGCL_INLINE_HOT explicit event_source(const string& url) noexcept
        : event_source(http::client(), url, options()) {
        }

        SGCL_INLINE_HOT event_source(const string& url, const options& o) noexcept
        : event_source(http::client(), url, o) {
        }

        SGCL_API event_source(const http::client& via, const string& url, const options& o) noexcept;

        // The next event, connecting and reconnecting as needed; the error
        // it gave up with
        // `next(...)` on this thread, `co_await async_next(...)` in a task
        SGCL_API expected<event, io::error> next() const;

        SGCL_API async::task<expected<event, io::error>> async_next() const;

        // The stream's last event id as of the events it gave, as its
        // reader's last_event_id (an id-only block at a stream's end
        // included, the id of an event the end cut never): Last-Event-ID of
        // a reconnection
        SGCL_API string last_event_id() const;

        // The reconnection time now: the stream's retry, or options::retry
        SGCL_API duration retry() const;

        // The connection closed, no more reconnections: next gives
        // io::errc::closed
        SGCL_API void close() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

        // The same stream: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const event_source& a, const event_source& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The stream (re)opened: its status and type checked
        SGCL_API static async::task<optional<io::error>> _open(tracked_ptr<detail::EventSourceState> s) noexcept;

        SGCL_API static async::task<expected<event, io::error>> _co_next(tracked_ptr<detail::EventSourceState> s) noexcept;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT event_source(sgcl::detail::FromWord, const tracked_ptr<detail::EventSourceState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::EventSourceState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::EventSourceState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::EventSourceState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::event) == 40);
    static_assert(alignof(sgcl::net::http::event) == 8);
    static_assert(sizeof(sgcl::net::http::event_stream) == 8);
    static_assert(alignof(sgcl::net::http::event_stream) == 8);
    static_assert(sizeof(sgcl::net::http::event_reader) == 8);
    static_assert(alignof(sgcl::net::http::event_reader) == 8);
    static_assert(sizeof(sgcl::net::http::event_source) == 8);
    static_assert(alignof(sgcl::net::http::event_source) == 8);
    static_assert(sizeof(sgcl::net::http::event_source::options) == 56);
    static_assert(alignof(sgcl::net::http::event_source::options) == 8);
}
#endif
// ABI layout end

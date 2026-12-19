//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/events.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/stop_token.h>
#include <atomic>
#include <mutex>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/response.h>
#include <src/core/detail/counted_memory.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // The event stream's interpretation (WHATWG HTML §9.2.6): bytes in,
        // events out, as the bytes come. Lines end in CRLF, LF or CR alone
        // (a CR at a piece's end waits to see whether an LF follows); a
        // byte order mark at the stream's start is dropped; a line that
        // starts with ':' is a comment; a field without a colon has an
        // empty value; one space after the colon is dropped. The fields:
        // event, data (appended with an LF), id (unless it holds NUL: the
        // last event ID buffer, kept across events), retry (ASCII digits
        // alone). An empty line dispatches: the buffer becomes the last
        // event ID string, and the event is given unless its data is
        // empty; a dispatch without data that read a retry gives a marker
        // instead (ParsedEvent::marker), one for a run of them. An event or
        // a line past `limit` bytes is too large.
        //
        // The line and the event being read lie in counted plain memory
        // (DESIGN 1412): a reader let go of inside an event of up to
        // `limit` bytes leaves them to the sweep counted, so readers let go
        // of bring their cycle. A dispatched event's data and type are
        // copied out into the event at their size, and the room past
        // BufferKeep (64 KB) is given back where a line or an event ends;
        // the end of the reading (finish: the stream's end, a failure, an
        // event past the limit) gives all of it back. The library's own
        // (src/: moved out of sgcl/net/http/events.h, which nothing public
        // needs it in)
        class EventParser {
        public:
            SGCL_INLINE_HOT explicit EventParser(size_t limit) noexcept
            : _limit(limit) {
            }

            // false when an event or a line passed the limit
            SGCL_API bool feed(const char* p, size_t n, vector<ParsedEvent>& out) noexcept;

            // The stream's end, or a failure: an event without its empty
            // line is dropped, its id never dispatched; a retry it read is
            // the stream's (a marker). The line's and the event's room
            // given back
            SGCL_API void finish(vector<ParsedEvent>& out) noexcept;

            // The last event ID string: the buffer at the last dispatch
            SGCL_INLINE_HOT const string& last_id() const noexcept {
                return _dispatched;
            }

            // A stream that starts from a last event id (a reconnection)
            SGCL_INLINE_HOT void set_last_id(const string& id) noexcept {
                _id = id;
                _dispatched = id;
            }

            // The bytes the parser's own buffers hold now (the tests look)
            SGCL_INLINE_HOT size_t held_bytes() const noexcept {
                return _line.capacity() + _data.capacity() + _type.capacity();
            }

        private:
            SGCL_API bool _process(vector<ParsedEvent>& out) noexcept;

            // A marker of the string and the retry now, merged into the
            // one at the queue's end
            SGCL_API void _mark(vector<ParsedEvent>& out) noexcept;

            size_t _limit;
            bool _started = false;
            uint8_t _bom = 0;
            bool _after_cr = false;
            bool _id_changed = false;   // an id field changed the buffer since the last dispatch
            // plain: counted (DESIGN 1412): the line being read, at most the limit (max_event_bytes, 1 MB by default), room past
            // BufferKeep (64 KB) given back where a line ends, all of it at the reading's end (finish);
            // HttpEventsDroppedPlain.AReaderLetGoOfInsideAnEventLeavesNoPlainMemory
            sgcl::detail::CountedString _line;
            // plain: counted (DESIGN 1412): the event being read, at most the limit (max_event_bytes, 1 MB by default), room past
            // BufferKeep given back where an event ends, all of it at the reading's end (finish);
            // HttpEventsDroppedPlain.AReaderLetGoOfInsideAnEventLeavesNoPlainMemory, AReadersEndGivesTheEventsRoomBack
            sgcl::detail::CountedString _data;
            // plain: counted (DESIGN 1412): the event's type, at most a line, as _data
            sgcl::detail::CountedString _type;
            string _id;           // the last event ID buffer: each event takes it as one word
            string _dispatched;   // the last event ID string, the buffer at the last dispatch
            optional<int64_t> _retry;
        };

        struct EventReaderState {
            io::reader body;
            // plain: counted (DESIGN 1412): its line and the event being read (EventParser), each at most max_event_bytes
            // (1 MB by default), the room past 64 KB given back where a line or an event ends; all of it given back at every
            // end of the reading (took(): the stream's end, a failure, an event past the limit; an event_source's close(),
            // EventSourceAccess::finish), to the sweep counted when the reader is let go of inside an event;
            // HttpEventsDroppedPlain.AReaderLetGoOfInsideAnEventLeavesNoPlainMemory, AReadersEndGivesTheEventsRoomBack,
            // ASourceClosedInsideAnEventGivesTheRoomBack. The events parsed and not given (`ready`) are those one block of 16 KiB
            // completed, the first one of them begun before
            EventParser parser;
            vector<ParsedEvent> ready;   // the events parsed and not given yet, from `next` on
            size_t next = 0;
            tracked_ptr<array<byte, 16384>> block = make_tracked<array<byte, 16384>>();
            bool ended = false;
            optional<io::error> failure;
            optional<duration> retry;   // the last retry the stream set, as of the events given
            string last_id;             // the last event ID string, as of the events given

            SGCL_INLINE_HOT EventReaderState(const io::reader& b, size_t limit) noexcept
            : body(b)
            , parser(limit) {
            }

            // the bytes read handed to the parser: false at the end or a failure;
            // either ends the stream, and a retry read in the block it cut is
            // the stream's (finish: a marker)
            bool took(const expected<size_t, io::error>& n) noexcept {
                if (!n) {
                    parser.finish(ready);
                    failure = n.error();
                    return false;
                }
                if (*n == 0) {
                    parser.finish(ready);
                    ended = true;
                    return false;
                }
                if (!parser.feed(reinterpret_cast<const char*>(block->data()), *n, ready)) {
                    parser.finish(ready);
                    failure = net::detail::net_error(net::errc::body_too_large, "events", "an event");
                    return false;
                }
                return true;
            }

            // The next event; the markers before it taken on the way (the
            // retry as of its place). An event's id is the last event ID
            // string at its dispatch: the dispatches without data before
            // it (an id alone) are in it already. The events wait in
            // `ready` from `next` on; once all are given the vector is
            // cleared and keeps its room, so a stream given one event at a
            // time costs the queue nothing an event. The room is bounded
            // by the block, not by a message: the smallest event, `data`
            // and an empty line, is 6 bytes, so a block of 16 KiB completes
            // at most 2731 events (one begun in the block before), and the
            // vector's buffer for them, the allocator's size class, is at
            // most 3640 ParsedEvents of 72 bytes, 262 080 B, kept for the
            // stream's life (giving it back past 64 KiB cost a dense
            // stream 10 % in time: eleven doublings a block). Before, a
            // deque: it drops its blocks when it empties and took a new
            // one for the next event, 2340 B an event of 8 bytes (DESIGN
            // 756)
            SGCL_INLINE_HOT optional<event> pop() noexcept {
                while (next < ready.size()) {
                    ParsedEvent p = std::move(ready[next]);
                    if (++next == ready.size()) {
                        ready.clear();
                        next = 0;
                    }
                    if (p.retry) {
                        retry = duration(std::chrono::milliseconds(*p.retry));
                    }
                    last_id = p.id;
                    if (!p.marker()) {
                        return to_event(std::move(p));
                    }
                }
                return nullopt;
            }

            // Every event given, at the end or a failure: the last event
            // ID string is the parser's, the dispatches without data after
            // the last event included
            void drained() noexcept {
                last_id = parser.last_id();
            }
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct EventSourceState {
            // rules-lint: ok no secret: the client's credentials are reset when the source is made; cfg holds them, closed by
            // close() (close_settings; NetCloseSecrets_Tests.EventSourceCloseForgetsItsDigestSpace)
            http::client client;
            // The client's settings, taken once when the source is made and
            // shared by its connections (send_with); the client above keeps
            // no credentials (its pool alone serves). close() closes them:
            // the credentials zeroed, the pool's spaces answered with them
            // dropped (close_settings; RULES 3.17, package 1340)
            tracked_ptr<ClientSettings> cfg;

            string url;
            http::headers headers;
            duration retry;
            int max_reconnects = -1;
            size_t max_event_bytes = 0;
            async::stop_token stop;
            optional<event_reader> reader;
            optional<response> current;
            int reconnects = 0;
            bool connected_once = false;
            string last_id;
            optional<io::error> done;   // given up: every next gives it
            // The reader's users: the next calls running (a count), or -1
            // while one end of the work (close(), the last call to leave
            // after it) ends the reading: its parser's room given back at
            // close() when no call runs, else by the last call to leave
            // (RULES 3.6 e, DESIGN 1412; the review's F6)
            std::atomic<int> users{0};
            std::atomic<bool> closing{false};   // close() called (seq_cst with users: one of the two sees the other)
            // Over every read and write of reader, current, done, last_id and
            // retry: a next() writes them on one thread while close(), a copy's
            // close() or a getter reads them on another (RULES 3.14; package
            // 1412, round 3). Held across no suspension and no blocking call:
            // a handle copied or moved, a field assigned; what allocates (an
            // error's text) is made before it, and what ends (a response's
            // close, a parser's finish) runs after it on the copy taken
            std::mutex lock;
        };
    }
}

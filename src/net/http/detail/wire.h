//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/gathered.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/h2/stream.h>
#include <sgcl/net/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <system_error>
#include <utility>

namespace sgcl::inline v1::net::http::detail {
    using sgcl::io::detail::fail;

    // The bytes of a connection as HTTP reads them: a buffer in front of
    // it, 8 KB (io's block) to begin with, grown for a head that does not
    // fit (doubling, up to the head's limit) and given back to 8 KB where
    // the connection waits for its next request or goes back to a client's
    // pool (trim). A
    // head is copied out of it into a string of exactly its size, which
    // the request or the response keeps and its fields are slices of; the
    // body is read through it (what is buffered first, copied out). Nothing
    // hands out a slice of the buffer, so it is unmanaged memory the Wire
    // owns, freed with it. As an io::reader it is what is left of the
    // connection after a head: what hijack hands over.
    class Wire;   // src/net/http/detail/wire_state.h (the library's alone)

    // The body of a request that has none, as a stream: at its end at
    // once. One for the program, with no state and nothing managed in it,
    // handed out by reference (an io::reader of it holds no owner), so
    // that a request without a body makes no object for its body().
    struct NoBody {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte>) const noexcept {
            return size_t(0);
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte>) const noexcept {
            co_return size_t(0);
        }
    };

    SGCL_API extern constinit NoBody no_body;
}

namespace sgcl::inline v1::io::detail {
    template<>
    inline constexpr bool ProcessLifetime<net::http::detail::NoBody> = true;
}

namespace sgcl::inline v1::net::http::detail {

    // A body that is in memory already (a cached response's): a view of
    // its bytes, which it keeps alive; read by copying out of it, no
    // connection under it
    struct BodyMemory {
        slice<const byte> bytes;
    };

    // A body as an io::reader: its source, a limit, and what is done at its
    // end (the client gives the connection or the stream back, the server
    // goes on to the next request or ends the handler's turn). The source
    // is one of three, chosen when the body is made: the wire of HTTP/1.1
    // with its framing, an HTTP/2 stream (h2::StreamState: its DATA as it
    // came, its trailers, its end or its reset), on either side, or bytes
    // in memory (BodyMemory: a cached response's). A read
    // past the limit is net::errc::body_too_large; the framing broken is
    // malformed_response for a response and a 400 for a request (the
    // status kept in error_status for the server); a stream reset is
    // connection_reset. Given up before its end (discard past its bound,
    // abandon), an HTTP/2 body is reset with CANCEL, as Go does: HTTP/2 has
    // no connection to drain.
    class Body : public io::mixin::reader<Body> {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT Body(tracked_ptr<Wire> wire, BodyFraming framing, uint64_t limit, bool response) noexcept
        : _wire(std::move(wire)), _framing(framing), _limit(limit), _response(response) {
            _remaining = framing.length;
            if (framing.kind == Framing::none) {
                _done = true;
            }
        }

        // The body of an HTTP/2 stream; its content-length, when the head
        // gave one, lets read_everything read it straight into a vector
        // of its size (as a body of HTTP/1.1 with a length)
        SGCL_INLINE_HOT Body(tracked_ptr<h2::StreamState> stream, uint64_t limit, bool response, optional<uint64_t> length = nullopt) noexcept
        : _framing{length ? Framing::length : Framing::until_close, length ? *length : 0}, _limit(limit), _response(response), _h2(std::move(stream)) {
            _remaining = _framing.length;
        }

        // A body of the bytes given, whole (a cached response's): no wire,
        // no connection; read straight out of them
        Body(const slice<const byte>& whole, bool response)
        : _framing{whole.empty() ? Framing::none : Framing::length, whole.size()}, _limit(0), _response(response), _memory(make_tracked<BodyMemory>(BodyMemory{whole})) {
            _remaining = _framing.length;
            if (whole.empty()) {
                _done = true;
            }
        }

        // The caller's memory lent to the read it waits for (DESIGN 825 point 2, 833)
        SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte> out) {
            return _checked_read(out).wait();
        }

        // The HTTP/2 stream under the body, null over HTTP/1.1: gRPC's server
        // watches it for a reset once the body has ended
        SGCL_INLINE_HOT const tracked_ptr<h2::StreamState>& h2_stream() const noexcept {
            return _h2;
        }

        // A limit below the one the body was made with (a body_limit
        // middleware's); zero is none, so a limit of none takes any
        SGCL_INLINE_HOT void lower_limit(uint64_t max) noexcept {
            if (max && (!_limit || max < _limit)) {
                _limit = max;
            }
        }

        SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return _checked_read(out);   // the frame keeps out, its owner with it
        }

        // async_read's work over a slice (its owner kept in the frame) or a
        // lent span (read's, read_text's room: the caller's frame holding it).
        // A read is a user of the body from its start to its end (enter,
        // leave): a close() beside it stops it, and one before it ends it
        // with io::errc::closed, the body untouched
        template<class B>
        async::task<expected<size_t, io::error>> _checked_read(B out) noexcept {
            if (!enter()) [[unlikely]] {
                co_return fail(_closed_error());
            }
            if (_failed) {
                leave();
                co_return fail(*_failed);
            }
            if (_done || out.empty()) {
                leave();
                co_return size_t(0);
            }
            if (_before) {
                auto hook = std::move(_before);
                _before = {};
                auto h = co_await hook();
                if (!h) {
                    auto e = _fail(h.error());
                    leave();
                    co_return e;
                }
            }
            auto r = co_await _read(out);
            if (!r) [[unlikely]] {
                auto e = _fail(_stop_error(r.error()));
                leave();
                co_return e;
            }
            _read_total += *r;
            if (_limit && _read_total > _limit) {
                _error_status = 413;
                auto e = _fail(net::detail::net_error(net::errc::body_too_large, "read", "body"));
                leave();
                co_return e;
            }
            if (_done) {
                _finish(true);
            }
            leave();
            co_return *r;
        }

        // Everything to the end, bounded by the limit. A length declared
        // (when it is at most what has come plus 64 KB: a peer's number is
        // not trusted with more before its bytes come, see read_text) is
        // read straight into a vector of that size; any other body is
        // gathered in unmanaged memory and copied once into a vector of its
        // size. The reads are the wire's, a copy out of its buffer or a read
        // of the connection in this task (the reactor, never the pool), so
        // the gathered bytes are written by nothing that outlives the frame.
        // The same as text (request::text, response::text): a length
        // declared read straight into the string's object, of its size;
        // any other body gathered and copied once into a string of its
        // size (a vector first and a string of it was two of each).
        //
        // A declared length is the peer's number: a string of its size is
        // made only when the length is at most what has come plus 64 KB
        // (sgcl::detail::IngressReserve: the whole body in the buffer, or a
        // small one); a longer body is gathered as its bytes come, so that a
        // head declaring a megabyte and nothing after it costs no megabyte
        // (DESIGN 540). A length past the limit fails before anything is
        // made or read
        SGCL_API async::task<expected<string, io::error>> read_text() noexcept;

        SGCL_API async::task<expected<vector<byte>, io::error>> read_everything() noexcept;

        // Everything to the end into wiping storage (response::secret_text,
        // DESIGN 1608), bounded by the limit as read_everything: a length
        // declared read into a room IngressReserve sizes (what has come, or
        // the length up to 64 KiB more), any other body into a room of what
        // has come and at least 1 KiB; each growth a new block twice the
        // size (never past a declared length), the old one zeroed
        // (secret_bytes' own). A body set_wipe marked leaves nothing behind
        // in the wire's buffer
        SGCL_API async::task<expected<crypto::secret_bytes, io::error>> read_secret() noexcept;

        // The body is a secret (a client's request with set_secret_response;
        // DESIGN 1608): every byte of it leaving the wire's buffer, read,
        // dropped or given up, is zeroed there, and the wire wipes what its
        // compaction and its resize leave behind for the connection's life
        // (Wire::wipe). Over HTTP/2 the stream does it (StreamState::wipe)
        SGCL_API void set_wipe() noexcept;

        SGCL_INLINE_HOT bool done() const noexcept {
            return _done;
        }

        SGCL_INLINE_HOT bool failed() const noexcept {
            return (bool)_failed;
        }

        SGCL_INLINE_HOT int error_status() const noexcept {
            return _error_status;
        }

        SGCL_INLINE_HOT uint64_t read_total() const noexcept {
            return _read_total;
        }

        SGCL_INLINE_HOT const headers& trailers() const noexcept {
            if (_h2) {
                return _done ? _h2->trailers_ref() : _no_trailers;
            }
            return _chunked ? _chunked->trailers() : _no_trailers;
        }

        SGCL_INLINE_HOT bool http2() const noexcept {
            return (bool)_h2;
        }

        // Called once, before the first read: the server's 100 Continue
        SGCL_INLINE_HOT void set_before_first_read(function<async::task<expected<void, io::error>>()> f) noexcept {
            _before = std::move(f);
        }

        // Whether that call is still to come: nothing of the body read (the
        // server's 100 Continue not sent)
        SGCL_INLINE_HOT bool continue_pending() const noexcept {
            return (bool)_before;
        }

        // A server's body of HTTP/1.1: a read of the connection waits for
        // the body's next bytes at most `idle` (the server's
        // body_idle_timeout), never past `cap` (its read_timeout's deadline,
        // time_point() for none), which the connection's deadline is set
        // back to at the body's end. Zero: the deadline stays as it is
        SGCL_INLINE_HOT void set_idle(duration idle, time_point cap) noexcept {
            _idle = idle;
            _cap = cap;
        }

        // Called once at the end: clean when the body was read to its end
        SGCL_INLINE_HOT void set_on_end(function<void(bool)> f) {
            _on_end = std::move(f);
            if (_done) {
                _finish(true);
            }
        }

        // Reads the rest of the body and drops it, up to about `most` bytes
        // (a server between requests): true when the body came to its end.
        // The bytes are dropped where they lie, in the wire's buffer, which
        // is refilled when they are gone: no block of its own, nothing
        // copied; counted against the limit as a read is.
        SGCL_API async::task<bool> discard(uint64_t most) noexcept;

        // What the buffer holds of the rest, read without waiting: whether
        // the body could be finished from it (a response's close())
        SGCL_API bool discard_buffered();

        // The body given up part way (a response closed, a read that failed:
        // its limit, its decoding, the peer). HTTP/2: what came is dropped,
        // its window given back, and the stream reset (CANCEL) unless it had
        // ended, so that neither the stream nor the connection's window is
        // held by a body nobody reads (a stream both sides ended is gone from
        // the connection, and only its reader can give its bytes back).
        // Called by a user of the body (between enter and leave: a reader
        // after its own read failed) or by close()'s giving up, which no
        // user runs beside
        SGCL_INLINE_HOT void abandon() {
            if (_h2 && !_done && !_h2->drop_buffered() && !_h2->was_reset()) {
                _h2->owner->reset(_h2->id, h2::ErrorCode::cancel);
            }
            _finish(false);
        }

        // A user of the body for one operation that reads it (a read, a
        // response's whole text or bytes, the abandon after its failure):
        // false when the body was closed, the operation then touching
        // nothing of it (io::errc::closed). Every true is matched by one
        // leave(); the last user to leave a body closed beside it gives the
        // body up (close())
        SGCL_INLINE_HOT bool enter() {
            if (_claim.fetch_add(Reading, std::memory_order_seq_cst) & Closed) [[unlikely]] {
                leave();
                return false;
            }
            return true;
        }

        SGCL_INLINE_HOT void leave() {
            const uint32_t v = _claim.fetch_sub(Reading, std::memory_order_seq_cst) - Reading;
            if ((v & (Readers | Closed | GivingUp)) == Closed) [[unlikely]] {
                _last_user_gives_up();
            }
        }

        // The body given up from any thread, a read of it running or not (a
        // response's close(); package 1412, round 4). With no user, here:
        // what the buffer holds of the rest dropped, the end clean when that
        // was all of it, else abandon(). Beside a user: the running read
        // stopped as stop_read() stops it, and the last user to leave gives
        // the body up. A body that has ended is not stopped: its connection
        // may be serving another request. Every read from then on ends with
        // io::errc::closed. A second close() does nothing
        SGCL_API void close();

        // The reader done with the body before its end, from another task
        // while a read of it may wait (gRPC's call, its handler returned
        // with the requests unread; DESIGN 1412): the read that waits ends,
        // and every later one, so that the handler can return with the body
        // the server's again. HTTP/2: the stream's reading stopped
        // (io::errc::closed); the server resets the stream NO_ERROR after
        // its response (RFC 9113 §8.1), which gives back the window of what
        // came. HTTP/1.1: the connection's read deadline put in the past
        // (ETIMEDOUT), kept so by every later read's arming (_arm); the
        // server answers and closes the connection, the body not drained.
        // It touches only what is safe beside a read: the stream's lock, the
        // claim word, the connection's deadline. A body that has ended is
        // not stopped (its connection given back to a pool may carry
        // another request), and an end that comes after a stop is unclean:
        // the connection closed, never pooled (package 1412, round 4)
        SGCL_API void stop_read();

    private:
        // HTTP/2's first room for a body gathered whole: what has come, at
        // least 512 bytes (Go's io.ReadAll), not io's 8 KB block, so that a
        // stream whose body has not come yet holds little (DESIGN 564, P-D);
        // the growth doubles from it
        static constexpr size_t H2FirstRoom = 512;

        SGCL_INLINE_HOT void _first_room(io::detail::Gathered& all) const noexcept {
            if (_h2) {
                all.reserve(std::max(H2FirstRoom, _h2->buffered()));
            }
        }

        // HTTP/2: what came is dropped; before the end the stream is reset
        // (CANCEL): true when the body had ended
        SGCL_API bool _h2_discard();

        // Lent (DESIGN 827): the caller holds out's memory (async_read's
        // slice, read's caller, read_text's frame) and awaits the read at once
        SGCL_API async::task<expected<size_t, io::error>> _read(span<byte> out) noexcept;

        // Whether a body of a declared length is read straight into its
        // result (nothing read of it yet), the result's room grown with
        // what has come (IngressReserve), never past the length
        SGCL_API bool _declared() const noexcept;

        // What has come of the body and waits to be read: the wire's
        // buffer, an HTTP/2 stream's bytes
        SGCL_API size_t _arrived() const noexcept;

        // A body past its limit: 413 for the server, body_too_large for the reader
        io::error _too_large() {
            _error_status = 413;
            return _fail(net::detail::net_error(net::errc::body_too_large, "read", "body")).error();
        }

        // Before a read that goes to the connection (the buffer empty): the
        // read's deadline, the body's idle time from now (set_idle)
        SGCL_API void _arm() noexcept;

        // The body's bytes in the wire's buffer dropped, as far as they go
        // (to its end at most): how many of the body's own there were, the
        // framing's left out; the framing broken is an error
        SGCL_API expected<size_t, io::error> _drop_buffered() noexcept;

        struct Chunk {
            const byte* data = nullptr;
            size_t data_size = 0;
            int error = 0;
        };

        // One step of the decoder over the buffer; the data it hands back
        // stays in the buffer until the caller has copied it (the buffer is
        // consumed past it at once, which is safe: nothing refills it
        // before the copy)
        SGCL_API Chunk _chunked_step(size_t room) noexcept;

        // The wire's bytes of the body dropped: zeroed first when set_wipe
        SGCL_API void _consume(size_t n) noexcept;

        // A chunk's data zeroed in the wire's buffer when set_wipe, once
        // copied or dropped
        SGCL_API void _wipe_chunk(const Chunk& c) noexcept;

        SGCL_API io::error _framing_error() noexcept;

        expected<size_t, io::error> _fail(const io::error& e) {
            _failed = e;
            if (!_error_status) {
                _error_status = e.code() == std::errc::timed_out ? 408 : 400;   // 408: the body's bytes stopped coming (set_idle, read_timeout)
            }
            _finish(false);
            return fail(e);
        }

        // The end claimed once (Ended), its callback taken by the claimer:
        // clean only when the body was read to its end and no stop came
        // before the claim (a stop's past deadline may still reach the
        // connection, which is then closed, never given back to a pool)
        SGCL_API void _finish(bool clean);

        // The claim word (_claim): the users running and what was asked of
        // the body, one atomic word whose read-modify-writes are ordered
        // among themselves, so that of two sides (a stop and the end, a
        // close and a read) one always sees the other (package 1412, round 4)
        static constexpr uint32_t Reading = 1;          // a user running: the low 16 bits count them
        static constexpr uint32_t Readers = 0xFFFF;
        static constexpr uint32_t Stopped = 1u << 16;   // a stop before the end: reads end, the end is unclean
        static constexpr uint32_t Closed = 1u << 17;    // close(): every read from then on ends with io::errc::closed
        static constexpr uint32_t GivingUp = 1u << 18;  // close()'s giving up claimed (by close() or the last user)
        static constexpr uint32_t Ended = 1u << 19;     // the end claimed (_finish): the callback taken

        // The running read ended: HTTP/2's stream stops its reading, the
        // connection of HTTP/1.1 gets a past read deadline
        SGCL_API void _stop();

        // What a close() asks once no user runs: the rest dropped where it
        // lies in the buffer, else the body abandoned
        SGCL_API void _give_up();

        // The last user of a closed body gives it up, once (GivingUp claimed)
        SGCL_API void _last_user_gives_up();

        // A read that failed beside a close(): io::errc::closed, the error
        // the stop made (a past deadline, a stopped stream) not the reader's
        SGCL_API io::error _stop_error(const io::error& e) const;

        static io::error _closed_error() {
            return io::error(io::errc::closed, "read", "body");
        }

        tracked_ptr<Wire> _wire;
        BodyFraming _framing;
        uint64_t _limit;
        uint64_t _remaining = 0;
        uint64_t _read_total = 0;
        // plain: a chunk line at most MaxLine (4 KB) and the trailers at most max_trailer (32 KB by default) (DESIGN 886)
        optional<ChunkedDecoder> _chunked;   // a chunked body's, made by its first step
        headers _no_trailers;
        optional<io::error> _failed;
        function<async::task<expected<void, io::error>>()> _before;
        function<void(bool)> _on_end;
        int _error_status = 0;
        bool _done = false;
        bool _response;
        bool _wipe = false;                  // set_wipe: a secret body (DESIGN 1608)
        tracked_ptr<h2::StreamState> _h2;
        tracked_ptr<BodyMemory> _memory;     // a body in memory (no _wire): its bytes
        duration _idle = duration::zero();   // set_idle: a server's body of HTTP/1.1
        time_point _cap;
        std::atomic<uint32_t> _claim{0};     // the users, the stop, the close and the end (Reading … Ended): other tasks write it
    };
}

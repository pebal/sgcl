//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/ip.h>
#include <src/core/detail/counted_memory.h>
#include <src/net/http/detail/chunks.h>
#include <src/net/http/detail/h2/connection.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/request_check.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/http/detail/server_state.h>
#include <src/net/detail/limits.h>
#include <src/net/detail/write_part.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <src/net/http/detail/wire_state.h>
#include <src/net/http/request_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

// The server's HTTP/2 (RFC 9113): one connection, after ALPN chose "h2" or
// the client's preface came on a plain connection (h2c by prior knowledge).
// The connection's task reads frames into the machine (connection.h) under
// the connection's lock; a request that opens a stream runs the server's
// handler as in HTTP/1.1, in a task of its own, its body read from the
// stream (Body over h2::StreamState), its response written through a
// WriterImpl on the stream (HEADERS, DATA within the windows, a flush as
// DATA without END_STREAM). One task writes: whatever the machine has to
// send is taken under the lock and written by it, in order.
namespace sgcl::inline v1::net::http::detail::h2 {
    SGCL_INLINE_HOT int64_t now_ns() noexcept {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
    }

    // A stream of the server's: the request it carries
    struct ServerStream final : StreamState {
        tracked_ptr<RequestImpl> req;
        bool started = false;
        bool small_body = false;       // a body of at most SmallBody bytes declared, no Expect: its handler starts with its first bytes
        bool deferred = false;         // its turn came before them: it starts when they come
        bool body_came = false;        // DATA with bytes, or the end, came
        BodyCount count;               // the DATA against the content-length (§8.1.1)
        int64_t read_by = 0;           // the request's body whole by then (ns; 0: no limit, or it came)
        int64_t write_by = 0;          // the response whole by then (ns; 0: no limit)

        SGCL_INLINE_HOT ServerStream(uint32_t id, tracked_ptr<StreamOwner> owner) noexcept
        : StreamState(id, std::move(owner)) {
        }
    };

    // A request whose declared body is at most this many bytes, and which
    // does not ask Expect: 100-continue, has its handler started with the
    // body's first bytes (or its end), not with its HEADERS: it does not
    // start only to wait for a DATA that comes in the next record (the TLS
    // POST profile: a park and a wake of the handler per request). Go starts
    // the handler with the HEADERS; what the handler sees is the same
    inline constexpr uint64_t SmallBody = 16 * 1024;

    // The streams of a connection whose handlers run or wait, by their
    // identifiers: open addressing in one managed array (it holds the
    // streams' words), deletion by backward shift as the machine's
    // StreamTable does (no tombstones gather). 64 slots at first (1 KB),
    // twice as many past half full, back to 64 when its last stream leaves
    // (a burst's room does not stay with an idle connection): a connection
    // has a few streams at once, and only a queue of requests waiting for
    // a handler grows it, bounded by the machine's limit against rapid
    // reset (4 × max_concurrent_streams waiting, then GOAWAY). Nothing is
    // allocated for a stream in a table that has room (sgcl::map took a
    // node).
    // A range of its slots in use: `for (auto& [id, st] : streams)`
    SGCL_API extern constinit std::atomic<size_t> stream_table_high;   // the largest table a connection grew to (the tests look)

    // The output of a connection not yet written (the machine's, and what
    // the writer has in hand) at which the connection stops making more: no
    // new request's handler starts and a handler's DATA waits, until the
    // writer has taken it down to half. The reader goes on (the client's
    // SETTINGS acknowledgement, WINDOW_UPDATE and RST_STREAM still read):
    // what the machine answers by itself is bounded by its count of control
    // frames, the streams by max_concurrent_streams. A client that opens its
    // windows and stops reading while it sends requests (CVE-2019-9517) holds
    // about this much, not what its requests would make; Go's handler waits
    // for each frame it writes
    inline constexpr size_t OutputHighWater = net::detail::Backlog::DefaultHighWater;
    SGCL_API extern constinit std::atomic<size_t> output_high;   // the most output a connection held unwritten (the tests look)

    class ServerStreams {
    public:
        struct Slot {
            uint32_t id = 0;   // 0: empty
            tracked_ptr<ServerStream> st;
        };

        class iterator {
        public:
            SGCL_INLINE_HOT iterator(Slot* p, Slot* end) noexcept
            : _p(p), _end(end) {
                _skip();
            }

            SGCL_INLINE_HOT Slot& operator*() const noexcept {
                return *_p;
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                ++_p;
                _skip();
                return *this;
            }

            SGCL_INLINE_HOT bool operator!=(const iterator& o) const noexcept {
                return _p != o._p;
            }

        private:
            Slot* _p;
            Slot* _end;

            void _skip() noexcept {
                while (_p != _end && _p->id == 0) {
                    ++_p;
                }
            }
        };

        static constexpr size_t Initial = 64;

        SGCL_INLINE_HOT ServerStreams() noexcept
        : _slots(Initial) {
        }

        tracked_ptr<ServerStream> find(uint32_t id) const noexcept {
            const Slot* s = _slots.data();
            for (size_t i = _home(id);; i = (i + 1) & _mask()) {
                if (s[i].id == id) {
                    return s[i].st;
                }
                if (s[i].id == 0) {
                    return tracked_ptr<ServerStream>();
                }
            }
        }

        SGCL_INLINE_HOT void insert_or_assign(uint32_t id, tracked_ptr<ServerStream> st) noexcept {
            if (Slot* s = _at(id)) {
                s->st = std::move(st);
                return;
            }
            if (2 * (_size + 1) > _slots.size()) {
                _grow();
            }
            _place(id, std::move(st));
            ++_size;
        }

        void erase(uint32_t id) noexcept {
            Slot* s = _at(id);
            if (!s) {
                return;
            }
            Slot* d = _slots.data();
            size_t i = size_t(s - d);
            d[i] = Slot();
            --_size;
            for (size_t j = (i + 1) & _mask(); d[j].id != 0; j = (j + 1) & _mask()) {
                const size_t h = _home(d[j].id);
                // j's entry may move to i when its home is not in (i, j]
                const bool stays = i <= j ? (i < h && h <= j) : (i < h || h <= j);
                if (!stays) {
                    d[i] = std::move(d[j]);
                    d[j] = Slot();
                    i = j;
                }
            }
            if (_size == 0 && _slots.size() > Initial) [[unlikely]] {
                _slots = vector<Slot>(Initial);
            }
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _size == 0;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _size;
        }

        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _slots.size();
        }

        SGCL_INLINE_HOT iterator begin() noexcept {
            return iterator(_slots.data(), _slots.data() + _slots.size());
        }

        SGCL_INLINE_HOT iterator end() noexcept {
            return iterator(_slots.data() + _slots.size(), _slots.data() + _slots.size());
        }

    private:
        vector<Slot> _slots;
        size_t _size = 0;

        SGCL_INLINE_HOT size_t _mask() const noexcept {
            return _slots.size() - 1;
        }

        SGCL_INLINE_HOT size_t _home(uint32_t id) const noexcept {
            return size_t(uint64_t(id) * 0x9E3779B97F4A7C15ull >> 32) & _mask();
        }

        Slot* _at(uint32_t id) noexcept {
            Slot* s = _slots.data();
            for (size_t i = _home(id);; i = (i + 1) & _mask()) {
                if (s[i].id == id) {
                    return &s[i];
                }
                if (s[i].id == 0) {
                    return nullptr;
                }
            }
        }

        void _place(uint32_t id, tracked_ptr<ServerStream> st) noexcept {
            Slot* s = _slots.data();
            size_t i = _home(id);
            while (s[i].id != 0) {
                i = (i + 1) & _mask();
            }
            s[i].id = id;
            s[i].st = std::move(st);
        }

        void _grow() noexcept {
            vector<Slot> old = std::move(_slots);
            _slots = vector<Slot>(old.size() * 2);
            for (auto& x : old) {
                if (x.id) {
                    _place(x.id, std::move(x.st));
                }
            }
            size_t high = stream_table_high.load(std::memory_order_relaxed);
            while (_slots.size() > high && !stream_table_high.compare_exchange_weak(high, _slots.size(), std::memory_order_relaxed)) {
            }
        }
    };

    // Why a connection's streams can no longer be read or written: the
    // server closed the connection (its close() or shutdown(), decided by
    // the server's own act, never by the connection's state, which the
    // writer's failed write sets too), the writer's write failed (its
    // error: the client gone, write_idle_timeout), or the client ended it
    // (the stream's reset) (DESIGN 1620)
    enum class EndCause : uint8_t { reset, closed, written };

    struct EndReason {
        EndCause cause = EndCause::reset;
        optional<io::error> written;   // the writer's failed write's error (EndCause::written)
    };

    // The error a stream's read or write answers for that reason:
    // io::errc::closed where the server closed the connection, as over
    // HTTP/1.1 (close.md); the writer's own error where its write failed;
    // the stream's reset (ECONNRESET) where the client ended it
    SGCL_API io::error ended_error(const char* op, const EndReason& why) noexcept;

    class ServerH2 final : public StreamOwner {
    public:
        SGCL_INLINE_HOT ServerH2(net::connection c, tracked_ptr<ServerImpl> s, tracked_ptr<detail::ServerSettings> cfg, tracked_ptr<ServerConn> node) noexcept
        : _c(std::move(c))
        , _s(std::move(s))
        , _cfg(std::move(cfg))
        , _node(std::move(node))
        , _m(*this, _machine_settings(*_cfg))
        , _wake(1) {
            _remote = _c.remote_endpoint();
        }

        // --- the machine's events (under the lock) ----------------------------

        SGCL_API ErrorCode on_request(uint32_t id, Block&& b, bool end_stream, bool start) noexcept;

        SGCL_INLINE_HOT void on_start(uint32_t id) noexcept {
            if (auto st = _find(id)) {
                _turn(*st);
            } else {
                _to_start.push_back(id);   // gone: _start_waiting gives its place back
            }
        }

        // A request's turn to run: now, or with its body's first bytes
        // (SmallBody)
        SGCL_INLINE_HOT void _turn(ServerStream& st) noexcept {
            if (st.small_body && !st.body_came) {
                st.deferred = true;
                return;
            }
            _to_start.push_back(st.id);
        }

        // Its body's first bytes (or its end) came: a deferred start is due
        SGCL_INLINE_HOT void _body_came(ServerStream& st) noexcept {
            st.body_came = true;
            if (st.deferred) {
                st.deferred = false;
                _to_start.push_back(st.id);
            }
        }

        SGCL_API void on_trailers(uint32_t id, Block&& b);

        SGCL_API void on_data(uint32_t id, const uint8_t* p, size_t n, bool end_stream);

        SGCL_INLINE_HOT void on_reset(uint32_t id, ErrorCode code) {
            if (auto st = _find(id)) {
                st->dropped = true;   // the machine gave back what the stream held
                st->unread_dropped = 0;   // ...the bytes of a malformed body among them (a reset in the same feed)
                st->reset_by(code);
                _backlog.poke();   // its handler, waiting for the output to go down, sees the reset
                _forget_unstarted(*st);
            }
        }

        // A stream reset before its handler started (by the peer, or by us:
        // a malformed body, its read_timeout) never starts: it leaves the
        // table at once, so that the connection can go idle (a stream left
        // there was waited for by nobody: the machine skips a reset one when
        // its turn comes). Its turn had come (deferred, or among _to_start):
        // _start_waiting gives the place back, finding it gone. Under the lock
        SGCL_INLINE_HOT void _forget_unstarted(ServerStream& st) {
            if (st.started) {
                return;
            }
            const uint32_t id = st.id;
            const bool held = st.deferred;
            st.deferred = false;
            _streams.erase(id);
            if (held) {
                _to_start.push_back(id);
            }
            _idle_if_empty();
        }

        // No stream left (under the lock): idle, for shutdown() to close it
        // as it closes an idle connection of HTTP/1.1 (the reader, waiting
        // for bytes, takes it back when they come), and the reader's wait
        // bounded by idle_timeout from now: a connection whose last stream
        // ended while its reader waited (a handler's end, a reset by the
        // ticker) was closed only once the peer sent a frame
        SGCL_API void _idle_if_empty() noexcept;

        SGCL_API void on_window(uint32_t id);

        SGCL_INLINE_HOT void on_goaway(uint32_t, ErrorCode) noexcept {
        }

        SGCL_INLINE_HOT void on_ping_ack(const uint8_t*) noexcept {
        }

        // --- StreamOwner ---------------------------------------------------------

        expected<void, io::error> send_headers(uint32_t id, const FieldBlock& block, bool end_stream) override {
            bool sent = false;
            bool ended = false;
            EndReason why;
            {
                std::lock_guard<std::mutex> g(_lock);
                // encoded only when it will go: the encoder's table is the
                // peer's decoder's (RFC 7541 §2.2). Not once the connection
                // has ended (_closing): its streams are reset for their
                // handlers, while the machine still has them open
                ended = _closing;
                if (ended) {
                    why = _end_reason();
                }
                if (!ended && !_m.failed() && _m.sendable(id)) {
                    _block.clear();
                    _m.encoder().begin_block(_block);
                    block.encode(_m.encoder(), _block);
                    sent = _m.send_headers(id, reinterpret_cast<const uint8_t*>(_block.data()), _block.size(), end_stream);
                    give_back_room(_block);
                    _measure();
                }
            }
            _kick();
            if (!sent) {
                return unexpected(ended ? ended_error("write", why) : stream_reset_error("write", ErrorCode::cancel));
            }
            return {};
        }

        SGCL_API expected<size_t, io::error> send_now(uint32_t id, const FieldBlock* block, bool headers_end, const BodyBuffer* data, bool end_stream) override;

        async::task<expected<void, io::error>> send_data(uint32_t id, span<const byte> data, bool end_stream) noexcept override {
            return _send_data(tracked_ptr<ServerH2>(this), id, data, {}, end_stream, false);
        }

        async::task<expected<void, io::error>> send_block(uint32_t id, slice<const byte> data, bool end_stream) noexcept override {
            return _send_data(tracked_ptr<ServerH2>(this), id, data, data.owner(), end_stream, true);
        }

        // The blocks kept until the write that sends them in place is done
        // (the pump gives them back after its next write)
        SGCL_API void retire(BodyBuffer& body) override;

        // Under the lock: a block's piece as DATA in place when it is worth
        // a piece of the write of its own, else copied
        SGCL_INLINE_HOT size_t _send_block_now(uint32_t id, const slice<const byte>& s, bool end_stream) noexcept {
            if (s.size() < InPlaceMin) {
                return _m.send_data(id, reinterpret_cast<const uint8_t*>(s.data()), s.size(), end_stream);
            }
            return _m.send_data_in_place(id, s, end_stream);
        }

        // The bytes as DATA within the windows and below the output's mark
        // (OutputHighWater): a step queues what both allow, then waits for
        // the window (writable) or for the writer to take the output down
        // (the backlog, a wait that a reset of the stream ends too: poke),
        // whichever stopped it; the stream looked at again after each wait
        // `data` where it lies, `keep` its owner: a block's (in place, the
        // pieces sent as slices of it) or nothing (copied, the caller's
        // bytes lent to the task's end)
        SGCL_API static async::task<expected<void, io::error>> _send_data(tracked_ptr<h2::ServerH2> h, uint32_t id, span<const byte> data, tracked_ptr<const void> keep, bool end_stream, bool in_place) noexcept;

        // The bytes a reader took given back. Not once the machine let the
        // stream go reset (dropped): it gave back what the stream held then,
        // these among them when the reader took them before the reset and
        // gives them back after it (the stream's lock is let go first)
        void consumed(StreamState& s, size_t n) override {
            {
                std::lock_guard<std::mutex> g(_lock);
                if (s.dropped) {
                    return;
                }
                _m.consumed(s.id, n);
            }
            _kick();
        }

        void reset(uint32_t id, ErrorCode code) override {
            {
                std::lock_guard<std::mutex> g(_lock);
                auto st = _find(id);
                if (st) {
                    st->unread_dropped += st->reset_by(code);
                    _backlog.poke();
                }
                _let_go(st, id, code);
            }
            _kick();
        }

        // RST_STREAM from us (under the lock): the machine gives back what
        // the stream held when it has it; when it let it go before (both
        // sides ended: a body the handler left unread, the response whole),
        // the bytes dropped unread are given back here, or the connection's
        // window would shrink by them for good
        void _let_go(const tracked_ptr<ServerStream>& st, uint32_t id, ErrorCode code) noexcept {
            if (_m.reset(id, code)) {
                if (st) {
                    st->dropped = true;
                    st->unread_dropped = 0;
                }
            } else if (st && !st->dropped && st->unread_dropped) {
                _m.consumed(id, st->unread_dropped);
                st->unread_dropped = 0;
            }
        }

        // Under the lock: why the streams' reads and writes fail, the
        // reason decided at the end (_closing), or before it the one that
        // stands now (the writer gone: the server's close, its failed
        // write, or the end's close of the backlog)
        SGCL_API EndReason _end_reason() const noexcept;

        // --- the connection's tasks -----------------------------------------------

        // The connection's reader: frames fed to the machine until the end
        SGCL_API static async::task<> serve(tracked_ptr<h2::ServerH2> h, tracked_ptr<Wire> wire) noexcept;

    private:
        net::connection _c;
        tracked_ptr<ServerImpl> _s;
        tracked_ptr<detail::ServerSettings> _cfg;
        tracked_ptr<ServerConn> _node;
        std::mutex _lock;
        // plain: counted (DESIGN 1412): the connection's machine, its buffers counted plain memory (connection.h, hpack.h):
        // the HPACK tables, at most the header table size the endpoints set (4 KB by default), the stream table, and one
        // frame's buffers, a field block up to its limit; the block's, the output's and the decoder's room given back at the
        // connection's end (let_go_room); HttpDroppedPlain.AFieldBlockNeverEndedLeavesNoPlainMemory (DESIGN 886, 1388)
        ServerConnection<ServerH2> _m;
        ServerStreams _streams;
        // plain: counted (DESIGN 1412): the stream ids of one feed's requests to start, at most the streams the connection
        // allows, given back past 16 when it empties (IdQueue)
        connection_detail::IdQueue _to_start;   // requests to start, gathered under the lock, started after it (in order, popped at the front)
        // plain: counted (DESIGN 1412): the stream ids of one feed's malformed requests, cleared after the feed, given back at the
        // connection's end (serve); 4 bytes a stream, under what a let-go loop can see: its path run by
        // HttpDroppedPlain.AMalformedFieldBlockLeavesNoPlainMemory
        sgcl::detail::CountedVector<uint32_t> _malformed;    // streams to reset PROTOCOL_ERROR once feed returns
        // plain: counted (DESIGN 1412): one field block being encoded, its room kept up to KeepRoom (64 KB); given back at the
        // connection's end (serve); HttpDroppedPlain.AFieldBlockNeverEndedLeavesNoPlainMemory (DESIGN 886, 1388)
        Bytes _block;                        // a field block being encoded (under the lock; its room kept up to KeepRoom)
        // plain: counted (DESIGN 1412): one burst's output, its room kept up to KeepRoom (64 KB); given back at the connection's
        // end (serve); HttpDroppedPlain.AFieldBlockNeverEndedLeavesNoPlainMemory (DESIGN 886, 1388)
        Bytes _send;                         // the output's own bytes, taken by the writer (swapped with the machine's, which gives a burst's room back)
        vector<ServerConnection<ServerH2>::OutPiece> _send_pieces;   // the DATA payloads in place among them, slices of their blocks
        vector<net::detail::WritePart> _parts;   // the write's pieces in order (the writer's, kept for its room): the queued pieces with their owners, the rest lent from _send
        tracked_ptr<ByteChunk> _retired;     // body blocks queued in place, back to the pool after the next write (under the lock)
        tracked_ptr<ByteChunk> _retired_last;

        // A block's piece shorter than this is copied into the output, not
        // sent as a piece of its own
        static constexpr size_t InPlaceMin = 512;
        // The pieces of a write the writer's vector keeps between writes
        static constexpr size_t PartsKeep = 2 * ServerConnection<ServerH2>::PiecesKeep + 1;
        async::channel<void> _wake;          // something to send (a signal, one held)
        async::event _pump_done;
        async::wait_group _handlers;
        net::endpoint _remote;
        bool _closing = false;
        EndCause _end_cause = EndCause::reset;   // why the connection ended, set with _closing (under the lock)
        optional<io::error> _written;            // the writer's failed write's error, set before it closes the connection (under the lock)
        time_point _idle_until;   // without streams: the idle_timeout's deadline, from when the last stream went (none while streams are open)
        net::detail::Backlog _backlog{OutputHighWater};   // the output not yet written, against OutputHighWater
        size_t _in_flight = 0;               // what the writer took and is writing (under the lock)
        std::atomic<bool> _held{false};      // requests not started for the mark: the writer starts them below it

        SGCL_INLINE_HOT static h2::ServerSettings _machine_settings(const detail::ServerSettings& cfg) noexcept {
            h2::ServerSettings m;
            m.max_concurrent_streams = cfg.max_concurrent_streams;
            m.max_header_list_size = uint32_t(std::min<size_t>(cfg.max_header_bytes, 0xFFFFFFFFu));
            return m;
        }

        SGCL_INLINE_HOT tracked_ptr<ServerStream> _find(uint32_t id) noexcept {
            return _streams.find(id);
        }

        SGCL_INLINE_HOT void _kick() {
            _wake.try_send();
        }

        // Under the lock, after the output changed: the backlog is the
        // machine's output and what the writer has in hand
        SGCL_INLINE_HOT void _measure() {
            const size_t pending = _m.pending_output() + _in_flight;
            _backlog.set(pending);
            if (pending > output_high.load(std::memory_order_relaxed)) [[unlikely]] {
                size_t high = output_high.load(std::memory_order_relaxed);
                while (pending > high && !output_high.compare_exchange_weak(high, pending, std::memory_order_relaxed)) {
                }
            }
        }

        // The pieces of the write in order: the output's own bytes up to
        // each payload in place, the payload, and the bytes after the last
        SGCL_API void _gather() noexcept;

        // The requests whose turn came, started (after the lock: a handler
        // may call the connection at once). Not while the output is at its
        // mark: a handler started then would only add to it (a peer that
        // does not read, its requests answered at once, CVE-2019-9517); the
        // writer starts them once it has taken the output down (_pump).
        // The mark is looked at before each start (the handlers started
        // just before may have reached it), under the lock the output is
        // measured under: the rest are held for the writer. Once the writer
        // is gone (the backlog closed) none is started: their places are
        // given back. Each start counted in _handlers under the lock, so
        // that the end (_closing set under it) awaits every handler started
        // before it
        SGCL_API void _start_waiting();

        // A handler's end: its place to the next request, its stream
        // forgotten; at shutdown, the connection's GOAWAY
        SGCL_API void _release(uint32_t id);

        // One request: routed, its handler run, its response finished
        SGCL_API static async::task<> _run(tracked_ptr<h2::ServerH2> h, tracked_ptr<ServerStream> st) noexcept;

        // The one writer: the machine's output, taken under the lock, sent
        // in order; after the last GOAWAY with every stream closed, the
        // connection closed (the reader waiting on it wakes). The output is
        // taken whole, its own bytes swapped out (no copy) and the DATA
        // payloads in place as pieces among them: one write of the pieces
        // (a sendmsg; over TLS sealed from where they lie). The body
        // blocks retired before the take go back to the pool once that
        // write is done: every piece of them was in it or in one before
        SGCL_API static async::task<> _pump(tracked_ptr<h2::ServerH2> h) noexcept;

        // The time for the machine (SETTINGS unanswered, streams starved of
        // window: connection.h) and for the streams' read_timeout,
        // body_idle_timeout and write_timeout: a request whose body has not
        // come whole by its read_timeout, or whose handler has waited in a
        // read of it for body_idle_timeout with nothing come (HTTP/1.1's
        // rule, per read; its reads fail with ETIMEDOUT), is reset CANCEL
        // (its handler's reads fail), a response not whole by its
        // write_timeout is reset INTERNAL_ERROR (as Go's onWriteTimeout); the
        // connection lives. Once a second, or a quarter of the shorter
        // timeout (10 ms at least): a stream is reset up to a period late
        //
        // The ticker holds the connection weakly: asleep, it keeps nothing
        // of it alive, and a connection that has ended is garbage at once,
        // not a tick later (with its server, its buffers, its TLS state)
        SGCL_API static int64_t _tick_period(const detail::ServerSettings& cfg) noexcept;

        static async::task<> _ticker(weak_ptr<ServerH2> weak, int64_t period) noexcept {
            do {
                co_await async::after(std::chrono::nanoseconds(period));
            } while (_tick(weak));
        }

        // One tick, in a frame of its own on the worker's stack: true while the
        // ticker sleeps on. The connection, held while the tick runs, its
        // lock's guard and the walk over its streams lie in this call's frame,
        // never in the ticker's, which keeps only the weak pointer and its
        // sleep in every build: a build without optimization keeps every local
        // of a coroutine in its frame, and the guard's reference to the
        // connection's lock, which no destructor clears, held the connection
        // there for as long as the ticker slept. Not noexcept: what a tick
        // throws (a wake that starts a worker) reaches the ticker's promise, as
        // it did when the body lay in the coroutine
        SGCL_API SGCL_NOINLINE static bool _tick(const weak_ptr<ServerH2>& weak);
    };

    // The connection's HTTP/2, from its first byte (the wire holds what
    // was read of it already)
    SGCL_API async::task<> serve(tracked_ptr<ServerImpl> s, tracked_ptr<detail::ServerSettings> cfg, tracked_ptr<ServerConn> node, tracked_ptr<Wire> wire) noexcept;
}

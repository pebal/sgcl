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
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/headers.h>
#include <src/net/http/detail/h2/client_connection.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/h2/request_check.h>
#include <src/net/http/detail/h2/stream.h>
#include <src/net/detail/write_part.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/map.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <system_error>
#include <utility>

// The client's HTTP/2 (RFC 9113): one connection to an origin shared by the
// requests to it, a stream each (the client's pool holds it, client.h). The
// connection's task reads frames into the machine (client_connection.h)
// under the connection's lock; a request opens a stream (its field block
// encoded under the same lock), sends its body as DATA within the windows,
// and waits for its response's head; the response's body is a Body over
// the stream (h2::StreamState), its window given back as it is read. One
// task writes: whatever the machine has to send is taken under the lock
// and written by it, in order. A request's deadlines (the whole exchange,
// the head) are timers on its stream: past one, the stream is reset
// (CANCEL) and its reader gets ETIMEDOUT; the connection lives.
namespace sgcl::inline v1::net::http::detail {
    class Wire;
}

namespace sgcl::inline v1::net::http::detail::h2 {
    // A test's look at the client reader's room after each consume (DESIGN
    // 1608: no byte of a secret body left in it outside what is buffered)
    SGCL_API extern constinit std::atomic<void (*)(const Wire&)> read_room_test_hook;

    SGCL_INLINE_HOT int64_t client_clock_ns() noexcept {
        return std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
    }

    inline io::error timed_out_error(const char* op) noexcept {
        return io::error(error_code(ETIMEDOUT, std::system_category()), op, "HTTP/2 stream");
    }

    // A request's stream: what the connection's events leave for the
    // request's task (under the connection's lock, then read by the task
    // after `headed` signals)
    struct ClientStream final : StreamState {
        enum class Fate : uint8_t {
            open,
            headed,        // the final head came
            refused,       // REFUSED_STREAM: never processed, retried whatever the method (§8.7)
            unprocessed,   // above the last of the server's GOAWAY: never processed (§6.8)
            reset,         // reset by the server or by the machine
            lost,          // the connection ended before the head
            too_large,     // the head past max_header_list_size
            malformed,     // no :status, a pseudo-field unknown, a bad length
            timed_out,
            closed         // the client was closed before the head (close_now): never retried
        };

        async::channel<void> headed;               // the fate settled (a signal, one held)
        tracked_ptr<ResponseImpl> head;            // the final response, once headed
        Fate fate = Fate::open;
        bool head_request = false;                 // HEAD: no body whatever the length says
        bool sent_all = false;                     // END_STREAM sent
        bool remote_ended = false;                 // END_STREAM received
        std::atomic<bool> expired = {false};       // a deadline passed (the timer's thread)
        bool wants_informational = false;          // the 1xx kept for the request (a reverse proxy forwards them)
        int interim = 0;                           // the 1xx that came: at most Max1xx
        BodyCount count;                           // the DATA against the response's content-length (§8.1.1)
        size_t head_later = 0;                     // HEAD's DATA not yet given back (after the feed)
        bool malformed = false;                    // its body broke its length (or its trailers §8.2): reset after the feed, what comes dropped
        vector<pair<int, http::headers>> informational;   // the 1xx that came, not yet taken (under the connection's lock)
        tracked_ptr<async::detail::Timer> deadline;
        tracked_ptr<async::detail::Timer> head_deadline;

        SGCL_INLINE_HOT explicit ClientStream(tracked_ptr<StreamOwner> owner) noexcept
        : StreamState(0, std::move(owner)), headed(1) {
        }

        SGCL_API void cancel_timers() noexcept;
    };

    // The connection's settings the client gives
    struct TransportSettings {
        ClientSettings machine;
        duration idle_timeout;      // a connection without streams this long: GOAWAY and closed
        uint64_t max_body_bytes = 0;
    };

    class ClientH2 final : public StreamOwner {
    public:
        SGCL_INLINE_HOT ClientH2(net::connection c, const TransportSettings& s) noexcept
        : _c(std::move(c)), _idle_timeout(s.idle_timeout), _m(*this, s.machine), _wake(1) {
            _last_active = client_clock_ns();
        }

        // Called once, when the connection leaves service (its pool forgets it)
        SGCL_INLINE_HOT void set_on_closed(function<void()> f) noexcept {
            _on_closed = std::move(f);
        }

        // --- the pool's side ------------------------------------------------------

        // A place for one request (a stream it will open); false when the
        // connection takes no more (going away, closed, its streams full)
        SGCL_INLINE_HOT bool reserve() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            if (_closed || _drained || !_m.can_open() || _m.open_streams() + _reserved >= _m.stream_limit()) {
                return false;
            }
            ++_reserved;
            return true;
        }

        SGCL_INLINE_HOT void unreserve() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            if (_reserved) {
                --_reserved;
            }
        }

        // The server's limit of streams, once its SETTINGS came (0 before):
        // a second connection to the origin starts from it, not from 100
        SGCL_INLINE_HOT uint32_t learned_limit() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _m.peer_settings_received() ? _m.stream_limit() : 0;
        }

        // Whether the connection may take requests at all (not going away)
        SGCL_INLINE_HOT bool usable() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return !_closed && !_drained && !_m.goaway_received() && !_m.failed();
        }

        // The request's stream opened with its field block, the reservation
        // used: false when it could not open (the connection went away or
        // its limit fell meanwhile: the caller goes to another)
        bool open(const tracked_ptr<ClientStream>& st, const FieldBlock& block, bool end_stream) {
            if (block.secret) {
                return _open_secret(st, block, end_stream);
            }
            uint32_t id = 0;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (_reserved) {
                    --_reserved;
                }
                // encoded only when it will go: the encoder's table is the
                // server's decoder's (RFC 7541 §2.2)
                if (!_closed && !_drained && _m.can_open()) {
                    _block.clear();
                    _m.encoder().begin_block(_block);
                    block.encode(_m.encoder(), _block);
                    id = _m.open_stream(reinterpret_cast<const uint8_t*>(_block.data()), _block.size(), end_stream);
                    give_back_room(_block);
                }
                if (id) {
                    st->id = id;
                    st->sent_all = end_stream;
                    _streams.insert_or_assign(id, st);
                    _last_active = client_clock_ns();
                }
            }
            _kick();
            return id != 0;
        }

        // What became of a request's stream (open while nothing yet)
        SGCL_INLINE_HOT ClientStream::Fate fate_of(const tracked_ptr<ClientStream>& st) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return st->fate;
        }

        // The informational responses that came for the stream, taken
        SGCL_INLINE_HOT vector<pair<int, http::headers>> take_informational(const tracked_ptr<ClientStream>& st) noexcept {
            std::lock_guard<std::mutex> g(_lock);
            vector<pair<int, http::headers>> out = std::move(st->informational);
            st->informational = vector<pair<int, http::headers>>();
            return out;
        }

        // A request's deadlines as timers on its stream: past one the stream
        // is reset and its reader and the request's task learn ETIMEDOUT.
        // The timers hold the stream weakly (as a descriptor's deadline
        // does): a cancelled one waits in the timers' heap until it is
        // swept, and one that held the stream would keep it, and through
        // it the connection, alive until then
        SGCL_INLINE_HOT void arm(const tracked_ptr<ClientStream>& st, time_point deadline, time_point head_deadline) {
            weak_ptr<void> target(st);
            if (deadline != time_point()) {
                st->deadline = async::detail::add_weak_timer(deadline, target, &ClientH2::_expire);
            }
            if (head_deadline != time_point()) {
                st->head_deadline = async::detail::add_weak_timer(head_deadline, target, &ClientH2::_expire_head);
            }
        }

        // --- the machine's events (under the lock) ------------------------------

        SGCL_API ErrorCode on_response(uint32_t id, Block&& b, bool end_stream, bool informational);

        SGCL_API void on_trailers(uint32_t id, Block&& b);

        SGCL_INLINE_HOT void on_data(uint32_t id, const uint8_t* p, size_t n, bool end_stream) {
            if (auto st = _find(id)) {
                _deliver(st, p, n, end_stream);   // a secret body's payload zeroed in the read room by the reader's consume (wipes; DESIGN 1608)
            }
        }

        SGCL_INLINE_HOT void _deliver(const tracked_ptr<ClientStream>& st, const uint8_t* p, size_t n, bool end_stream) {
            if (st->malformed) {
                st->unread_dropped += n;   // reset once feed returns: dropped, given back then
                return;
            }
            if (st->head_request) {
                // HEAD: a body's bytes are not the response's (§8.1),
                // given back on the stream once feed returns
                if (n && !st->head_later) {
                    _head_later.push_back(st);
                }
                st->head_later += n;
                n = 0;
            } else if (!st->count.data(n, end_stream)) {
                _malformed_body(st, n);   // §8.1.1: DATA past the content-length, or an end short of it
                return;
            }
            st->add(p, n, end_stream);
            if (end_stream) {
                st->remote_ended = true;
                _forget_if_done(st);
            }
        }

        SGCL_API void on_reset(uint32_t id, ErrorCode code);

        SGCL_INLINE_HOT void on_unprocessed(uint32_t id) {
            if (auto st = _find(id)) {
                st->dropped = true;
                st->unread_dropped = 0;
                _streams.erase(id);
                st->fate = ClientStream::Fate::unprocessed;
                st->reset_by(ErrorCode::refused_stream);
                st->headed.try_send();
            }
        }

        SGCL_API void on_window(uint32_t id);

        SGCL_INLINE_HOT void on_goaway(uint32_t, ErrorCode) noexcept {
            _going_away = true;
        }

        SGCL_INLINE_HOT void on_ping_ack(const uint8_t*) noexcept {
        }

        // --- StreamOwner ---------------------------------------------------------

        expected<void, io::error> send_headers(uint32_t id, const FieldBlock& block, bool end_stream) override {
            bool sent = false;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (!_m.failed() && _m.sendable(id)) {
                    _block.clear();
                    _m.encoder().begin_block(_block);
                    block.encode(_m.encoder(), _block);
                    sent = _m.send_headers(id, reinterpret_cast<const uint8_t*>(_block.data()), _block.size(), end_stream);
                    give_back_room(_block);
                    if (sent && end_stream) {
                        _local_end(id);
                    }
                }
            }
            _kick();
            if (!sent) {
                return unexpected(stream_reset_error("write", ErrorCode::cancel));
            }
            return {};
        }

        async::task<expected<void, io::error>> send_data(uint32_t id, span<const byte> data, bool end_stream) noexcept override {
            return _send_data(tracked_ptr<ClientH2>(this), id, data, {}, end_stream, false, false);
        }

        // A request's body in memory as DATA in place: the frames' headers
        // in the machine's output, their payloads pieces of `data` where it
        // lies, written by the pump as the pieces of one write (TLS seals
        // them there). Each piece is a slice of the body's owner (the
        // request's string or vector, never changed), which it holds until
        // the write that takes it is done. A short piece is copied, as
        // send_data copies
        SGCL_INLINE_HOT async::task<expected<void, io::error>> send_data_held(uint32_t id, slice<const byte> data, bool end_stream) noexcept {
            return _send_data(tracked_ptr<ClientH2>(this), id, data, data.owner(), end_stream, true, false);
        }

        // A secret body as DATA in place (DESIGN 1608): `data` a room of the
        // caller's own, every byte of it a piece in place however short
        // (never copied into the output), each piece marked secret and
        // zeroed by the pump once its write ends, done or failed; what the
        // stream never takes (its reset, the connection's end) zeroed here
        SGCL_INLINE_HOT async::task<expected<void, io::error>> send_data_secret(uint32_t id, slice<const byte> data, bool end_stream) noexcept {
            return _send_data(tracked_ptr<ClientH2>(this), id, data, data.owner(), end_stream, true, true);
        }

        // `data` where it lies, `keep` its owner (in place: the pieces are
        // slices of it) or nothing (copied: the caller's bytes, lent);
        // `secret`: send_data_secret's
        static async::task<expected<void, io::error>> _send_data(tracked_ptr<h2::ClientH2> h, uint32_t id, span<const byte> data, tracked_ptr<const void> keep, bool end_stream, bool in_place,
                                                                 bool secret) noexcept {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
            size_t at = 0;
            for (;;) {
                tracked_ptr<ClientStream> st;
                bool done = false;
                bool dead = false;
                {
                    std::lock_guard<std::mutex> g(h->_lock);
                    st = h->_find(id);
                    if (!st || st->was_reset() || h->_m.failed() || !h->_m.sendable(id) || (secret && h->_drained)) {
                        dead = true;
                    } else {
                        if (in_place && (secret || data.size() - at >= InPlaceMin)) {
                            at += h->_m.send_data_in_place(id, slice<const byte>(keep, data.data() + at, data.size() - at), end_stream, secret);
                        } else {
                            at += h->_m.send_data(id, p + at, data.size() - at, end_stream);
                        }
                        done = at == data.size() && (!end_stream || !h->_m.sendable(id));
                        if (done && end_stream) {
                            h->_local_end(id);
                        }
                        h->_last_active = client_clock_ns();
                    }
                }
                h->_kick();
                if (dead) {
                    if (secret) {
                        // the rest no write will take: zeroed now (the room is the caller's own, written by nobody else)
                        crypto::detail::secure_zero(const_cast<byte*>(data.data()) + at, data.size() - at);
                    }
                    co_return unexpected(st && st->expired.load() ? timed_out_error("write") : stream_reset_error("write", ErrorCode::cancel));
                }
                if (done) {
                    co_return expected<void, io::error>();
                }
                co_await st->writable.receive();
            }
        }

        // A stream both sides ended is gone from the machine without its
        // bytes given back: they go back as they are read. One the machine
        // let go reset (dropped) had them given back then: a read after it,
        // or one that took its bytes before the reset and gives them back
        // after (the stream's lock is let go first), gives nothing, or the
        // connection's window would grow past what the peer was allowed
        void consumed(StreamState& s, size_t n) override {
            {
                std::lock_guard<std::mutex> g(_lock);
                if (!s.dropped) {
                    _m.consumed(s.id, n);
                }
            }
            // A read's wake of the writer (the window update) is quiet: a
            // read on a thread of the program (an executor's) where the
            // workers cannot start queues the writer for their next start
            // instead of throwing out of the read, whose bytes it already
            // took (text.md, bytes.md: the async form throws nothing;
            // DESIGN 1130, 1500)
            async::detail::QuietWakes quiet;
            _kick();
        }

        void reset(uint32_t id, ErrorCode code) override {
            {
                std::lock_guard<std::mutex> g(_lock);
                auto st = _find(id);
                size_t unread = 0;
                if (st) {
                    _streams.erase(id);
                    unread = st->reset_by(code, st->expired.load() ? optional<io::error>(timed_out_error("read")) : nullopt);
                    if (st->fate == ClientStream::Fate::open) {
                        st->fate = st->expired.load() ? ClientStream::Fate::timed_out : ClientStream::Fate::reset;
                    }
                    st->headed.try_send();
                }
                if (_m.reset(id, code)) {
                    if (st) {
                        st->dropped = true;   // the machine gave back what the stream held
                    }
                } else if (unread) {
                    _m.consumed(id, unread);   // gone from the machine (both sides ended): the bytes dropped unread given back here
                }
            }
            _kick();
        }

        // --- the connection's tasks ------------------------------------------------

        // The machine started, the reader, the writer and the clock begun
        static void start(const tracked_ptr<ClientH2>& h) {
            {
                std::lock_guard<std::mutex> g(h->_lock);
                h->_m.start(client_clock_ns());
            }
            h->_kick();
            async::go(_pump(h));
            async::go(_ticker(weak_ptr<ClientH2>(h), _tick_period(h->_idle_timeout)));
            async::go(_read(h));
        }

        // The connection given up (the client's close_idle, the pool's end):
        // GOAWAY when no stream is open, and closed
        void close_if_idle() {
            bool close = false;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (!_closed && _streams.empty() && _reserved == 0) {
                    _m.goaway(ErrorCode::no_error);
                    _closed = true;   // before the pump sees the GOAWAY: it closes the writing side after it
                    close = true;
                }
            }
            if (close) {
                _kick();
                _leave(false);
            }
        }

        // The connection ended, idle or not (the client's close(), DESIGN
        // 1351): every open stream reset by the client, its reader's error
        // io::errc::closed and a request waiting for its head answered so
        // (fate closed); the places reserved given back; a GOAWAY queued; the
        // connection's deadlines put at now, so that the reader ends at once
        // and the pump writes what the socket takes at once and no more
        // (the reader then closes the connection); the ticker woken to end.
        // Waits for nothing; its wakes are quiet (QuietWakes: they start
        // no worker). Not under the pool's lock: the pool's forgetting
        // takes it. noexcept,
        // read whole (DESIGN 1347, O6): the machine's GOAWAY writes into its
        // output (counted memory, a refusal ends the program), the resets
        // and wakes throw only for an empty handle, which none of its
        // channels, events and stop sources is, and the pool's forgetting
        // (remove_h2) is noexcept
        SGCL_API void close_now() noexcept;

        SGCL_INLINE_HOT size_t streams() noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _streams.size();
        }

    private:
        net::connection _c;
        duration _idle_timeout;
        std::mutex _lock;
        // plain: counted (DESIGN 1412): the connection's machine, its buffers counted plain memory (connection.h, hpack.h):
        // the HPACK tables, at most the header table size the endpoints set (4 KB by default), the stream table, and one
        // frame's buffers, a field block up to its limit; the block's, the output's and the decoder's room given back where
        // the reader ends (_read, let_go_room); HttpDroppedPlain.AClientsFieldBlockNeverEndedLeavesNoPlainMemory (DESIGN 886)
        ClientConnection<ClientH2> _m;
        map<uint32_t, tracked_ptr<ClientStream>> _streams;   // the streams the machine has, as it has them
        size_t _reserved = 0;
        // plain: counted (DESIGN 1412): one field block being encoded, its room kept up to KeepRoom (64 KB) (a request's
        // Authorization, zeroed at once: DESIGN 1033); given back where the reader ends (_read);
        // HttpDroppedPlain.AClientsFieldBlockNeverEndedLeavesNoPlainMemory
        Bytes _block;                        // a field block being encoded (under the lock; its room kept up to KeepRoom)
        // plain: counted (DESIGN 1412): one burst's output, its room kept up to KeepRoom (64 KB); given back where the reader
        // ends (_read); HttpDroppedPlain.AClientsFieldBlockNeverEndedLeavesNoPlainMemory
        Bytes _send;                         // the output's own bytes, taken by the writer (swapped with the machine's, which gives a burst's room back)
        vector<ClientConnection<ClientH2>::OutPiece> _send_pieces;   // the DATA payloads in place among them, each holding its body
        vector<net::detail::WritePart> _parts;   // the write's pieces in order (the pump's, kept for its room): the queued pieces with their owners, the rest lent from _send

        // A body's piece shorter than this is copied into the output
        static constexpr size_t InPlaceMin = 512;
        // The pieces of a write the pump's vector keeps between writes
        static constexpr size_t PartsKeep = 2 * ClientConnection<ClientH2>::PiecesKeep + 1;
        async::channel<void> _wake;          // something to send (a signal, one held)
        async::event _pump_done;
        function<void()> _on_closed;
        int64_t _last_active = 0;
        vector<tracked_ptr<ClientStream>> _head_later;   // HEAD's streams with DATA to give back after the feed (head_later)
        vector<tracked_ptr<ClientStream>> _malformed;    // streams whose body broke its length, reset PROTOCOL_ERROR after the feed
        bool _closed = false;
        bool _left = false;
        bool _going_away = false;
        bool _write_closed = false;          // the pump's
        bool _drained = false;               // the pump's last drain done (under _lock): nothing queued after it would be taken, so no stream opens (DESIGN 1033)
    public:
        // A stream whose body is a secret opened on the connection (DESIGN
        // 1608), set before its HEADERS go and never cleared: from the feed
        // that first sees it on, for the connection's life, the reader's
        // wire zeroes every byte the machine consumed (every stream's frames,
        // a late DATA of a stream the machine let go among them) and what
        // its compaction and resize leave behind (Wire::wipe), as the
        // HTTP/1.1 wire does. Read in the feed's hold of the lock, the one
        // the stream's open took after setting it
        std::atomic<bool> wipes{false};
    private:
        optional<async::event> _sleep;       // the ticker's sleep (under _lock): set by close_now, so that the ticker ends then, not a period later

        SGCL_INLINE_HOT tracked_ptr<ClientStream> _find(uint32_t id) noexcept {
            auto it = _streams.find(id);
            return it == _streams.end() ? tracked_ptr<ClientStream>() : it->second;
        }

        SGCL_INLINE_HOT void _kick() {
            _wake.try_send();
        }

        // The pieces of the pump's write in order: the output's own bytes up
        // to each payload in place, the payload, and the bytes after the last
        SGCL_API void _gather() noexcept;

        // Both sides ended: the machine has let the stream go, so does the
        // table (the Body keeps the state for its reader)
        SGCL_INLINE_HOT void _forget_if_done(const tracked_ptr<ClientStream>& st) noexcept {
            if (st->remote_ended && st->sent_all) {
                _streams.erase(st->id);
            }
        }

        SGCL_INLINE_HOT void _remote_end(const tracked_ptr<ClientStream>& st) {
            st->add(nullptr, 0, true);
            st->remote_ended = true;
            _forget_if_done(st);
        }

        // Every regular field of a block as §8.2.1 and §8.2.2 have it (a
        // block's pseudo-fields are judged where they are read)
        SGCL_INLINE_HOT static bool _fields_valid(const http::headers& fields) noexcept {
            for (auto& f : HeadersAccess::fields(fields)) {
                auto n = f.first.as_string_view();
                if (!n.empty() && n[0] != ':' && (!field_valid(n, f.second.as_string_view()) || connection_specific(n))) {
                    return false;
                }
            }
            return true;
        }

        // A response's body that breaks its content-length (§8.1.1), or
        // trailers §8.2 refuses: a malformed response, which a client must
        // not accept. Its reader gets malformed_response; the stream stays
        // in the table, what more comes of it dropped and counted (a reset
        // of the peer's or the machine's in the same feed then finds it),
        // and is reset PROTOCOL_ERROR once feed returns (an event does not
        // call the machine). `extra`: the bytes of the DATA that broke it,
        // never added to the stream
        void _malformed_body(const tracked_ptr<ClientStream>& st, size_t extra = 0) {
            st->malformed = true;
            st->unread_dropped += extra + st->reset_by(ErrorCode::protocol_error, net::detail::net_error(net::errc::malformed_response, "read", "body"));
            _malformed.push_back(st);
        }

        // A head the client does not accept (§8.1.1, §8.2, §8.3.2; a list
        // past max_header_list_size): the request's fate and its end now.
        // The machine resets the stream when it still has it; a final
        // HEADERS that ended the stream took it out of the machine already,
        // and nothing else would tell the request. No body has come before
        // the head: nothing to give back
        SGCL_API ErrorCode _refuse_head(const tracked_ptr<ClientStream>& st, ClientStream::Fate fate, ErrorCode code);

        SGCL_INLINE_HOT void _local_end(uint32_t id) noexcept {
            if (auto st = _find(id)) {
                st->sent_all = true;
                _forget_if_done(st);
            }
        }

        // The timer's thread: the whole exchange's deadline passed
        SGCL_INLINE_HOT static void _expire(void* p) {
            auto st = static_cast<ClientStream*>(p);
            st->expired.store(true);
            st->owner->reset(st->id, ErrorCode::cancel);
        }

        // The head's deadline passed: only while the head has not come
        SGCL_API static void _expire_head(void* p);

        // Out of service: the pool forgets it; `lost`: every stream still
        // open ends with the connection's loss
        void _leave(bool lost) {
            function<void()> f;
            {
                std::lock_guard<std::mutex> g(_lock);
                _closed = true;
                if (lost) {
                    for (auto& [k, st] : _streams) {
                        if (st->fate == ClientStream::Fate::open) {
                            st->fate = ClientStream::Fate::lost;
                        }
                        st->reset_by(ErrorCode::cancel, io::error(std::make_error_code(std::errc::connection_reset), "read", "HTTP/2 connection"));
                        st->headed.try_send();
                    }
                    _streams.clear();
                }
                if (!_left) {
                    _left = true;
                    f = std::move(_on_closed);
                    _on_closed = {};
                }
            }
            if (f) {
                f();
            }
        }

        // open() of a block carrying a credential (DESIGN 1033): its room,
        // managed, made before the lock (RULES 3.8) at the block's bound;
        // the block encoded into the scratch reserved to that bound (no
        // growth with the secret in it), copied into the room and sent in
        // place (open_stream_in_place), the scratch zeroed at once; the
        // pump zeroes the room's pieces once their write ends
        SGCL_API SGCL_NOINLINE bool _open_secret(const tracked_ptr<ClientStream>& st, const FieldBlock& block, bool end_stream);

        // The pieces of a write marked secret zeroed (their write ended,
        // done or failed): the bytes of a field block with a credential
        SGCL_API static void _zero_secret_pieces(vector<ClientConnection<ClientH2>::OutPiece>& pieces) noexcept;

        // The reader: frames fed to the machine until the end
        SGCL_API static async::task<> _read(tracked_ptr<h2::ClientH2> h) noexcept;

        // The one writer: the machine's output, taken under the lock, sent in
        // order. Taken whole: its own bytes swapped out (no copy), the DATA
        // payloads in place as pieces among them, one write of the pieces;
        // the bodies they lie in held by the pieces until that write is done
        SGCL_API static async::task<> _pump(tracked_ptr<h2::ClientH2> h) noexcept;

        // The time for the machine (SETTINGS unanswered, streams starved of
        // window) and the idle connection closed: once a second, or a
        // quarter of idle_timeout when that is shorter (10 ms at least).
        //
        // The ticker holds the connection weakly, as the server's does
        // (serve.h): asleep, it keeps nothing of it alive, and a connection
        // that has ended is garbage at once, not a tick later (with its
        // TLS state, its buffers, the pool it points to)
        SGCL_INLINE_HOT static int64_t _tick_period(duration idle_timeout) noexcept {
            int64_t period = 1'000'000'000;
            if (idle_timeout > duration::zero()) {
                period = std::min(period, std::max<int64_t>(10'000'000, idle_timeout.nanoseconds() / 4));
            }
            return period;
        }

        // Each sleep published in the connection (_sleep) before it is
        // awaited, so that close_now wakes the ticker to end at once; the
        // frame keeps the sleep's event, which holds nothing of the
        // connection
        static async::task<> _ticker(weak_ptr<ClientH2> weak, int64_t period) noexcept {
            for (;;) {
                async::event sleep = async::after(std::chrono::nanoseconds(period));
                if (!_sleeping(weak, sleep)) {
                    break;
                }
                co_await sleep;
                if (!_tick(weak)) {
                    break;
                }
            }
        }

        // The sleep published, in a frame of its own (as _tick): false when
        // the connection is gone or closed
        SGCL_API SGCL_NOINLINE static bool _sleeping(const weak_ptr<ClientH2>& weak, const async::event& sleep) noexcept;

        // One tick, in a frame of its own on the worker's stack: true while the
        // ticker sleeps on. The connection, held while the tick runs, and its
        // lock's guard lie in this call's frame, never in the ticker's, which
        // keeps only the weak pointer and its sleep in every build: a build
        // without optimization keeps every local of a coroutine in its frame,
        // and the guard's reference to the connection's lock, which no
        // destructor clears, held the connection there for as long as the
        // ticker slept. Not noexcept: what a tick throws (a wake that starts a
        // worker) reaches the ticker's promise, as it did when the body lay in
        // the coroutine
        SGCL_API SGCL_NOINLINE static bool _tick(const weak_ptr<ClientH2>& weak);
    };

    // The tests' hook (tests/net/http/secrets_freed.cpp): the pump's last
    // drain done, on its thread, outside the lock, before _pump_done is set
    // (DESIGN 1033: an open after it is refused)
    SGCL_API extern constinit std::atomic<void (*)(ClientH2&)> pump_drained_test_hook;
}

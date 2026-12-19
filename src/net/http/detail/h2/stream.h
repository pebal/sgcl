//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <src/net/http/detail/h2/error.h>
#include <src/net/http/detail/h2/hpack.h>
#include <src/net/http/detail/chunks.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <system_error>
#include <utility>

// One HTTP/2 stream as the rest of net::http sees it, on either side: the
// body that comes in (Body reads it as it reads a body off the wire in
// HTTP/1.1) and the way out (the response of the server's WriterImpl, the
// request of the client). The connection behind it is a StreamOwner: the
// server's connection (serve.h) or the client's (transport.h), each over
// its machine (connection.h) and its lock.
namespace sgcl::inline v1::net::http::detail::h2 {
    // A field block to send, encoded by the connection under its lock (the
    // encoder's table is the connection's; the blocks go in the order they
    // were encoded). Made on the stack by whoever sends: nothing allocated
    struct FieldBlock {
        virtual void encode(Encoder& e, Bytes& out) const noexcept = 0;

        // The block carries a credential (a request's Authorization,
        // DESIGN 1033): encoded with no growth of `out` after it begins,
        // sent in place and zeroed once written (ClientH2::open)
        bool secret = false;
        size_t bound = 0;   // with secret: the most bytes the encoding can take

    protected:
        ~FieldBlock() = default;
    };

    struct StreamState;

    // The connection, as its streams use it (virtual in detail: the
    // server's and the client's connections)
    class StreamOwner {
    public:
        virtual ~StreamOwner() = default;

        // HEADERS (and its CONTINUATIONs): not flow-controlled, queued at
        // once; an error when the stream or the connection is gone
        virtual expected<void, io::error> send_headers(uint32_t id, const FieldBlock& block, bool end_stream) = 0;

        // DATA, as the windows allow: the task ends when the last byte is
        // queued (END_STREAM with it when asked). The bytes are copied into
        // the connection's output where they lie: the caller keeps them
        // until the task, awaited at once, ends (lent, DESIGN 827)
        virtual async::task<expected<void, io::error>> send_data(uint32_t id, span<const byte> data, bool end_stream) noexcept = 0;

        // The same for a piece of a body's block (BodyBuffer), which the
        // connection may send in place, not copied: the block stays
        // unchanged until retire() has it and the connection gives it back
        // to the pool. The default copies, as send_data
        virtual async::task<expected<void, io::error>> send_block(uint32_t id, slice<const byte> data, bool end_stream) noexcept {
            co_return co_await send_data(id, data, end_stream);   // the frame holds the slice to the copy's end
        }

        // A body's blocks once all of them are queued (send_now,
        // send_block): the connection gives them back to the worker's pool
        // when what it queued of them is written. The default gives them
        // back at once (it copied them)
        virtual void retire(BodyBuffer& body) {
            body.release();
        }

        // HEADERS (when a block is given; END_STREAM on them with
        // headers_end) and as much of `data` as the windows allow, in one
        // step: one hold of the connection's lock and one wake of its
        // writer, so that a response small enough goes out in one write
        // (over TLS one record), not a write for its HEADERS and another
        // for its DATA (`data` null: none; its blocks may be sent in place,
        // as by send_block, and go to retire() after). The result is the bytes of `data` taken (all of
        // them: END_STREAM with the last when end_stream; none and
        // end_stream: an empty DATA with END_STREAM); the rest is sent by
        // send_data. The owner without it (the default) sends the HEADERS
        // alone and takes nothing
        SGCL_API virtual expected<size_t, io::error> send_now(uint32_t id, const FieldBlock* block, bool headers_end, const BodyBuffer* data, bool end_stream);

        // n bytes of the stream's body taken by its reader: the peer's
        // window given back (nothing, once the connection let the stream go
        // reset: the machine gave back what it had not seen consumed)
        virtual void consumed(StreamState& stream, size_t n) = 0;

        // RST_STREAM with the code (a body given up: CANCEL)
        virtual void reset(uint32_t id, ErrorCode code) = 0;
    };

    // The first bytes of a stream's body, while they are few: a block of a
    // size class (256 B, 1 KB, 4 KB) that holds what came, a type of its
    // own for each class (pages of their own)
    template<size_t N>
    struct FirstBytes {
        std::byte bytes[N];
    };

    // The unread bytes of a stream whose body is a secret (StreamState::
    // wipe, a request's set_secret_response; DESIGN 1608): a room of
    // wiping storage, [_at, _end) of it unread, never a managed block. A
    // read zeroes what it took; a growth doubles into a new block and the
    // old one is zeroed (secret_bytes' own); clear() zeroes the rest. What
    // it holds is bounded by the window the stream gave the peer
    // counted: the room a counted block's member (WipedBytes lies in a
    // CountedPtr of the stream), its own block secret_bytes' plain one
    class WipedBytes {
    public:
        size_t size() const noexcept {
            return _end - _at;
        }

        void append(const uint8_t* p, size_t n) noexcept {
            if (_room.size() - _end < n) {
                if (_at) {
                    // the read bytes were zeroed as they went: the unread
                    // moved to the front, the tail they leave zeroed
                    byte* b = _room.as_span().data();
                    const size_t k = _end - _at;
                    sgcl::detail::move_bytes(b, b + _at, k);
                    crypto::detail::secure_zero(b + k, _end - k);
                    _at = 0;
                    _end = k;
                }
                if (_room.size() - _end < n) {
                    crypto::secret_bytes bigger(std::max({_room.size() * 2, _end + n, size_t(256)}));
                    sgcl::detail::copy_bytes(bigger.as_span().data(), _room.as_span().data(), _end);
                    _room = std::move(bigger);   // the old block zeroed as it goes
                }
            }
            sgcl::detail::copy_bytes(_room.as_span().data() + _end, p, n);
            _end += n;
        }

        size_t take(byte* out, size_t n) noexcept {
            const size_t k = std::min(n, size());
            byte* from = _room.as_span().data() + _at;
            sgcl::detail::copy_bytes(out, from, k);
            crypto::detail::secure_zero(from, k);
            _at += k;
            if (_at == _end) {
                _at = _end = 0;
            }
            return k;
        }

    private:
        crypto::secret_bytes _room;
        size_t _at = 0;
        size_t _end = 0;
    };

    // The error a stream reset gives its reader and writer
    inline io::error stream_reset_error(const char* op, ErrorCode code) noexcept {
        (void)code;
        return io::error(std::make_error_code(std::errc::connection_reset), op, "HTTP/2 stream");
    }

    // A stream's state: made by the connection when the stream opens, held
    // (one word) by the connection's table of its streams, by the Body that
    // reads it and by the writer that answers on it. The incoming bytes are
    // kept here, unmanaged, until read; the connection adds to them under
    // its lock and then this one's, a reader takes them under this one's
    // alone and gives the window back after (the order is always the
    // connection's lock before this one)
    struct StreamState {
        uint32_t id;
        tracked_ptr<StreamOwner> owner;
        async::channel<void> readable;      // bytes, the end or a reset came (a signal, one held)
        async::channel<void> writable;      // the window opened, or a reset
        tracked_ptr<void> request;          // the server's request (RequestImpl), for a handler that waits its turn
        http::headers trailers;             // set once, with the end
        // The connection's accounts of the stream's window, under the
        // connection's lock: `dropped` once its machine let the stream go
        // reset (what it held, read or not, went back to the connection's
        // window then: a consumed after it gives nothing, the bytes a reader
        // took before the reset among them); `unread_dropped`, bytes the
        // connection still owes back when the machine had already let the
        // stream go, both sides ended (a body dropped unread, the DATA that
        // broke its length)
        bool dropped = false;
        size_t unread_dropped = 0;
        // The body is a secret (a client's request with set_secret_response,
        // set before its HEADERS go; DESIGN 1608): its DATA kept in
        // WipedBytes, never in the managed blocks, and the connection's
        // reader zeroes every byte it consumed from its read room from then
        // on (ClientH2::wipes)
        bool wipe = false;

        SGCL_INLINE_HOT StreamState(uint32_t id, tracked_ptr<StreamOwner> owner) noexcept
        : id(id), owner(std::move(owner)), readable(1), writable(1) {
        }

        // --- the connection's side (under its lock) -------------------------

        SGCL_INLINE_HOT void add(const uint8_t* p, size_t n, bool end) {
            {
                std::lock_guard<std::mutex> g(_lock);
                if (n) {
                    _put(p, n);
                }
                _ended = _ended || end;
            }
            readable.try_send();
        }

        SGCL_INLINE_HOT void end_with(http::headers fields) {
            {
                std::lock_guard<std::mutex> g(_lock);
                trailers = std::move(fields);
                _ended = true;
            }
            readable.try_send();
        }

        // `why`: the error the reader gets, when it is not the reset's (the
        // client's deadline: ETIMEDOUT; the connection lost). The result is
        // the bytes of the body dropped unread (0 when it was reset
        // already): the connection gives them back when its machine no
        // longer has the stream to give them back with
        size_t reset_by(ErrorCode code, optional<io::error> why = nullopt) {
            optional<async::stop_source> stop;
            size_t unread = 0;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (_reset) {
                    return 0;
                }
                _reset = true;
                _code = code;
                _why = std::move(why);
                unread = _buffered();
                _data.release();
                _drop_first();
                stop = std::move(_on_reset);
            }
            readable.try_send();
            writable.try_send();
            if (stop) {
                stop->request_stop();
            }
            return unread;
        }

        // The reader done with the body before its end, from another task
        // (gRPC's call, its handler returned with the requests unread;
        // DESIGN 1412; a response's close() beside its read): the read that
        // waits, a wait for the end (wait_end) and every later one end with
        // io::errc::closed. It touches this stream's state alone, which no
        // other request ever shares (a stream's id is never used again), so
        // a stop after the stream ended reaches nothing else. What comes
        // after it stays in the stream, within
        // the window the stream gave, until the server's RST_STREAM
        // (NO_ERROR after a whole response, RFC 9113 §8.1) drops it and the
        // connection gives its bytes back (reset_by)
        void stop_reading() {
            {
                std::lock_guard<std::mutex> g(_lock);
                _read_stopped = true;
            }
            readable.try_send();
        }

        // A stop requested when the stream is reset (at once when it was):
        // a call that ends when its client cancels (gRPC's context), with
        // no task of its own waiting for it
        SGCL_API void stop_on_reset(async::stop_source s);

        SGCL_INLINE_HOT void window_opened() {
            writable.try_send();
        }

        // --- the reader's side -------------------------------------------------

        // Bytes of the body into out, 0 at its end; the window given back
        // for what was taken. A read that waits for the peer's bytes notes
        // when it began (read_waiting_since: the server's body_idle_timeout,
        // per read as HTTP/1.1's). Lent (DESIGN 827): the caller (Body's
        // read) holds out's owner and awaits the read at once
        async::task<expected<size_t, io::error>> read(span<byte> out) noexcept {
            bool waited = false;
            for (;;) {
                size_t n = 0;
                bool ended = false;
                bool reset = false;
                optional<io::error> error;
                {
                    std::lock_guard<std::mutex> g(_lock);
                    if (_reset) {
                        reset = true;
                        error = _why ? *_why : stream_reset_error("read", _code);
                    } else if (_read_stopped) {
                        reset = true;
                        error = io::error(io::errc::closed, "read", "HTTP/2 stream");
                    } else {
                        n = _take(out.data(), out.size());
                        ended = _ended;
                    }
                }
                if (reset || n || ended || out.empty()) {
                    if (waited) {
                        _waiting_since.store(0, std::memory_order_relaxed);
                    }
                    if (reset) {
                        co_return unexpected(std::move(*error));
                    }
                    if (n) {
                        owner->consumed(*this, n);
                    }
                    co_return n;
                }
                if (!waited) {
                    waited = true;
                    _waiting_since.store(_stamp(), std::memory_order_relaxed);
                }
                co_await readable.receive();
            }
        }

        // The stream's end awaited, once every byte of the body was read (a
        // length met, trailers still to come): nothing more is to come but
        // the end; a byte more is the connection's to judge (§8.1.1), a
        // reset is the error, a stop (stop_reading) io::errc::closed
        SGCL_API async::task<expected<void, io::error>> wait_end() noexcept;

        // What came is dropped (its window given back); whether the body
        // had come to its end
        bool drop_buffered() {
            size_t n = 0;
            bool ended = false;
            {
                std::lock_guard<std::mutex> g(_lock);
                n = _buffered();
                _data.release();
                _drop_first();
                ended = _ended && !_reset;
            }
            if (n) {
                owner->consumed(*this, n);
            }
            return ended;
        }

        SGCL_INLINE_HOT bool ended() const noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _ended && _buffered() == 0;
        }

        // The body's bytes come and not yet read (a Body's read of a
        // declared length: what has arrived, IngressReserve)
        SGCL_INLINE_HOT size_t buffered() const noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _buffered();
        }

        SGCL_INLINE_HOT bool was_reset() const noexcept {
            std::lock_guard<std::mutex> g(_lock);
            return _reset;
        }

        // Since when the reader waits for the peer's bytes (or the end), on
        // sgcl::clock in nanoseconds; 0 when it does not wait, or when the
        // stream keeps an idle time of its own (exempt_from_idle)
        SGCL_INLINE_HOT int64_t read_waiting_since() const noexcept {
            return _idle_exempt.load(std::memory_order_relaxed) ? 0 : _waiting_since.load(std::memory_order_relaxed);
        }

        // The server's body_idle_timeout not applied to this stream: a
        // protocol over it times its own reads (gRPC's message_idle_timeout,
        // a bidi call's client quiet between messages)
        SGCL_INLINE_HOT void exempt_from_idle() noexcept {
            _idle_exempt.store(true, std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT const http::headers& trailers_ref() const noexcept {
            return trailers;
        }

    private:
        // now on sgcl::clock, never 0 (0: not waiting)
        static int64_t _stamp() noexcept {
            const int64_t t = std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count();
            return t ? t : 1;
        }

        // The DATA come and not yet read: a stream's first bytes, when they
        // are at most FirstMost, in a block of their size class (`_first`,
        // [_first_begin, _first_end) of it unread), so that a stream with a
        // short body, or with the first bytes of a long one, does not take
        // an 8 KB block; past that, managed 8 KB blocks from the worker's
        // pool (_data, DESIGN 277), the first block's unread bytes moved
        // there first. Bytes go to _first only while _data is empty: its
        // bytes always come before _data's
        static constexpr size_t FirstMost = 4096;

        SGCL_INLINE_HOT size_t _buffered() const noexcept {
            return (_first_end - _first_begin) + _data.size() + (_wiped ? _wiped->size() : 0);
        }

        void _put(const uint8_t* p, size_t n) noexcept {
            if (wipe) [[unlikely]] {
                if (!_wiped) {
                    _wiped = sgcl::detail::make_counted<WipedBytes>();
                }
                _wiped->append(p, n);
                return;
            }
            if (_data.empty()) {
                if (_first_end + n <= _first.size()) {
                    sgcl::detail::copy_bytes(_first.data() + _first_end, p, n);
                    _first_end += uint32_t(n);
                    return;
                }
                if (_first_begin == _first_end && n <= FirstMost) {
                    _first = _first_block(n);
                    sgcl::detail::copy_bytes(_first.data(), p, n);
                    _first_begin = 0;
                    _first_end = uint32_t(n);
                    return;
                }
            }
            if (_first_end > _first_begin) {
                _data.append(_first.data() + _first_begin, _first_end - _first_begin);
            }
            _drop_first();
            _data.append(p, n);
        }

        size_t _take(byte* out, size_t n) noexcept {
            if (_wiped) [[unlikely]] {
                return _wiped->take(out, n);
            }
            size_t done = 0;
            if (_first_end > _first_begin) {
                done = std::min<size_t>(n, _first_end - _first_begin);
                sgcl::detail::copy_bytes(out, _first.data() + _first_begin, done);
                _first_begin += uint32_t(done);
                if (_first_begin == _first_end) {
                    _first_begin = _first_end = 0;   // read: the block's room for the next bytes
                }
            }
            if (done < n && !_data.empty()) {
                done += _data.take(out + done, n - done);
            }
            return done;
        }

        SGCL_INLINE_HOT void _drop_first() noexcept {
            _first = slice<byte>();
            _first_begin = _first_end = 0;
            _wiped.reset();   // a secret body's rest zeroed (its secret_bytes)
        }

        // A block of the smallest class that holds n (at most FirstMost)
        static slice<byte> _first_block(size_t n) noexcept {
            if (n <= 256) {
                return _first_of<256>();
            }
            if (n <= 1024) {
                return _first_of<1024>();
            }
            return _first_of<FirstMost>();
        }

        template<size_t N>
        static slice<byte> _first_of() noexcept {
            tracked_ptr<FirstBytes<N>> b = make_tracked<FirstBytes<N>>();
            byte* at = reinterpret_cast<byte*>(b->bytes);
            return slice<byte>(b, at, N);
        }

        mutable std::mutex _lock;
        std::atomic<int64_t> _waiting_since{0};
        std::atomic<bool> _idle_exempt{false};
        slice<byte> _first;
        uint32_t _first_begin = 0;
        uint32_t _first_end = 0;
        detail::ByteChunks _data;
        sgcl::detail::CountedPtr<WipedBytes> _wiped;   // a wiping stream's unread bytes (wipe), made by its first DATA
        bool _ended = false;
        bool _reset = false;
        bool _read_stopped = false;   // the reader done before the end (stop_reading)
        ErrorCode _code = ErrorCode::no_error;
        optional<io::error> _why;
        optional<async::stop_source> _on_reset;
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// src/net/http/detail/wire.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/error.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/detail/wire.h>
#include <src/net/connection_state.h>
#include <src/net/detail/lent.h>
#include <src/core/detail/counted_memory.h>
#include <sgcl/crypto/secure_zero.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http::detail {
    class Wire;

    // A test's look at the block a wire's resize lets go of, just before it
    // goes (DESIGN 1608: zeroed whole on a wire that carried a secret body)
    SGCL_API extern constinit std::atomic<void (*)(const Wire&, span<const byte>)> resize_test_hook;

    class Wire final : public io::mixin::reader<Wire> {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT explicit Wire(const net::connection& c) noexcept
        : _c(c), _data(config::io_buffer_size) {
        }

        Wire(const Wire&) = delete;
        Wire& operator=(const Wire&) = delete;

        // A connection that carried a secret body zeroes its room when it
        // goes: the net under the zeroing at the work's end (the reader's as
        // the bytes leave, drop_wiping, let_go_room), for a wire dropped in
        // the middle of an exchange, whose response the program let go of
        // unread (DESIGN 1608). Only the wire's own plain block: nothing
        // managed is touched (RULES 3.8)
        ~Wire() {
            if (wipe) [[unlikely]] {
                crypto::detail::secure_zero(_data.data(), _data.size());
            }
        }

        SGCL_INLINE_HOT const net::connection& connection() const noexcept {
            return _c;
        }

        // The bytes of the response going out (a head with what follows it
        // in one send), kept from one exchange to the next with its
        // capacity: a response's head costs the system's allocator nothing
        // after the connection's first (WriterImpl: the one exchange that
        // writes at a time, its send awaited before the next begins).
        // plain: counted (DESIGN 1412): one exchange's head and small body, kept between exchanges for its capacity, at most
        // OutKeep (64 KB) once the connection waits (trim_out); to the sweep with the connection, counted;
        // HttpDroppedPlain.ALiveConnectionsBlocksAreCounted (DESIGN 561, 886)
        sgcl::detail::CountedString out;

        // At the point the connection waits for its next request: past
        // OutKeep of room given back (a response written through `out`
        // whole, chunked or flushed, grew it to its size, and the room
        // stayed for the connection's life); the head's room stays
        static constexpr size_t OutKeep = size_t(64) << 10;

        SGCL_INLINE_HOT void trim_out() noexcept {
            if (out.capacity() > OutKeep) {
                sgcl::detail::CountedString().swap(out);
            }
        }

        // At the point the connection waits for its next request (a
        // server's keep-alive) or goes back to a client's pool: out as
        // trim_out leaves it, and the input's room back to io's block (8
        // KB) when what is buffered fits it. A head past the block grew the
        // input (doubling, up to the head's limit: 1 MiB for a client's
        // response), and that room stayed for the connection's life: 512
        // KB a pooled connection after one 130 KB response head (DESIGN
        // 561). One compare a request; the allocator pays again only after
        // a head past 8 KB
        SGCL_INLINE_HOT void trim() noexcept {
            trim_out();
            if (_data.size() > config::io_buffer_size && buffered() <= config::io_buffer_size) [[unlikely]] {
                _resize(config::io_buffer_size);
            }
        }

        // A server's body reading with its idle deadline in force on the
        // connection (Body::_arm), and the deadline that stands for when it
        // is not (read_timeout's, or none): put back at the body's end, and
        // by a hijack, so that the connection handed over keeps the
        // server's deadline, not a body's
        bool idle_armed = false;
        time_point idle_cap;

        SGCL_INLINE_HOT void disarm_idle() noexcept {
            if (idle_armed) {
                idle_armed = false;
                _c.set_read_deadline(idle_cap);
            }
        }

        SGCL_INLINE_HOT size_t buffered() const noexcept {
            return _end - _begin;
        }

        // A secret body has passed or is passing through the buffer (a
        // client's request with set_secret_response; DESIGN 1608): from
        // then on, for the connection's life, a compaction zeroes the room
        // its move leaves behind and a resize zeroes the block it lets go
        // of, so that no copy of a body's bytes outlives their read (the
        // reader zeroes what it consumes: Body::set_wipe, the HTTP/2
        // client's reader, ClientH2::wipes). Both are paths of a full
        // buffer, never of a read's common step
        bool wipe = false;

        // The buffered bytes taken into out, as far as they go, and zeroed
        // where they lay (a secret body's: Body::set_wipe)
        SGCL_INLINE_HOT size_t take_wiping(span<byte> out) noexcept {
            const size_t n = std::min(out.size(), buffered());
            sgcl::detail::copy_bytes(out.data(), _data.data() + _begin, n);
            crypto::detail::secure_zero(_data.data() + _begin, n);
            consume(n);
            return n;
        }

        // n buffered bytes dropped and zeroed (a secret body's, dropped)
        SGCL_INLINE_HOT void consume_wiping(size_t n) noexcept {
            n = std::min(n, buffered());
            crypto::detail::secure_zero(_data.data() + _begin, n);
            consume(n);
        }

        // What is buffered zeroed and dropped (a secret body given up with
        // its connection, which is never pooled then)
        SGCL_INLINE_HOT void drop_wiping() noexcept {
            crypto::detail::secure_zero(_data.data() + _begin, buffered());
            _begin = _end = 0;
        }

        // The whole room, every byte of it, what is buffered or not: for a
        // test's check that no byte of a secret body stays in it (DESIGN
        // 1608)
        SGCL_INLINE_HOT span<const byte> room() const noexcept {
            return span<const byte>(_data.data(), _data.size());
        }

        // The input's room
        SGCL_INLINE_HOT size_t capacity() const noexcept {
            return _data.size();
        }

        // Room for at least n bytes buffered (HTTP/2: a frame whole)
        SGCL_INLINE_HOT void reserve(size_t n) noexcept {
            if (n > _data.size()) {
                _grow(n);
            }
        }

        // The buffer brought back to `keep` bytes when it is larger and
        // holds no more than that (HTTP/2: the room a large frame took,
        // given back when the connection has no stream). TODO(DESIGN 561
        // pt 2): the shared shrink helper of the connection buffers
        void shrink(size_t keep) noexcept {
            if (_data.size() <= keep || buffered() > keep) {
                return;
            }
            _resize(keep);
        }

        // The end of the connection's work (its exchanges done, an error,
        // close(), the peer gone; not a connection taken over): the room
        // grown past io's block for a head or a frame given back now, not
        // with the connection's state at the sweep, where it would be
        // counted garbage bringing a cycle (DESIGN 1388, 1394, 1412). What
        // is buffered past the block then has no reader (a head or a frame
        // the peer cut short) and goes with it; bytes the block holds stay
        void let_go_room() noexcept {
            if (wipe) [[unlikely]] {
                // a connection that carried a secret body: its work's end
                // zeroes the whole room, what is buffered with it (no reader
                // is left for it), so that no byte of a body waits for the
                // sweep (DESIGN 1608)
                crypto::detail::secure_zero(_data.data(), _data.size());
                _begin = 0;
                _end = 0;
            }
            if (_data.size() <= config::io_buffer_size) [[likely]] {
                return;
            }
            if (buffered() > config::io_buffer_size) {
                _begin = 0;
                _end = 0;
            }
            _resize(config::io_buffer_size);
        }

        // Bytes put in the buffer as if they had come from the connection
        // (a test's request: its body read from memory, test.h)
        void preload(std::string_view bytes) noexcept {
            if (_data.size() - _end < bytes.size()) {
                _grow(buffered() + bytes.size());
            }
            sgcl::detail::copy_bytes(_data.data() + _end, bytes.data(), bytes.size());
            _end += bytes.size();
        }

        SGCL_INLINE_HOT std::string_view view() const noexcept {
            return std::string_view(reinterpret_cast<const char*>(_data.data()) + _begin, _end - _begin);
        }

        SGCL_INLINE_HOT void consume(size_t n) noexcept {
            _begin += std::min(n, buffered());
            if (_begin == _end) {
                _begin = _end = 0;
            }
        }

        // A connection of the client's pool looked at before a request goes
        // on it: whether its peer ended it, or sent bytes no request asked
        // for, while it waited; tried without waiting (ConnImpl::look_read:
        // always a try, never the skip after a short read, since no wait
        // follows; DESIGN 1436). False when the connection would wait
        // (alive) and when it cannot be tried that way (a transport that
        // cannot try, a read in progress): then nothing is known
        bool peer_gone() {
            if (buffered()) {
                return true;
            }
            if (_end == _data.size()) {
                _compact();
            }
            span<byte> room(_data.data() + _end, _data.size() - _end);
            bool slow = false;
            auto r = net::detail::ConnectionAccess::impl(_c).look_read(room, slow);
            if (slow) {
                return false;
            }
            if (!r) {
                return true;   // its error
            }
            if (!*r) {
                return false;  // it would wait: nothing came
            }
            _end += **r;       // 0: its end; more: bytes nobody asked for
            return true;
        }

        // More bytes from the connection into the buffer: how many, 0 at
        // the end of the stream
        async::task<expected<size_t, io::error>> fill() noexcept {
            if (_end == _data.size()) {
                if (_begin == 0) {
                    co_return size_t(0);   // full: the caller's limit decides
                }
                _compact();
            }
            span<byte> room(_data.data() + _end, _data.size() - _end);   // the frame holds this Wire, and so the buffer, until the read is done
            auto r = co_await net::detail::async_lent_read(_c, room);
            if (!r) {
                co_return fail(r);
            }
            _end += *r;
            co_return *r;
        }

        // One step of fill() without a frame of its own, for a coroutine
        // that loops over it: the connection tried (ConnImpl::try_read);
        // done with the result (bytes read into the buffer, 0 at the end of
        // the stream or with the buffer full, or the error); or `ready`,
        // the connection's readiness, for the caller to await in its own
        // frame and try again; or `slow`: the connection cannot be read
        // so, and the caller awaits fill(). A server's wait for the next
        // request and its head cost the frame of the coroutine that waits,
        // where the waiting way was three more (fill's, the connection's,
        // the transport's).
        //
        //     for (;;) {
        //         auto step = wire->try_fill();
        //         if (step.done) { r = step.result; break; }
        //         if (step.slow) { r = co_await wire->fill(); break; }
        //         if (auto ready = co_await step.ready; !ready) { r = fail(ready); break; }
        //     }
        struct FillStep {
            expected<size_t, io::error> result = size_t(0);
            bool done = false;
            bool slow = false;
            net::detail::Readiness ready;
        };

        FillStep try_fill() {
            FillStep step;
            if (_end == _data.size()) {
                if (_begin == 0) {
                    step.done = true;   // full: the caller's limit decides
                    return step;
                }
                _compact();
            }
            span<byte> room(_data.data() + _end, _data.size() - _end);
            auto& impl = net::detail::ConnectionAccess::impl(_c);
            auto r = impl.try_read(room, step.slow);
            if (step.slow) {
                return step;
            }
            if (!r) {
                step.result = fail(r);
                step.done = true;
                return step;
            }
            if (*r) {
                _end += **r;
                step.result = **r;
                step.done = true;
                return step;
            }
            step.ready = impl.raw_readable();
            return step;
        }

        // A head: everything to the empty line that ends it, copied into a
        // string of its size, the empty lines before it skipped; nullopt
        // when the stream ended before a byte of it; header_too_large past
        // max bytes; io::errc::unexpected_eof when it ended inside
        async::task<expected<optional<string>, io::error>> read_head(size_t max) noexcept {
            size_t searched = 0;
            for (;;) {
                size_t skip = leading_empty_lines(reinterpret_cast<const char*>(_data.data()) + _begin, buffered());
                if (skip) {
                    // at most a head's worth of them
                    _skipped += skip;
                    consume(skip);
                    searched = 0;
                    if (_skipped > max) {
                        co_return fail(net::detail::net_error(net::errc::header_too_large, "read", "head"));
                    }
                }
                auto v = view();
                size_t end = find_head_end(v.data(), std::min(v.size(), max), searched);
                if (end) {
                    string head(v.substr(0, end));
                    consume(end);
                    _skipped = 0;
                    co_return optional<string>(std::move(head));
                }
                if (buffered() >= max) {
                    co_return fail(net::detail::net_error(net::errc::header_too_large, "read", "head"));
                }
                searched = head_search_resume(buffered());
                if (_end == _data.size()) {
                    _grow(std::min(max, _data.size() * 2));   // doubling, capped at the head's limit (pitfall 14)
                }
                bool was_empty = buffered() == 0;
                expected<size_t, io::error> r = size_t(0);
                for (;;) {   // fill() in this frame (try_fill)
                    auto step = try_fill();
                    if (step.done) {
                        r = std::move(step.result);
                        break;
                    }
                    if (step.slow) {
                        r = co_await fill();
                        break;
                    }
                    if (auto ready = co_await step.ready; !ready) {
                        r = fail(ready);
                        break;
                    }
                }
                if (!r) {
                    co_return fail(r);
                }
                if (*r == 0) {
                    if (was_empty && _skipped == 0) {
                        co_return optional<string>();
                    }
                    co_return fail(io::error(io::errc::unexpected_eof, "read", "head"));
                }
            }
        }

        // io::reader: the buffered bytes first, then the connection
        SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte> out) {
            return read_lent(out).wait();   // the caller's memory, lent to the read it waits for
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept {
            return _read_into(out);   // the frame keeps out, its owner with it
        }

        // async_read into lent memory (DESIGN 827): the caller (Body's read,
        // the synchronous read above) holds the memory and awaits the read at
        // once
        async::task<expected<size_t, io::error>> read_lent(span<byte> out) noexcept {
            return _read_into(out);
        }

    private:
        template<class B>
        async::task<expected<size_t, io::error>> _read_into(B out) noexcept {
            if (out.empty()) {
                co_return size_t(0);
            }
            if (buffered()) {
                size_t n = std::min(out.size(), buffered());
                sgcl::detail::copy_bytes(out.data(), _data.data() + _begin, n);
                consume(n);
                co_return n;
            }
            if constexpr (std::is_same_v<B, slice<byte>>) {
                co_return co_await _c.async_read(out);
            } else {
                co_return co_await net::detail::async_lent_read(_c, out);
            }
        }

        SGCL_INLINE_HOT void _compact() noexcept {
            size_t n = buffered();
            if (_begin && n) {
                sgcl::detail::move_bytes(_data.data(), _data.data() + _begin, n);
                if (wipe) [[unlikely]] {
                    crypto::detail::secure_zero(_data.data() + n, _end - n);   // what the move left behind (DESIGN 1608)
                }
            }
            _begin = 0;
            _end = n;
        }

        // A buffer of at least `want` bytes, the buffered ones moved in
        void _grow(size_t want) noexcept {
            if (want <= _data.size()) {
                _compact();
                return;
            }
            _resize(want);
        }

        // A buffer of exactly `room` bytes (>= buffered()), the buffered
        // ones at its front: a new block of the counted allocator, the
        // buffered bytes alone copied into it. Never the old block resized:
        // the system's allocator may shrink a block in place and keep its
        // size (a 16 KB block brought back to 8 KB held 16 KB on macOS,
        // HttpMemorySurvey.A4_ServerWireKeepsAGrownHeadBuffer), and a
        // resize copies the whole block, not only what it holds
        void _resize(size_t room) noexcept {
            const size_t n = buffered();
            sgcl::detail::CountedArray<byte> other(room);
            if (n) {
                sgcl::detail::copy_bytes(other.data(), _data.data() + _begin, n);
            }
            if (wipe) [[unlikely]] {
                crypto::detail::secure_zero(_data.data(), _data.size());   // the block let go of (DESIGN 1608)
            }
            if (auto look = resize_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                look(*this, span<const byte>(_data.data(), _data.size()));
            }
            _data = std::move(other);
            _begin = 0;
            _end = n;
        }

        net::connection _c;
        // io's block (8 KB) at rest, grown for a head or an HTTP/2 frame,
        // in counted plain memory (DESIGN 1412): the collector's trigger
        // counts the block while the connection lives, the 8 KB at rest
        // among it, so connections let go of with their blocks bring their
        // cycle; the room past the block given back where the reader comes
        // to rest (trim(), room_at_rest) and at every end of the
        // connection's work (let_go_room(): the HTTP/1 and HTTP/2 servers,
        // the HTTP/2 client's reader, the HTTP/1 client's failures and ends)
        // (RULES 3.6 e; DESIGN 886, 1388, 1394, 1412)
        // plain: counted (DESIGN 1412): a head's limit (a server's max_header_bytes, 32 KB by default; a client's
        // max_response_header_bytes, 1 MiB) or the max_frame_size its end announced (16 KB the server's), 8 KB at rest to the
        // sweep, counted; HttpDroppedPlain.AHeadNeverEndedLeavesNoPlainMemory, AClientsHeadNeverEndedLeavesNoPlainMemory,
        // AClientsLargeHeadOnAClosedConnectionLeavesNoPlainMemory, AClientsFrameNeverEndedLeavesNoPlainMemory,
        // ALiveConnectionsBlocksAreCounted
        sgcl::detail::CountedArray<byte> _data;
        size_t _begin = 0;
        size_t _end = 0;
        size_t _skipped = 0;
    };
}

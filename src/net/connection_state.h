//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/connection.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/reactor.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/buffered.h>
#include <sgcl/io/detail/bytes.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/detail/fd.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/connection.h>
#include <sgcl/core/detail/bytes.h>
#include <src/net/detail/sockaddr.h>
#include <src/core/detail/os.h>   // os::io_count: a call's most bytes (DESIGN 840)
#include <src/net/detail/conn_lock.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/park_lock.h>
#include <src/net/detail/write_part.h>
#include <src/async/timer_state.h>   // add_weak_timer_keeping (MemoryConn::set_deadline)
#include <src/net/detail/write_idle.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstring>
#include <mutex>
#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <coroutine>
#include <cstdint>
#include <utility>
#include <vector>
#if defined(__linux__)
#include <csignal>
#include <pthread.h>
#include <sys/sendfile.h>
#endif

namespace sgcl::inline v1::net {
    namespace detail {
        // One waiting side of a direction of the pair in memory, in the
        // direction's own object: a task's frame or a thread's word, under
        // the direction's lock. The read lock and the write lock of the
        // ends let one reader and one writer wait on a direction at a time,
        // so a slot each is all a wait needs: no waiter is made, nothing is
        // allocated. `woken` says a wake came since the waiter's look, so
        // a task that looked, let go of the lock and suspends after a wake
        // goes on at once (PipeWait), and a thread's word is 1 once woken
        struct PipeSlot {
            tracked_ptr<sgcl::detail::FrameWord> frame;   // a task waiting: made ready by the wake
            std::atomic<uint32_t> word = {0};             // a thread waiting: 1 once woken
            bool thread = false;                          // a thread waits on `word`
            bool woken = false;                           // a wake since the waiter's look
        };

        // The wakes of a call, made once the lock is let go of: the task
        // to its worker's next slot (the waker suspends right after, as a
        // channel's rendezvous does, and the woken task runs on its core),
        // the thread's word notified. The direction's object, which holds
        // the word, is kept by the waker (its end's tracked_ptr)
        class PipeWakes {
        public:
            // Under the lock: the slot's waiter woken once the lock is let go of
            SGCL_INLINE_HOT void add(PipeSlot& s) noexcept {
                s.woken = true;
                if (s.frame) {
                    _frame[_frames++] = s.frame;
                    s.frame = nullptr;   // a tracked_ptr moved is copied: the slot let go of
                } else if (s.thread) {
                    s.thread = false;
                    s.word.store(1, std::memory_order_release);
                    _word[_words++] = &s.word;
                }
            }

            SGCL_INLINE_HOT void fire() noexcept {
                for (unsigned i = 0; i < _frames; ++i) {
                    async::detail::enqueue_quiet(std::move(_frame[i]), true);
                    _frame[i] = nullptr;
                }
                for (unsigned i = 0; i < _words; ++i) {
                    _word[i]->notify_one();
                }
                _frames = _words = 0;
            }

            SGCL_INLINE_HOT ~PipeWakes() {
                fire();
                for (auto& w : _word) {
                    *static_cast<std::atomic<uint32_t>* volatile*>(&w) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
                }
            }

            PipeWakes() noexcept = default;
            PipeWakes(const PipeWakes&) = delete;
            PipeWakes& operator=(const PipeWakes&) = delete;

        private:
            tracked_ptr<sgcl::detail::FrameWord> _frame[2];   // a close wakes both sides of a direction
            std::atomic<uint32_t>* _word[2] = {};             // in the direction's object, which the waker holds
            unsigned _frames = 0;
            unsigned _words = 0;
        };

        // One direction of the pair: the rendezvous of its writer and its
        // reader under one lock (a compare-exchange to take it, an exchange
        // to let it go). A write offers its rest, the writer's own memory,
        // which it holds while it waits (DESIGN 833 point 2: no copy, no
        // owner); the reader copies out of it under the lock, answers how
        // much it took and keeps nothing; the writer then offers the rest
        // or returns. The deadlines of the direction's two sides (the
        // reading end's read deadline, the writing end's write deadline)
        // and their timers lie here, under the same lock
        struct MemoryPipe {
            sgcl::detail::ParkLock lock;
            bool offered = false;       // a write's bytes on offer
            bool answered = false;      // the reader took `took` of them: the writer's turn
            bool writer_done = false;   // the writing end closed or close_write: the end of the stream
            bool reader_done = false;   // the reading end closed: a write fails (EPIPE)
            const byte* lent = nullptr;
            size_t lent_size = 0;
            size_t took = 0;
            time_point read_deadline;   // time_point() for none
            time_point write_deadline;
            tracked_ptr<async::detail::Timer> read_timer;    // armed for a deadline, cancelled when it changes or its half of the end ends (close, close_write)
            tracked_ptr<async::detail::Timer> write_timer;
            PipeSlot reader;
            PipeSlot writer;
        };

        // The wait of a task on its slot: suspended, its frame in the slot,
        // unless a wake came since its look (the lock taken again for it).
        // Awaited in the frame of the connection's own operation
        // (ConnImpl's async_read, async_read_full, _co_write: no frame of
        // the transport's) or of the transport's waiting form; the
        // direction's object is kept by the end that frame holds, its
        // `this` (RULES 3.5). A frame destroyed while it waits (a sweep's,
        // on garbage: the slot that holds the frame dies with it) runs
        // this destructor, which touches nothing but its own words
        struct PipeWait {
            MemoryPipe* pipe;
            PipeSlot* slot;

            SGCL_INLINE_HOT bool await_ready() const noexcept {
                return false;
            }

            template<class P>
            SGCL_INLINE_HOT bool await_suspend(std::coroutine_handle<P> h) noexcept {
                tracked_ptr<sgcl::detail::FrameWord> f = sgcl::detail::frame_of(h);
                pipe->lock.lock();
                if (slot->woken) {
                    pipe->lock.unlock();
                    return false;
                }
                slot->frame = std::move(f);
                pipe->lock.unlock();   // nothing of the awaiter touched past this: a wake may resume the task at once
                return true;
            }

            SGCL_INLINE_HOT void await_resume() const noexcept {
            }

            SGCL_INLINE_HOT ~PipeWait() {
                *static_cast<MemoryPipe* volatile*>(&pipe) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
                *static_cast<PipeSlot* volatile*>(&slot) = nullptr;
            }
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class ConnImpl
        : public io::mixin::reader<ConnImpl>
        , public io::mixin::writer<ConnImpl> {
        public:
            using families = sgcl::families<io::family::reader, io::family::writer>;

            using io::mixin::writer<ConnImpl>::write;
            using io::mixin::writer<ConnImpl>::async_write;

            virtual ~ConnImpl() = default;

            SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte> buffer) {
                if (buffer.empty()) {
                    return size_t(0);
                }
                std::lock_guard<ConnLock> guard(_read_lock);
                return _buffered ? _buffered->read(buffer) : raw_read(buffer);
            }

            // The result in one variable, returned at one place: a frame keeps
            // a temporary of its own for every co_return of a value, so that
            // five of them made it 72 words, past the 512 B class (DESIGN 1154)
            async::task<expected<size_t, io::error>> async_read(slice<byte> buffer) noexcept {
                expected<size_t, io::error> r = size_t(0);
                if (!buffer.empty()) {
                    auto guard = co_await _read_lock.scoped_lock();
                    if (_buffered) {
                        r = co_await _buffered->async_read(buffer);
                    } else if (_tries & WaitInCaller) {   // the pair in memory: its look and wait in this frame, no frame of the transport's
                        while (!_pipe_read(buffer, r)) {
                            co_await _pipe_wait(Descriptor::Read);
                        }
                    } else if (!(_tries & TryRead) || !_tried_read(buffer, r)) {   // a transport that tries: the bytes there taken with no frame of its own
                        r = co_await awaited_raw_read(buffer);
                    }
                }
                co_return std::move(r);
            }

            // The whole buffer, as read_full (DESIGN 370): 0 when the stream
            // ends before its first byte, io::errc::unexpected_eof with the
            // count read when it ends part way, the error of a piece that
            // failed. One frame for the call, the read lock held from its
            // first piece to its last: the reader table's entry and
            // connection::async_read_full take this form, the class's own
            // (MIXINS 8), where the generic loop made a frame of its own and
            // one of async_read a piece, besides the transport's
            async::task<expected<size_t, io::error>> async_read_full(slice<byte> buffer) noexcept {
                return _co_read_full(std::move(buffer));   // the frame holds the slice, and so its owner, to the read's end
            }

            SGCL_INLINE_HOT expected<size_t, io::error> write(span<const byte> data) {
                return lent_write(data);
            }

            SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept {
                return _co_write(std::move(data));   // the frame holds the slice, and so its owner, to the write's end
            }

            // Readiness I/O on memory the caller keeps alive (DESIGN 825
            // point 2, RULES 3.9): the library's protocols read into and
            // write from a buffer of their frame or of a state they hold
            // (a stack array, a std::string, a block reached by a raw
            // pointer), which has no owner a slice could carry. The same
            // operations as async_read and async_write, the buffer a span
            // (the synchronous read and write take a span themselves, DESIGN
            // 833: lent_write is write, lent_read takes what the line buffer
            // holds without refilling it); an async form is awaited before
            // the memory goes (the frame that awaits it holds the memory). A
            // read after read_line takes the line buffer's bytes first, as
            // read does (copied out of the block, then skipped)
            SGCL_INLINE_HOT expected<size_t, io::error> lent_read(span<byte> buffer) {
                if (buffer.empty()) {
                    return size_t(0);
                }
                std::lock_guard<ConnLock> guard(_read_lock);
                if (_buffered && _buffered->buffered()) {
                    return _take_buffered(buffer);
                }
                return raw_read(buffer);
            }

            async::task<expected<size_t, io::error>> async_lent_read(span<byte> buffer) noexcept {
                expected<size_t, io::error> r = size_t(0);   // returned at one place, as async_read's
                if (!buffer.empty()) {
                    auto guard = co_await _read_lock.scoped_lock();
                    if (_buffered && _buffered->buffered()) {
                        r = _take_buffered(buffer);
                    } else if (_tries & WaitInCaller) {   // as async_read: the pair's look and wait in this frame
                        while (!_pipe_read(buffer, r)) {
                            co_await _pipe_wait(Descriptor::Read);
                        }
                    } else if (!(_tries & TryRead) || !_tried_read(buffer, r)) {   // as async_read
                        r = co_await awaited_raw_read(buffer);
                    }
                }
                co_return std::move(r);
            }

            SGCL_INLINE_HOT expected<size_t, io::error> lent_write(span<const byte> data) {
                std::lock_guard<ConnLock> guard(_write_lock);
                return raw_write(data);
            }

            SGCL_INLINE_HOT async::task<expected<size_t, io::error>> async_lent_write(span<const byte> data) noexcept {
                return _co_write(data);
            }

            // The whole buffer, as read_full: 0 when the stream ends before
            // its first byte, io::errc::unexpected_eof when it ends part way
            expected<size_t, io::error> lent_read_full(span<byte> buffer) {
                size_t n = 0;
                while (n < buffer.size()) {
                    auto got = lent_read(buffer.subspan(n));
                    if (!got) {
                        return fail(got);
                    }
                    if (*got == 0) {
                        return _ended_at(n);
                    }
                    n += *got;
                }
                return n;
            }

            // The same in one frame, as async_read_full (the pieces read as
            // async_lent_read reads them)
            async::task<expected<size_t, io::error>> async_lent_read_full(span<byte> buffer) noexcept {
                return _co_read_full(buffer);
            }

            // Whether a task's read tries the transport before it makes a
            // frame of the transport's (TryRead): the line buffer's raw
            // reader asks (ConnRawReader::async_read, connection.cpp)
            SGCL_INLINE_HOT bool tries_reads() const noexcept {
                return _tries & TryRead;
            }

            // A read without a frame, for a reader that waits for the
            // transport's readiness itself (raw_readable): the bytes there
            // now (n > 0), 0 at the end of the stream, nothing (nullopt)
            // when the transport would wait; or its error. `slow` set, and
            // nothing read, when this way does not serve: a transport that
            // cannot try, a read in progress, a line buffer that may hold
            // bytes (read_line was used). The caller then reads the waiting
            // way (async_read). Through the same checks as a read that
            // waits (the transport's try_raw_read). A server's head read
            // this way costs one frame, the reader's, where the waiting way
            // was three (the fill's, this class's, the transport's).
            //
            // With the connection's switch on (set_wait_after_short_read),
            // nullopt may come with no try at all: the transport's last
            // read was short, which on its kind of stream means it took all
            // there was (take_short_read), and a try would answer EAGAIN; the
            // bytes that come since bring an edge the readiness keeps (the
            // slot's Ready, which the short read's prepare dropped before its
            // recv). So the
            // caller awaits raw_readable() after nullopt, as every reader of
            // the library does; one that only looks, waiting for nothing
            // after it, takes look_read (DESIGN 1436)
            expected<optional<size_t>, io::error> try_read(span<byte> buffer, bool& slow) {
                return _try_read(buffer, slow, true);
            }

            // The same, always tried: a look at the connection with no
            // wait after it (the client pool's look at a kept connection,
            // whose peer may have ended it since its last read)
            expected<optional<size_t>, io::error> look_read(span<byte> buffer, bool& slow) {
                return _try_read(buffer, slow, false);
            }

            // The switch of the skip, off by default: on, a short raw read of
            // a transport whose short read means it took all there was (a
            // TCP socket, SocketConn::_recv_now) is marked, and the next
            // read goes to the readiness wait without a try. Turned on only
            // by a protocol of the library that defines no urgent data and
            // whose exchange measured one system call fewer (amqp's and
            // nats's clients), once, when it takes the connection; never by a
            // relay. A protocol that hands its connection on (to the program,
            // a tunnel, an upgrade) turns it off at the hand-over; neither of
            // the two hands its connection on.
            //
            // The limit: a TCP read stops short at a peer's urgent mark
            // (MSG_OOB) with bytes after it in the socket and no new edge
            // (getsockopt(2) on macOS: a receive returns "the smaller of the
            // amount available or the amount requested" and "may still
            // return less ... if the type of data next in the receive queue
            // is different"; Linux's epoll(7) reads a short read of a stream
            // socket the same way, untested here), so with the switch on
            // those bytes are read at the peer's next bytes, its close or the
            // read deadline, not at once. Lifting it would take a try after
            // every short read, the switch's off form (a system call a
            // read). A transport over another (TLS) passes the switch to its
            // own (DESIGN 1436)
            virtual void set_wait_after_short_read(bool on) noexcept {   // lint-rules-grep: ok a transport over another (TLS) passes it on, as the raw reads of ConnImpl's transports are virtual
                _wait_after_short.store(on, std::memory_order_relaxed);
                if (!on) {
                    _short_read.store(false, std::memory_order_relaxed);
                }
            }

            SGCL_INLINE_HOT bool wait_after_short_read() const noexcept {
                return _wait_after_short.load(std::memory_order_relaxed);
            }

            // Whether the transport's last raw read was short and nothing
            // has read it or waited on it since, taken (the mark cleared):
            // its next read may go to the readiness wait without a try.
            // Marked only with the switch on (note_short_read); a transport
            // over another (TLS) answers for what it holds first, then asks
            // its own (DESIGN 1436)
            virtual bool take_short_read() noexcept {   // lint-rules-grep: ok TLS answers for its plaintext and records first, then asks its transport, as the raw reads of ConnImpl's transports are virtual
                return _take_short_read();
            }

            // A wait on the transport's readiness has returned: the edge it
            // took is no longer the readiness's, so the next read tries
            // (Readiness::await_resume; a wait the skip did not make, a
            // server's idle wait, may have taken the edge of bytes that wait)
            SGCL_INLINE_HOT void waited_readable() const noexcept {
                if (wait_after_short_read()) [[unlikely]] {
                    _short_read.store(false, std::memory_order_relaxed);
                }
            }

            // A write begun without a frame: what the transport takes at
            // once, when no other write is in progress (try_raw_write), and
            // a task for the rest only when it would wait. done is the
            // write's result when it ended now (all of it taken, or an
            // error); rest, when set, is the write going on, which holds
            // the write lock from here to its end, so that no other write
            // lands between the two parts. A server's response that the
            // socket takes whole costs no coroutine frame (four of them
            // per response before: the writer's, the send's, this class's
            // and the transport's).
            struct started_write {
                expected<size_t, io::error> done = size_t(0);
                optional<async::task<expected<size_t, io::error>>> rest;
            };

            started_write start_write(const slice<const byte>& data) {
                return _start_write(data);   // the task of the rest holds the slice, and so its owner
            }

            // The same over memory the caller keeps alive (lent_write): the
            // task of the rest, when there is one, holds a span of it, so the
            // caller awaits that task before the memory goes
            started_write start_lent_write(span<const byte> data) {
                return _start_write(data);
            }

            // The same over several pieces in order, as one write: a
            // response's head and the blocks of its body, which a socket
            // takes in one sendmsg and TLS seals into its records straight
            // from the blocks, with no copy of the body into one buffer
            // first. The pieces are held by `parts` (a piece made of a slice
            // keeps its block; a lent piece, of a span, is the caller's to keep
            // until the rest ends) for as long as the rest of the write needs them
            started_write start_write_parts(const vector<WritePart>& parts) {
                started_write s;
                size_t total = 0;
                for (auto& p : parts) {
                    total += p.size();
                }
                if (total == 0) {
                    return s;
                }
                if (!_write_lock.try_lock()) {
                    s.rest.emplace(_write_rest_parts(tracked_ptr<ConnImpl>(this), parts, 0, total, nullopt));
                    return s;
                }
                auto r = try_raw_write_parts(parts.data(), parts.size());
                if (!r || *r == total) {
                    _write_lock.unlock();
                    s.done = std::move(r);
                    return s;
                }
                s.rest.emplace(_write_rest_parts(tracked_ptr<ConnImpl>(this), parts, *r, total, ConnLock::guard(_write_lock)));
                return s;
            }

            // The n bytes of the file `fd` from `offset` (read by pread: the
            // file's position is the caller's), as one write under the
            // write lock: the transport's own way (a socket: sendfile, no
            // copy through the process), else blocks read and written as
            // the pieces of one write (TLS seals its records from them).
            // The bytes sent: fewer than n when the file ended first
            SGCL_INLINE_HOT expected<size_t, io::error> send_file(int fd, uint64_t offset, uint64_t n) {
                std::lock_guard<ConnLock> guard(_write_lock);
                return raw_send_file(fd, offset, n);
            }

            async::task<expected<size_t, io::error>> async_send_file(int fd, uint64_t offset, uint64_t n) noexcept {
                auto guard = co_await _write_lock.scoped_lock();
                co_return co_await awaited_raw_send_file(fd, offset, n);
            }

            // A line without its "\n" (or "\r\n"), copied out of the
            // buffer; nullopt at the end of the stream
            // `c.read_line()` on this thread, `co_await c.async_read_line()` in a task
            SGCL_INLINE_HOT expected<optional<string>, io::error> read_line() {
                return _block_read_line();
            }

            SGCL_INLINE_HOT async::task<expected<optional<string>, io::error>> async_read_line() noexcept {
                return _co_read_line();
            }

            // The line whole in the line buffer's block (the common case:
            // the lines of a refill but its last) copied out of the block at
            // once, with no slice of it and no frame of the buffer's; the
            // rest the buffer's whole way
            SGCL_INLINE_HOT expected<optional<string>, io::error> _block_read_line()  {
                std::lock_guard<ConnLock> guard(_read_lock);
                auto& b = _buffer();
                if (auto line = b.take_line_in_block()) [[likely]] {
                    return optional<string>(string(*line));
                }
                return _line_of(b.read_line());
            }

            // In a task the common case takes the lock nobody holds
            // (try_lock) and the line in the block with no awaiter of its
            // own, so that the task's frame (one a line) holds little more
            // than its promise; the rest, a lock that is held or a line
            // still to come, waits in a frame of its own
            async::task<expected<optional<string>, io::error>> _co_read_line() noexcept {
                if (_line_ready()) [[likely]] {
                    co_return _take_ready_line();   // no named local: the frame keeps the promise and little else
                }
                co_return co_await _co_read_line_waited();
            }

            // The read lock taken when nobody holds it and the next line lies
            // whole in the block (the lock kept for _take_ready_line); false,
            // the lock not held, for the waiting way
            SGCL_INLINE_HOT bool _line_ready() noexcept {
                if (!_read_lock.try_lock()) [[unlikely]] {
                    return false;
                }
                if (!_buffer().has_line_in_block()) [[unlikely]] {
                    _read_lock.unlock();
                    return false;
                }
                return true;
            }

            // That line copied out under the lock (the block is the next
            // refill's after it), then the lock let go of
            SGCL_INLINE_HOT optional<string> _take_ready_line() noexcept {
                optional<string> got(std::in_place, *_buffered->take_line_in_block());
                _read_lock.unlock();
                return got;
            }

            async::task<expected<optional<string>, io::error>> _co_read_line_waited() noexcept {
                auto guard = co_await _read_lock.scoped_lock();
                auto& b = _buffer();
                if (auto line = b.take_line_in_block()) {
                    co_return optional<string>(string(*line));
                }
                co_return _line_of(co_await b.async_read_line());
            }

            // The close in a task, as the handle's async_close: an io::reader
            // or io::writer made of a connection binds this object, and its
            // async_close comes here rather than to the blocking pool
            virtual async::task<expected<void, io::error>> async_close() noexcept {
                co_return close();
            }

            // Takes no lock: a read in progress keeps the bound it started
            // with, the next read_line takes the new one
            SGCL_INLINE_HOT void set_max_line(size_t n) noexcept {
                _max_line.store(n, std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT size_t max_line() const noexcept {
                return _max_line.load(std::memory_order_relaxed);
            }

            virtual expected<size_t, io::error> raw_read(span<byte> buffer) = 0;
            virtual async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> buffer) noexcept = 0;
            virtual expected<size_t, io::error> raw_write(span<const byte> data) = 0;
            virtual async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept = 0;

            // What the transport has for buffer without waiting: n > 0, 0 at
            // the end of the stream, nullopt when it would wait; or its
            // error. The default has nothing (a transport without it is
            // read the waiting way: raw_readable says it cannot tell)
            virtual expected<optional<size_t>, io::error> try_raw_read(span<byte>) {
                return optional<size_t>();
            }

            // The transport's readiness to be read, as an awaitable without
            // a frame; the default cannot tell (Readiness::supported false)
            virtual Readiness raw_readable() noexcept {
                return Readiness();
            }

            // What the transport takes of data without waiting: all of it,
            // a part, or none (0: it would wait); or its error. Through the
            // same checks as a write that waits (a close, the deadline).
            // The default takes none: the write goes the waiting way
            virtual expected<size_t, io::error> try_raw_write(span<const byte>) {
                return size_t(0);
            }

            // The pieces in order without waiting, as try_raw_write takes
            // one: the bytes taken of all of them together. The default
            // takes them one after another and stops at the first not
            // taken whole
            virtual expected<size_t, io::error> try_raw_write_parts(const WritePart* parts, size_t n) {
                size_t done = 0;
                for (size_t i = 0; i < n; ++i) {
                    auto r = try_raw_write(parts[i]);
                    if (!r) {
                        return r;
                    }
                    done += *r;
                    if (*r < parts[i].size()) {
                        break;
                    }
                }
                return done;
            }

            // The rest of the pieces from byte `done` of them all, waiting:
            // the bytes written from there. The default writes them one
            // after another
            virtual async::task<expected<size_t, io::error>> awaited_raw_write_parts(vector<WritePart> parts, size_t done) noexcept {
                size_t written = 0;
                for (auto& p : parts) {
                    if (done >= p.size()) {
                        done -= p.size();
                        continue;
                    }
                    auto r = co_await awaited_raw_write(span<const byte>(p).subspan(done));
                    if (!r) {
                        co_return fail(r);
                    }
                    written += *r;
                    done = 0;
                }
                co_return written;
            }

            // The rest of a write a try (try_raw_write, try_raw_write_parts)
            // took in part, the writes kept to this one since the try
            // (start_write's task holding the write lock, send_file's pieces,
            // a TLS connection over this one under its record mutex): data
            // from where the try stopped, the same bytes. A transport that
            // keeps the record of the try sealed (TLS) goes on from it, by
            // this contract rather than by the data's address; the plain
            // forms are new writes, which never take bytes of an earlier try
            // for theirs, even at the same address (a buffer written again
            // after a task of the rest was dropped). The defaults are the
            // plain forms
            virtual async::task<expected<size_t, io::error>> awaited_raw_write_rest(span<const byte> data) noexcept {
                return awaited_raw_write(data);
            }

            virtual expected<size_t, io::error> raw_write_rest(span<const byte> data) {
                return raw_write(data);
            }

            virtual expected<size_t, io::error> try_raw_write_rest(span<const byte> data) {
                return try_raw_write(data);
            }

            virtual async::task<expected<size_t, io::error>> awaited_raw_write_parts_rest(vector<WritePart> parts, size_t done) noexcept {
                return awaited_raw_write_parts(std::move(parts), done);
            }

            // A file's bytes (send_file), the transport's way; the default
            // reads them into blocks and writes the blocks as pieces
            virtual expected<size_t, io::error> raw_send_file(int fd, uint64_t offset, uint64_t n) {
                return _send_file_blocks(fd, offset, n);
            }

            virtual async::task<expected<size_t, io::error>> awaited_raw_send_file(int fd, uint64_t offset, uint64_t n) noexcept {
                return _co_send_file_blocks(tracked_ptr<ConnImpl>(this), fd, offset, n);
            }

            // Descriptors passed with bytes over a unix-domain socket
            // (SCM_RIGHTS: connection::send_descriptors and
            // receive_descriptors), the write's and the read's locks taken as
            // a write and a read take them. A transport without a socket of
            // its own (TLS, the pair in memory) refuses: EOPNOTSUPP
            using RightsRead = ConnRightsRead;

            expected<size_t, io::error> send_rights(span<const byte> data, span<const int> fds) {
                std::lock_guard<ConnLock> guard(_write_lock);
                return raw_send_rights(data, fds);
            }

            // rules-lint: ok the program's descriptors, held for the call it awaits
            async::task<expected<size_t, io::error>> async_send_rights(slice<const byte> data, std::vector<int> fds) noexcept {
                auto guard = co_await _write_lock.scoped_lock();
                co_return co_await awaited_raw_send_rights(data, std::move(fds));
            }

            // A read with descriptors bypasses read_line's buffer: bytes
            // waiting in it would be skipped, and are refused (EBUSY)
            expected<RightsRead, io::error> receive_rights(span<byte> buffer, size_t max) {
                std::lock_guard<ConnLock> guard(_read_lock);
                if (_buffered && _buffered->buffered()) {
                    return fail(system_error(EBUSY, "receive_descriptors", describe()));
                }
                return raw_receive_rights(buffer, max);
            }

            async::task<expected<RightsRead, io::error>> async_receive_rights(slice<byte> buffer, size_t max) noexcept {
                auto guard = co_await _read_lock.scoped_lock();
                if (_buffered && _buffered->buffered()) {
                    co_return fail(system_error(EBUSY, "receive_descriptors", describe()));
                }
                co_return co_await awaited_raw_receive_rights(buffer, max);
            }

            virtual expected<size_t, io::error> raw_send_rights(span<const byte>, span<const int>) {
                return fail(system_error(EOPNOTSUPP, "send_descriptors", describe()));
            }

            virtual async::task<expected<size_t, io::error>> awaited_raw_send_rights(span<const byte> data, std::vector<int> fds) noexcept {
                co_return raw_send_rights(data, span<const int>(fds));
            }

            virtual expected<RightsRead, io::error> raw_receive_rights(span<byte>, size_t) {
                return fail(system_error(EOPNOTSUPP, "receive_descriptors", describe()));
            }

            virtual async::task<expected<RightsRead, io::error>> awaited_raw_receive_rights(span<byte> buffer, size_t max) noexcept {
                co_return raw_receive_rights(buffer, max);
            }

            // Ends the connection both ways; the operations in progress end
            // with io::errc::closed. close and set_deadline wake the waits
            // in progress and never wait themselves (noexcept, as the
            // socket's descriptor is); close_write may wait (TLS writes its
            // close_notify through the record's lock)
            virtual expected<void, io::error> close() noexcept = 0;
            virtual bool is_closed() const noexcept = 0;

            // The socket's descriptor, for a call the library does not make
            // (send_descriptors of another connection); -1 for a
            // transport without one of its own (TLS, the pair in memory) or
            // a closed one
            virtual int socket_fd() const noexcept {
                return -1;
            }
            virtual expected<void, io::error> close_write() = 0;

            // The same in a task (connection::async_close_write): a transport
            // whose close_write never waits answers in place (the socket's
            // shutdown, the pair in memory, the simulated network, an SSH
            // channel's EOF); TLS awaits its close_notify, a transport over
            // another forwards to that one's
            virtual async::task<expected<void, io::error>> async_close_write() noexcept {   // lint-rules-grep: ok one more operation of the transports' interface (socket, TLS, memory), as each of ConnImpl's
                co_return close_write();   // rules-lint: ok only the transports whose close_write never waits come here; TLS and the deflate wrapper override this
            }

            virtual void set_deadline(int dir, time_point t) noexcept = 0;
            virtual time_point deadline(int dir) const noexcept = 0;   // time_point() for none

            // The most bytes one system call of a write takes from now on,
            // 0 for no bound of the connection's own (DESIGN 1057): between
            // two calls a write looks at its deadline, so a deadline put in
            // the past ends a long write within one piece of it, where a
            // peer that reads as fast as it comes would let one call take
            // megabytes. Set by the HTTP client while an answer may come
            // during a request's body, reset after it; a transport without
            // calls of its own (the pair in memory) ignores it, TLS passes
            // it to the transport under it
            virtual void set_write_piece(size_t) noexcept {}   // lint-rules-grep: ok one more operation of the transports' interface (socket, TLS, memory), as each of ConnImpl's

            // The write's idle bound from now on, zero for none (an HTTP
            // server's write_idle_timeout, DESIGN 1246): a write that waits
            // for the peer to take bytes fails ETIMEDOUT once it waited
            // `idle` with no progress, so a write that makes progress goes
            // on and one that makes none ends; the write deadline
            // (set_deadline) still bounds it as a whole, and deadline()
            // answers that deadline alone. The socket's (SocketConn) starts
            // the bound again at each wait, so at each time the socket became
            // writable again (the reactor's write edge): a reader that takes
            // bytes in steps the system does not pass on within one bound (its
            // window opens in steps of its own) is cut while it reads (DESIGN
            // 1246, round 3: the system's count of unsent bytes was tried and
            // dropped, it moved at the edges alone here). TLS passes
            // it to the transport under it, whose waits its records' writes
            // are. The pair in memory (MemoryConn), the simulated network
            // (SimConn) and an SSH channel (ChannelConn, the connections of
            // ssh::client::listen) see their peer's progress exactly and
            // start the bound again at each: the reader's take of the
            // offered bytes, room the reader's read gave on the link, a
            // window adjust of at least a byte (DESIGN 1276). The default,
            // which ignores the bound, is left to a transport no server is
            // given (imap's DeflateConn)
            virtual void set_write_idle(duration) noexcept {}   // lint-rules-grep: ok one more operation of the transports' interface (socket, TLS, memory), as each of ConnImpl's

            // Whether a write failed because the idle bound above ran out
            // (not the write deadline), cleared by the asking: an HTTP
            // server tells on_error once per connection it cut so (DESIGN
            // 1246). False for a transport that ignores the bound; TLS asks
            // the transport under it
            virtual bool take_write_idle_cut() noexcept {   // lint-rules-grep: ok one more operation of the transports' interface (socket, TLS, memory), as each of ConnImpl's
                return false;
            }

            virtual endpoint local_endpoint() const noexcept {
                return endpoint();
            }

            virtual endpoint remote_endpoint() const noexcept {
                return endpoint();
            }

            virtual string path() const noexcept {
                return string();
            }

            virtual expected<void, io::error> set_no_delay(bool) noexcept {
                return fail(system_error(EOPNOTSUPP, "set_no_delay", describe()));
            }

            virtual expected<void, io::error> set_keep_alive(std::chrono::nanoseconds) noexcept {
                return fail(system_error(EOPNOTSUPP, "set_keep_alive", describe()));
            }

            virtual expected<net::peer_credentials, io::error> peer_credentials() const noexcept {
                return fail(system_error(EOPNOTSUPP, "peer_credentials", describe()));
            }

            // What an error names the connection by: "tcp 1.2.3.4:5->6.7.8.9:80"
            virtual string describe() const noexcept = 0;

            // The bytes there now left where they are (MSG_PEEK), for a
            // reader that must not take more than it parses (the PROXY
            // protocol's header, proxy_protocol.h): n > 0, 0 at the end of
            // the stream, nullopt when the transport would wait; or its
            // error. `supported` false for a transport that cannot look
            // (TLS, the pair in memory), nothing read
            virtual expected<optional<size_t>, io::error> try_raw_peek(span<byte>, bool& supported) {
                supported = false;
                return optional<size_t>();
            }

            // The PROXY protocol's header the connection came with, set by
            // its listener (proxy_protocol.h) before the connection is
            // handed out, so read without a lock; a transport over another
            // (TLS) has its transport's
            virtual tracked_ptr<proxy_protocol::header> proxy_header() const noexcept {
                return _proxy_header;
            }

            // The header kept, and the addresses it gives (the valid ones)
            // put in place of the socket's
            virtual void adopt_proxy_header(const tracked_ptr<proxy_protocol::header>& h, const endpoint& local, const endpoint& remote) noexcept {
                (void)local;
                (void)remote;
                _proxy_header = h;
            }

        protected:
            tracked_ptr<proxy_protocol::header> _proxy_header;

            // A file sent through blocks (the default of raw_send_file):
            // rounds of up to FileBlocks blocks of 32 KB read by pread, each
            // round the pieces of one write; the blocks held by the pieces
            // (and by the frame) until the write is done
            static constexpr size_t FileBlocks = 4;
            using FileBlock = io::detail::CopyBlock;

            // One round read into the blocks: the bytes read (0: the file's end)
            static expected<size_t, io::error> _read_round(int fd, uint64_t at, uint64_t left, tracked_ptr<FileBlock>* blocks, vector<WritePart>& parts) noexcept {
                parts.clear();
                size_t round = 0;
                for (size_t k = 0; k < FileBlocks && left > round; ++k) {
                    if (!blocks[k]) {
                        blocks[k] = make_tracked<FileBlock>();
                    }
                    const size_t want = size_t(std::min<uint64_t>(blocks[k]->size(), left - round));
                    ssize_t got;
                    do {
                        got = ::pread(fd, blocks[k]->data(), want, off_t(at + round));
                    } while (got < 0 && errno == EINTR);
                    if (got < 0) {
                        return fail(system_error(errno, "read", string("file")));
                    }
                    if (got == 0) {
                        break;
                    }
                    parts.push_back(slice<const byte>(blocks[k], blocks[k]->data(), size_t(got)));
                    round += size_t(got);
                    if (size_t(got) < want) {
                        break;   // short: most likely the end; the next round tells
                    }
                }
                return round;
            }

            expected<size_t, io::error> _send_file_blocks(int fd, uint64_t offset, uint64_t n) {
                tracked_ptr<FileBlock> blocks[FileBlocks];
                vector<WritePart> parts;
                uint64_t sent = 0;
                while (sent < n) {
                    auto round = _read_round(fd, offset + sent, n - sent, blocks, parts);
                    if (!round) {
                        return fail(round);
                    }
                    if (*round == 0) {
                        break;
                    }
                    auto r = try_raw_write_parts(parts.data(), parts.size());
                    if (!r) {
                        return fail(r);
                    }
                    if (*r < *round) {
                        // the rest of the same write, from where the try
                        // stopped: a transport that kept a batch it took in
                        // part (TLS: records sealed, their tail unsent) goes
                        // on from it, never sealing those bytes again, which
                        // a write of the rest as new data would do
                        auto rest = awaited_raw_write_parts_rest(parts, *r).wait();
                        if (!rest) {
                            return fail(rest);
                        }
                    }
                    sent += *round;
                }
                return size_t(sent);
            }

            static async::task<expected<size_t, io::error>> _co_send_file_blocks(tracked_ptr<ConnImpl> self, int fd, uint64_t offset, uint64_t n) noexcept {
                tracked_ptr<FileBlock> blocks[FileBlocks];
                vector<WritePart> parts;
                uint64_t sent = 0;
                while (sent < n) {
                    auto round = _read_round(fd, offset + sent, n - sent, blocks, parts);
                    if (!round) {
                        co_return fail(round);
                    }
                    if (*round == 0) {
                        break;
                    }
                    auto r = self->try_raw_write_parts(parts.data(), parts.size());
                    if (!r) {
                        co_return fail(r);
                    }
                    if (*r < *round) {
                        auto rest = co_await self->awaited_raw_write_parts_rest(parts, *r);
                        if (!rest) {
                            co_return fail(rest);
                        }
                    }
                    sent += *round;
                }
                co_return size_t(sent);
            }

        protected:
            // A raw read's result, by a transport whose short read means it
            // took all there was (SocketConn over TCP), with the switch on:
            // short is 0 < n < asked; every other result (filled, the end,
            // would wait, an error), and every other read of the direction
            // (a peek, a read with descriptors), clears it
            SGCL_INLINE_HOT void note_short_read(bool short_read) noexcept {
                _short_read.store(short_read, std::memory_order_relaxed);
            }

            // The mark taken: a load, and a store only when it was set
            SGCL_INLINE_HOT bool _take_short_read() noexcept {
                if (!_short_read.load(std::memory_order_relaxed)) [[likely]] {
                    return false;
                }
                _short_read.store(false, std::memory_order_relaxed);
                return true;
            }

        private:
            expected<optional<size_t>, io::error> _try_read(span<byte> buffer, bool& slow, bool may_skip) {
                slow = false;
                if (!raw_readable().supported() || !_read_lock.try_lock()) {
                    slow = true;
                    return optional<size_t>();
                }
                if (_buffered) {
                    _read_lock.unlock();
                    slow = true;
                    return optional<size_t>();
                }
                if (may_skip && !buffer.empty() && wait_after_short_read() && take_short_read()) {   // off: one load, no call
                    _read_lock.unlock();
                    return optional<size_t>();   // the last read took all there was: the readiness, no try
                }
                auto r = try_raw_read(buffer);
                _read_lock.unlock();
                return r;
            }

            // async_write and async_lent_write: B a slice (held by the frame
            // to the write's end) or a span (the caller's memory)
            // The result returned at one place, as async_read's
            template<class B>
            async::task<expected<size_t, io::error>> _co_write(B data) noexcept {
                expected<size_t, io::error> r = size_t(0);
                auto guard = co_await _write_lock.scoped_lock();
                size_t took = 0;   // what a try took (TryWrite), the rest written from there
                if ((_tries & WaitInCaller) && !data.empty()) {
                    // the pair in memory: the offer is data's memory, which this frame holds (a
                    // slice) or its caller keeps while it awaits (a span), until the reader's
                    // answer or its withdrawal under the direction's lock (an error); the look
                    // and the wait in this frame, no frame of the transport's
                    size_t written = 0;
                    while (!_pipe_write(data, written, r)) {
                        co_await _pipe_wait(Descriptor::Write);
                    }
                } else if (!(_tries & TryWrite) || data.empty()) {   // a socket's and TLS's _tries are 0
                    r = co_await awaited_raw_write(data);
                } else if (!_tried_write(data, r, took)) {
                    // what the transport took at once with no frame of its own (all, or an
                    // error, ended above); none: the waiting way; a part: the rest the waiting
                    // way, from where the try stopped (awaited_raw_write_rest)
                    if (took == 0) {
                        r = co_await awaited_raw_write(data);
                    } else {
                        r = co_await awaited_raw_write_rest(span<const byte>(data).subspan(took));
                        if (r) {
                            r = took + *r;
                        }
                    }
                }
                co_return std::move(r);
            }

            // async_read_full and async_lent_read_full: B a slice (held by
            // the frame to the read's end; a piece through the line buffer
            // once read_line made one, as async_read reads) or a span (the
            // caller's memory; a piece out of the line buffer while it holds
            // bytes, as async_lent_read reads). Every piece in this frame,
            // under the read lock taken once: the pair in memory waits here,
            // a transport that tries (the simulated network) takes what is
            // there here; the others' waiting form is their frame a piece,
            // as async_read's
            template<class B>
            async::task<expected<size_t, io::error>> _co_read_full(B buffer) noexcept {
                expected<size_t, io::error> r = size_t(0);   // a piece's result, then the call's, returned at one place (as async_read's)
                if (!buffer.empty()) {
                    auto guard = co_await _read_lock.scoped_lock();
                    size_t n = 0;
                    do {
                        // the rest of the buffer made again after every wait: no view of it kept across one
                        if (_buffered && (std::is_same_v<B, slice<byte>> || _buffered->buffered())) {
                            if constexpr (std::is_same_v<B, slice<byte>>) {
                                r = co_await _buffered->async_read(buffer.subspan(n));
                            } else {
                                r = _take_buffered(span<byte>(buffer).subspan(n));
                            }
                        } else if (_tries & WaitInCaller) {
                            while (!_pipe_read(span<byte>(buffer).subspan(n), r)) {
                                co_await _pipe_wait(Descriptor::Read);
                            }
                        } else if (!(_tries & TryRead) || !_tried_read(span<byte>(buffer).subspan(n), r)) {
                            r = co_await awaited_raw_read(span<byte>(buffer).subspan(n));
                        }
                    } while (_counted(r, n, buffer.size()));
                }
                co_return std::move(r);
            }

            // A piece of a read_full counted into n (DESIGN 370): true to
            // read on; false with the call's result in r: n once the buffer
            // is full, the end of the stream (0 before the first byte,
            // io::errc::unexpected_eof with n beside it part way), the
            // piece's error as it is
            SGCL_INLINE_HOT static bool _counted(expected<size_t, io::error>& r, size_t& n, size_t size) noexcept {
                if (!r) [[unlikely]] {
                    return false;
                }
                if (*r == 0) [[unlikely]] {
                    if (n) {
                        _ended_part_way(r, n);
                    }
                    return false;
                }
                n += *r;
                if (n < size) {
                    return true;
                }
                r = n;
                return false;
            }

            SGCL_NOINLINE static void _ended_part_way(expected<size_t, io::error>& r, size_t n) noexcept {
                r = _ended_at(n);
            }

            // A try of a transport that tries (TryRead): true with its result
            // in r (the bytes there, the end, an error); false when it would
            // wait. Out of line: its temporaries stay out of the frames of
            // the coroutines that call it
            SGCL_NOINLINE bool _tried_read(span<byte> buffer, expected<size_t, io::error>& r) {
                auto t = try_raw_read(buffer);
                if (!t) {
                    r = fail(t);
                    return true;
                }
                if (*t) {
                    r = **t;
                    return true;
                }
                return false;
            }

            // A try of a write (TryWrite): true when the write ended in it
            // (all taken, or its error), the result in r; else false with
            // what it took in `took` (0: none), the rest to write waiting
            SGCL_NOINLINE bool _tried_write(span<const byte> data, expected<size_t, io::error>& r, size_t& took) {
                auto t = try_raw_write(data);
                if (!t || *t == data.size()) {
                    r = std::move(t);
                    return true;
                }
                took = *t;
                return false;
            }

            // The pair in memory's look and wait, for the operations above
            // that wait in their own frame (WaitInCaller): one look under
            // the direction's lock: true with its result in r (the bytes,
            // the end, an error); false, the waiter's slot ready for the
            // wait the caller then awaits (a wake since the look ends it at
            // once).
            // Defined after MemoryConn, the transport they reach
            bool _pipe_read(span<byte> buffer, expected<size_t, io::error>& r);
            bool _pipe_write(span<const byte> data, size_t& written, expected<size_t, io::error>& r);
            PipeWait _pipe_wait(int dir) noexcept;

            // The end of the stream after n bytes of a read_full
            SGCL_INLINE_HOT static expected<size_t, io::error> _ended_at(size_t n) noexcept {
                if (n == 0) {
                    return size_t(0);   // the end before the first byte: the end of the stream
                }
                return fail(io::error(io::errc::unexpected_eof, "read", {}, n));   // part way, n beside it
            }

            // A lent read's bytes from the line buffer, which holds some:
            // copied out of its block, then skipped (neither call reads the
            // transport: the bytes are there)
            expected<size_t, io::error> _take_buffered(span<byte> out) {
                auto got = _buffered->peek(std::min(out.size(), _buffered->buffered()));
                if (!got) {
                    return fail(got);
                }
                const size_t n = got->size();
                sgcl::detail::copy_bytes(out.data(), got->data(), n);
                (void)_buffered->discard(n);
                return n;
            }

            // start_write and start_lent_write: B as _co_write's
            template<class B>
            started_write _start_write(const B& data) {
                started_write s;
                if (data.empty()) {
                    return s;
                }
                if (!_write_lock.try_lock()) {   // another write in progress: this one after it, the whole of it
                    s.rest.emplace(_write_rest(tracked_ptr<ConnImpl>(this), data, 0, nullopt));
                    return s;
                }
                auto r = try_raw_write(data);
                if (!r || *r == data.size()) {
                    _write_lock.unlock();
                    s.done = std::move(r);
                    return s;
                }
                s.rest.emplace(_write_rest(tracked_ptr<ConnImpl>(this), data, *r, ConnLock::guard(_write_lock)));   // the lock handed to the task
                return s;
            }

            // The rest of a write begun by start_write, from `done` on;
            // `held`: the write lock taken by start_write, a parameter, so
            // that a task dropped without being awaited lets go of it with
            // its frame
            template<class B>
            static async::task<expected<size_t, io::error>> _write_rest(tracked_ptr<ConnImpl> self, B data, size_t done, optional<ConnLock::guard> held) noexcept {
                // with the lock handed over, the rest of the try; else a new write
                const bool rest = held.has_value();
                if (!held) {
                    held.emplace(co_await self->_write_lock.scoped_lock());
                }
                const span<const byte> tail = span<const byte>(data).subspan(done);
                auto r = co_await (rest ? self->awaited_raw_write_rest(tail) : self->awaited_raw_write(tail));
                held.reset();   // at the write's end, not the frame's: the frame lives as long as whoever holds the task
                if (!r) {
                    co_return fail(r);
                }
                co_return done + *r;
            }

            static async::task<expected<size_t, io::error>> _write_rest_parts(tracked_ptr<ConnImpl> self, vector<WritePart> parts, size_t done, size_t total,
                                                                             optional<ConnLock::guard> held) noexcept {
                const bool rest = held.has_value();
                if (!held) {
                    held.emplace(co_await self->_write_lock.scoped_lock());
                }
                auto r = co_await (rest ? self->awaited_raw_write_parts_rest(std::move(parts), done) : self->awaited_raw_write_parts(std::move(parts), done));
                held.reset();
                if (!r) {
                    co_return fail(r);
                }
                (void)total;
                co_return done + *r;
            }

            // Under the read lock
            SGCL_INLINE_HOT io::detail::BufferedReaderState& _buffer() noexcept {
                if (!_buffered) [[unlikely]] {
                    _make_buffer();
                }
                _buffered->set_max_line(_max_line.load(std::memory_order_relaxed));
                return *_buffered;
            }

            // The line buffer made by the first read_line, out of line: its
            // temporaries (a reader, three tracked words) cost the callers'
            // frames nothing (a task's frame keeps every local of its body)
            SGCL_NOINLINE void _make_buffer() noexcept {
                _buffered = make_tracked<io::detail::BufferedReaderState>(io::reader(tracked_ptr<ConnRawReader>(make_tracked<ConnRawReader>(tracked_ptr<ConnImpl>(this)))));
            }

            SGCL_INLINE_HOT static expected<optional<string>, io::error> _line_of(const expected<optional<string_slice>, io::error>& r) {
                if (!r) {
                    return fail(r);
                }
                if (!*r) {
                    return optional<string>();
                }
                return optional<string>(string(**r));
            }

            // What both directions read on every call and nobody writes per
            // call (the vptr, the header, the reader's two words) on the
            // object's first line; each direction's lock, written twice a
            // call, on cache lines of its own after it, and a pad after the
            // write lock before the fields of the derived class (a socket's
            // descriptor, read by both directions): a reader and a writer
            // take theirs at once on two threads (a server's reading task
            // beside its responses) and neither writes a line the other
            // reads (the three pads, a cache line each, 384 bytes)
            tracked_ptr<io::detail::BufferedReaderState> _buffered;   // made by the first read_line; its block managed (a line's slice holds it), every line copied out under the lock
            std::atomic<size_t> _max_line = {64 * 1024};  // a line from the network is bounded

        protected:
            // The tasks' forms that try the transport first (async_read,
            // async_lent_read and the line buffer's raw reader; async_write):
            // a transport in memory, whose try takes no system call and whose
            // awaited form would cost a frame more for bytes that are there
            // (the simulated network). A socket's try is a system call its
            // awaited form makes too: none (a write sent at once measured no
            // gain, DESIGN 875). WaitInCaller: the pair in memory, whose
            // look and wait the tasks' forms (async_read, async_lent_read,
            // the read_full loop, _co_write) make in their own frame, with
            // no frame of the transport's (DESIGN 1154). Set by the
            // derived class's constructor, read only after
            static constexpr uint8_t TryRead = 1;
            static constexpr uint8_t TryWrite = 2;
            static constexpr uint8_t WaitInCaller = 4;
            uint8_t _tries = 0;

        private:
            [[maybe_unused]] unsigned char _pad_shared[sgcl::config::cache_line_size] = {};
            ConnLock _read_lock;
            mutable std::atomic<bool> _short_read = {false};   // the transport's last raw read was short (note_short_read): on the read lock's line, written by the reads
            // the switch (set_wait_after_short_read), read by every raw read: the pad shorter by the two, the size unchanged
            // rules-lint: ok one thread at a time writes the two: the switch is set by the protocol's client when it takes the connection, before its reader starts; the mark by that one reader (its reads, its wait's end) (DESIGN 1436)
            std::atomic<bool> _wait_after_short = {false};
            [[maybe_unused]] unsigned char _pad_read[sgcl::config::cache_line_size - 2 * sizeof(std::atomic<bool>)] = {};
            ConnLock _write_lock;
            [[maybe_unused]] unsigned char _pad_write[sgcl::config::cache_line_size] = {};
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        // Called after every recv of a socket connection's read (the
        // blocking, the awaited, the try) with the connection and the
        // call's result (the bytes, -1 when the socket would wait, -2 for
        // another error), when set: the tests' count of the raw reads an
        // exchange makes (DESIGN 1436). One relaxed load a read when unset
        SGCL_API extern constinit std::atomic<void (*)(const ConnImpl*, long)> socket_recv_test_hook;

        class SocketConn final : public ConnImpl {
        public:
            SGCL_INLINE_HOT SocketConn(int fd, bool tcp, endpoint local, endpoint remote, const string& path) noexcept
            : _d(fd)
            , _local(local)
            , _remote(remote)
            , _path(path)
            , _tcp(tcp) {
            }

            bool take_short_read() noexcept override {
                return _take_short();
            }

            expected<size_t, io::error> raw_read(span<byte> b) override {
                if (b.empty()) {
                    return size_t(0);
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("read", describe()));
                }
                bool look = true;   // this try reads the clock for the deadline; the next one not (the wait between them looked: its _result, or its start when this try did not), so one read of the clock a try and a wait instead of two
                bool wait_first = _take_short();   // the last read took all there was: its wait first, which looks at the deadline itself (DESIGN 1436)
                for (;;) {
                    if (!wait_first) {
                        auto n = _recv_now(b, look);
                        if (!n) {
                            return fail(n);
                        }
                        if (*n) {
                            return **n;
                        }
                    }
                    auto r = _d.wait(Descriptor::Read, look && !wait_first);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "read", describe()));
                    }
                    look = wait_first ? false : !look;
                    wait_first = false;
                }
            }

            async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
                if (b.empty()) {
                    co_return size_t(0);
                }
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("read", describe()));
                }
                bool look = true;   // this try reads the clock for the deadline; the next one not (the wait between them looked: its _result, or its start when this try did not), so one read of the clock a try and a wait instead of two
                bool wait_first = _take_short();   // as raw_read's (DESIGN 1436)
                for (;;) {
                    if (!wait_first) {
                        auto n = _recv_now(b, look);
                        if (!n) {
                            co_return fail(n);
                        }
                        if (*n) {
                            co_return **n;
                        }
                    }
                    auto r = co_await _d.async_wait(Descriptor::Read, look && !wait_first);
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "read", describe()));
                    }
                    look = wait_first ? false : !look;
                    wait_first = false;
                }
            }

            expected<optional<size_t>, io::error> try_raw_read(span<byte> b) noexcept override {
                if (b.empty()) {
                    return optional<size_t>(size_t(0));
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("read", describe()));
                }
                return _recv_now(b);
            }

            Readiness raw_readable() noexcept override {
                return Readiness(_d, *this);
            }

            expected<optional<size_t>, io::error> try_raw_peek(span<byte> b, bool& supported) noexcept override {
                supported = true;
                if (b.empty()) {
                    return optional<size_t>(size_t(0));
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("read", describe()));
                }
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read", true)) {
                        return fail(*e);
                    }
                    _d.prepare(Descriptor::Read);   // the Ready dropped: the mark of a short read with it
                    if (wait_after_short_read()) [[unlikely]] {
                        note_short_read(false);
                    }
                    ssize_t n = ::recv(_d.fd(), b.data(), sgcl::detail::os::io_count(b.size()), MSG_PEEK);   // up to n
                    if (n >= 0) {
                        return optional<size_t>(size_t(n));
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "read", describe()));
                    }
                    return optional<size_t>();
                }
            }

            void adopt_proxy_header(const tracked_ptr<proxy_protocol::header>& h, const endpoint& local, const endpoint& remote) noexcept override {
                _proxy_header = h;
                if (local.is_valid()) {
                    _local = local;
                }
                if (remote.is_valid()) {
                    _remote = remote;
                }
            }

            // The bytes with the descriptors (SCM_RIGHTS in the first
            // sendmsg; the rest of the bytes, if that one took part of them,
            // as a write sends them), waiting as a write waits. The bytes may
            // not be empty: a stream carries descriptors with bytes only
            expected<size_t, io::error> raw_send_rights(span<const byte> data, span<const int> fds) override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("send_descriptors", describe()));
                }
                if (auto e = _rights_args(data, fds.size())) {
                    return fail(*e);
                }
                size_t written = 0;
                bool look = true;
                for (;;) {
                    auto would_wait = written == 0 ? _sendmsg_now(data, fds, written, look) : _send_now(data, written, look);
                    if (!would_wait) {
                        return fail(would_wait);
                    }
                    if (!*would_wait) {
                        return written;
                    }
                    auto r = _wait_write(look);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "send_descriptors", describe()));
                    }
                    look = !look;
                }
            }

            // rules-lint: ok the program's descriptors, held for the call it awaits
            async::task<expected<size_t, io::error>> awaited_raw_send_rights(span<const byte> data, std::vector<int> fds) noexcept override {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("send_descriptors", describe()));
                }
                if (auto e = _rights_args(data, fds.size())) {
                    co_return fail(*e);
                }
                size_t written = 0;
                bool look = true;
                for (;;) {
                    auto would_wait = written == 0 ? _sendmsg_now(data, fds, written, look) : _send_now(data, written, look);
                    if (!would_wait) {
                        co_return fail(would_wait);
                    }
                    if (!*would_wait) {
                        co_return written;
                    }
                    const bool idle = _idle_arm();   // the write's idle bound for this wait (set_write_idle)
                    auto r = co_await _d.async_wait(Descriptor::Write, look);
                    if (idle) {
                        _idle_disarm(r);
                    }
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "send_descriptors", describe()));
                    }
                    look = !look;
                }
            }

            // Bytes, and the descriptors that came with them (at most `max`),
            // waiting as a read waits
            expected<RightsRead, io::error> raw_receive_rights(span<byte> b, size_t max) override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("receive_descriptors", describe()));
                }
                bool look = true;
                for (;;) {
                    auto n = _recvmsg_now(b, max, look);
                    if (!n) {
                        return fail(n);
                    }
                    if (*n) {
                        return std::move(**n);
                    }
                    auto r = _d.wait(Descriptor::Read, look);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "receive_descriptors", describe()));
                    }
                    look = !look;
                }
            }

            async::task<expected<RightsRead, io::error>> awaited_raw_receive_rights(span<byte> b, size_t max) noexcept override {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("receive_descriptors", describe()));
                }
                bool look = true;
                for (;;) {
                    auto n = _recvmsg_now(b, max, look);
                    if (!n) {
                        co_return fail(n);
                    }
                    if (*n) {
                        co_return std::move(**n);
                    }
                    auto r = co_await _d.async_wait(Descriptor::Read, look);
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "receive_descriptors", describe()));
                    }
                    look = !look;
                }
            }

            expected<size_t, io::error> raw_write(span<const byte> data) override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("write", describe()));
                }
                size_t written = 0;
                bool look = true;   // this try reads the clock for the deadline; the next one not (the wait between them looked: its _result, or its start when this try did not), so one read of the clock a try and a wait instead of two
                for (;;) {
                    auto would_wait = _send_now(data, written, look);
                    if (!would_wait) {
                        return fail(would_wait);
                    }
                    if (!*would_wait) {
                        return written;
                    }
                    auto r = _wait_write(look);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "write", describe()));
                    }
                    look = !look;
                }
            }

            async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("write", describe()));
                }
                size_t written = 0;
                bool look = true;   // this try reads the clock for the deadline; the next one not (the wait between them looked: its _result, or its start when this try did not), so one read of the clock a try and a wait instead of two
                for (;;) {
                    auto would_wait = _send_now(data, written, look);
                    if (!would_wait) {
                        co_return fail(would_wait);
                    }
                    if (!*would_wait) {
                        co_return written;
                    }
                    const bool idle = _idle_arm();   // the write's idle bound for this wait (set_write_idle)
                    auto r = co_await _d.async_wait(Descriptor::Write, look);
                    if (idle) {
                        _idle_disarm(r);
                    }
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "write", describe()));
                    }
                    look = !look;
                }
            }

            expected<size_t, io::error> try_raw_write(span<const byte> data) noexcept override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("write", describe()));
                }
                size_t written = 0;
                auto would_wait = _send_now(data, written);
                if (!would_wait) {
                    return fail(would_wait);
                }
                return written;
            }

            // The pieces in one sendmsg (up to 64 of them a call), as long
            // as the socket takes them whole
            expected<size_t, io::error> try_raw_write_parts(const WritePart* parts, size_t n) noexcept override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("write", describe()));
                }
                size_t total = 0;
                for (size_t i = 0; i < n; ++i) {
                    total += parts[i].size();
                }
                size_t written = 0;
                bool deadline = true;
                while (written < total) {
                    if (auto e = _check(Descriptor::Write, "write", deadline)) {
                        return fail(*e);
                    }
                    deadline = true;
                    iovec v[64];
                    int k = 0;
                    size_t skip = written;
                    size_t room = _piece_room(sgcl::detail::os::MaxIoCount);   // the pieces of one call together (DESIGN 840): the last cut, the rest the next round's
                    for (size_t i = 0; i < n && k < 64 && room; ++i) {
                        size_t size = parts[i].size();
                        if (skip >= size) {
                            skip -= size;
                            continue;
                        }
                        v[k].iov_base = const_cast<byte*>(parts[i].data() + skip);
                        v[k].iov_len = std::min(size - skip, room);
                        room -= v[k].iov_len;
                        skip = 0;
                        ++k;
                    }
                    msghdr m{};
                    m.msg_iov = v;
                    m.msg_iovlen = k;
                    _d.prepare(Descriptor::Write);
                    ssize_t sent = ::sendmsg(_d.fd(), &m, SendFlags);
                    if (sent >= 0) {
                        written += size_t(sent);
                        continue;
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "write", describe()));
                    }
                    break;
                }
                return written;
            }

            // A file by sendfile(2): the kernel moves its pages to the
            // socket, nothing through the process. Waits as a write does
            // (the reactor, the write deadline); a socket or a file the
            // call does not take (a Unix socket on some systems) goes the
            // blocks' way from where sendfile stopped
            expected<size_t, io::error> raw_send_file(int fd, uint64_t offset, uint64_t n) override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("write", describe()));
                }
                uint64_t sent = 0;
                bool look = true;
                for (;;) {
                    auto s = _send_file_now(fd, offset, n, sent, look);
                    if (!s) {
                        return fail(s);
                    }
                    if (*s == FileSend::done) {
                        return size_t(sent);
                    }
                    if (*s == FileSend::unsupported) {
                        auto r = _send_file_blocks(fd, offset + sent, n - sent);
                        if (!r) {
                            return fail(r);
                        }
                        return size_t(sent + *r);
                    }
                    auto r = _wait_write(look);
                    if (r != WaitResult::ready) {
                        return fail(wait_error(r, _d, "write", describe()));
                    }
                    look = !look;
                }
            }

            async::task<expected<size_t, io::error>> awaited_raw_send_file(int fd, uint64_t offset, uint64_t n) noexcept override {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("write", describe()));
                }
                uint64_t sent = 0;
                bool look = true;
                for (;;) {
                    auto s = _send_file_now(fd, offset, n, sent, look);
                    if (!s) {
                        co_return fail(s);
                    }
                    if (*s == FileSend::done) {
                        co_return size_t(sent);
                    }
                    if (*s == FileSend::unsupported) {
                        auto r = co_await _co_send_file_blocks(tracked_ptr<ConnImpl>(this), fd, offset + sent, n - sent);
                        if (!r) {
                            co_return fail(r);
                        }
                        co_return size_t(sent + *r);
                    }
                    const bool idle = _idle_arm();   // the write's idle bound for this wait (set_write_idle)
                    auto r = co_await _d.async_wait(Descriptor::Write, look);
                    if (idle) {
                        _idle_disarm(r);
                    }
                    if (r != WaitResult::ready) {
                        co_return fail(wait_error(r, _d, "write", describe()));
                    }
                    look = !look;
                }
            }

            expected<void, io::error> close() noexcept override {
                int e = _d.close();
                if (e) {
                    return fail(system_error(e, "close", describe()));
                }
                return {};
            }

            bool is_closed() const noexcept override {
                return _d.closing();
            }

            expected<void, io::error> close_write() noexcept override {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("close_write", describe()));
                }
                if (::shutdown(_d.fd(), SHUT_WR) != 0) {
                    return fail(system_error(errno, "close_write", describe()));
                }
                return {};
            }

            // The write deadline kept apart as well (_write_fixed): a write
            // that waits under the idle bound has the descriptor's deadline
            // at the earlier of the two for that wait (_idle_arm), and gives
            // it back after (_idle_disarm). A write deadline set while such a
            // wait is armed keeps the wait's bound: the earlier of the two is
            // stored, read again until this store and the wait's arming agree
            // (DESIGN 1246, round 3)
            void set_deadline(int dir, time_point t) noexcept override {
                if (dir != Descriptor::Write) {
                    _d.set_deadline(dir, t);
                    return;
                }
                _write_fixed.store(t, std::memory_order_seq_cst);
                time_point end = _idle_end.load(std::memory_order_seq_cst);
                for (;;) {
                    _d.set_deadline(dir, end == time_point() ? t : _earlier(t, end));
                    const time_point now_end = _idle_end.load(std::memory_order_seq_cst);
                    if (now_end == end) {
                        break;
                    }
                    end = now_end;
                }
            }

            time_point deadline(int dir) const noexcept override {
                return dir == Descriptor::Write ? _write_fixed.load(std::memory_order_seq_cst) : _d.deadline(dir);
            }

            void set_write_piece(size_t n) noexcept override {
                _piece.store(n, std::memory_order_relaxed);
            }

            void set_write_idle(duration idle) noexcept override {
                _write_idle.store(idle > duration::zero() ? idle : duration::zero(), std::memory_order_relaxed);
            }

            bool take_write_idle_cut() noexcept override {
                return _idle_cut.exchange(false, std::memory_order_relaxed);
            }

            endpoint local_endpoint() const noexcept override {
                return _local;
            }

            endpoint remote_endpoint() const noexcept override {
                return _remote;
            }

            string path() const noexcept override {
                return _path;
            }

            expected<void, io::error> set_no_delay(bool on) noexcept override {
                if (!_tcp) {
                    return ConnImpl::set_no_delay(on);
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("set_no_delay", describe()));
                }
                int v = on ? 1 : 0;
                if (::setsockopt(_d.fd(), IPPROTO_TCP, TCP_NODELAY, &v, sizeof(v)) != 0) {
                    return fail(system_error(errno, "set_no_delay", describe()));
                }
                return {};
            }

            // The peer of a unix socket: getpeereid and LOCAL_PEERPID on
            // macOS (the BSDs: getpeereid alone), SO_PEERCRED on Linux
            expected<net::peer_credentials, io::error> peer_credentials() const noexcept override {
                if (_tcp) {
                    return ConnImpl::peer_credentials();
                }
                Operation op(const_cast<Descriptor&>(_d));
                if (!op) {
                    return fail(closed_error("peer_credentials", describe()));
                }
                net::peer_credentials out;
#if defined(__linux__)
                struct Ucred {   // struct ucred, which <sys/socket.h> declares only under _GNU_SOURCE
                    int32_t pid;
                    uint32_t uid;
                    uint32_t gid;
                } c = {};
                socklen_t n = sizeof c;
                if (::getsockopt(_d.fd(), SOL_SOCKET, SO_PEERCRED, &c, &n) != 0) {
                    return fail(system_error(errno, "peer_credentials", describe()));
                }
                out.uid = c.uid;
                out.gid = c.gid;
                out.pid = c.pid;
#else
                uid_t uid;
                gid_t gid;
                if (::getpeereid(_d.fd(), &uid, &gid) != 0) {
                    return fail(system_error(errno, "peer_credentials", describe()));
                }
                out.uid = uint32_t(uid);
                out.gid = uint32_t(gid);
#if defined(LOCAL_PEERPID)
                pid_t pid = 0;
                socklen_t n = sizeof pid;
                if (::getsockopt(_d.fd(), SOL_LOCAL, LOCAL_PEERPID, &pid, &n) == 0) {
                    out.pid = int(pid);
                }
#endif
#endif
                return out;
            }

            expected<void, io::error> set_keep_alive(std::chrono::nanoseconds idle) noexcept override {
                if (!_tcp) {
                    return ConnImpl::set_keep_alive(idle);
                }
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("set_keep_alive", describe()));
                }
                if (int e = detail::set_keep_alive(_d.fd(), idle)) {
                    return fail(system_error(e, "set_keep_alive", describe()));
                }
                return {};
            }

            string describe() const noexcept override {
                if (!_tcp) {
                    return string("unix ") + _path;
                }
                return string("tcp ") + _local.to_string() + "->" + _remote.to_string();
            }

            // A connect that answered EINPROGRESS, waited for: 0 once
            // connected, or the error (an errno value; ECANCELED for the
            // stop, and for the reactor stopping). The socket is not shared
            // yet, so the local endpoint is set here too.
            int connected() {
                Operation op(_d);
                if (!op) {
                    return ECANCELED;
                }
                for (;;) {
                    int st = _connect_state();
                    if (st != EINPROGRESS) {
                        return st;
                    }
                    auto r = _d.wait(Descriptor::Write);
                    if (r != WaitResult::ready) {
                        return wait_errno(r, _d);
                    }
                }
            }

            async::task<int> _co_connected(async::stop_token stop) noexcept {
                Operation op(_d);
                if (!op) {
                    co_return ECANCELED;
                }
                for (;;) {
                    int st = _connect_state();
                    if (st != EINPROGRESS) {
                        co_return st;
                    }
                    if (stop.stop_requested()) {
                        co_return ECANCELED;
                    }
                    WaitResult r;
                    if (stop.stop_possible()) {   // the wait as a channel, a case of a select beside the stop
                        auto w = _d.begin_wait(Descriptor::Write);
                        r = w.result;
                        if (!w.done) {
                            bool stopped = false;
                            co_await sgcl::async::select(w.channel->on_receive([] {}), stop.on_stop([&] { stopped = true; }));
                            r = _d.end_wait(w);
                            if (stopped) {
                                co_return ECANCELED;
                            }
                        }
                    } else {
                        r = co_await _d.async_wait(Descriptor::Write);
                    }
                    if (r != WaitResult::ready) {
                        co_return wait_errno(r, _d);
                    }
                }
            }

            SGCL_INLINE_HOT void set_local(endpoint e) noexcept {
                _local = e;
            }

            SGCL_INLINE_HOT void set_remote(endpoint e) noexcept {
                _remote = e;
            }

            // The descriptor, for the setup of a socket not yet shared
            SGCL_INLINE_HOT int fd() const noexcept {
                return _d.fd();
            }

            int socket_fd() const noexcept override {
                return _d.closing() ? -1 : _d.fd();
            }

        private:
            // The mark of a short read taken (ConnImpl::_take_short_read):
            // the wait comes without a try, so without a prepare. The edge
            // mark an older try of the number left on this thread (prepare
            // leaves it when no wait follows) is dropped: its count is older
            // than the short read's reset, and the wait would answer ready
            // for an edge that read took, a try more that finds nothing.
            // Without a mark the wait goes by Ready, which the short read's
            // reset dropped (Descriptor::prepare; DESIGN 1436)
            SGCL_INLINE_HOT bool _take_short() noexcept {
                if (!_take_short_read()) [[likely]] {
                    return false;
                }
                sgcl::async::detail::poll_edge_mark.slot = nullptr;
                return true;
            }

            // One receive without waiting, for the three reads (the blocking,
            // the awaited, the try): the descriptor's state looked at first
            // (a close, the read deadline), then the call. The bytes (0 at
            // the end of the stream), nullopt when the socket would wait,
            // or the error
            expected<optional<size_t>, io::error> _recv_now(span<byte> b, bool deadline = true) noexcept {
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "read", deadline)) {
                        return fail(*e);
                    }
                    _d.prepare(Descriptor::Read);
                    const size_t asked = sgcl::detail::os::io_count(b.size());
                    ssize_t n = ::recv(_d.fd(), b.data(), asked, 0);   // up to n: a short count returned (DESIGN 840)
                    if (auto hook = socket_recv_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                        const int e = errno;   // the call's, read below
                        hook(this, n >= 0 ? long(n) : e == EAGAIN || e == EWOULDBLOCK ? -1L : -2L);
                        errno = e;
                    }
                    // A short count on TCP took all the socket held (getsockopt(2): the smaller of
                    // the amount available or the amount requested), but at a peer's urgent mark:
                    // marked only under the switch (set_wait_after_short_read), which leaves no mark
                    // when turned off, so an off connection stores nothing; a unix socket's stops at
                    // a record with descriptors too, so it never marks (DESIGN 1436)
                    if (wait_after_short_read()) [[unlikely]] {
                        note_short_read(_tcp && n > 0 && size_t(n) < asked);
                    }
                    if (n >= 0) {
                        return optional<size_t>(size_t(n));
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "read", describe()));
                    }
                    return optional<size_t>();
                }
            }

            // The part of a write that goes without waiting, from `written`
            // on, for the three writes (the blocking, the awaited, the
            // try): the descriptor's state looked at before every send (a
            // close, the deadline of the direction), then the send. false:
            // everything written; true: the socket would wait; or the error
            expected<bool, io::error> _send_now(span<const byte> data, size_t& written, bool deadline = true) noexcept {
                while (written < data.size()) {
                    if (auto e = _check(Descriptor::Write, "write", deadline)) {
                        return fail(*e);
                    }
                    deadline = true;   // a send after a partial one: the clock read as before
                    _d.prepare(Descriptor::Write);
                    ssize_t n = ::send(_d.fd(), data.data() + written, _piece_room(sgcl::detail::os::io_count(data.size() - written)), SendFlags);   // the loop goes on from a short count (DESIGN 840)
                    if (n >= 0) {
                        written += size_t(n);
                        continue;
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "write", describe()));
                    }
                    return true;
                }
                return false;
            }

            // The most descriptors one message carries (SCM_MAX_FD on Linux)
            static constexpr size_t MaxRights = 253;

            // What send_descriptors refuses before a call: a socket that is no
            // unix-domain one (EOPNOTSUPP), no bytes or too many descriptors
            // (EINVAL)
            optional<io::error> _rights_args(span<const byte> data, size_t n) const noexcept {
                if (_tcp) {
                    return system_error(EOPNOTSUPP, "send_descriptors", describe());
                }
                if (data.empty() || n == 0 || n > MaxRights) {
                    return system_error(EINVAL, "send_descriptors", describe());
                }
                return nullopt;
            }

            // The first sendmsg, with the descriptors; as _send_now otherwise
            expected<bool, io::error> _sendmsg_now(span<const byte> data, span<const int> fds, size_t& written, bool deadline) noexcept {
                for (;;) {
                    if (auto e = _check(Descriptor::Write, "send_descriptors", deadline)) {
                        return fail(*e);
                    }
                    _d.prepare(Descriptor::Write);
                    alignas(struct ::cmsghdr) char control[CMSG_SPACE(sizeof(int) * MaxRights)] = {};
                    struct ::iovec iov = {const_cast<byte*>(data.data()), sgcl::detail::os::io_count(data.size())};   // the rest by _send_now below (DESIGN 840)
                    struct ::msghdr m = {};
                    m.msg_iov = &iov;
                    m.msg_iovlen = 1;
                    m.msg_control = control;
                    m.msg_controllen = socklen_t(CMSG_SPACE(sizeof(int) * fds.size()));
                    struct ::cmsghdr* c = CMSG_FIRSTHDR(&m);
                    c->cmsg_level = SOL_SOCKET;
                    c->cmsg_type = SCM_RIGHTS;
                    c->cmsg_len = socklen_t(CMSG_LEN(sizeof(int) * fds.size()));
                    sgcl::detail::copy_bytes(CMSG_DATA(c), fds.data(), sizeof(int) * fds.size());
                    ssize_t n = ::sendmsg(_d.fd(), &m, SendFlags);
                    if (n >= 0) {
                        written = size_t(n);
                        return written < data.size() ? expected<bool, io::error>(_send_now(data, written, true)) : expected<bool, io::error>(false);
                    }
                    int e = errno;
                    if (e == EINTR) {
                        continue;
                    }
                    if (e != EAGAIN && e != EWOULDBLOCK) {
                        return fail(system_error(e, "send_descriptors", describe()));
                    }
                    return true;
                }
            }

            // One recvmsg without waiting: the bytes and the descriptors
            // (close-on-exec), nullopt when the socket would wait. Descriptors
            // past `max` the kernel dropped (MSG_CTRUNC): what came is closed
            // and the read is EMSGSIZE
            expected<optional<RightsRead>, io::error> _recvmsg_now(span<byte> b, size_t max, bool deadline) noexcept {
                max = std::min(max, MaxRights);
                for (;;) {
                    if (auto e = _check(Descriptor::Read, "receive_descriptors", deadline)) {
                        return fail(*e);
                    }
                    _d.prepare(Descriptor::Read);
                    if (wait_after_short_read()) [[unlikely]] {
                        note_short_read(false);   // a unix socket's: never marked
                    }
                    alignas(struct ::cmsghdr) char control[CMSG_SPACE(sizeof(int) * MaxRights)] = {};
                    struct ::iovec iov = {b.data(), sgcl::detail::os::io_count(b.size())};   // up to n
                    struct ::msghdr m = {};
                    m.msg_iov = &iov;
                    m.msg_iovlen = 1;
                    m.msg_control = control;
                    m.msg_controllen = socklen_t(CMSG_SPACE(sizeof(int) * std::max<size_t>(max, 1)));
#if defined(MSG_CMSG_CLOEXEC)
                    ssize_t n = ::recvmsg(_d.fd(), &m, MSG_CMSG_CLOEXEC);
#else
                    ssize_t n = ::recvmsg(_d.fd(), &m, 0);
#endif
                    if (n < 0) {
                        int e = errno;
                        if (e == EINTR) {
                            continue;
                        }
                        if (e != EAGAIN && e != EWOULDBLOCK) {
                            return fail(system_error(e, "receive_descriptors", describe()));
                        }
                        return optional<RightsRead>();
                    }
                    RightsRead r;
                    r.bytes = size_t(n);
                    for (struct ::cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
                        if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) {
                            continue;
                        }
                        // what the header says came, but no more than the
                        // control block holds: under MSG_CTRUNC macOS keeps
                        // the length of all that was sent, and the ints past
                        // the block's end (zeros) were closed as descriptor 0
                        const unsigned char* at = CMSG_DATA(c);
                        const size_t room = size_t((const unsigned char*)control + m.msg_controllen - at);
                        const size_t count = std::min<size_t>((c->cmsg_len - CMSG_LEN(0)) / sizeof(int), room / sizeof(int));
                        for (size_t i = 0; i < count; ++i) {
                            int fd;
                            std::memcpy(&fd, at + i * sizeof(int), sizeof(int));   // an int of the control block, unaligned as it may be
                            ::fcntl(fd, F_SETFD, FD_CLOEXEC);
                            r.fds.push_back(fd);
                        }
                    }
                    if (m.msg_flags & MSG_CTRUNC) {
                        for (int fd : r.fds) {
                            ::close(fd);
                        }
                        return fail(system_error(EMSGSIZE, "receive_descriptors", describe()));
                    }
                    return optional<RightsRead>(std::move(r));
                }
            }

            enum class FileSend : uint8_t { done, would_wait, unsupported };

            // The part of a file's sending that goes without waiting, from
            // `sent` on: done (all of it, or the file ended), would_wait, or
            // unsupported (sendfile does not take this socket or file: the
            // caller goes on another way from `sent`); or the error. The
            // descriptor's state looked at before every call, as a send
            expected<FileSend, io::error> _send_file_now(int fd, uint64_t offset, uint64_t n, uint64_t& sent, bool deadline = true) noexcept {
                while (sent < n) {
                    if (auto e = _check(Descriptor::Write, "write", deadline)) {
                        return fail(*e);
                    }
                    deadline = true;
                    _d.prepare(Descriptor::Write);
                    const uint64_t want = std::min<uint64_t>(n - sent, uint64_t(1) << 30);
#if defined(__APPLE__)
                    off_t len = off_t(want);
                    const int rc = ::sendfile(fd, _d.fd(), off_t(offset + sent), &len, nullptr, 0);
                    const int e = rc == 0 ? 0 : errno;
                    sent += uint64_t(len);   // what went, also with EAGAIN and EINTR
                    if (rc == 0) {
                        if (len == 0) {
                            return FileSend::done;   // the file ended before n
                        }
                        continue;
                    }
#elif defined(__linux__)
                    off_t at = off_t(offset + sent);
                    const ssize_t k = _linux_sendfile(fd, at, size_t(want));
                    const int e = k < 0 ? errno : 0;
                    if (k > 0) {
                        sent += uint64_t(k);
                        continue;
                    }
                    if (k == 0) {
                        return FileSend::done;   // the file ended before n
                    }
#else
                    const int e = ENOSYS;
#endif
                    if (e == EINTR) {
                        continue;
                    }
                    if (e == EAGAIN || e == EWOULDBLOCK) {
                        return FileSend::would_wait;
                    }
                    if (e == ENOTSUP || e == EOPNOTSUPP || e == ENOTSOCK || e == EINVAL || e == ENOSYS) {
                        return FileSend::unsupported;
                    }
                    return fail(system_error(e, "write", describe()));
                }
                return FileSend::done;
            }

#if defined(__linux__)
            // sendfile has no MSG_NOSIGNAL: SIGPIPE held back for the call
            // on this thread, and one it raised taken off before it is
            // unblocked (a write to a connection the peer closed is EPIPE,
            // as a send's)
            ssize_t _linux_sendfile(int fd, off_t& at, size_t n) noexcept {
                sigset_t pipe_only;
                sigset_t old;
                sigemptyset(&pipe_only);
                sigaddset(&pipe_only, SIGPIPE);
                pthread_sigmask(SIG_BLOCK, &pipe_only, &old);
                const ssize_t k = ::sendfile(_d.fd(), fd, &at, n);
                const int e = errno;
                if (k < 0 && e == EPIPE) {
                    const timespec zero = {0, 0};
                    while (sigtimedwait(&pipe_only, nullptr, &zero) == SIGPIPE) {
                    }
                }
                pthread_sigmask(SIG_SETMASK, &old, nullptr);
                errno = e;
                return k;
            }
#endif

            // 0 connected, EINPROGRESS still connecting, else the error
            int _connect_state() noexcept {
                int err = 0;
                socklen_t len = sizeof(err);
                if (::getsockopt(_d.fd(), SOL_SOCKET, SO_ERROR, &err, &len) != 0) {
                    return errno;
                }
                if (err) {
                    return err;
                }
                SockAddr peer;
                if (::getpeername(_d.fd(), peer.get(), &peer.size) == 0) {
                    return 0;
                }
                if (errno == ENOTCONN) {
                    return EINPROGRESS;
                }
                // The connect failed between the two calls: macOS then answers
                // getpeername with EINVAL, and the error is in SO_ERROR now
                // (measured: 7135 of 20000 refused loopback connects)
                int failed = errno;
                if (::getsockopt(_d.fd(), SOL_SOCKET, SO_ERROR, &err, &len) == 0 && err) {
                    return err;
                }
                return failed;
            }

            // Before a system call: closing, or the deadline passed (the
            // clock read unless `deadline` is false: the wait just before
            // looked at it)
            SGCL_INLINE_HOT optional<io::error> _check(int dir, const char* op, bool deadline = true) const noexcept {
                if (_d.closing()) {
                    return closed_error(op, describe());
                }
                if (deadline && _d.expired(dir)) {
                    return system_error(ETIMEDOUT, op, describe());
                }
                return nullopt;
            }

            // Before a wait for the peer to take a write's bytes: the idle
            // bound (set_write_idle) in force for this wait, the direction's
            // deadline the earlier of the write deadline and now plus the
            // bound (saturated: sgcl::duration's sum with a point). Whether
            // it was armed, for _idle_disarm after the wait. Nothing but a
            // load when no bound is set
            SGCL_INLINE_HOT bool _idle_arm() noexcept {
                const duration idle = _write_idle.load(std::memory_order_relaxed);
                if (idle == duration::zero()) [[likely]] {
                    return false;
                }
                _idle_arm(idle);
                return true;
            }

            static time_point _earlier(time_point fixed, time_point by) noexcept {
                return fixed != time_point() && fixed < by ? fixed : by;
            }

            // The wait's point (_idle_end, which set_deadline keeps) stored
            // before the write deadline is read; a set_deadline that falls
            // between that read and the store below has stored its deadline
            // first: read again until the two agree, as _idle_disarm does
            SGCL_NOINLINE void _idle_arm(duration idle) noexcept {
                const time_point now = sgcl::clock::now();
                const time_point by = now + idle;
                _idle_end.store(by, std::memory_order_seq_cst);
                time_point fixed = _write_fixed.load(std::memory_order_seq_cst);
                if (auto hook = idle_arm_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook(by);
                }
                for (;;) {
                    _d.move_deadline(Descriptor::Write, _earlier(fixed, by));
                    const time_point now_fixed = _write_fixed.load(std::memory_order_seq_cst);
                    if (now_fixed == fixed) {
                        break;
                    }
                    fixed = now_fixed;
                }
            }

            // After the wait: the write deadline back on the descriptor, so
            // that a later write that does not wait sees no bound of this
            // wait's, and the wait's point cleared first. A set_deadline that
            // came meanwhile has stored its deadline first: read again until
            // the two agree. A wait that timed out before the write deadline
            // came timed out on the idle bound: marked for
            // take_write_idle_cut (both come at once: the write deadline's)
            SGCL_NOINLINE void _idle_disarm(WaitResult r) noexcept {
                _idle_end.store(time_point(), std::memory_order_seq_cst);
                time_point fixed = _write_fixed.load(std::memory_order_seq_cst);
                for (;;) {
                    _d.move_deadline(Descriptor::Write, fixed);
                    const time_point now_fixed = _write_fixed.load(std::memory_order_seq_cst);
                    if (now_fixed == fixed) {
                        break;
                    }
                    fixed = now_fixed;
                }
                if (r == WaitResult::timed_out && (fixed == time_point() || sgcl::clock::now() < fixed)) {
                    _idle_cut.store(true, std::memory_order_relaxed);
                }
            }

            // A wait of a thread for the peer to take a write's bytes, under
            // the idle bound when one is set
            WaitResult _wait_write(bool look) {
                const bool idle = _idle_arm();
                const WaitResult r = _d.wait(Descriptor::Write, look);
                if (idle) {
                    _idle_disarm(r);
                }
                return r;
            }

            // A call's most bytes: n, or the piece set_write_piece gave
            SGCL_INLINE_HOT size_t _piece_room(size_t n) const noexcept {
                const size_t piece = _piece.load(std::memory_order_relaxed);
                return piece && piece < n ? piece : n;
            }

            Descriptor _d;
            endpoint _local;
            endpoint _remote;
            string _path;
            bool _tcp;
            std::atomic<size_t> _piece{0};   // set_write_piece's, 0 for none
            std::atomic<duration> _write_idle{duration::zero()};   // set_write_idle's, zero for none
            std::atomic<time_point> _write_fixed{time_point()};    // the write deadline set_deadline gave, time_point() for none
            std::atomic<bool> _idle_cut{false};                     // a write wait timed out on the idle bound (take_write_idle_cut)
            std::atomic<time_point> _idle_end{time_point()};        // the armed wait's point of the bound (set_deadline keeps it), time_point() for none
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class MemoryConn final : public ConnImpl {
        public:
            SGCL_INLINE_HOT MemoryConn(tracked_ptr<MemoryPipe> in, tracked_ptr<MemoryPipe> out) noexcept
            : _in(std::move(in))
            , _out(std::move(out)) {
                _tries = WaitInCaller;   // the tasks' forms look and wait in their own frame (look_read, look_write, wait_on)
            }

            expected<size_t, io::error> raw_read(span<byte> b) override {
                if (b.empty()) {
                    return size_t(0);
                }
                MemoryPipe& p = *_in;
                for (;;) {
                    optional<expected<size_t, io::error>> r;
                    {
                        PipeWakes wakes;
                        Guard guard(p.lock);
                        r = _try_read(b, wakes);
                        if (!r) {
                            _thread_waits(p.reader);
                        }
                    }
                    if (r) {
                        return std::move(*r);
                    }
                    _park(p.reader);
                }
            }

            // The waiting form, for the callers that await a transport's
            // task (the line buffer's raw reader); a connection's own
            // operations look and wait in their frame instead
            async::task<expected<size_t, io::error>> awaited_raw_read(span<byte> b) noexcept override {
                if (b.empty()) {
                    co_return size_t(0);
                }
                expected<size_t, io::error> r = size_t(0);
                while (!look_read(b, r)) {
                    co_await wait_on(Descriptor::Read);
                }
                co_return std::move(r);
            }

            expected<size_t, io::error> raw_write(span<const byte> data) override {
                if (data.empty()) {
                    return size_t(0);
                }
                MemoryPipe& p = *_out;
                size_t written = 0;
                for (;;) {
                    optional<expected<size_t, io::error>> r;
                    WriteIdleArm arm;
                    {
                        PipeWakes wakes;
                        Guard guard(p.lock);
                        r = _try_write(data, written, wakes, arm);
                        if (!r) {
                            _thread_waits(p.writer);
                        }
                    }
                    if (r) {
                        return std::move(*r);
                    }
                    if (arm.point != time_point()) [[unlikely]] {
                        _idle_armed(arm);
                    }
                    _park(p.writer);
                }
            }

            // The waiting form, for the callers that await a transport's
            // task (a write begun by start_write, the pieces of a gathered
            // write, a file's blocks); a connection's own write looks and
            // waits in its frame instead
            async::task<expected<size_t, io::error>> awaited_raw_write(span<const byte> data) noexcept override {
                if (data.empty()) {
                    co_return size_t(0);
                }
                expected<size_t, io::error> r = size_t(0);
                size_t written = 0;
                while (!look_write(data, written, r)) {
                    co_await wait_on(Descriptor::Write);   // the offer stays the awaiting frame's memory until the answer or its withdrawal
                }
                co_return std::move(r);
            }

            // One look of a task's read under the read direction's lock:
            // true with the result in r (the bytes on offer copied, as many
            // as b holds; the end; the error); false, the reader's slot
            // ready for wait_on (its `woken` down). The wakes the look makes
            // fire after the lock. Out of line: its locals stay out of the
            // frame of the coroutine that looks
            SGCL_NOINLINE bool look_read(span<byte> b, expected<size_t, io::error>& r) {
                optional<expected<size_t, io::error>> got;
                {
                    PipeWakes wakes;
                    Guard guard(_in->lock);
                    got = _try_read(b, wakes);
                }
                if (!got) {
                    return false;
                }
                r = std::move(*got);
                return true;
            }

            // One look of a task's write: what the reader took of the offer
            // counted into `written`, the rest offered (data's memory, which
            // the caller keeps until the answer or the withdrawal), the
            // count when all is taken, the error (an offer not taken
            // withdrawn), true with it in r; or false, the writer's slot
            // ready for wait_on
            SGCL_NOINLINE bool look_write(span<const byte> data, size_t& written, expected<size_t, io::error>& r) {
                optional<expected<size_t, io::error>> got;
                WriteIdleArm arm;
                {
                    PipeWakes wakes;
                    Guard guard(_out->lock);
                    got = _try_write(data, written, wakes, arm);
                }
                if (!got) {
                    if (arm.point != time_point()) [[unlikely]] {
                        _idle_armed(arm);   // before the wait: a wake meanwhile is kept by the slot (woken)
                    }
                    return false;
                }
                r = std::move(*got);
                return true;
            }

            // The wait after a look that found nothing, awaited in the
            // looking frame (a frame of this end's, which holds it)
            SGCL_INLINE_HOT PipeWait wait_on(int dir) noexcept {
                MemoryPipe& p = dir == Descriptor::Read ? *_in : *_out;
                return PipeWait{&p, dir == Descriptor::Read ? &p.reader : &p.writer};
            }

            // Both directions ended: the peer reads the end, and a peer's
            // write fails; a wait of this end in progress ends. The
            // deadlines' timers and the idle bound's go (RULES 3.13). Run by the sweep on a pair
            // that dies with it (a destructor of garbage): nothing
            expected<void, io::error> close() noexcept override {
                if (sgcl::detail::dies_in_sweep(this) || _closed.exchange(true, std::memory_order_acq_rel)) {
                    return {};
                }
                tracked_ptr<async::detail::Timer> read_timer;
                tracked_ptr<async::detail::Timer> write_timer;
                tracked_ptr<async::detail::Timer> idle_timer;
                {
                    PipeWakes wakes;
                    Guard guard(_in->lock);
                    _in->reader_done = true;
                    read_timer = _in->read_timer;
                    _in->read_timer = nullptr;
                    wakes.add(_in->reader);
                    wakes.add(_in->writer);
                }
                {
                    PipeWakes wakes;
                    Guard guard(_out->lock);
                    _out->writer_done = true;
                    write_timer = _out->write_timer;
                    _out->write_timer = nullptr;
                    idle_timer = _idle.drop();
                    wakes.add(_out->reader);
                    wakes.add(_out->writer);
                }
                _cancel(read_timer);
                _cancel(write_timer);
                WriteIdle::cancel(idle_timer);
                return {};
            }

            bool is_closed() const noexcept override {
                return _closed.load(std::memory_order_acquire);
            }

            // The writing half ended: the peer reads the end, a write of
            // this end fails; the write deadline's timer and the idle
            // bound's go, as close's go (RULES 3.13)
            expected<void, io::error> close_write() override {
                if (is_closed()) {
                    return fail(closed_error("close_write", describe()));
                }
                tracked_ptr<async::detail::Timer> write_timer;
                tracked_ptr<async::detail::Timer> idle_timer;
                {
                    PipeWakes wakes;
                    Guard guard(_out->lock);
                    _out->writer_done = true;
                    write_timer = _out->write_timer;
                    _out->write_timer = nullptr;
                    idle_timer = _idle.drop();
                    wakes.add(_out->reader);
                    wakes.add(_out->writer);
                }
                _cancel(write_timer);
                WriteIdle::cancel(idle_timer);
                return {};
            }

            // The deadline of a direction of this end, and the wait in
            // progress woken to look at it; a timer for it, which wakes the
            // wait when it passes (on an object it does not keep: a timer
            // left by an abandoned end keeps nothing). The timer is added by
            // the arm that never throws for a refused start of the timers'
            // thread (std::system_error, the process at its limit of
            // threads): this function is noexcept, and the plain add's throw
            // ended the program here; the timer then waits in its heap and
            // fires once the next add starts the thread (DESIGN 1090, 1151)
            void set_deadline(int dir, time_point t) noexcept override {
                MemoryPipe& p = dir == Descriptor::Read ? *_in : *_out;
                tracked_ptr<async::detail::Timer> armed;
                if (t != time_point() && !is_closed()) {
                    // rules-lint: ok E7: add_weak_timer_keeping wakes nothing: _refused closes a channel timer's channel alone, and this timer has a fire (DESIGN 1090, 1151)
                    armed = async::detail::add_weak_timer_keeping(t, weak_ptr<void>(tracked_ptr<MemoryConn>(this)),
                                                                  dir == Descriptor::Read ? &MemoryConn::_read_passed : &MemoryConn::_write_passed);
                }
                tracked_ptr<async::detail::Timer> old;
                {
                    PipeWakes wakes;
                    Guard guard(p.lock);
                    auto& deadline = dir == Descriptor::Read ? p.read_deadline : p.write_deadline;
                    auto& timer = dir == Descriptor::Read ? p.read_timer : p.write_timer;
                    deadline = t;
                    old = timer;
                    timer = armed;
                    // the direction's half of this end ended (close, close_write: under this lock, before
                    // or after the timer was made): no wait to wake, no timer kept
                    if (dir == Descriptor::Read ? p.reader_done : p.writer_done) {
                        timer = nullptr;
                    } else {
                        armed = nullptr;   // kept: not cancelled below
                    }
                    wakes.add(dir == Descriptor::Read ? p.reader : p.writer);
                }
                _cancel(old);
                _cancel(armed);
            }

            time_point deadline(int dir) const noexcept override {
                MemoryPipe& p = dir == Descriptor::Read ? *_in : *_out;
                Guard guard(p.lock);
                time_point t = dir == Descriptor::Read ? p.read_deadline : p.write_deadline;
                return t;
            }

            // The write's idle bound (an HTTP server's write_idle_timeout,
            // DESIGN 1246, 1276): a write waiting for the peer to take its
            // offer fails ETIMEDOUT, marked for take_write_idle_cut, once it
            // waited the bound since its first wait or since the peer's last
            // take of its bytes, whichever came later; the write deadline
            // still bounds it as a whole, and ends it unmarked. Read by the
            // write's next look: a write that waits already keeps its point
            SGCL_INLINE_HOT void set_write_idle(duration idle) noexcept override {
                _write_idle.store(idle > duration::zero() ? idle : duration::zero(), std::memory_order_relaxed);
            }

            SGCL_INLINE_HOT bool take_write_idle_cut() noexcept override {
                return _idle_cut.exchange(false, std::memory_order_relaxed);
            }

            string describe() const noexcept override {
                return string("pipe");
            }

            // The timer of a direction's deadline, armed or none (a test's
            // look at what close and close_write leave)
            tracked_ptr<async::detail::Timer> deadline_timer(int dir) const noexcept {
                MemoryPipe& p = dir == Descriptor::Read ? *_in : *_out;
                Guard guard(p.lock);
                return dir == Descriptor::Read ? p.read_timer : p.write_timer;
            }

            // Whether a task's frame or a thread waits in this end's slot of
            // a direction (a test's look at the waits the operations make in
            // their own frames)
            bool waits(int dir) const noexcept {
                MemoryPipe& p = dir == Descriptor::Read ? *_in : *_out;
                Guard guard(p.lock);
                const PipeSlot& s = dir == Descriptor::Read ? p.reader : p.writer;
                return s.frame || s.thread;
            }

        private:
            // The direction's lock held for a scope, let go of before the
            // wakes of the call (a PipeWakes declared before it fires after)
            using Guard = std::lock_guard<sgcl::detail::ParkLock>;

            // Under the lock: the bytes on offer taken (as many as `b`
            // holds), the end, the error; or nothing, and the reader waits
            optional<expected<size_t, io::error>> _try_read(span<byte> b, PipeWakes& wakes) {
                MemoryPipe& p = *_in;
                if (is_closed()) {
                    return expected<size_t, io::error>(fail(closed_error("read", describe())));
                }
                if (_expired(p.read_deadline)) {
                    return expected<size_t, io::error>(fail(system_error(ETIMEDOUT, "read", describe())));
                }
                if (p.offered && !p.answered) {
                    const size_t n = std::min(p.lent_size, b.size());
                    sgcl::detail::copy_bytes(b.data(), p.lent, n);
                    p.took = n;
                    p.answered = true;
                    wakes.add(p.writer);
                    return expected<size_t, io::error>(n);
                }
                if (p.writer_done) {
                    return expected<size_t, io::error>(size_t(0));
                }
                p.reader.woken = false;
                return nullopt;
            }

            // Under the lock: what the reader took of the offer counted (a
            // take: the idle bound starts again at the next wait); the rest
            // offered, or the count when all is taken, or the error (an
            // offer not taken withdrawn: the bound's end among them, once
            // its point passed with no take since); or nothing, and the
            // writer waits for the answer, the bound armed for the wait
            // when it is set and not armed yet. A write the reader answers
            // at once still waits for that answer, a wait like any: under a
            // bound each wait reads the clock once. Every end of the write
            // (the count, an error) clears the point, so none is carried to
            // the next write
            optional<expected<size_t, io::error>> _try_write(span<const byte> data, size_t& written, PipeWakes& wakes, WriteIdleArm& arm) {
                MemoryPipe& p = *_out;
                if (p.answered) {
                    written += p.took;   // at least a byte: a reader takes at least one
                    p.offered = false;
                    p.answered = false;
                    p.lent = nullptr;
                    _idle_progress();
                }
                if (written == data.size()) {
                    _idle_progress();
                    return expected<size_t, io::error>(written);
                }
                const duration idle = _write_idle.load(std::memory_order_relaxed);
                optional<io::error> e;
                if (is_closed()) {
                    e = closed_error("write", describe());
                } else if (_expired(p.write_deadline)) {
                    e = system_error(ETIMEDOUT, "write", describe());   // the deadline's, unmarked
                } else if (p.writer_done) {
                    e = closed_error("write", describe());   // close_write
                } else if (p.reader_done) {
                    e = system_error(EPIPE, "write", describe());
                } else if ((idle != duration::zero() || _idle.end != time_point()) && _idle_passed(idle, arm)) [[unlikely]] {
                    e = system_error(ETIMEDOUT, "write", describe());
                    _idle_cut.store(true, std::memory_order_relaxed);
                }
                if (e) {
                    p.offered = false;   // not taken (the reader takes under the lock): withdrawn
                    p.lent = nullptr;
                    _idle_progress();
                    return expected<size_t, io::error>(fail(*e));
                }
                if (!p.offered) {
                    p.offered = true;
                    p.lent = data.data() + written;
                    p.lent_size = data.size() - written;
                    wakes.add(p.reader);
                }
                p.writer.woken = false;
                return nullopt;
            }

            // Under the lock, at the write's wait (its errors looked at
            // before, the deadline's among them): the bound's look
            // (WriteIdle::passed), the clock read once
            SGCL_NOINLINE bool _idle_passed(duration idle, WriteIdleArm& arm) noexcept {
                return _idle.passed(idle, [] { return sgcl::clock::now(); }, arm);
            }

            // Under the lock: the waiting write's point cleared (a take, the
            // write's end); a load and no store while none is set, so the
            // end's line stays clean on the round trips of a pair without
            // the bound
            SGCL_INLINE_HOT void _idle_progress() noexcept {
                if (_idle.end != time_point()) [[unlikely]] {
                    _idle.end = time_point();
                }
            }

            // After the lock: the test hook told of the wait's point (tell),
            // and the timer claimed made and installed, unless a later look
            // or the timer's fire claimed another point meanwhile or the
            // writing half ended (the timer made then cancelled). Held
            // weakly (RULES 3.4): a pair dropped while its writer waits is
            // collected
            SGCL_NOINLINE void _idle_armed(const WriteIdleArm& arm, bool tell = true) noexcept {
                tracked_ptr<async::detail::Timer> t = WriteIdle::make(arm, tell, tracked_ptr<MemoryConn>(this), &MemoryConn::_idle_fired);
                if (!t) {
                    return;
                }
                tracked_ptr<async::detail::Timer> drop;
                {
                    Guard guard(_out->lock);
                    drop = _idle.install(arm, t, !_out->writer_done);
                }
                WriteIdle::cancel(drop);
            }

            // The bound's timer, on the timer's thread (WriteIdle::fired):
            // the waiting write's point passed, the writer woken and its
            // look fails it; the point later, the rest armed
            static void _idle_fired(void* self) {
                auto& c = *static_cast<MemoryConn*>(self);
                WriteIdleArm again;
                {
                    PipeWakes wakes;
                    Guard guard(c._out->lock);
                    MemoryPipe& p = *c._out;
                    switch (c._idle.fired(sgcl::clock::now(), !p.writer_done, again)) {
                    case WriteIdle::Fired::nothing:
                        return;
                    case WriteIdle::Fired::wake:
                        wakes.add(p.writer);
                        return;
                    case WriteIdle::Fired::again:
                        break;
                    }
                }
                c._idle_armed(again, false);   // the rest of the bound: no wait armed it, no hook told
            }

            SGCL_INLINE_HOT static bool _expired(time_point deadline) noexcept {
                return deadline != time_point() && sgcl::clock::now() >= deadline;
            }

            // Under the lock: a thread's wait on its slot, its word down
            SGCL_INLINE_HOT static void _thread_waits(PipeSlot& s) noexcept {
                s.thread = true;
                s.word.store(0, std::memory_order_relaxed);
            }

            // A thread parked until its slot's wake (the lock let go of)
            static void _park(PipeSlot& s) noexcept {
                sgcl::detail::parked([&] { s.word.wait(0, std::memory_order_acquire); });
            }

            static void _cancel(const tracked_ptr<async::detail::Timer>& t) noexcept {
                if (t) {
                    t->cancelled.store(true, std::memory_order_release);
                    async::detail::timer_cancelled(*t);
                }
            }

            // A deadline's timer, on the timer's thread: the wait of the
            // direction woken to look at the clock
            static void _read_passed(void* p) {
                auto& c = *static_cast<MemoryConn*>(p);
                PipeWakes wakes;
                Guard guard(c._in->lock);
                wakes.add(c._in->reader);
            }

            static void _write_passed(void* p) {
                auto& c = *static_cast<MemoryConn*>(p);
                PipeWakes wakes;
                Guard guard(c._out->lock);
                wakes.add(c._out->writer);
            }

            tracked_ptr<MemoryPipe> _in;
            tracked_ptr<MemoryPipe> _out;
            std::atomic<bool> _closed = {false};
            // The writing end's idle bound (set_write_idle), under _out's
            // lock: its point started again by each take of the reader's.
            // Here, not in the pipe's direction, whose object keeps its size
            // (DESIGN 1276: 24 bytes more there, before or after its slots,
            // cost the round trips of many pairs 6 to 13 per cent)
            WriteIdle _idle;
            std::atomic<bool> _idle_cut = {false};                  // a write failed on the idle bound (take_write_idle_cut)
            std::atomic<duration> _write_idle = {duration::zero()};  // set_write_idle's, zero for none
        };
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        // ConnImpl's look and wait of the pair in memory (WaitInCaller is
        // set by MemoryConn alone)
        SGCL_INLINE_HOT bool ConnImpl::_pipe_read(span<byte> buffer, expected<size_t, io::error>& r) {
            return static_cast<MemoryConn&>(*this).look_read(buffer, r);
        }

        SGCL_INLINE_HOT bool ConnImpl::_pipe_write(span<const byte> data, size_t& written, expected<size_t, io::error>& r) {
            return static_cast<MemoryConn&>(*this).look_write(data, written, r);
        }

        SGCL_INLINE_HOT PipeWait ConnImpl::_pipe_wait(int dir) noexcept {
            return static_cast<MemoryConn&>(*this).wait_on(dir);
        }
    }
}
namespace sgcl::inline v1::net {
    namespace detail {
        class ListenerImpl {
        public:
            SGCL_INLINE_HOT ListenerImpl(int fd, bool tcp, endpoint local, const string& path, bool unlink_on_close) noexcept
            : _d(fd)
            , _local(local)
            , _path(path)
            , _tcp(tcp)
            , _unlink(unlink_on_close) {
            }

            virtual ~ListenerImpl() = default;

            // `co_await c.async_accept()` in a task, `c.accept().wait()` on a thread
            SGCL_INLINE_HOT expected<connection, io::error> accept() {
                return _block_accept();
            }

            SGCL_INLINE_HOT async::task<expected<connection, io::error>> async_accept() noexcept {
                return _co_accept();
            }

            virtual expected<connection, io::error> _block_accept()  {
                Operation op(_d);
                if (!op) {
                    return fail(closed_error("accept", describe()));
                }
                std::chrono::nanoseconds pause(0);
                for (;;) {
                    if (_d.closing()) {
                        return fail(closed_error("accept", describe()));
                    }
                    SockAddr from;
                    _d.prepare(Descriptor::Read);
                    int s = ::accept(_d.fd(), from.get(), &from.size);
                    if (s >= 0) {
                        return _accepted(s, from);
                    }
                    int e = errno;
                    if (e == EINTR || e == ECONNABORTED) {
                        continue;
                    }
                    if (e == EAGAIN || e == EWOULDBLOCK) {
                        auto r = _d.wait(Descriptor::Read);
                        if (r != WaitResult::ready) {
                            return fail(wait_error(r, _d, "accept", describe()));
                        }
                        continue;
                    }
                    if (_exhausted(e)) {
                        pause = _next_pause(pause);
                        (void)sgcl::async::select(_closed.on_receive([] {}), sgcl::async::timeout(sgcl::clock::now() + pause, [] {})).wait();
                        continue;
                    }
                    return fail(system_error(e, "accept", describe()));
                }
            }

            virtual async::task<expected<connection, io::error>> _co_accept() noexcept {
                Operation op(_d);
                if (!op) {
                    co_return fail(closed_error("accept", describe()));
                }
                std::chrono::nanoseconds pause(0);
                for (;;) {
                    if (_d.closing()) {
                        co_return fail(closed_error("accept", describe()));
                    }
                    SockAddr from;
                    _d.prepare(Descriptor::Read);
                    int s = ::accept(_d.fd(), from.get(), &from.size);
                    if (s >= 0) {
                        co_return _accepted(s, from);
                    }
                    int e = errno;
                    if (e == EINTR || e == ECONNABORTED) {
                        continue;
                    }
                    if (e == EAGAIN || e == EWOULDBLOCK) {
                        auto r = co_await _d.async_wait(Descriptor::Read);
                        if (r != WaitResult::ready) {
                            co_return fail(wait_error(r, _d, "accept", describe()));
                        }
                        continue;
                    }
                    if (_exhausted(e)) {
                        pause = _next_pause(pause);
                        co_await sgcl::async::select(_closed.on_receive([] {}), sgcl::async::timeout(sgcl::clock::now() + pause, [] {}));
                        continue;
                    }
                    co_return fail(system_error(e, "accept", describe()));
                }
            }

            // The descriptor first, then the channel of the pause: an accept
            // woken from its pause finds the closing bit set
            virtual expected<void, io::error> close() noexcept {
                int e = _d.close();
                {
                    // an accept waiting out a pause woken quietly (DESIGN
                    // 1130): noexcept, and a wake where the workers cannot
                    // start would end the program; the task is queued for
                    // their next start
                    sgcl::async::detail::QuietWakes quiet;
                    _closed.close();
                }
                if (_unlink && !_unlinked.exchange(true, std::memory_order_acq_rel)) {
                    ::unlink(_path.c_str());
                }
                if (e) {
                    return fail(system_error(e, "close", describe()));
                }
                return {};
            }

            virtual bool is_closed() const noexcept {
                return _d.closing();
            }

            virtual endpoint local_endpoint() const noexcept {
                return _local;
            }

            virtual string path() const noexcept {
                return _path;
            }

            virtual string describe() const noexcept {
                return _tcp ? string("tcp ") + _local.to_string() : string("unix ") + _path;
            }

        protected:
            // A listener over another (TLS's): no socket of its own
            SGCL_INLINE_HOT ListenerImpl() noexcept
            : _d(-1, false)
            , _tcp(false)
            , _unlink(false) {
            }

        private:
            // The descriptors (or the kernel's memory) run out: the
            // connection waits in the backlog, the listener stays readable,
            // and an accept in a loop would spin; so a pause, doubled from
            // 5 ms to a second, as Go's server takes
            SGCL_INLINE_HOT static bool _exhausted(int e) noexcept {
                return e == EMFILE || e == ENFILE || e == ENOBUFS || e == ENOMEM;
            }

            SGCL_INLINE_HOT static std::chrono::nanoseconds _next_pause(std::chrono::nanoseconds p) noexcept {
                using namespace std::chrono_literals;
                if (p == std::chrono::nanoseconds::zero()) {
                    return 5ms;
                }
                return std::min<std::chrono::nanoseconds>(p * 2, 1s);
            }

            expected<connection, io::error> _accepted(int s, SockAddr& from) noexcept {
                if (!prepare_socket(s)) {
                    int e = errno;
                    ::close(s);
                    return fail(system_error(e, "accept", describe()));
                }
                endpoint local, remote;
                if (_tcp) {
                    tune_tcp(s);
                    remote = from_sockaddr(from.get());
                    local = local_of(s);
                }
                return ConnectionAccess::make(tracked_ptr<ConnImpl>(make_tracked<SocketConn>(s, _tcp, local, remote, _path)));
            }

            Descriptor _d;
            async::detail::ChannelState<void> _closed;   // closed by close(): ends the pause after EMFILE
            endpoint _local;
            string _path;
            bool _tcp;
            bool _unlink;
            std::atomic<bool> _unlinked = {false};
        };
    }
}

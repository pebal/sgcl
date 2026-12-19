//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <utility>

// The limits a server keeps against a peer that takes more than it gives
// (DESIGN 540, the audit's group (h)): what is waiting to be written, and
// how many connections (requests, handshakes) are let in at once. Small
// and general on purpose: the HTTP/2 server and HTTP/1.1's accept use them
// first; SSH, the MQTT broker, JSON-RPC, WebDAV and AMQP take the same.
//
// - Backlog: the bytes queued for a peer and not yet written. A peer that
//   stops reading while it keeps sending requests (HTTP/2 with the windows
//   it opened itself, CVE-2019-9517) makes the answers pile up; at the
//   high-water mark the side that makes them (a handler writing; the
//   start of new requests) waits until the writer has taken the backlog
//   down to half the mark, or until poke() asks it to look at its own
//   state. Flow control of the connection, as Go's HTTP/2 writer makes a
//   handler wait for its frame: not a slowdown of anything below the
//   mark.
// - Admission: a gate of at most N places (connections of a listener,
//   handshakes in progress, requests in flight on one connection). A place
//   is taken at once or refused (try_enter: the caller closes or answers
//   "busy"), or waited for (enter: the caller stops reading meanwhile), and
//   given back by leave(). A limit of zero is none: every enter succeeds,
//   the count is kept all the same.
//
// Both live in a managed object, never on a thread's stack: they hold
// handles (an event, a semaphore), and a wait or a wake, run on whichever
// worker or thread calls it, makes and drops the backlog's event inside the
// object. Neither is copied.
namespace sgcl::inline v1::net::detail {
    class Backlog {
    public:
        // 1 MB: what one write of a connection takes well (a socket's
        // buffer is a few hundred KB), and little beside the connection's
        // other buffers
        static constexpr size_t DefaultHighWater = size_t(1) << 20;

        // A high-water mark of zero is taken as 1
        SGCL_INLINE_HOT explicit Backlog(size_t high_water = DefaultHighWater) noexcept
        : _high(high_water ? high_water : 1) {
        }

        Backlog(const Backlog&) = delete;
        Backlog& operator=(const Backlog&) = delete;

        // The bytes counted now
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n.load(std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT size_t high_water() const noexcept {
            return _high;
        }

        // At or past the mark: the side that makes output waits (wait())
        SGCL_INLINE_HOT bool over() const noexcept {
            return _n.load(std::memory_order_relaxed) >= _high;
        }

        // n bytes queued
        SGCL_INLINE_HOT void add(size_t n) noexcept {
            _n.fetch_add(n, std::memory_order_seq_cst);
        }

        // n bytes written (at most what was added): the waiters woken once
        // the count is down to half the mark
        SGCL_INLINE_HOT void remove(size_t n) {
            const size_t was = _n.fetch_sub(n, std::memory_order_seq_cst);
            assert(n <= was && "Backlog::remove: more than was added");
            if (was - n <= _high / 2) {
                _wake_if_waiting();
            }
        }

        // The count as the owner measures it (an owner whose queue is
        // a buffer of its own: its size, plus what its writer has in hand)
        SGCL_INLINE_HOT void set(size_t n) {
            _n.store(n, std::memory_order_seq_cst);
            if (n <= _high / 2) {
                _wake_if_waiting();
            }
        }

        // One wait while the count is at or past the mark, until it falls
        // to half the mark or poke(): true (at once when it is below the
        // mark), false once the backlog is closed (the writer gone: nothing
        // will be taken down any more). One wake: the caller looks at its own
        // state (a stream reset meanwhile) and waits again while over()
        async::task<bool> wait() noexcept {
            return wait(pokes());
        }

        // The same, ended at once by a poke() made since pokes() gave
        // `seen`: the owner reads pokes() with the state it looks at (under
        // its own lock, where it pokes), so that a poke between that look
        // and the wait is not lost
        async::task<bool> wait(uint64_t seen) noexcept {
            if (_closed.load(std::memory_order_seq_cst)) {
                co_return false;
            }
            if (_n.load(std::memory_order_seq_cst) < _high || _pokes.load(std::memory_order_seq_cst) != seen) {
                co_return true;
            }
            optional<async::event> drained;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (!_drained) {
                    _drained.emplace();
                }
                drained = *_drained;
                _waiting.store(true, std::memory_order_seq_cst);
            }
            // looked at again after the registration: a remove(), set() or
            // poke() made before it saw no waiter (all sequentially
            // consistent: one of the two sees the other)
            if (_closed.load(std::memory_order_seq_cst) || _n.load(std::memory_order_seq_cst) < _high ||
                _pokes.load(std::memory_order_seq_cst) != seen) {
                _wake();
            } else {
                co_await *drained;
            }
            co_return !_closed.load(std::memory_order_seq_cst);
        }

        // The waiters woken without a change of the count, to look at their
        // own state (an owner's stream reset while its writer waits); a
        // wait(seen) that begins after it ends at once
        SGCL_INLINE_HOT void poke() {
            _pokes.fetch_add(1, std::memory_order_seq_cst);
            _wake_if_waiting();
        }

        // The pokes so far, for wait(seen)
        SGCL_INLINE_HOT uint64_t pokes() const noexcept {
            return _pokes.load(std::memory_order_seq_cst);
        }

        // Whether a wait is registered now (the tests look)
        SGCL_INLINE_HOT bool waiting() const noexcept {
            return _waiting.load(std::memory_order_seq_cst);
        }

        // The writer gone: every wait ends false, now and later
        void close() {
            _closed.store(true, std::memory_order_seq_cst);
            _wake();
        }

        SGCL_INLINE_HOT bool closed() const noexcept {
            return _closed.load(std::memory_order_acquire);
        }

    private:
        SGCL_INLINE_HOT void _wake_if_waiting() {
            if (_waiting.load(std::memory_order_seq_cst)) {
                _wake();
            }
        }

        void _wake() {
            optional<async::event> e;
            {
                std::lock_guard<std::mutex> g(_lock);
                if (_drained) {
                    e = std::move(_drained);
                    _drained.reset();
                }
                _waiting.store(false, std::memory_order_seq_cst);
            }
            if (e) {
                e->set();
            }
        }

        std::atomic<size_t> _n{0};
        size_t _high;
        std::atomic<bool> _waiting{false};
        std::atomic<bool> _closed{false};
        std::atomic<uint64_t> _pokes{0};
        std::mutex _lock;                     // the event's: taken by a wait that registers and by a wake
        optional<async::event> _drained;      // made by the first wait past the mark, set by the wake below it
    };

    class Admission {
    public:
        // At most `most` places at once; zero: no limit
        SGCL_INLINE_HOT explicit Admission(size_t most = 0) noexcept
        : _most(most)
        , _places(most ? most : 1) {
        }

        Admission(const Admission&) = delete;
        Admission& operator=(const Admission&) = delete;

        // A place taken when one is free and nobody waits for one: true;
        // false (nothing taken) when all are taken, or after close()
        SGCL_INLINE_HOT bool try_enter() noexcept {
            if (_closed.load(std::memory_order_acquire)) {
                return false;
            }
            if (_most && !_places.try_acquire()) {
                return false;
            }
            if (_most && _closed.load(std::memory_order_acquire)) [[unlikely]] {
                async::detail::QuietWakes quiet;   // noexcept: a waiter woken where the workers cannot start is queued for their next start (DESIGN 1130)
                _places.release();   // close()'s permit, taken in a race with it: passed on to a waiter
                return false;
            }
            _active.fetch_add(1, std::memory_order_relaxed);
            return true;
        }

        // A place, waited for when all are taken (after the waiters before):
        // true; false after close(), the place not taken
        SGCL_API async::task<bool> enter() noexcept;

        // A place given back (one try_enter or enter gave)
        SGCL_INLINE_HOT void leave() {
            [[maybe_unused]] const size_t was = _active.fetch_sub(1, std::memory_order_relaxed);
            assert(was > 0 && "Admission::leave without a place");
            if (_most) {
                _places.release();
            }
        }

        // No more places: try_enter and enter false from now on, the
        // waiters woken (false); the places held stay theirs until leave()
        void close() {
            if (_closed.exchange(true, std::memory_order_acq_rel)) {
                return;
            }
            if (_most) {
                _places.release(1);   // one waiter woken, which passes it on (enter)
            }
        }

        // The places taken now
        SGCL_INLINE_HOT size_t active() const noexcept {
            return _active.load(std::memory_order_relaxed);
        }

        // The most places, zero for none
        SGCL_INLINE_HOT size_t limit() const noexcept {
            return _most;
        }

    private:
        size_t _most;
        std::atomic<size_t> _active{0};
        std::atomic<bool> _closed{false};
        async::semaphore _places;
    };
}

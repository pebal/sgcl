//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/reactor.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/async/channel.h>

#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <coroutine>
#include <cstdint>
#include <mutex>
#include <unistd.h>

namespace sgcl::inline v1::io::detail {
    // How a wait for readiness ended: the descriptor is ready (or the wait
    // was cut short for a reason that is not an error, and the caller
    // looks again), it was closed, its deadline passed, the reactor
    // stopped under it (scheduler::stop), or the reactor cannot watch it
    // (Descriptor::wait_failure says why)
    enum class WaitResult {
        ready,
        closed,
        timed_out,
        cancelled,
        failed
    };

    // Called by Descriptor::close with the number, after the close's wake
    // of the waits in progress and before its timers are dropped and its
    // own hold let go of (the ::close and the slot's clear, when no
    // operation holds the descriptor), when set: a test's way to put a
    // wait's publication between the wake and the clear
    // (tests/net/short_read.cpp, DESIGN 1675)
    SGCL_API extern constinit std::atomic<void (*)(int)> descriptor_close_test_hook;

    // A descriptor shared by the tasks and threads that use one file or
    // one socket (io::file, net's sockets):
    // Go's fdMutex and pollDesc in one, written for this reactor.
    //
    // The race it closes: a task reads the number, another closes the
    // descriptor, the kernel gives the number to the next socket opened,
    // and the first task's recv lands on a stranger's connection. So every
    // operation holds the descriptor for as long as it runs (acquire,
    // release: a count in one atomic word), close() only sets the closing
    // bit in that word and wakes the waits in progress, and the ::close
    // itself is made by whoever lets go of the word last, the close or the
    // last operation. After the bit is set no operation starts; the number
    // is the descriptor's own until the ::close.
    //
    // The wait of an operation is on the reactor's slot for the number
    // (reactor.h: PollSlot): registered with the kernel once, at the
    // first wait in a direction, edge-triggered, while that wait holds the
    // descriptor (_register: the wait itself parks holding nothing), and
    // dropped from the slot right before the ::close (Reactor::release).
    // The operation around a wait holds the descriptor across it, a
    // readiness awaited without a frame included (net's Readiness), so
    // that the slot is never cleared under a park: a park the clear wiped
    // would get no wake, and its look would take nothing back (DESIGN
    // 1675). An operation
    // tries its call first and waits only on EAGAIN; the wait parks the
    // task in the slot's word for the direction, and an edge that came
    // after the call's try is kept there, so the wait then answers at once
    // and the call is tried again. A plain thread's wait for a number the
    // descriptor owns blocks instead in a kernel queue of the thread's own
    // (kqueue), holding the descriptor for the whole wait, on the slot's
    // list of the direction's threads (src/async/thread_wait.h): its
    // number's registration there answers for an edge after the try; a
    // thread that cannot make a queue, and a number not owned, wait in the
    // word as a task does. A wait woken
    // without readiness (a close, the deadline of its direction passing:
    // the direction's timer, one per descriptor, _arm; a deadline changed
    // while it waits)
    // tells the causes apart afterwards: closing is a close, a deadline in
    // the past a timeout, a generation moved (every change of a deadline
    // moves it) a look again, the reactor's incarnation moved its stop;
    // none of these is a readiness.
    //
    // A cause is set first and the waits are woken after it (_wake_waits:
    // the slot's interrupt); a wait publishes itself and looks at the
    // causes after it; both sequentially consistent: either the waker finds
    // the wait parked, or the wait sees the cause and takes itself back.
    //
    // The descriptor lives inside the managed object of its file or
    // socket; its destructor, on the collector's thread after the sweep
    // that finds the owner dead, closes a descriptor nobody closed. A
    // parked task keeps its frame, and so the owner, alive through the
    // slot's roots while it waits. One that is not owned (the standard
    // streams) is never given back to the kernel: a close only ends the
    // operations on it, and its registration stays with the open number.
    class Descriptor {
        using PollSlot = sgcl::async::detail::PollSlot;
        using PollWaiter = sgcl::async::detail::PollWaiter;
        using Timer = sgcl::async::detail::Timer;

    public:
        static constexpr int Read = 0;
        static constexpr int Write = 1;

    private:
        // What a wait saw before it parked, for its look after
        struct Parking {
            uint64_t generation = 0;
            uint64_t incarnation = 0;
            uint64_t token = 0;        // the park's token (PollSlot::publish), for the look's take_back: its own park and no other
            PollSlot* slot = nullptr;
            int dir = Read;
        };

    public:
        SGCL_INLINE_HOT explicit Descriptor(int fd, bool owns = true) noexcept
        : _fd(fd)
        , _owns(owns) {
        }

        Descriptor(const Descriptor&) = delete;
        Descriptor& operator=(const Descriptor&) = delete;

        SGCL_INLINE_HOT ~Descriptor() {
            _drop_timers();   // an abandoned descriptor's timers: cancelled, swept from the heaps (they held it weakly)
            if (!(_state.load(std::memory_order_acquire) & Closed) && _owns) {
                sgcl::async::detail::reactor_instance().release(_fd);
                ::close(_fd);
            }
        }

        SGCL_INLINE_HOT int fd() const noexcept {
            return _fd;
        }

        // An operation begins: false once close() has been called
        SGCL_API bool acquire() noexcept;

        // The operation ends; the last one after a close closes
        SGCL_INLINE_HOT void release() noexcept {
            (void)_release();
        }

        // Whether close() has been called
        SGCL_INLINE_HOT bool closing() const noexcept {
            return (_state.load(std::memory_order_seq_cst) & Closing) != 0;
        }

        // Whether the descriptor has been let go of: close() called and the
        // last operation that began before it ended (what the close leaves
        // to that operation done); every write made on it has returned
        SGCL_INLINE_HOT bool released() const noexcept {
            return (_state.load(std::memory_order_acquire) & Closed) != 0;
        }

        // The closing bit set and the waits in progress woken; the ::close
        // now when no operation runs, else by the last to end. Holds the
        // word itself meanwhile, so that the number cannot be closed and
        // given to another descriptor under it. The error of the ::close
        // when it was made here (0 when it went well, or was left to an
        // operation, a plain thread's wait in its own kernel queue among
        // them, or was made before)
        SGCL_API int close() noexcept;

        // The deadline of a direction, time_point{} for none; a change
        // wakes the waits in progress, which look at it again
        SGCL_INLINE_HOT void set_deadline(int dir, time_point t) noexcept {
            _deadline[dir].store(_rep(t), std::memory_order_seq_cst);
            _generation.fetch_add(1, std::memory_order_seq_cst);
            _wake_waits();
        }

        // The deadline of a direction set without waking anyone, for the
        // one waiter of the direction that sets it right before its own
        // wait and back right after (net's write idle bound,
        // SocketConn::set_write_idle): its wait reads the generation after
        // this store, so nothing needs a wake, and the direction's timer
        // follows as for any deadline (_arm: moved earlier at the wait,
        // armed again by _expire when the deadline went later)
        SGCL_INLINE_HOT void move_deadline(int dir, time_point t) noexcept {
            _deadline[dir].store(_rep(t), std::memory_order_seq_cst);
        }

        // Why a wait answered failed: the errno of the kernel's refusal to
        // register the descriptor, or io::errc::unsupported for a number
        // past the reactor's table. Never a readiness at once: a call
        // that answers EAGAIN on a descriptor the reactor cannot watch
        // would be tried again forever.
        SGCL_API error_code wait_failure() const noexcept;

        SGCL_INLINE_HOT time_point deadline(int dir) const noexcept {
            return _point(_deadline[dir].load(std::memory_order_seq_cst));
        }

        // Whether the direction's deadline is set and has passed
        SGCL_INLINE_HOT bool expired(int dir) const noexcept {
            auto d = _deadline[dir].load(std::memory_order_seq_cst);
            return d != 0 && sgcl::clock::now() >= _point(d);
        }

        // Before every try of a call that may answer EAGAIN: a readiness
        // kept from before the try is dropped, since the try sees it
        // (reactor.h: PollSlot::reset), and the count of the kernel's
        // events the try comes after is kept for the wait that follows it
        // on this thread (PollEdgeMark): an event after the try, which
        // another waiter in the direction may take (its wake, the Ready),
        // then makes the wait answer ready rather than sleep (a wait in the
        // slot's word; a plain thread's wait in its own kernel queue takes
        // the mark off the thread unused, the number's registration there
        // answering for such an event). A caller
        // that waits without it is not told of such an event. One mark per
        // thread: a prepare of another descriptor or direction between
        // this try and its wait (a write made inside a read's try) takes
        // its place, and the wait then has no count (the same as no
        // prepare); the wait takes the mark only when it names its own
        // slot and direction, and counts it only under the number's
        // generation it was read in: a try that needed no wait leaves its
        // mark on the thread, and a wait there without a prepare of its
        // own, on the number given to another descriptor since, has no
        // count either (PollSlot::counted_since).
        SGCL_INLINE_HOT void prepare(int dir) noexcept {
            PollSlot* s = _slot.load(std::memory_order_relaxed);
            if (!s) [[unlikely]] {
                s = _find_slot();
                if (!s) {
                    return;
                }
            }
            sgcl::async::detail::poll_edge_mark = {s, dir, s->reset(dir)};
        }

        // One wait for the direction's readiness, after a call that
        // answered EAGAIN, on this thread: in the thread's own kernel queue,
        // holding the descriptor until it returns (so a close meanwhile
        // leaves its ::close to this wait), or in the slot's word (above).
        // `deadline_looked`: the caller
        // looked at the deadline just before its call (SocketConn's try),
        // so the start of the wait does not read the clock again; a
        // deadline that passes meanwhile is the deadline's timer's, armed
        // by the wait, which wakes it as it wakes every wait past it
        SGCL_API WaitResult wait(int dir, bool deadline_looked = false);

        // The same in a task: `co_await d.async_wait(dir)`, the task
        // suspended and the worker given back meanwhile. Nothing of the
        // awaiter (it lives in the task's frame) is touched after the
        // publication, from which the task may be resumed on another
        // worker; what the look after it needs is copied out before.
        // At the end of the program (async/scheduler.h: runtime_exit) the
        // reactor starts no more, and a wait it cannot serve leaves the
        // task suspended, held by nothing, as a task parked at exit stays:
        // answered cancelled, a loop that tries again (an accept loop)
        // would spin on its worker and hold the exit's join forever. A
        // thread's wait ends cancelled.
        class wait_op {
        public:
            SGCL_INLINE_HOT bool await_ready() {
                if (auto r = _d->_begin(_p.dir, _p, _look)) {
                    _result = *r;
                    if (*r == WaitResult::cancelled && sgcl::async::detail::runtime_exiting()) [[unlikely]] {
                        _at_exit = true;
                        return false;
                    }
                    return true;
                }
                return false;
            }

            template<class P>
            bool await_suspend(std::coroutine_handle<P> h) {
                if (_at_exit) [[unlikely]] {
                    return true;   // parked for good: the program is ending
                }
                PollSlot& s = *_p.slot;
                int dir = _p.dir;
                uint64_t edge = _edge(s, dir);
                auto c = s.claim(dir, edge);
                if (c == PollSlot::Claimed::ready) {
                    _result = WaitResult::ready;
                    return false;
                }
                _d->_arm(dir);
                Descriptor* d = _d;
                Parking p = _p;
                tracked_ptr<PollWaiter> behind;
                _suspended = true;
                if (c == PollSlot::Claimed::ours) {
                    s.frame(dir) = sgcl::detail::frame_of(h);
                    if (!s.publish(dir, p.token)) {
                        return _not_parked(WaitResult::ready);
                    }
                } else {
                    behind = make_tracked<PollWaiter>();
                    behind->frame = sgcl::detail::frame_of(h);
                    if (!s.push(dir, behind, false, edge)) {
                        behind->frame = nullptr;
                        return _not_parked(d->_result(p));   // nobody ahead: the causes looked at, as a waiter woken from the list does
                    }
                }
                // published: from here on only the locals. The look takes
                // back this park alone (the token; a waiter behind, its own
                // record): the park may be gone, taken by a wake while this
                // thread was delayed, and the direction parked again by this
                // coroutine's next wait on another worker (DESIGN 776)
                auto hook = sgcl::async::detail::poll_look_test_hook.load(std::memory_order_relaxed);
                if (hook) [[unlikely]] {
                    hook(s, dir, false, false);
                }
                bool taken = false;
                if (d->_changed(p)) {
                    taken = !behind ? s.take_back(dir, p.token) : s.remove(dir, behind.get());
                }
                if (hook) [[unlikely]] {
                    hook(s, dir, true, taken);
                }
                if (taken) {
                    if (behind) {
                        behind->frame = nullptr;
                    }
                    return _not_parked(d->_result(p));   // taken back: the frame is this call's again
                }
                return true;
            }

            SGCL_INLINE_HOT WaitResult await_resume() noexcept {
                if (_suspended) {
                    return _d->_result(_p);
                }
                return _result;
            }

        private:
            friend class Descriptor;

            SGCL_INLINE_HOT wait_op(Descriptor& d, int dir, bool look) noexcept
            : _d(&d)
            , _look(look) {
                _p.dir = dir;
            }

            SGCL_INLINE_HOT bool _not_parked(WaitResult r) noexcept {
                _suspended = false;
                _result = r;
                return false;
            }

            Descriptor* _d;
            Parking _p;
            WaitResult _result = WaitResult::ready;
            bool _look = true;
            bool _suspended = false;
            bool _at_exit = false;   // suspended with nothing to resume it (await_ready)
        };

        SGCL_INLINE_HOT wait_op async_wait(int dir, bool deadline_looked = false) noexcept {
            return wait_op(*this, dir, !deadline_looked);
        }

        // The wait as a channel, for a select with another case (a stop
        // token): begin_wait parks a waiter whose wake closes the channel
        // (signalled first when ready), and answers at once (done) when
        // the descriptor is closing, the deadline has passed, readiness is
        // there already, or a cause came meanwhile; end_wait, after the
        // select, takes the waiter back if nothing woke it, and says why
        // the wait ended.
        //
        //     auto w = d.begin_wait(dir);
        //     if (!w.done) { co_await select(w.channel->on_receive(...), stop.on_stop(...)); }
        //     auto r = w.done ? w.result : d.end_wait(w);
        struct Wait {
            tracked_ptr<async::detail::ChannelState<void>> channel;
            tracked_ptr<PollWaiter> waiter;
            Parking parking;
            bool main = false;
            bool done = false;
            WaitResult result = WaitResult::ready;
        };

        SGCL_API Wait begin_wait(int dir);

        SGCL_INLINE_HOT WaitResult end_wait(Wait& w) noexcept {
            if (!w.channel->closed()) {
                (void)_take_back(w);   // not woken (the other case won): taken back, or its wake is on the way and closes a channel nobody reads
            }
            return _result(w.parking);
        }

    private:
        static constexpr uint64_t Closing = uint64_t(1) << 63;
        static constexpr uint64_t Closed = uint64_t(1) << 62;
        static constexpr uint64_t CountMask = Closed - 1;

        // Before a park: the answers at once (a deadline passed, a close,
        // no reactor, a number the reactor has no slot for or cannot register: failed, wait_failure), else the
        // slot, registered for the direction
        SGCL_API optional<WaitResult> _begin(int dir, Parking& p, bool look_deadline = true);

        // The number registered with the kernel for the direction
        // (Reactor::arm: a kevent or an epoll_ctl on it), made while the
        // wait holds the descriptor, as every call on the number is: the
        // wait itself holds nothing while it parks (its operation does, a
        // readiness's awaiter included: DESIGN 1675), and without the hold
        // a close on another thread could ::close the number under the
        // registration (DESIGN 930). A close that comes
        // meanwhile leaves its ::close to this hold, made at its release
        // after the registration, and the wait answers closed
        SGCL_API optional<WaitResult> _register(int dir, PollSlot& s, uint64_t incarnation);

        // The edges' count prepare kept on this thread for this slot and
        // direction, taken (NoEdge when the try had no prepare)
        SGCL_INLINE_HOT static uint64_t _edge(PollSlot& s, int dir) noexcept {
            auto& m = sgcl::async::detail::poll_edge_mark;
            if (m.slot == &s && m.dir == dir) {
                m.slot = nullptr;
                return m.edge;
            }
            return PollSlot::NoEdge;
        }

        // The slot of the number when its chunk is made (prepare before
        // the first wait), kept
        SGCL_API PollSlot* _find_slot() noexcept;

        // The look after the publication: a cause set since the look before
        SGCL_INLINE_HOT bool _changed(const Parking& p) const noexcept {
            return closing() || _generation.load(std::memory_order_seq_cst) != p.generation || sgcl::async::detail::reactor_instance().live() != p.incarnation;
        }

        // Why a wait ended, woken or taken back
        SGCL_API WaitResult _result(const Parking& p) const noexcept;

        // noexcept (end_wait's, begin_wait's look): the waiters behind a
        // park taken back are woken quietly, a start of the workers that
        // fails queuing their tasks (DESIGN 1151; before, its
        // std::system_error ended the program here)
        SGCL_INLINE_HOT bool _take_back(Wait& w) noexcept {
            PollSlot& s = *w.parking.slot;
            return w.main ? s.take_back_quietly(w.parking.dir, w.parking.token) : s.remove(w.parking.dir, w.waiter.get());
        }

        // The timer of the direction's deadline, one per descriptor and
        // direction, as Go's pollDesc has its rt and wt: armed by the first
        // wait under a deadline, and kept while the deadline only moves
        // later, which is what a kept connection does (the idle deadline
        // set again at every request: a timer made per wait was an
        // allocation and a heap's add per request). A timer armed at or
        // before the deadline serves it: when it fires before the deadline
        // it arms the rest (_expire), as Go's modtimer moves a timer
        // later lazily. A deadline moved earlier than the armed timer moves
        // that timer to it in its heap at the next wait (DESIGN 1085); one
        // already out of its heap (popped to fire) is replaced by a timer
        // of its own, the old one cancelled. No timer while nobody waits: a
        // deadline set and never waited under costs nothing.
        SGCL_API void _arm(int dir);

        // Under _timers: a timer at dl in place of the armed one. The timer
        // holds the descriptor weakly: a connection abandoned without a
        // close is collected, and its number closed by the destructor, as
        // before, not kept until its deadline; the timer then runs out into
        // nothing. The weak pointer made once, at the first arming.
        SGCL_INLINE_HOT void _arm_at(int dir, int64_t dl) {
            _drop_timer(dir);
            if (_self.expired()) {
                _self = tracked_ptr<void>(this);
            }
            _armed[dir] = sgcl::async::detail::add_weak_timer(_point(dl), _self, dir == Read ? &Descriptor::_expire_read : &Descriptor::_expire_write);
            _armed_when[dir].store(dl, std::memory_order_release);   // after the timer is in: a wait that sees it relies on a timer that exists
        }

        // Under _timers: the armed timer cancelled and forgotten
        SGCL_INLINE_HOT void _drop_timer(int dir) noexcept {
            if (auto& t = _armed[dir]) {
                t->cancelled.store(true, std::memory_order_release);
                sgcl::async::detail::timer_cancelled(*t);
                t = nullptr;
            }
            _armed_when[dir].store(0, std::memory_order_release);
        }

        // Both timers cancelled: the close, which ends every wait and
        // every deadline
        SGCL_INLINE_HOT void _drop_timers() noexcept {
            std::lock_guard lock(_timers);
            _drop_timer(Read);
            _drop_timer(Write);
        }

        SGCL_INLINE_HOT int _release() noexcept {
            uint64_t s = _state.fetch_sub(1, std::memory_order_seq_cst) - 1;
            if ((s & Closing) && (s & CountMask) == 0) {
                return _close_now();
            }
            return 0;
        }

        // Once: the slot dropped by the reactor and the number given back
        // to the kernel, in that order (reactor.h: Reactor::release); the
        // slot of a number not owned stays registered with it
        SGCL_INLINE_HOT int _close_now() noexcept {
            if (_state.fetch_or(Closed, std::memory_order_acq_rel) & Closed) {
                return 0;
            }
            if (!_owns) {
                return 0;
            }
            sgcl::async::detail::reactor_instance().release(_fd);
            return ::close(_fd) == 0 ? 0 : errno;
        }

        SGCL_INLINE_HOT static Wait _early(Wait& w, WaitResult r) noexcept {
            w.done = true;
            w.result = r;
            return w;
        }

        // The waits in progress woken without readiness, their cause set
        // before this (a close, a deadline changed or passed). Quietly:
        // close() and set_deadline() are noexcept, so a wake whose start of
        // the workers fails queues its task for their next start and
        // throws nothing (rule 5 of async, as a destructor's wake; before
        // DESIGN 1119 the std::system_error ended the program here)
        SGCL_INLINE_HOT void _wake_waits() noexcept {
            if (auto s = sgcl::async::detail::reactor_instance().find(_fd)) {
                s->interrupt_quietly(Read);
                s->interrupt_quietly(Write);
            }
        }

        // The timer of a direction's deadline, on the timer's thread. The
        // armed one is due (a fire that finds another armed, later than
        // now, is of a timer replaced as it fired: nothing to do). The
        // deadline passed: the waits woken, and they see it (a wait that
        // began after the deadline moved sees the deadline it has, and
        // takes no wake as a timeout: _result reads the deadline, not the
        // wake). The deadline moved later meanwhile: the rest armed,
        // nobody woken. No deadline any more: nothing.
        SGCL_API void _expire(int dir);

        SGCL_INLINE_HOT static void _expire_read(void* self) {
            static_cast<Descriptor*>(self)->_expire(Read);
        }

        SGCL_INLINE_HOT static void _expire_write(void* self) {
            static_cast<Descriptor*>(self)->_expire(Write);
        }

        SGCL_INLINE_HOT static int64_t _rep(time_point t) noexcept {
            return std::chrono::nanoseconds(t.time_since_epoch()).count();
        }

        SGCL_INLINE_HOT static time_point _point(int64_t rep) noexcept {
            return time_point() + std::chrono::nanoseconds(rep);
        }

        std::atomic<uint64_t> _state = {0};         // closing, closed, and the operations in progress
        std::atomic<uint64_t> _generation = {0};    // moved by a deadline changed or passed
        std::atomic<int64_t> _deadline[2] = {{0}, {0}};
        std::atomic<PollSlot*> _slot = {nullptr};   // the reactor's slot for the number, once a wait has found it (prepare)
        std::atomic<int> _failure = {0};            // the errno of the last failed registration, 0 for a number past the table
        std::atomic<int64_t> _armed_when[2] = {{0}, {0}};   // the point of the armed timer of a direction, 0 for none (_arm)
        tracked_ptr<Timer> _armed[2];                // the armed timers (under _timers)
        weak_ptr<void> _self;                        // this descriptor, for its timers (under _timers)
        std::mutex _timers;                          // the arming, the fire and the close of the timers: none of them on a wait's usual path
        const int _fd;
        const bool _owns;
    };

    // An operation's hold on the descriptor, for a scope: false (and no
    // hold) when the descriptor is closing
    class Operation {
    public:
        SGCL_INLINE_HOT explicit Operation(Descriptor& d) noexcept
        : _d(&d)
        , _held(d.acquire()) {
        }

        Operation(const Operation&) = delete;
        Operation& operator=(const Operation&) = delete;

        SGCL_INLINE_HOT ~Operation() {
            if (_held) {
                _d->release();
            }
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _held;
        }

    private:
        Descriptor* _d;
        bool _held;
    };
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/io/detail/descriptor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/descriptor.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/io/error.h>
#include <src/async/thread_wait.h>   // a plain thread's wait in its own kernel queue
#include <src/async/timer_state.h>   // Timers::move_earlier

#include <atomic>
#include <cassert>
#include <cstdint>
#include <mutex>
#include <system_error>

namespace sgcl::inline v1::io::detail {
    constinit std::atomic<void (*)(int)> descriptor_close_test_hook = {nullptr};

    bool Descriptor::acquire() noexcept {
        uint64_t s = _state.load(std::memory_order_relaxed);
        do {
            if (s & Closing) {
                return false;
            }
        } while (!_state.compare_exchange_weak(s, s + 1, std::memory_order_seq_cst, std::memory_order_relaxed));
        return true;
    }

    auto Descriptor::begin_wait(int dir) -> Wait {
        Wait w;
        if (auto r = _begin(dir, w.parking)) {
            return _early(w, *r);
        }
        PollSlot& s = *w.parking.slot;
        uint64_t edge = _edge(s, dir);
        auto c = s.claim(dir, edge);
        if (c == PollSlot::Claimed::ready) {
            return _early(w, WaitResult::ready);
        }
        w.main = c == PollSlot::Claimed::ours;
        w.channel = make_tracked<async::detail::ChannelState<void>>(1);
        w.waiter = make_tracked<PollWaiter>();
        w.waiter->keep = w.channel;
        w.waiter->ch = w.channel.get();
        _arm(dir);
        if (w.main) {
            s.waiter(dir) = w.waiter;
            if (!s.publish(dir, w.parking.token)) {
                return _early(w, WaitResult::ready);
            }
        } else if (!s.push(dir, w.waiter, false, edge)) {
            return _early(w, _result(w.parking));   // nobody ahead: the causes looked at (a close may have freed the direction)
        }
        if (_changed(w.parking) && _take_back(w)) {
            return _early(w, _result(w.parking));
        }
        return w;
    }
}

namespace sgcl::inline v1::io::detail {
    int Descriptor::close() noexcept {
        uint64_t s = _state.load(std::memory_order_relaxed);
        do {
            if (s & Closing) {
                return 0;
            }
        } while (!_state.compare_exchange_weak(s, (s | Closing) + 1, std::memory_order_seq_cst, std::memory_order_relaxed));
        _wake_waits();
        if (auto hook = descriptor_close_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook(_fd);   // tests/net/short_read.cpp: a wait's publication between the wake and the clear
        }
        _drop_timers();
        return _release();
    }

    auto Descriptor::_find_slot() noexcept -> PollSlot* {
        PollSlot* s = sgcl::async::detail::reactor_instance().find(_fd);
        if (s) {
            _slot.store(s, std::memory_order_relaxed);
        }
        return s;
    }

    auto Descriptor::wait_failure() const noexcept -> error_code {
        int e = _failure.load(std::memory_order_relaxed);
        return e ? error_code(e, std::system_category()) : make_error_code(io::errc::unsupported);
    }

    auto Descriptor::wait(int dir, bool deadline_looked) -> WaitResult {
        // rule 1 of async: a thread parks here; a task awaits async_wait,
        // through the async_ form of the call (async_read, async_write,
        // async_accept, async_connect ...), and gives the worker back
        assert(!sgcl::async::detail::on_worker() && "a blocking call on a descriptor blocks the worker: co_await its async_ form from a task");
        Parking p;
#if SGCL_REACTOR_KQUEUE
        if (_owns) [[likely]] {
            // _begin's answers at once, without its registration
            p.dir = dir;
            p.generation = _generation.load(std::memory_order_seq_cst);
            auto dl = _deadline[dir].load(std::memory_order_seq_cst);
            if (!deadline_looked && dl != 0 && sgcl::clock::now() >= _point(dl)) {
                return WaitResult::timed_out;
            }
            if (closing()) {
                return WaitResult::closed;
            }
            auto& reactor = sgcl::async::detail::reactor_instance();
            p.incarnation = reactor.running();   // a stop still ends the wait: its sweep interrupts every slot
            if (!p.incarnation) {
                return WaitResult::cancelled;
            }
            p.slot = reactor.slot(_fd);
            if (!p.slot) {
                _failure.store(0, std::memory_order_relaxed);
                return WaitResult::failed;
            }
            _slot.store(p.slot, std::memory_order_relaxed);
            const int queue = sgcl::async::detail::thread_queue(*p.slot, dir);
            if (queue >= 0) [[likely]] {
                // The thread blocks in its own kernel queue, the kernel
                // waking it for the readiness (src/async/thread_wait.h):
                // nothing of the slot's word is taken and the number is not
                // registered with the reactor's queue. The try's mark is
                // taken off the thread unused: the number's filter answers
                // for an edge since the try. The number is held for the
                // whole wait: its registration in the thread's queue is made
                // by the call that blocks, and no ::close of the number runs
                // under a call that names it (DESIGN 930); a close meanwhile
                // wakes the wait and leaves its ::close to this hold's
                // release, after the wait is out of the kernel and off the
                // slot's list
                (void)_edge(*p.slot, dir);
                Operation hold(*this);
                if (!hold) {
                    return WaitResult::closed;
                }
                _arm(dir);
                struct Look {
                    const Descriptor* d;
                    const Parking* p;
                } look = {this, &p};
                auto changed = [](const void* l) noexcept {
                    auto& x = *static_cast<const Look*>(l);
                    return x.d->_changed(*x.p);
                };
                if (int e = sgcl::async::detail::thread_wait(*p.slot, dir, _fd, queue, changed, &look)) {
                    _failure.store(e, std::memory_order_relaxed);   // read by the same thread, from the result
                    return WaitResult::failed;
                }
                return _result(p);
            }
            // no queue for this thread: the slot's way, the number
            // registered with the reactor as _begin registers it
            if (!sgcl::async::detail::Reactor::registered(*p.slot, dir, p.incarnation)) [[unlikely]] {
                if (auto r = _register(dir, *p.slot, p.incarnation)) {
                    return *r;
                }
            }
        } else if (auto r = _begin(dir, p, !deadline_looked)) {
            return *r;
        }
#else
        if (auto r = _begin(dir, p, !deadline_looked)) {
            return *r;
        }
#endif
        PollSlot& s = *p.slot;
        uint64_t edge = _edge(s, dir);
        auto c = s.claim(dir, edge);
        if (c == PollSlot::Claimed::ready) {
            return WaitResult::ready;
        }
        tracked_ptr<PollWaiter> me = make_tracked<PollWaiter>();   // the thread's word, held by this stack while it waits
        bool main = c == PollSlot::Claimed::ours;
        _arm(dir);
        if (main) {
            s.waiter(dir) = me;
            if (!s.publish(dir, p.token)) {
                return WaitResult::ready;
            }
        } else if (!s.push(dir, me, false, edge)) {
            return _result(p);   // nobody ahead: the causes looked at (a close may have freed the direction)
        }
        // the look takes back this park alone (the token): the hook and the token as in wait_op::await_suspend
        auto hook = sgcl::async::detail::poll_look_test_hook.load(std::memory_order_relaxed);
        if (hook) [[unlikely]] {
            hook(s, dir, false, false);
        }
        bool taken = false;
        if (_changed(p)) {
            taken = main ? s.take_back(dir, p.token) : s.remove(dir, me.get());
        }
        if (hook) [[unlikely]] {
            hook(s, dir, true, taken);
        }
        if (taken) {
            return _result(p);
        }
        sgcl::detail::parked([&] { me->signal.wait(0, std::memory_order_acquire); });   // the waker's release store of 1
        return _result(p);
    }

    auto Descriptor::_begin(int dir, Parking& p, bool look_deadline) -> optional<WaitResult> {
        p.dir = dir;
        p.generation = _generation.load(std::memory_order_seq_cst);
        auto dl = _deadline[dir].load(std::memory_order_seq_cst);
        if (look_deadline && dl != 0 && sgcl::clock::now() >= _point(dl)) {
            return WaitResult::timed_out;
        }
        if (closing()) {
            return WaitResult::closed;
        }
        auto& reactor = sgcl::async::detail::reactor_instance();
        p.incarnation = reactor.running();
        if (!p.incarnation) {
            return WaitResult::cancelled;   // no queue: the wait ends with nothing, and the next one tries again
        }
        p.slot = reactor.slot(_fd);
        if (!p.slot) {
            _failure.store(0, std::memory_order_relaxed);
            return WaitResult::failed;
        }
        _slot.store(p.slot, std::memory_order_relaxed);   // the slot's memory is never given back: any thread may read it through a stale copy
        if (!sgcl::async::detail::Reactor::registered(*p.slot, dir, p.incarnation)) [[unlikely]] {
            return _register(dir, *p.slot, p.incarnation);
        }
        return nullopt;
    }

    // Held for the system call alone: the ::close a close left to this hold
    // runs at the release, the kevent returned. On macOS a close() of a
    // number racing a kevent EV_ADD of it on another thread can stay asleep
    // in the kernel until the kqueue itself is closed (seen 2026-11-01 on
    // Darwin 25.5 in a program of plain system calls: a socket's close on one
    // thread against its EV_ADD on another stayed asleep at the 8th to the
    // 2 297th try in eight runs, a socket pair or an accepted TCP socket
    // alike; such a process cannot even exit, its thread held in the
    // close: http::test_server's destructor, DESIGN 930); and a number
    // closed and given to another descriptor under the registration would be
    // registered for this slot. The hold is a scope: a registration the
    // kernel refuses wakes the direction (Reactor::arm: fire), which may
    // throw (an enqueue, a worker's start), and the hold is let go of then
    // too, or the number would never be closed
    SGCL_NOINLINE auto Descriptor::_register(int dir, PollSlot& s, uint64_t incarnation) -> optional<WaitResult> {
        int e;
        {
            Operation hold(*this);
            if (!hold) {
                return WaitResult::closed;
            }
            e = sgcl::async::detail::reactor_instance().arm(_fd, s, dir, incarnation);
        }
        if (e) {
            _failure.store(e, std::memory_order_relaxed);   // read by the same thread, from the result
            return WaitResult::failed;
        }
        if (closing()) {
            return WaitResult::closed;   // closed under the registration: the number given back at the hold's release above, or by the operation still holding it
        }
        return nullopt;
    }

    auto Descriptor::_result(const Parking& p) const noexcept -> WaitResult {
        if (closing()) {
            return WaitResult::closed;
        }
        if (expired(p.dir)) {
            return WaitResult::timed_out;
        }
        if (_generation.load(std::memory_order_seq_cst) != p.generation) {
            return WaitResult::ready;   // a deadline changed: look again
        }
        if (sgcl::async::detail::reactor_instance().live() != p.incarnation) {
            return WaitResult::cancelled;   // the reactor stopped (scheduler::stop)
        }
        return WaitResult::ready;
    }

    void Descriptor::_arm(int dir) {
        auto dl = _deadline[dir].load(std::memory_order_seq_cst);
        if (dl == 0) {
            return;
        }
        auto a = _armed_when[dir].load(std::memory_order_acquire);
        if (a != 0 && a <= dl) [[likely]] {
            return;
        }
        std::lock_guard lock(_timers);
        a = _armed_when[dir].load(std::memory_order_relaxed);
        if (a == 0 || a > dl) {
            // a deadline earlier than the armed timer: that timer moved to it
            // in its heap (Timers::move_earlier, DESIGN 1046), no new Timer
            // and no cancelled one left behind (DESIGN 1085 C); one already
            // out of its heap (popped to fire, its call waiting for _timers;
            // a simulation's) is refused, and a new one armed as before
            if (a != 0 && _armed[dir] && sgcl::async::detail::timers_instance().move_earlier(*_armed[dir], _point(dl))) {
                _armed_when[dir].store(dl, std::memory_order_release);
                return;
            }
            // rules-lint: ok W8 pairs the lock by its member: the destructor that takes _timers takes only its own dying descriptor's, which no live hold is on; every other take runs through a live owner (DESIGN 1509)
            _arm_at(dir, dl);
        }
    }

    void Descriptor::_expire(int dir) {
        auto now = _rep(sgcl::clock::now());
        int64_t dl;
        {
            std::lock_guard lock(_timers);
            auto a = _armed_when[dir].load(std::memory_order_relaxed);
            if (a == 0 || a > now) {
                return;
            }
            _armed[dir] = nullptr;
            _armed_when[dir].store(0, std::memory_order_release);
            dl = _deadline[dir].load(std::memory_order_seq_cst);
            if (dl > now && !closing()) {
                // rules-lint: ok W8 pairs the lock by its member: the destructor that takes _timers takes only its own dying descriptor's, which no live hold is on; every other take runs through a live owner (DESIGN 1509)
                _arm_at(dir, dl);
                return;
            }
        }
        if (dl != 0) {
            _generation.fetch_add(1, std::memory_order_seq_cst);
            _wake_waits();
        }
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/reactor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/reactor.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/resource_limit.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/ticks.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/scheduler_hooks.h>   // reactor_start_test_hook
#include <src/async/sweep_lock.h>
#include <src/async/thread_memory.h>
#include <src/async/thread_wait.h>   // thread_wake_all: the interrupt's take of the thread lists

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <ctime>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

// The reactor thread zeroes its dead stack before each wait only at -O0
// (below, _run): the optimization decides, not NDEBUG, as for the workers'
// clear (src/core/detail/library_settings.h: SGCL_WORKER_STACK_CLEAR; DESIGN
// 1292), so that an optimized build with assertions keeps the stack of the
// one without; MSVC, which names no optimization level to the preprocessor,
// follows NDEBUG
#if defined(__OPTIMIZE__) || (defined(_MSC_VER) && !defined(__clang__) && defined(NDEBUG))
#define SGCL_REACTOR_CLEARS_DEAD_STACK 0
#else
#define SGCL_REACTOR_CLEARS_DEAD_STACK 1
#endif

namespace sgcl::inline v1::async {
    namespace detail {
        constinit std::atomic<unsigned> poll_number_limit = {PollChunkSize * PollChunkCount};
        constinit std::atomic<void (*)(int)> poll_push_test_hook = {nullptr};
        constinit std::atomic<void (*)(PollSlot&, int)> poll_fire_test_hook = {nullptr};
        constinit std::atomic<void (*)(PollSlot&, int, bool, bool)> poll_look_test_hook = {nullptr};
        constinit std::atomic<void (*)(int)> poll_arm_test_hook = {nullptr};
        constinit std::atomic<bool (*)() noexcept> reactor_start_test_hook = {nullptr};
        constinit thread_local PollEdgeMark poll_edge_mark;

        auto PollSlot::claim(int dir, uint64_t edge) noexcept -> Claimed {
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_relaxed);
            for (;;) {
                if (counted_since(s, edge)) {
                    return Claimed::ready;   // an event since the try: another waiter may have taken it; the Ready, if there, left for the others
                }
                if (s & Claim) {
                    return Claimed::busy;   // Ready, if there, is for the one ahead: its publish takes it and it tries again
                }
                if (s & Ready) {
                    if (st.compare_exchange_weak(s, s & ~Ready, std::memory_order_acquire, std::memory_order_relaxed)) {
                        return Claimed::ready;
                    }
                } else if (st.compare_exchange_weak(s, s | Claim, std::memory_order_acquire, std::memory_order_relaxed)) {
                    return Claimed::ours;
                }
            }
        }

        bool PollSlot::_untake(int dir, uint64_t token, bool& behind) noexcept {
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_relaxed);
            do {
                if (!(s & Parked) || (s & ~Flags) != token) {
                    return false;   // not parked, or another's park: this waiter's was taken by a wake, which stepped the count, or the number was closed
                }
            } while (!st.compare_exchange_weak(s, s & ~Parked, std::memory_order_acquire, std::memory_order_relaxed));
            _clear_record(dir);
            s = st.fetch_and(~(Claim | Overflow), std::memory_order_acq_rel);
            behind = (s & Overflow) != 0;
            return true;
        }

        bool PollSlot::take_back(int dir, uint64_t token) {
            bool behind = false;
            if (!_untake(dir, token, behind)) {
                return false;
            }
            if (behind) {
                _wake_overflow(dir, true, nullptr);
            }
            return true;
        }

        bool PollSlot::take_back_quietly(int dir, uint64_t token) noexcept {
            bool behind = false;
            if (!_untake(dir, token, behind)) {
                return false;
            }
            if (behind) {
                QuietWakes quiet;   // only with waiters to wake (interrupt_quietly's form)
                _wake_overflow(dir, true, nullptr);
            }
            return true;
        }

        PollChunk::PollChunk() noexcept
        : roots(make_tracked<PollRoots>()) {
            for (unsigned i = 0; i < PollChunkSize; ++i) {
                slots[i].roots = roots.get();
                slots[i].index = i;
            }
        }

        SGCL_NOINLINE uint64_t Reactor::_running_slow() {
            RuntimeStart starting;
            if (!starting) {
                return 0;
            }
            SweepLock lock(_m, "the reactor's lock");
            return _start() ? _live.load(std::memory_order_relaxed) : 0;
        }

#if ((SGCL_REACTOR_KQUEUE)) && ((SGCL_REACTOR_WORKERS_POLL))
        int Reactor::_seat_wait(void* events, int capacity, bool block) noexcept {
            auto& seat = poll_seat;
            seat.inside.fetch_add(1, std::memory_order_seq_cst);
            seat.polls.fetch_add(1, std::memory_order_relaxed);
            int n = -1;
            if (seat.enabled.load(std::memory_order_seq_cst)) {
                static constexpr struct timespec zero = {0, 0};
                const int queue = reactor_instance()._queue.load(std::memory_order_acquire);
                if (block) {
                    sgcl::detail::parked([&] { n = ::kevent(queue, nullptr, 0, static_cast<struct kevent*>(events), capacity, nullptr); });
                } else {
                    n = ::kevent(queue, nullptr, 0, static_cast<struct kevent*>(events), capacity, &zero);
                }
                if (n < 0 && errno == EINTR) {
                    n = 0;
                }
            }
            seat.inside.fetch_sub(1, std::memory_order_release);
            return n;
        }

        void Reactor::_seat_dispatch(void* events, int n, tracked_ptr<FrameWord>& first) {
            auto& r = reactor_instance();
            auto* ev = static_cast<struct kevent*>(events);
            Scheduler::DispatchScope scope(&first);   // each task to its last worker, the first kept, the rest to the global queue
            bool one_shot = false;
            {
                WakeBatch batch;
                batch.affine();
                for (int i = 0; i < n; ++i) {
                    if (ev[i].filter == EVFILT_USER) {
                        if (ev[i].ident == StopIdent) {
                            struct kevent again;
                            EV_SET(&again, StopIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
                            ::kevent(r._queue.load(std::memory_order_acquire), &again, 1, nullptr, 0, nullptr);
                        }
                        continue;
                    }
                    uint64_t u = (uint64_t)(uintptr_t)ev[i].udata;
                    if (!(u & PollTag)) {
                        one_shot = true;
                        continue;
                    }
                    r.dispatch(u, ev[i].filter == EVFILT_WRITE ? 1 : 0, batch);
                }
            }
            if (one_shot) {
                Waits ready;
                {
                    SweepLock lock(r._m, "the reactor's lock");
                    r._take_one_shot(ev, n, ready);
                }
                _end(ready, true);
            }
        }

        void Reactor::_seat_wake_backstop() noexcept {
            auto& r = reactor_instance();
            if (!r._watching.load(std::memory_order_seq_cst)) {
                r._wake_watch();
            }
        }
#endif

        Reactor& reactor_instance() {
            struct Instance : Reactor {
                Instance() {
                    reactor_exit_hook.store([] { reactor_instance().stop(false); }, std::memory_order_release);
                }

                ~Instance() {
                    runtime_exit();
                }
            };
            static Instance reactor;
            return reactor;
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void poll_wake(PollWaiter& w, bool ready, WakeBatch* batch) {
            if (w.frame) {
                tracked_ptr<FrameWord> f = w.frame;
                w.frame = nullptr;
                poll_wake(std::move(f), batch);
            } else if (w.ch) {
                if (ready) {
                    w.ch->close_ready();
                } else {
                    w.ch->close();
                }
            } else {
                w.signal.store(1, std::memory_order_release);   // the thread's wait reads it with acquire
                w.signal.notify_one();                          // the record is held by the waker's pointer, alive under the call
            }
        }

        uint64_t PollSlot::reset(int dir) noexcept {
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_acquire);
            while ((s & (Ready | Claim)) == Ready) {
                // acquire: the try's reads of the kernel's buffers come after
                // the Ready is dropped, never before it (an edge the try
                // missed would then be dropped with the stale one)
                if (st.compare_exchange_weak(s, s & ~Ready, std::memory_order_acquire, std::memory_order_acquire)) {
                    break;
                }
            }
            return s & ~Flags;   // the count and the generation (counted_since)
        }

        bool PollSlot::publish(int dir, uint64_t& token) {
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_relaxed);
            while (!(s & Ready)) {
                if (st.compare_exchange_weak(s, s | Parked, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                    token = s & ~Flags;   // the count and the generation this park was made under (take_back)
                    return true;
                }
            }
            _clear_record(dir);   // still this waiter's: Claim is held
            s = st.fetch_and(~(Ready | Claim | Overflow), std::memory_order_acq_rel);   // release: the record cleared before the next claim
            if (s & Overflow) {
                _wake_overflow(dir, true, nullptr);
            }
            return false;
        }

        bool PollSlot::push(int dir, const tracked_ptr<PollWaiter>& w, bool level, uint64_t edge) noexcept {
            if (auto hook = poll_push_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(dir);
            }
            _lock();
            w->next = overflow(dir);
            overflow(dir) = w;
            uint64_t s = state[dir].fetch_or(Overflow, std::memory_order_seq_cst);   // the publication, as publish's
            if (!level && (!(s & Claim) || (s & Ready) || counted_since(s, edge))) {
                overflow(dir) = w->next;   // still the head: pushed under the lock
                w->next = nullptr;
                _unlock();
                return false;
            }
            _unlock();
            return true;
        }

        bool PollSlot::remove(int dir, PollWaiter* w) noexcept {
            _lock();
            for (tracked_ptr<PollWaiter>* link = &overflow(dir); *link; link = &(*link)->next) {
                if (link->get() == w) {
                    *link = w->next;
                    w->next = nullptr;
                    _unlock();
                    return true;
                }
            }
            _unlock();
            return false;
        }

        void PollSlot::fire(int dir, WakeBatch* batch) {
            fire(dir, uint32_t(state[dir].load(std::memory_order_relaxed) >> GenShift) & GenMask, batch);
        }

        void PollSlot::fire(int dir, uint32_t gen, WakeBatch* batch) {
            if (auto hook = poll_fire_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(*this, dir);
            }
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_relaxed);
            uint64_t n;
            do {
                if ((uint32_t(s >> GenShift) & GenMask) != gen) {
                    return;                     // another generation's event: its descriptor closed, the number maybe another's
                }
                if (s & Parked) {
                    n = s & ~Parked;            // the parked one woken: its record read below, the claim given up after
                } else if (s & Claim) {
                    n = s | Ready;              // one filling its record: its publish takes the readiness
                } else if (s & Overflow) {
                    n = (s & ~Overflow) | Ready;   // waiters with nobody ahead: all woken, each tries again, and the edge kept for a waiter on its way (its try came before it; the bit may be a push's that found the direction free, with nobody on the list)
                } else {
                    n = s | Ready;              // nobody waits: the next wait takes the readiness
                }
                n = (n & ~EdgeMask) | ((s + EdgeOne) & EdgeMask);   // counted: a waiter whose try came before it does not sleep (claim, push)
            } while (!st.compare_exchange_weak(s, n, std::memory_order_acq_rel, std::memory_order_relaxed));
            if (s & Parked) {
                _wake_parked(dir, true, batch);
            } else if (!(s & Claim) && (s & Overflow)) {
                _wake_overflow(dir, true, batch);
            }
        }

        void PollSlot::interrupt(int dir) {
            // the plain threads first, after the cause's store (sequentially
            // consistent: the other half of a thread's join and look); their
            // wakes throw nothing, so a refused start of the workers below
            // leaves no thread behind
            if (threads[dir].load(std::memory_order_seq_cst) != 0) {
                thread_wake_all(*this, dir);
            }
            auto& st = state[dir];
            uint64_t s = st.load(std::memory_order_seq_cst);   // after the cause's store: the other half of the waiter's publish and look
            uint64_t n;
            do {
                if (!(s & (Parked | Overflow))) {
                    return;
                }
                n = s & ~(Parked | Overflow);
                if (s & Parked) {
                    n = (n & ~EdgeMask) | ((s + EdgeOne) & EdgeMask);   // the parked record's wake counted: its waiter's token is stale from here on (take_back)
                }
            } while (!st.compare_exchange_weak(s, n, std::memory_order_seq_cst, std::memory_order_seq_cst));
            if (s & Parked) {
                try {
                    _wake_parked(dir, false, nullptr);
                } catch (...) {   // a start of the workers refused (rule 5 of the module): the waiters behind woken all the same, the first error the caller's (DESIGN 1119)
                    if (s & Overflow) {
                        try {
                            _wake_overflow(dir, false, nullptr);
                        } catch (...) {   // the same refusal, its tasks queued: the first error is enough
                        }
                    }
                    throw;
                }
            }
            if (s & Overflow) {
                _wake_overflow(dir, false, nullptr);
            }
        }

        void PollSlot::interrupt_quietly(int dir) noexcept {
            if (!(state[dir].load(std::memory_order_seq_cst) & (Parked | Overflow))) {
                if (threads[dir].load(std::memory_order_seq_cst) != 0) {
                    thread_wake_all(*this, dir);   // plain threads alone: no task to wake, nothing quiet to scope
                }
                return;   // interrupt()'s own first look, with its order: nobody to wake
            }
            QuietWakes quiet;
            interrupt(dir);
        }

        void PollSlot::_wake_parked(int dir, bool ready, WakeBatch* batch) {
            tracked_ptr<FrameWord> f = frame(dir);
            tracked_ptr<PollWaiter> w = waiter(dir);
            _clear_record(dir);
            uint64_t s = state[dir].fetch_and(~(Claim | Overflow), std::memory_order_acq_rel);   // release: the record cleared before the next claim
            try {
                if (f) {
                    poll_wake(std::move(f), batch);
                } else if (w) {
                    poll_wake(*w, ready, batch);
                }
            } catch (...) {   // a start of the workers refused: the waiters behind, Overflow taken above, woken all the same (DESIGN 1119)
                if (s & Overflow) {
                    try {
                        _wake_overflow(dir, true, batch);
                    } catch (...) {
                    }
                }
                throw;
            }
            if (s & Overflow) {
                _wake_overflow(dir, true, batch);
            }
        }

        void PollSlot::_wake_overflow(int dir, bool ready, WakeBatch* batch) {
            _lock();
            tracked_ptr<PollWaiter> w = overflow(dir);
            if (w) {
                overflow(dir) = nullptr;
            }
            _unlock();
            while (w) {
                tracked_ptr<PollWaiter> next = w->next;
                w->next = nullptr;
                try {
                    poll_wake(*w, ready, batch);
                } catch (...) {   // a start of the workers refused: the list is off the slot, so the rest is woken here or never (DESIGN 1119)
                    while (next) {
                        tracked_ptr<PollWaiter> after = next->next;
                        next->next = nullptr;
                        try {
                            poll_wake(*next, ready, batch);
                        } catch (...) {   // the same refusal, its task queued: the first error is the caller's
                        }
                        next = after;
                    }
                    throw;
                }
                w = next;
            }
        }

        Reactor::Reactor() {
            scheduler_instance();   // made after the scheduler, so destroyed before it (timer.h: Timers)
#if SGCL_REACTOR_WORKERS_POLL
            // the seat's calls, set before the queue is ever opened to the
            // workers (`enabled`, stored with release at the start)
            poll_seat.wait = &_seat_wait;
            poll_seat.dispatch = &_seat_dispatch;
            poll_seat.wake_poller = &_seat_wake_poller;
            poll_seat.wake_backstop = &_seat_wake_backstop;
#endif
        }

        void Reactor::watch(int fd, bool write, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
#if SGCL_REACTOR_KQUEUE
            _watch(fd, write ? EVFILT_WRITE : EVFILT_READ, 0, keep, ch);
#elif SGCL_REACTOR_EPOLL
            _watch_level(fd, write ? 1 : 0, keep, ch);
#else
            (void)fd; (void)write; (void)keep; (void)ch;
            static_assert(SGCL_REACTOR_KQUEUE || SGCL_REACTOR_EPOLL, "the reactor is kqueue and epoll only for now; IOCP is to come");
#endif
        }

        void Reactor::watch_exit(int pid, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
#if SGCL_REACTOR_KQUEUE
            _watch(pid, EVFILT_PROC, NOTE_EXIT, keep, ch);
#elif SGCL_REACTOR_EPOLL
            // For now a thread per process, in waitid with WNOWAIT (the
            // status left for waitpid); a pidfd on the reactor is to
            // come with the Linux machine
            std::thread([hold = root_ptr<void>(keep), ch, pid] {
                siginfo_t si;
                sgcl::detail::parked([&] {   // the whole life of the process: parked (DESIGN 598); a fresh thread, no dead frames below to clear
                    while (::waitid(P_PID, (id_t)pid, &si, WEXITED | WNOWAIT) < 0 && errno == EINTR) {
                    }
                });
                QuietWakes quiet;    // nobody called the thread: a wake that cannot start the workers queues its task (DESIGN 1116)
                ch->close_ready();   // the process ended
            }).detach();
#else
            (void)pid; (void)keep; (void)ch;
#endif
        }

        void Reactor::watch_vnode(int fd, unsigned notes, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
#if SGCL_REACTOR_KQUEUE
            _watch(fd, EVFILT_VNODE, notes, keep, ch);
#else
            (void)fd; (void)notes; (void)keep;
            ch->close();   // no such note: the wait ends with nothing
#endif
        }

        void Reactor::cancel(int fd) {
#if SGCL_REACTOR_KQUEUE
            if (runtime_exiting()) {
                return;   // the queue is gone or going, nothing to cancel, and the mutex may be destroyed (scheduler.h: runtime_exit)
            }
            Waits ended;
            {
                SweepLock lock(_m, "the reactor's lock");
                for (short filter : {EVFILT_READ, EVFILT_WRITE, EVFILT_VNODE}) {
                    auto it = _pending.find(Key(fd, filter));
                    if (it != _pending.end()) {
                        _take(it, ended);
                    }
                }
            }
            _end(ended, false);
#else
            if (auto s = find(fd)) {
                try {
                    s->interrupt(0);
                } catch (...) {   // a start of the workers refused: the writers woken all the same, the first error the caller's (DESIGN 1119)
                    try {
                        s->interrupt(1);
                    } catch (...) {
                    }
                    throw;
                }
                s->interrupt(1);
            }
#endif
        }

        auto Reactor::slot(int fd) noexcept -> PollSlot* {
            if (fd < 0 || unsigned(fd) >= poll_number_limit.load(std::memory_order_relaxed)) {
                return nullptr;
            }
            if (auto s = find(fd)) [[likely]] {
                return s;
            }
            auto& top = _chunks[unsigned(fd) >> PollChunkBits];
            auto made = new PollChunk();
            PollChunk* seen = nullptr;
            if (!top.compare_exchange_strong(seen, made, std::memory_order_acq_rel, std::memory_order_acquire)) {
                delete made;   // another thread made it first
                return &seen->slots[unsigned(fd) & (PollChunkSize - 1)];
            }
            return &made->slots[unsigned(fd) & (PollChunkSize - 1)];
        }

        int Reactor::arm(int fd, PollSlot& s, int dir, uint64_t inc) {
            uint64_t bit = uint64_t(1) << dir;
            uint64_t a = s.armed.load(std::memory_order_acquire);
            for (;;) {
                bool current = (a >> 2) == inc;
                if (current && (a & bit)) [[likely]] {
                    return 0;
                }
#if SGCL_REACTOR_EPOLL
                uint64_t n = (inc << 2) | 3;   // epoll: one entry per descriptor, both directions in it
#else
                uint64_t n = (current ? a : (inc << 2)) | bit;
#endif
                if (s.armed.compare_exchange_weak(a, n, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    break;
                }
            }
            if (auto hook = poll_arm_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                hook(fd);
            }
            int e = _register(fd, s, dir);
            if (e) {
#if SGCL_REACTOR_EPOLL
                s.armed.fetch_and(~uint64_t(3), std::memory_order_acq_rel);   // the next wait tries again
                try {
                    s.fire(0, nullptr);
                } catch (...) {   // a start of the workers refused: the writer woken all the same (DESIGN 1119)
                    try {
                        s.fire(1, nullptr);
                    } catch (...) {
                    }
                    throw;
                }
                s.fire(1, nullptr);   // a waiter of either direction that took the bits for a registration
#else
                s.armed.fetch_and(~bit, std::memory_order_acq_rel);   // the next wait tries again
                s.fire(dir, nullptr);   // and a waiter that took the bit for a registration and parked is woken: it tries its call, and its own wait registers and fails
#endif
            }
            return e;
        }

        void Reactor::release(int fd) noexcept {
            if (auto s = find(fd)) {
#if SGCL_REACTOR_EPOLL
                // epoll keeps an entry while any descriptor refers to the
                // file (a dup, a child's copy before its exec): taken out
                // before the close, as Go does
                int q = _queue.load(std::memory_order_acquire);
                if (q >= 0 && (s->armed.load(std::memory_order_acquire) & 3)) {
                    ::epoll_ctl(q, EPOLL_CTL_DEL, fd, nullptr);
                }
#endif
                s->clear();
            }
        }

        void Reactor::stop(bool wake) {
#if SGCL_REACTOR_KQUEUE || SGCL_REACTOR_EPOLL
            std::lock_guard stopping(_stop_m);   // one stop at a time: a second (two threads stopping the scheduler, the destructor at exit beside a stop) would join the thread again; it waits and finds the reactor stopped
#if SGCL_REACTOR_WORKERS_POLL
            {
                SweepLock lock(_m, "the reactor's lock");
                if (!_running) {
                    return;
                }
            }
            _close_to_workers();   // first, outside the lock: a worker handling its events may wait for it; the stop's wake below is then the thread's alone
#endif
            {
                SweepLock lock(_m, "the reactor's lock");
                if (!_running) {
                    return;
                }
                _stop = true;
                _wake_thread();
            }
            _thread.join();
            Waits ended;
            {
                SweepLock lock(_m, "the reactor's lock");
                _close_queue();
                _running = false;
#if SGCL_REACTOR_KQUEUE
                if (wake) {
                    _take_all(ended);   // the waits still registered: ended with nothing
                }
#endif
            }
            if (wake) {
                try {
                    _end(ended, false);
                } catch (...) {   // a start of the workers refused (rule 5 of the module): every wait ended, the slots' waiters woken all the same, the first error the caller's (DESIGN 1119)
                    try {
                        _sweep();
                    } catch (...) {
                    }
                    throw;
                }
                _sweep();
            }
#endif
        }

        void Reactor::_sweep() {
            std::exception_ptr failed;   // the first error of a wake (a start of the workers refused), the walk going on: every slot's waiters woken (DESIGN 1119)
            for (auto& c : _chunks) {
                if (auto chunk = c.load(std::memory_order_acquire)) {
                    for (auto& s : chunk->slots) {
                        for (int dir = 0; dir < 2; ++dir) {
                            try {
                                s.interrupt(dir);
                            } catch (...) {
                                if (!failed) {
                                    failed = std::current_exception();
                                }
                            }
                        }
                    }
                }
            }
            if (failed) {
                std::rethrow_exception(failed);
            }
        }

        void Reactor::_close_queue() noexcept {
            _live.store(0, std::memory_order_seq_cst);
            if (_kq >= 0) {
                _queue.store(-1, std::memory_order_release);
                ::close(_kq);
                _kq = -1;
            }
#if SGCL_REACTOR_EPOLL
            if (_wake_fd >= 0) {
                ::close(_wake_fd);
                _wake_fd = -1;
            }
#endif
        }

#if ((SGCL_REACTOR_KQUEUE)) && ((SGCL_REACTOR_WORKERS_POLL))
        void Reactor::_seat_wake_poller() noexcept {
            int q = reactor_instance()._queue.load(std::memory_order_acquire);
            if (q >= 0) {
                struct kevent ev;
                EV_SET(&ev, WorkerIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
                ::kevent(q, &ev, 1, nullptr, 0, nullptr);
            }
        }

        void Reactor::_wake_watch() noexcept {
            {
                std::lock_guard lock(_watch_m);
                _watch_wake = true;
            }
            _watch_cv.notify_one();
        }

        bool Reactor::_watch() {
            bool watching = _watching.load(std::memory_order_relaxed);
            uint32_t last = poll_seat.polls.load(std::memory_order_relaxed);
            unsigned idle = 0;
            for (;;) {
                {
                    std::unique_lock lock(_watch_m);
                    if (watching) {
                        if (!_watch_wake) {
                            sgcl::detail::parked([&] { (void)_watch_cv.wait_for(lock, WatchPeriod); });
                        }
                    } else {
                        while (!_watch_wake) {
                            sgcl::detail::parked([&] { _watch_cv.wait(lock); });
                        }
                    }
                    _watch_wake = false;
                }
                {
                    SweepLock lock(_m, "the reactor's lock");
                    if (_stop) {
                        return false;
                    }
                }
                auto& sched = scheduler_instance();
                if (!watching) {
                    watching = true;
                    _watching.store(true, std::memory_order_seq_cst);
                    last = poll_seat.polls.load(std::memory_order_relaxed);
                    idle = 0;
                    continue;
                }
                uint32_t h = poll_seat.holder.load(std::memory_order_seq_cst);
                const uint32_t polls = poll_seat.polls.load(std::memory_order_relaxed);
                if (h == PollSeat::Reactor) {
                    return true;
                }
                if (h == PollSeat::Free && polls == last && poll_seat.holder.compare_exchange_strong(h, PollSeat::Reactor, std::memory_order_acq_rel, std::memory_order_acquire)) {
                    // the time stamped: the worker that held the seat last was
                    // away for a period, and for WakeWindowUs the looks' polled
                    // tasks wake a sleeper to look (Scheduler::_find_work)
                    poll_seat.away_at.store(sgcl::detail::cpu_ticks(), std::memory_order_relaxed);
                    return true;
                }
                last = polls;
                if (!sched.holder_asleep_in_queue(h)) {
                    idle = 0;
                } else if (++idle >= WatchIdle) {
                    _watching.store(false, std::memory_order_seq_cst);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (sched.holder_asleep_in_queue(poll_seat.holder.load(std::memory_order_seq_cst))) {
                        watching = false;   // asleep until told
                    } else {
                        _watching.store(true, std::memory_order_seq_cst);   // a worker left the queue meanwhile: watched on
                        idle = 0;
                    }
                }
            }
        }

        void Reactor::_close_to_workers() noexcept {
            poll_seat.enabled.store(false, std::memory_order_seq_cst);
            for (unsigned i = 0; poll_seat.inside.load(std::memory_order_seq_cst) != 0; ++i) {
                if (i % 64 == 0) {
                    _seat_wake_poller();
                }
                std::this_thread::yield();
            }
        }
#endif

#if (SGCL_REACTOR_KQUEUE)
        void Reactor::_take_one_shot(const struct kevent* events, int n, Waits& ready) noexcept {
            for (int i = 0; i < n; ++i) {
                auto& ev = events[i];
                if (ev.filter == EVFILT_USER || ((uint64_t)(uintptr_t)ev.udata & PollTag)) {
                    continue;
                }
                auto it = _pending.find(Key(int(ev.ident), ev.filter));
                if (it != _pending.end() && it->second.number == (uint64_t)(uintptr_t)ev.udata) {
                    _take(it, ready);
                }
            }
        }

        void Reactor::_watch(int ident, short filter, unsigned fflags, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
            RuntimeStart in;   // the program ending: no queue started, the wait ends with nothing
            if (!in) {
                ch->close();
                return;
            }
            // the wait made whole, its root's cell taken, before the lock
            // (IoWait: nothing under _m makes a managed object)
            tracked_ptr<IoWait> made = make_tracked<IoWait>();
            made->keep = keep;
            made->ch = ch;
            made->self = made;
            IoWait* wait = made.get();
            Waits ended;
            bool ready = false;
            try {
                SweepLock lock(_m, "the reactor's lock");
                if (_start()) {
                    Key key(ident, filter);
                    auto it = _pending.find(key);
                    if (it != _pending.end()) {   // registered already: this wait rides on it
                        _join(it->second, wait);
                    } else {   // the node made whole before it enters the table
                        IoNode node;
                        node.number = ++_numbers;
                        node.waits.push_back(wait);
                        it = _pending.emplace(key, std::move(node)).first;
                    }
                    struct kevent ev;
                    EV_SET(&ev, ident, filter, EV_ADD | EV_ONESHOT, fflags, 0, (void*)(uintptr_t)it->second.number);
                    if (::kevent(_kq, &ev, 1, nullptr, 0, nullptr) == 0) {
                        return;
                    }
                    _take(it, ended);   // a descriptor the kernel cannot watch, a process that is gone: ready at once, the call after will say what is
                    ready = true;
                } else {   // no queue (kqueue() failed: descriptors exhausted): the wait ends with nothing, and the next one tries again
                    ended.push_back(wait);
                }
            } catch (...) {   // the reactor's thread refused (_start) or the table's memory: the wait never entered the table, and lets itself go
                made->self.reset();
                throw;
            }
            _end(ended, ready);
        }

        void Reactor::_take_all(Waits& out) noexcept {
            for (auto& [key, node] : _pending) {
                out.insert(out.end(), node.waits.begin(), node.waits.end());
            }
            _pending.clear();
        }

        bool Reactor::_start() {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::escape("a real descriptor waited on in a run (the reactor)");
                return false;
            }
#endif
            if (_running) {
                if (_stop) {
                    return false;
                }
                if (_kq >= 0) {
                    return true;
                }
                _thread.join();   // _run ended on a failed queue: its last step under _m set _kq
                _running = false;
            }
            os::raise_open_files();   // once per process (resource_limit.h)
            int kq = ::kqueue();
            if (kq < 0) {
                return false;
            }
            struct kevent ev[2];
            EV_SET(&ev[0], StopIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);     // the wake for stop()
            EV_SET(&ev[1], WorkerIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);   // the wake of a worker asleep in the queue
            if (::kevent(kq, ev, 2, nullptr, 0, nullptr) < 0) {
                ::close(kq);
                return false;
            }
            _kq = kq;
            _stop = false;
#if SGCL_REACTOR_WORKERS_POLL
            poll_seat.holder.store(PollSeat::Reactor, std::memory_order_release);   // the thread starts with the seat, before any worker can have it
            _watching.store(true, std::memory_order_relaxed);
            _watch_wake = false;
#endif
            try {
                if (auto hook = reactor_start_test_hook.load(std::memory_order_relaxed); hook && hook()) [[unlikely]] {
                    throw_refused_thread();   // a test's refusal: what std::thread throws, unwound as its (thread_memory.h)
                }
                _thread = std::thread([this] { _run(); });
            } catch (...) {
                ::close(kq);
                _kq = -1;
                refused_thread_memory("the reactor's thread");   // std::bad_alloc ends here (thread_memory.h)
                throw;
            }
            _running = true;
            _queue.store(kq, std::memory_order_release);
            _live.store(++_incarnations, std::memory_order_release);
#if SGCL_REACTOR_WORKERS_POLL
            poll_seat.enabled.store(true, std::memory_order_release);
#endif
            scheduler_stop_hook2.store([] { reactor_instance().stop(); }, std::memory_order_release);
            return true;
        }

        void Reactor::_run() {
            struct kevent events[64];
            Waits ready;
            // The thread's wakes are quiet for its whole life (QuietWakes):
            // nobody called it, so a wake whose start of the workers fails
            // (std::system_error: a process at its limit of threads) queues
            // its task for their next start and throws nothing; thrown, it
            // left this function and ended the program (DESIGN 1116, as the
            // blocking pool's publish, DESIGN 1106)
            QuietWakes quiet;
#if SGCL_REACTOR_CLEARS_DEAD_STACK
            const uintptr_t floor = dead_stack_floor();
#endif
            for (;;) {
#if SGCL_REACTOR_WORKERS_POLL
                if (poll_seat.holder.load(std::memory_order_acquire) != PollSeat::Reactor) {
                    if (!_watch()) {
                        return;
                    }
                }
#endif
#if SGCL_REACTOR_CLEARS_DEAD_STACK
                // A build at -O0: the dead stack zeroed before the wait,
                // as the other threads of the library do theirs
                // (scheduler.h: clear_dead_stack). The -O0 frames of a
                // dispatch leave copies of the frames it woke (a wake
                // batch's words, its temporaries) that an optimized
                // build keeps in registers or nulls; the conservative
                // scan of the parked reactor would keep them alive. An
                // optimized build, with assertions or without, is left
                // as it was (note 254)
                clear_dead_stack(floor);
#endif
                int n = 0;
                sgcl::detail::parked([&] { n = ::kevent(_kq, nullptr, 0, events, 64, nullptr); });
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                bool locked = n < 0;
                if (n > 0) {
#if SGCL_REACTOR_WORKERS_POLL
                    Scheduler::DispatchScope scope(nullptr);   // each task to its last worker while it looks (Scheduler::DispatchScope)
#endif
                    WakeBatch batch;
#if SGCL_REACTOR_WORKERS_POLL
                    batch.affine();
#endif
                    for (int i = 0; i < n; ++i) {
                        auto& ev = events[i];
                        uint64_t u = (uint64_t)(uintptr_t)ev.udata;
                        if (ev.filter == EVFILT_USER) {
                            locked |= ev.ident == StopIdent;   // a worker's wake (a stale one) is nothing here
                            continue;
                        }
                        if (!(u & PollTag)) {
                            locked = true;
                            continue;
                        }
                        dispatch(u, ev.filter == EVFILT_WRITE ? 1 : 0, batch);
                    }
                }
                if (locked) {
                    bool stop;
#if SGCL_REACTOR_WORKERS_POLL
                    if (n < 0) {
                        _close_to_workers();   // before the lock: a worker handling its events may wait for it
                    }
#endif
                    {
                        SweepLock lock(_m, "the reactor's lock");
                        if (n < 0) {   // the queue has failed: the waits end with nothing, and the next wait joins this thread and makes a queue again (_start)
                            _take_all(ready);
                            _close_queue();
                            stop = true;
                        } else {
                            _take_one_shot(events, n, ready);
                            stop = _stop;
                        }
                    }
                    _end(ready, n >= 0);
                    if (n < 0) {
                        _sweep();
                    }
                    if (stop) {
                        return;
                    }
                }
#if SGCL_REACTOR_WORKERS_POLL
                if (scheduler_instance().looking() != 0) {
                    poll_seat.holder.store(PollSeat::Free, std::memory_order_seq_cst);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (scheduler_instance().looking() == 0) {
                        uint32_t h = PollSeat::Free;
                        poll_seat.holder.compare_exchange_strong(h, PollSeat::Reactor, std::memory_order_acq_rel, std::memory_order_relaxed);   // nobody took it: kept (or a worker that did keeps it)
                    }
                }
#endif
            }
        }
#endif

#if !(SGCL_REACTOR_KQUEUE) && (SGCL_REACTOR_EPOLL)
        void Reactor::_watch_level(int fd, int dir, const tracked_ptr<void>& keep, ChannelState<void>* ch) {
            uint64_t inc = running();
            PollSlot* s = inc ? slot(fd) : nullptr;
            if (!s) {
                if (inc) {
                    ch->close_ready();   // a number past the table: ready at once, the call after says what is
                } else {
                    ch->close();
                }
                return;
            }
            if (arm(fd, *s, dir, inc)) {
                ch->close_ready();   // not watched: ready at once, the call after says what is (the one-shot way's rule)
                return;
            }
            tracked_ptr<PollWaiter> w = make_tracked<PollWaiter>();
            w->keep = keep;
            w->ch = ch;
            s->push(dir, w, true);
            struct pollfd p = {fd, short(dir ? POLLOUT : POLLIN), 0};
            bool now = ::poll(&p, 1, 0) > 0;
            if ((now || live() != inc) && s->remove(dir, w.get())) {
                if (now) {
                    ch->close_ready();
                } else {
                    ch->close();
                }
            }
        }

        bool Reactor::_start() {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                sim::detail::escape("a real descriptor waited on in a run (the reactor)");
                return false;
            }
#endif
            if (_running) {
                if (_stop) {
                    return false;
                }
                if (_kq >= 0) {
                    return true;
                }
                _thread.join();
                _running = false;
            }
            os::raise_open_files();   // once per process (resource_limit.h)
            int q = ::epoll_create1(EPOLL_CLOEXEC);
            if (q < 0) {
                return false;
            }
            int w = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
            struct epoll_event ev = {};
            ev.events = EPOLLIN;
            ev.data.u64 = 0;   // the wake for stop()
            if (w < 0 || ::epoll_ctl(q, EPOLL_CTL_ADD, w, &ev) < 0) {
                if (w >= 0) {
                    ::close(w);
                }
                ::close(q);
                return false;
            }
            _kq = q;
            _wake_fd = w;
            _stop = false;
            try {
                if (auto hook = reactor_start_test_hook.load(std::memory_order_relaxed); hook && hook()) [[unlikely]] {
                    throw_refused_thread();   // a test's refusal: what std::thread throws, unwound as its (thread_memory.h)
                }
                _thread = std::thread([this] { _run(); });
            } catch (...) {
                ::close(q);
                ::close(w);
                _kq = _wake_fd = -1;
                refused_thread_memory("the reactor's thread");   // std::bad_alloc ends here (thread_memory.h)
                throw;
            }
            _running = true;
            _queue.store(q, std::memory_order_release);
            _live.store(++_incarnations, std::memory_order_release);
            scheduler_stop_hook2.store([] { reactor_instance().stop(); }, std::memory_order_release);
            return true;
        }

        void Reactor::_run() {
            struct epoll_event events[64];
            // The thread's wakes are quiet for its whole life (QuietWakes):
            // nobody called it, so a wake whose start of the workers fails
            // (std::system_error: a process at its limit of threads) queues
            // its task for their next start and throws nothing; thrown, it
            // left this function and ended the program (DESIGN 1116, as the
            // blocking pool's publish, DESIGN 1106)
            QuietWakes quiet;
#if SGCL_REACTOR_CLEARS_DEAD_STACK
            const uintptr_t floor = dead_stack_floor();
#endif
            for (;;) {
#if SGCL_REACTOR_CLEARS_DEAD_STACK
                // A build at -O0: the dead stack zeroed before the wait,
                // as the other threads of the library do theirs
                // (scheduler.h: clear_dead_stack). The -O0 frames of a
                // dispatch leave copies of the frames it woke (a wake
                // batch's words, its temporaries) that an optimized
                // build keeps in registers or nulls; the conservative
                // scan of the parked reactor would keep them alive. An
                // optimized build, with assertions or without, is left
                // as it was (note 254)
                clear_dead_stack(floor);
#endif
                int n = 0;
                sgcl::detail::parked([&] { n = ::epoll_wait(_kq, events, 64, -1); });
                if (n < 0 && errno == EINTR) {
                    continue;
                }
                if (n < 0) {
                    {
                        SweepLock lock(_m, "the reactor's lock");
                        _close_queue();
                    }
                    _sweep();
                    return;
                }
                bool woken = false;
                {
                    WakeBatch batch;
                    for (int i = 0; i < n; ++i) {
                        uint64_t u = events[i].data.u64;
                        if (u == 0) {
                            woken = true;
                            continue;
                        }
                        uint32_t e = events[i].events;
                        if (e & (EPOLLIN | EPOLLRDHUP | EPOLLHUP | EPOLLERR)) {
                            dispatch(u, 0, batch);
                        }
                        if (e & (EPOLLOUT | EPOLLHUP | EPOLLERR)) {
                            dispatch(u, 1, batch);
                        }
                    }
                }
                if (woken) {
                    SweepLock lock(_m, "the reactor's lock");
                    if (_stop) {
                        return;
                    }
                }
            }
        }
#endif

#if (SGCL_REACTOR_KQUEUE || SGCL_REACTOR_EPOLL)
        void Reactor::_end(std::vector<IoWait*>& waits, bool ready) {
            // Every wait ended, then the first error rethrown, as
            // StopState::stop does: a close whose wake cannot start the
            // workers (std::system_error, to a caller that is not quiet:
            // cancel_waits, a stop) has queued its task already, and the
            // waits after it are taken off the reactor's lists, so they
            // are closed here or never (DESIGN 1119). Each wait's root is
            // cleared after its close, on either way out of it: nothing of
            // the wait is touched after that
            std::exception_ptr failed;
            for (IoWait* w : waits) {
                try {
                    if (ready) {
                        w->ch->close_ready();
                    } else {
                        w->ch->close();
                    }
                } catch (...) {
                    if (!failed) {
                        failed = std::current_exception();
                    }
                }
                w->self.reset();
            }
            waits.clear();
            if (failed) {
                std::rethrow_exception(failed);
            }
        }
#endif
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        Reactor::~Reactor() {
            stop();
        }
    }
}

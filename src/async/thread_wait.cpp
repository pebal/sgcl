//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A plain thread's wait for a descriptor in a kernel queue of its own
// (src/async/thread_wait.h; DESIGN 1443, 1452)
#include <src/async/thread_wait.h>
#include <sgcl/async/reactor.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <ctime>
#if SGCL_REACTOR_KQUEUE
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace sgcl::inline v1::async::detail {
    constinit std::atomic<bool (*)(PollSlot&, int, ThreadWaitStep)> poll_thread_test_hook = {nullptr};

#if SGCL_REACTOR_KQUEUE
    namespace {
        using Hook = bool (*)(PollSlot&, int, ThreadWaitStep);

        // The user event of a thread's queue: another ident than the
        // reactor's (1, 2), so that a trigger reaching another queue under
        // a number given again would name nothing there
        constexpr uintptr_t ThreadIdent = 3;

        // How many of the threads waiting for one direction of a descriptor
        // have the number registered in their queues at once: the list's
        // first ones. With two, a reader that reads and waits again finds
        // its place free (the other registered thread covered the list
        // meanwhile, so nothing was handed on) and takes it back with the
        // registration it kept, no system call. Measured (DESIGN 1450, the
        // design probe's copy, `async descmany` at 2 to 48 threads, load 2
        // to 5): one registered with the handover at every leave costs 2.7
        // to 3.4 us a round against two's 2.4 to 2.8, and the form before
        // (one registered, its handover taken back) 3.4 to 3.6; three cost
        // 3.2 to 3.5 us with 1.37 to 1.39 returns of the block a round, four
        // 4.8 to 6.3 with 1.60 to 1.64, against two's 1.06: every registered
        // thread is woken for an edge whose byte is still unread when it
        // looks. Changed only by a DESIGN entry (RULES 5 "Limits")
        constexpr unsigned Registered = 2;

        // The read of a queue that does not wait
        constexpr struct timespec NoWait = {0, 0};

        // The queue's number, hot: trivially destructible (RULES 5). -2
        // before the thread's first wait, -1 when none could be made
        constinit thread_local int thread_queue_number = -2;

        // The queue's close at the thread's end, a thread-local of its own,
        // touched when the queue is made. A record lives only inside its
        // thread's wait, so no other thread names the queue once the thread
        // ends (a trigger or a registration is made only for a listed record)
        struct ThreadQueueEnd {
            int queue = -1;

            ~ThreadQueueEnd() {
                if (queue >= 0) {
                    thread_queue_number = -1;
                    ::close(queue);
                }
            }
        };
        thread_local ThreadQueueEnd thread_queue_end;

        // The registration the thread keeps in its queue between its waits
        // (by edges): the slot, the number, the filter, and the slot's
        // generation it was made in. A close of the number takes it out of
        // the queue and moves the generation, so a kept registration of
        // another generation is one that is gone; `slot` null: none
        struct ThreadKept {
            PollSlot* slot = nullptr;
            int fd = -1;
            short filter = 0;
            uint32_t life = 0;
        };
        constinit thread_local ThreadKept thread_kept;

        SGCL_NOINLINE int thread_queue_make(PollSlot& s, int dir) noexcept {
            int q = -1;
            Hook hook = poll_thread_test_hook.load(std::memory_order_relaxed);
            if (!hook || !hook(s, dir, ThreadWaitStep::queue)) {
                q = ::kqueue();
                if (q >= 0) {
                    struct kevent ev;
                    EV_SET(&ev, ThreadIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
                    if (::kevent(q, &ev, 1, nullptr, 0, nullptr) < 0) {
                        ::close(q);
                        q = -1;
                    }
                }
            }
            if (q >= 0) {
                thread_queue_end.queue = q;
            }
            thread_queue_number = q;
            return q;
        }

        // Under the slot's lock: the thread of a listed record woken
        SGCL_INLINE_HOT void trigger(int q) noexcept {
            struct kevent ev;
            EV_SET(&ev, ThreadIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
            ::kevent(q, &ev, 1, nullptr, 0, nullptr);
        }

        // Under the slot's lock, by a thread that holds the descriptor: the
        // number registered in a listed record's queue, by edges, as the
        // thread's own registration is (that thread keeps it from the end of
        // its wait). The filter is run at the registration, so that thread
        // is woken when the descriptor is ready, now or later, and not
        // before. False when the kernel refused
        SGCL_INLINE_HOT bool give(const ThreadWait& w) noexcept {
            struct kevent ev;
            EV_SET(&ev, w.fd, w.filter, EV_ADD | EV_CLEAR, 0, 0, nullptr);
            return ::kevent(w.queue, &ev, 1, nullptr, 0, nullptr) == 0;
        }

        // A registration taken out of the thread's own queue, under its
        // hold of the descriptor or under the slot's lock with the
        // generation it was made in: true when it was there
        SGCL_INLINE_HOT bool take(int q, int fd, short filter) noexcept {
            struct kevent ev;
            EV_SET(&ev, fd, filter, EV_DELETE, 0, 0, nullptr);
            return ::kevent(q, &ev, 1, nullptr, 0, nullptr) == 0;
        }

        // Whether the thread's queue holds its kept registration of this
        // number, filter and life; a kept registration of anything else is
        // taken out here, since it would wake this wait for nothing: of the
        // other direction of this number, under this wait's own hold of the
        // descriptor; of another number (or of an earlier life of this one),
        // under that slot's lock and only while its generation is still the
        // registration's, which the number's close moves under the lock
        // before its ::close
        bool kept_now(PollSlot& s, int q, int fd, short filter) noexcept {
            ThreadKept& k = thread_kept;
            if (!k.slot) {
                return false;
            }
            const uint32_t life = s.generation();
            if (k.slot == &s && k.filter == filter && k.life == life) {
                return true;
            }
            if (k.slot == &s && k.life == life) {
                (void)take(q, k.fd, k.filter);
            } else {
                PollSlot& other = *k.slot;
                other.lock.lock();
                if (other.generation() == k.life) {
                    (void)take(q, k.fd, k.filter);
                }
                other.lock.unlock();
            }
            k = ThreadKept();
            return false;
        }

        // The join, under the lock. The registered records stand first on
        // the list, `Registered` at most. A record that finds fewer goes
        // first and is registered: by the registration its thread kept, or
        // by the one its blocking call adds; nothing is asked of another
        // thread's queue. One that finds them all goes last, unregistered,
        // and takes its kept registration out of its own queue, so that no
        // record behind the registered ones has the number in its queue and
        // a leaver may hand it one into a queue that holds none. The store
        // of the length is the publication: the look at the causes comes
        // after it. True when the record is registered
        bool join(PollSlot& s, int dir, ThreadWait& w) noexcept {
            s.lock.lock();
            ThreadWait* f = s.thread_first[dir];
            unsigned registered = 0;
            for (ThreadWait* r = f; r && r->head && registered < Registered; r = r->next) {
                ++registered;
            }
            if (registered < Registered) {
                w.prev = nullptr;
                w.next = f;
                if (f) {
                    f->prev = &w;
                } else {
                    s.thread_last[dir] = &w;
                }
                s.thread_first[dir] = &w;
                w.head = true;
            } else {
                w.prev = s.thread_last[dir];   // not null: the list holds the registered records
                w.next = nullptr;
                w.prev->next = &w;
                s.thread_last[dir] = &w;
                w.head = false;
                if (w.kept) {
                    (void)take(w.queue, w.fd, w.filter);
                    w.kept = false;
                }
            }
            w.listed = true;
            const bool head = w.head;
            s.threads[dir].store(s.threads[dir].load(std::memory_order_relaxed) + 1, std::memory_order_seq_cst);
            s.lock.unlock();
            return head;
        }

        // The leave, under the lock: the record off the list unless an
        // interrupt took it. When the new first record is not registered
        // (the registered ones stand first, so none is left on the list) it
        // is made registered: the handover, made only when the last
        // registered record leaves, by a registration in its queue or,
        // refused, by a trigger. True when the record left on its own, false
        // when an interrupt took it. After this no trigger is sent for the
        // record
        bool leave(PollSlot& s, int dir, ThreadWait& w, Hook hook) noexcept {
            s.lock.lock();
            if (w.listed) {
                if (w.prev) {
                    w.prev->next = w.next;
                } else {
                    s.thread_first[dir] = w.next;
                }
                if (w.next) {
                    w.next->prev = w.prev;
                } else {
                    s.thread_last[dir] = w.prev;
                }
                w.prev = w.next = nullptr;
                w.listed = false;
                s.threads[dir].store(s.threads[dir].load(std::memory_order_relaxed) - 1, std::memory_order_seq_cst);
                ThreadWait* f = s.thread_first[dir];
                if (f && !f->head) {
                    // listed under the lock: its thread holds the descriptor
                    // as this one does, and cannot leave meanwhile
                    f->head = true;
                    const bool refused = hook && hook(s, dir, ThreadWaitStep::handing);
                    if (!refused && give(*f)) {
                        f->given = true;
                    } else {
                        f->nudged = true;
                        trigger(f->queue);
                    }
                }
            }
            const bool own = !w.taken;
            s.lock.unlock();
            return own;
        }

        // Under the lock: what a user event woke the record for
        enum class Woken {
            nothing,
            taken,
            made_head
        };

        Woken look(PollSlot& s, ThreadWait& w) noexcept {
            s.lock.lock();
            const Woken r = w.taken ? Woken::taken : w.nudged ? Woken::made_head : Woken::nothing;
            s.lock.unlock();
            return r;
        }

        // One blocking call on the queue, parked (RULES 3.15a): the changes
        // and the events are plain memory of the caller's frame, above the
        // stack pointer the park publishes. An interrupted call is made again
        // with its changes (kqueue(2): adding an event again modifies it, no
        // duplicate is made)
        int block(int q, const struct kevent* change, int changes, struct kevent* out, int capacity) noexcept {
            int n = 0;
            sgcl::detail::parked([&] {
                do {
                    n = ::kevent(q, change, changes, out, capacity, nullptr);
                } while (n < 0 && errno == EINTR);
            });
            return n;
        }

        // After the leave: `sent` triggers were sent for the wait (taken,
        // nudged), all before the leave gave the lock up, and `users` user
        // events were retrieved. Two triggers before a retrieval are
        // retrieved once (EV_CLEAR), so one may still lie in the queue only
        // when fewer were retrieved: read once, without waiting
        void settle(PollSlot& s, int dir, int q, unsigned sent, unsigned users, Hook hook) noexcept {
            if (users >= sent) [[likely]] {
                return;
            }
            struct kevent out[2];
            int n = ::kevent(q, nullptr, 0, out, 2, &NoWait);
            for (int i = 0; i < n; ++i) {
                if (out[i].filter == EVFILT_USER && hook) [[unlikely]] {
                    (void)hook(s, dir, ThreadWaitStep::settled);
                }
            }
        }
    }

    int thread_queue(PollSlot& s, int dir) noexcept {
        int q = thread_queue_number;
        if (q != -2) [[likely]] {
            return q;
        }
        return thread_queue_make(s, dir);
    }

    int thread_wait(PollSlot& s, int dir, int fd, int q, bool (*changed)(const void*) noexcept, const void* what) noexcept {
        const Hook hook = poll_thread_test_hook.load(std::memory_order_relaxed);
        const short filter = dir ? EVFILT_WRITE : EVFILT_READ;
        ThreadWait w;
        w.queue = q;
        w.fd = fd;
        w.filter = filter;
        w.kept = kept_now(s, q, fd, filter);
        const bool kept = w.kept;
        bool head = join(s, dir, w);
        if (kept && !w.kept) {
            thread_kept = ThreadKept();   // taken out by the join, behind the registered records
        }
        if (hook) [[unlikely]] {
            (void)hook(s, dir, ThreadWaitStep::joined);
        }
        bool fired = false;     // the descriptor's event retrieved, or the registration refused
        unsigned users = 0;     // user events retrieved
        int error = 0;
        if (!changed(what)) {
            bool registered = head && w.kept;   // the number's filter in the queue: kept from an earlier wait, or added below
            for (;;) {
                struct kevent change;
                struct kevent out[2];   // the user event and one registration of the number at most
                int changes = 0;
                if (head && !registered) {
                    // by edges, as the reactor's own registration, and kept
                    // for the next wait: the filter is run at the
                    // registration (what came since the caller's try is
                    // reported now), a retrieval resets it, and what comes
                    // after the next try sets it again. A level registration
                    // kept would be reported for as long as the kernel calls
                    // the descriptor ready while its call answers EAGAIN (a
                    // pty's master with its terminal side closed)
                    EV_SET(&change, fd, filter, EV_ADD | EV_CLEAR, 0, 0, nullptr);
                    changes = 1;
                    registered = true;
                    thread_kept = {&s, fd, filter, s.generation()};
                }
                if (hook) [[unlikely]] {
                    (void)hook(s, dir, ThreadWaitStep::blocking);
                }
                const int n = block(q, changes ? &change : nullptr, changes, out, 2);
                if (n < 0) {
                    error = errno;   // the queue itself failed: what this call added taken out, nothing kept
                    if (changes) {
                        (void)take(q, fd, filter);
                        thread_kept = ThreadKept();
                    }
                    break;
                }
                bool user = false;
                for (int i = 0; i < n; ++i) {
                    if (out[i].filter == EVFILT_USER) {
                        user = true;
                    } else if (out[i].ident != uintptr_t(fd) || out[i].filter != filter) [[unlikely]] {
                        // a registration of another number or direction left
                        // in the queue: never (kept_now takes the kept one
                        // out, a leave's registration is the number's), and
                        // the wait goes on
                        if (hook) {
                            (void)hook(s, dir, ThreadWaitStep::stray);
                        }
                    } else {
                        if (out[i].flags & EV_ERROR) {
                            error = int(out[i].data);   // the registration refused: nothing was added (kqueue(2), EV_ERROR)
                            thread_kept = ThreadKept();
                        }
                        fired = true;
                    }
                }
                users += user ? 1 : 0;
                if (fired) {
                    if (hook) [[unlikely]] {
                        (void)hook(s, dir, ThreadWaitStep::fired);
                    }
                    break;
                }
                if (!user) {
                    continue;   // nothing retrieved: never, with no time limit
                }
                const Woken why = look(s, w);
                if (why == Woken::taken) {
                    if (hook) [[unlikely]] {
                        (void)hook(s, dir, ThreadWaitStep::taken);
                    }
                    break;
                }
                if (why == Woken::made_head && !head) {
                    head = true;   // nudged: the wait again, with the number's filter
                    if (hook) [[unlikely]] {
                        (void)hook(s, dir, ThreadWaitStep::made_head);
                    }
                    continue;
                }
                if (hook) [[unlikely]] {
                    (void)hook(s, dir, ThreadWaitStep::stray);   // a trigger outlives no wait, so never: the wait goes on
                }
            }
        }
        const bool own = leave(s, dir, w, hook);
        if (w.given) {
            // the registration a leaver made in this queue, by edges: the
            // thread's kept one from here on, as one its own call made. The
            // thread holds the descriptor, so the number's close, which
            // moves the generation, comes after this
            thread_kept = {&s, fd, filter, s.generation()};
        }
        settle(s, dir, q, (own ? 0u : 1u) + (w.nudged ? 1u : 0u), users, hook);
        return error;
    }
#endif

    void thread_wake_all(PollSlot& s, int dir) noexcept {
#if SGCL_REACTOR_KQUEUE
        const Hook hook = poll_thread_test_hook.load(std::memory_order_relaxed);
        s.lock.lock();
        for (ThreadWait* w = s.thread_first[dir]; w;) {
            ThreadWait* next = w->next;
            w->prev = w->next = nullptr;
            w->listed = false;
            w->taken = true;
            trigger(w->queue);   // under the lock: the waiter learns of the take at its leave, under it, and reads its queue for this trigger before it returns
            if (hook) [[unlikely]] {
                (void)hook(s, dir, ThreadWaitStep::triggered);
            }
            w = next;
        }
        s.thread_first[dir] = s.thread_last[dir] = nullptr;
        s.threads[dir].store(0, std::memory_order_seq_cst);
        s.lock.unlock();
#else
        (void)s;
        (void)dir;
#endif
    }
}

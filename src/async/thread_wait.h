//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// A plain thread's wait for a descriptor in a kernel queue of its own
// (DESIGN 1443, 1452), on kqueue. Private to the compiled library: the
// bodies in src/async/thread_wait.cpp, the caller io's descriptor
// (src/io/detail/descriptor.cpp: Descriptor::wait), the interrupt's take the
// reactor's (src/async/reactor.cpp: PollSlot::interrupt).
//
// The thread takes nothing of the slot's word and the number is not
// registered with the reactor's queue for it. It joins the slot's list of
// the direction's threads (under the slot's lock), holds the descriptor for
// the whole wait (the caller's), and blocks in kevent on its own queue, made
// at its first wait (kqueue and one user event) and closed at its end. Two
// records of a list at most, its first ones (the registered records), have
// the number's filter in their threads' queues, by edges; the others sleep
// on their user events alone. A thread that joins and finds fewer than two
// registered goes first and is registered: by the registration it kept
// from its last wait, with no system call, or by the one its blocking call
// adds. A thread that finds two goes last and takes its kept registration
// out of its own queue. An edge sets the filter in both registered queues:
// the thread that waits is woken, and when both wait, the second is
// returned to only if the data is still there when it looks (kqueue(2):
// the filter is run again at the retrieval). So a registered thread that
// leaves while the other registered one is still listed hands nothing on,
// whether it comes back or not: a reader that reads and waits again costs
// one kernel wait a round and no call more, and finds its place free when
// it comes back. Only the last registered thread that leaves makes the next
// record registered (the handover): it adds the number's filter, by edges,
// in that thread's queue itself, under the lock (the kernel wakes that
// thread only when the descriptor is ready); a registration the kernel
// refuses is replaced by a trigger of that thread's user event, and that
// thread registers the number itself (the nudge). The thread handed a
// registration keeps it as its own from the end of that wait; no
// registration is ever taken out of another thread's queue.
//
// A registered thread keeps its registration in its queue after its wait,
// for its next wait on the same number, direction and life of the number:
// a reader of one descriptor in a loop makes one kevent call a wait. The
// thread remembers its one kept registration (thread-local: the slot, the
// number, the filter, the slot's generation it was made in). It is taken
// out by the number's close (kqueue(2): "Calling close() on a file
// descriptor will remove any kevents that reference the descriptor"; the
// generation, which the close moves before its ::close, tells the thread);
// by the thread, under its own hold of the descriptor, when it joins behind
// two registered records or waits for the other direction; by the thread,
// under the old number's slot lock while its generation is still the
// registration's, when it waits for another number; and by the queue's
// close at the thread's end. A thread away with a kept registration costs
// the kernel a mark an edge and wakes nobody. Only a number the library
// owns waits so: its every close goes through the slot (Reactor::release,
// PollSlot::clear).
//
// Close, deadline and stop end the wait through the slot's interrupt
// (thread_wake_all): the cause is stored first, then the list's length is
// read; the waiter stores the length at its join, then looks at the
// causes; all sequentially consistent, so one of them sees the other. Every
// trigger of a thread's user event is sent under the slot's lock to a record
// on the list; the waiter learns of it under the same lock at its leave, and
// reads its queue once without waiting for a trigger it did not take yet,
// so none outlives its wait. What of the system the design leans on, and
// where it is stated: DESIGN 1443, 1452; its model of the interleavings:
// tests/net/poll_thread_model.py.

#include <sgcl/async/reactor.h>

namespace sgcl::inline v1::async::detail {
    // One wait of a plain thread, on the waiter's stack: plain memory, no
    // tracked word. On the slot's list of its direction from its join to its
    // leave, or to the interrupt that takes it off; while listed every field
    // but `queue`, `fd` and `filter` (written before the join, read by the
    // one that hands it a registration or triggers it, under the lock) is
    // read and written under the slot's lock alone
    struct ThreadWait {
        ThreadWait* prev = nullptr;
        ThreadWait* next = nullptr;
        int queue = -1;        // the waiting thread's kernel queue
        int fd = -1;           // the number waited for, and its filter: what a leaver registers in `queue`
        short filter = 0;
        bool listed = false;   // on the slot's list
        bool head = false;     // registered, one of the list's first two at most: has the number's filter in its queue, or is on its way to it (joined, nudged)
        bool taken = false;    // taken off the list by an interrupt: its user event triggered
        bool kept = false;     // at the join: the thread's queue holds its kept registration of this number, filter and life
        bool given = false;    // registered by a leave that added the number in `queue`, by edges: the thread's kept registration from the end of this wait
        bool nudged = false;   // registered by a leave that triggered its user event: it registers the number itself
    };

    // The slot's interrupt of the direction's threads: the list taken whole,
    // each thread's user event triggered under the lock (one system call a
    // thread). Called after the cause's store, when the list's length read
    // sequentially consistent is not 0; on a system without the thread
    // queues the list is always empty
    void thread_wake_all(PollSlot& s, int dir) noexcept;

#if SGCL_REACTOR_KQUEUE
    // The calling thread's kernel queue, made with its user event at the
    // thread's first call and closed at the thread's end; -1 when none could
    // be made (kqueue() refused: the descriptors exhausted), for the rest of
    // the thread's life: its waits go the slot's way
    int thread_queue(PollSlot& s, int dir) noexcept;

    // The wait of a thread whose queue is `queue`, for the number `fd` of
    // slot `s`, after the caller's try answered EAGAIN, the caller holding
    // the descriptor (so that no ::close of the number runs under a call that
    // names it). `changed(what)` is the caller's look at the causes, made
    // after the join. Ends when the descriptor's filter reports, when an
    // interrupt takes the record, or at once when the look sees a cause; the
    // record is off the list, no trigger of it left in the queue and no
    // registration of the number but the kept one. 0, or the errno of a
    // registration the kernel refused (or of the queue itself)
    int thread_wait(PollSlot& s, int dir, int fd, int queue, bool (*changed)(const void*) noexcept, const void* what) noexcept;
#endif
}

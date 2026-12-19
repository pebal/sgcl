//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>   // SGCL_REACTOR_IN_WORKERS

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park_lock.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/event.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/tracked_ptr.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

// SGCL_REACTOR_FORCE_EPOLL: the epoll branch compiled on another system,
// for a syntax check of it against a stub <sys/epoll.h> (never a build
// that runs)
#if (defined(__APPLE__) || defined(__FreeBSD__)) && !defined(SGCL_REACTOR_FORCE_EPOLL)
#include <sys/event.h>
#include <sys/time.h>
#include <unistd.h>
#define SGCL_REACTOR_KQUEUE 1
#define SGCL_REACTOR_EPOLL 0
#elif defined(__linux__) || defined(SGCL_REACTOR_FORCE_EPOLL)
#include <poll.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/wait.h>
#include <unistd.h>
#define SGCL_REACTOR_KQUEUE 0
#define SGCL_REACTOR_EPOLL 1
#else
#define SGCL_REACTOR_KQUEUE 0
#define SGCL_REACTOR_EPOLL 0
#endif

// The workers read the queue themselves (scheduler.h: SGCL_REACTOR_IN_WORKERS,
// PollSeat): kqueue only for now; epoll's thread works as it did
#if SGCL_REACTOR_KQUEUE && SGCL_REACTOR_IN_WORKERS
#define SGCL_REACTOR_WORKERS_POLL 1
#else
#define SGCL_REACTOR_WORKERS_POLL 0
#endif

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // The reactor: the readiness of file descriptors. Two ways in.
    //
    // The descriptors of the io and net modules (io::detail::Descriptor)
    // are registered with the kernel once, at their first wait, edge-
    // triggered (kqueue's EV_CLEAR, epoll's EPOLLET), and stay so until
    // they are closed: a wait is no system call and takes no lock. Each
    // descriptor number has a slot here (PollSlot) with one word per
    // direction, the state of the waits on it, which the waiting task and
    // the reactor's thread change with compare-exchanges; Go's pollDesc
    // with its rg and wg, in this library's terms. A read that would block
    // tries the call, then parks on the word; an edge that comes between
    // the try and the park is kept on the word (Ready) and the park takes
    // it instead of sleeping, and the call is tried again. A plain thread
    // (not a task) waiting for a descriptor the library owns blocks instead
    // in a kernel queue of its own, on kqueue: the kernel wakes it for the
    // readiness, not the reactor's thread (PollSlot, its thread lists).
    //
    // `readable(fd)` and `writable(fd)`, for any other descriptor: an
    // event set when fd can be read (or written) without blocking, or
    // when the wait is ended with nothing (cancel_waits); a one-shot
    // registration each (kqueue's EV_ONESHOT), under a lock. Under the
    // event a channel of signals, which gets a signal for the readiness
    // and is closed at the wake. A task writes `co_await readable(fd)` and
    // holds no thread until the data comes, a thread `readable(fd).wait()`;
    // a select bounds it (`readable(fd).on_set(f), timeout(1s, g)`), a
    // stop token cancels it. A wait woken by the event tries its call
    // again, and waits again when it would block. The two ways do not mix
    // on one descriptor number: the kernel keeps one entry per number and
    // filter, and the second registration would take the first's.
    // `exited(pid)` is the same for the end of a process.
    //
    // Under both one thread on the kernel's queue (kqueue here, epoll on
    // Linux, IOCP to come), asleep in the kernel until something is ready.
    // With kqueue the workers read the queue themselves (scheduler.h:
    // PollSeat): a worker with nothing to run waits in the queue, and runs
    // the first task an event makes ready on its own stack, with no wake of
    // another thread for it; the reactor's thread reads it only while every
    // worker is busy (and while no worker runs: a program of threads), and
    // sleeps otherwise.
    namespace detail {
        class Reactor;
        SGCL_API Reactor& reactor_instance();

        // One wait of the one-shot way: the channel to signal, held through
        // the object that holds it. The wait keeps itself (RULES 3.4, the
        // shared form): `self` is set to it before it enters the reactor's
        // table, which names it by its address, and cleared by whoever takes
        // it out of the table, once its channel is closed (Reactor::_end, a
        // wait given up dropped by _join), after which the collector takes
        // it. The table's lock is one a destructor of the sweep takes
        // (~WatchSource through cancel_waits), so nothing under it may take
        // a root's cell (a block of cells is a managed allocation): the cell
        // is taken when the wait is made, before the lock, and the table
        // moves addresses alone (DESIGN 1233)
        struct IoWait {
            tracked_ptr<void> keep;
            ChannelState<void>* ch = nullptr;   // a raw word read by the reactor's thread, its object kept by `keep` in this IoWait for as long as the wait is (RULES 3.5)
            root_ptr<IoWait> self;              // this wait, from its registration to its end
        };

        // One registration with the kernel of the one-shot way: the waits on
        // one descriptor in one direction, signalled together by its first
        // readiness. The kernel keeps one entry per descriptor and filter
        // (a second EV_ADD for the pair replaces the first entry's udata
        // rather than adding one), so two waits on one descriptor share the
        // registration here, or the first would never be signalled. The
        // kernel's udata is the registration's number, never a pointer: an
        // event may come for a registration already gone (cancelled while
        // the descriptor stays open, or taken from the kernel in one batch
        // with others just before a cancel), and a number that names
        // nothing any more is dropped without anything being read through
        // it.
        struct IoNode {
            uint64_t number = 0;
            std::vector<IoWait*> waits;   // each kept by its own root (IoWait::self) while it is here (RULES 3.5)
            size_t sweep_at = 8;   // the count of waits at which the given-up ones are dropped
        };

        // A wait on a registered descriptor that is not a coroutine in its
        // slot's own record: a thread that has no kernel queue of its own,
        // or waits for a number the library does not own (woken through
        // its word; ThreadWait for the others), a channel
        // (closed at the wake, with a signal before it for readiness: a case
        // of a select), or a coroutine behind another waiter in the same
        // direction (on the overflow list). A managed object: a thread holds
        // its own on its stack while it waits, the slot's roots hold the
        // rest.
        struct PollWaiter {
            tracked_ptr<FrameWord> frame;          // a coroutine's frame, else null
            tracked_ptr<void> keep;                // what holds the channel
            ChannelState<void>* ch = nullptr;           // a channel's, else null: a raw word read by the reactor's thread, its object kept by `keep` in this PollWaiter (RULES 3.5)
            tracked_ptr<PollWaiter> next;          // the overflow list's link
            std::atomic<uint32_t> signal = {0};    // a thread's: 1 once woken
        };

        // The slots come in chunks of 1024 descriptor numbers, made on the
        // first wait on a number of the chunk and kept for the process: the
        // kernel's udata names a slot by its number and generation, and an
        // event taken from the kernel just before a close may be handled
        // after it, so a slot's memory is never given back; a stale event
        // finds another generation there and is dropped. The generation is
        // in the direction's word itself (PollSlot::state), so the event's
        // look at it and its step are one compare-exchange: a close that
        // lands between the event's take from the queue and its step moves
        // the word, and the step fails, never landing on the next
        // descriptor with the number.
        inline constexpr unsigned PollChunkBits = 10;
        inline constexpr unsigned PollChunkSize = 1u << PollChunkBits;
        inline constexpr unsigned PollChunkCount = 4096;   // descriptor numbers below 4M

        // The first number past the table: PollChunkSize * PollChunkCount,
        // lowered only by a test, which has no way to open a descriptor
        // with a number that high (tests/net/poll.cpp)
        SGCL_API extern constinit std::atomic<unsigned> poll_number_limit;

        // Called by PollSlot::push before it links the waiter, when set: a
        // test's way to put a close between a waiter's claim, which found
        // the direction held, and its push (tests/net/poll.cpp)
        SGCL_API extern constinit std::atomic<void (*)(int)> poll_push_test_hook;

        // Called by PollSlot::fire (an event's step) before it looks at the
        // word, when set: a test's way to put a close between an event's
        // take from the queue and its step (tests/net/poll.cpp)
        struct PollSlot;
        SGCL_API extern constinit std::atomic<void (*)(PollSlot&, int)> poll_fire_test_hook;

        // Called by a waiter right after its publication, before its look
        // at the causes (`after` false), and once more after the look
        // (`after` true, `taken` whether it took a park back), when set: a
        // test's way to put a wake and another park between a waiter's
        // publication and its look (tests/net/poll.cpp)
        SGCL_API extern constinit std::atomic<void (*)(PollSlot&, int, bool, bool)> poll_look_test_hook;

        // Called by Reactor::arm right before the kernel's registration of
        // a number, with the number, when set: a test's way to put a close
        // between a wait's look at its descriptor and the registration
        // (tests/net/poll.cpp)
        SGCL_API extern constinit std::atomic<void (*)(int)> poll_arm_test_hook;

        // One wait of a plain thread blocked in a kernel queue of its own
        // (src/async/thread_wait.h): a record on the waiter's stack, plain
        // memory, on its slot's list of the direction while it waits
        struct ThreadWait;

        // The steps of a plain thread's wait in its own kernel queue at
        // which a test's hook is called (poll_thread_test_hook); the ones
        // marked so are called under the slot's lock, where the hook takes
        // no lock and allocates nothing managed
        enum class ThreadWaitStep {
            queue,       // before the thread's queue is made, at its first wait: true refuses it (the wait goes the slot's way, as when kqueue() fails)
            joined,      // the record on the list, before the look at the causes
            blocking,    // right before the call that blocks (and registers the number in the thread's queue, when it does)
            fired,       // the call returned the descriptor's event (or a refused registration): before the leave
            taken,       // the user event: the record taken off the list by an interrupt; before the leave
            made_head,   // the user event: the record made registered by a nudge, its wait made again with the number
            stray,       // a user event naming nothing of the wait, or an event of another number or direction (never: the wait goes on)
            handing,     // under the lock: the last registered record left, the list's first about to be made registered by a registration in its queue; true refuses it, as the kernel may (it is nudged)
            triggered,   // under the lock: a listed thread's user event triggered by an interrupt
            settled      // after the leave: a trigger of the wait read from the queue
        };

        // Called at the steps above, when set: a test's way to count a
        // thread's wakes and to put a close, a deadline or a stop between its
        // steps (tests/net/poll_thread.cpp). Its answer is read at `queue` and
        // `handing` alone
        SGCL_API extern constinit std::atomic<bool (*)(PollSlot&, int, ThreadWaitStep)> poll_thread_test_hook;

        // The edges' count a thread read before its last try, with the
        // number's generation (PollSlot::reset, by the descriptor's
        // prepare), for the wait that follows the try on the same thread
        // with no suspension between: the wait takes it (and clears it)
        // when it names its slot and direction. A try that read or wrote
        // what it asked for is followed by no wait, and its mark stays on
        // the thread: a later wait there that made no prepare of its own
        // takes it, and counts it only under the generation it was read in
        // (PollSlot::counted_since), never for another descriptor's life
        // on the number short of 2^31 closes of it (the generation's
        // width; past them at most one ready for nothing, a try of the
        // call more)
        struct PollEdgeMark {
            PollSlot* slot = nullptr;
            int dir = 0;
            uint64_t edge = 0;
        };
        SGCL_API extern constinit thread_local PollEdgeMark poll_edge_mark;

        // The tracked words of a chunk's slots, in one managed object that
        // the chunk roots (the slots themselves are plain memory, which
        // holds no tracked word): the coroutine parked in a slot, the
        // waiter record of a thread or channel parked there, and the head
        // of the overflow list, per direction. A parked coroutine's frame
        // lives while it waits, as it did on the channel of a one-shot
        // registration: a detached task reading a connection nobody else
        // references is not collected under its read.
        struct PollRoots {
            tracked_ptr<FrameWord> frame[PollChunkSize][2];
            tracked_ptr<PollWaiter> waiter[PollChunkSize][2];
            tracked_ptr<PollWaiter> overflow[PollChunkSize][2];
        };

        // A coroutine made ready: gathered into the reactor's batch, or
        // enqueued at once by a waker that has none
        SGCL_INLINE_HOT void poll_wake(tracked_ptr<FrameWord> frame, WakeBatch* batch) {
            if (batch) {
                batch->add(std::move(frame));
            } else {
                enqueue(std::move(frame), true);
            }
        }

        // A waiter record woken: a coroutine made ready, a channel closed
        // (with the ready bit when ready: the library tells a readiness
        // apart from a wait ended with nothing, and the event is set by the
        // close alone, so that a wait woken by it finds it set), a
        // thread's word set
        SGCL_API void poll_wake(PollWaiter& w, bool ready, WakeBatch* batch);

        // The waits on one descriptor number, a word per direction (Read 0,
        // Write 1), the bits of which say:
        //
        //   Ready     an edge came and no waiter has taken it yet
        //   Claim     one waiter holds the direction: its record (the
        //             frame, or the waiter) is being filled, or is parked,
        //             or is being read by the one waking it
        //   Parked    the record is published: a waker may take it
        //   Overflow  waiters behind the one that holds the direction are
        //             on the overflow list (under the slot's lock)
        //
        // A waiter, after its call answered EAGAIN: claim() takes Ready if
        // it is there (the call is tried again, no sleep), else takes Claim;
        // it fills the record and publish() sets Parked, unless Ready came
        // meanwhile, which publish takes, giving up the claim (the call is
        // tried again). The reactor's event (fire) takes Parked and wakes
        // the record; with a claim not yet parked it sets Ready, which the
        // publish then sees; with nobody there it sets Ready for the next
        // wait; with waiters behind and nobody ahead (Overflow alone, which
        // a push that found the direction free also leaves) it wakes them
        // and sets Ready as well, for a waiter between its try and its
        // claim, whose try came before the edge. So an edge is never lost
        // between the try and the park of the waiter that holds the
        // direction, and no lock is taken by either side. With several
        // waiters in a direction, another may take the edge (its wake, or
        // the Ready) while one is between its try and its claim: each event
        // is counted in the word, the waiter read the count before its try
        // (prepare), and its claim or push finds it moved and answers
        // ready, so it tries its call again rather than sleep on what the
        // edge brought (a waiter whose caller did not prepare has no count
        // and is not told).
        //
        // The one that takes Parked reads the record and clears it while
        // Claim still holds the direction, then gives up Claim (and takes
        // Overflow) with one exchange: a waiter that claims next writes a
        // record nobody reads any more.
        //
        // One waiter per direction parks in the record; a second (tasks
        // accepting on one listener, reading one pipe) goes on the overflow
        // list, and is woken whenever the one ahead gives up the direction,
        // however (a wake, a readiness at its publish, its own taking back):
        // it then tries its call again. A waiter behind never takes Ready
        // and never parks when the direction was free or Ready was there as
        // it pushed: its try may have come before an edge the one ahead was
        // woken for. The list is Go's fdMutex queue in effect, where Go
        // lets one waiter per direction in and makes the others wait on the
        // mutex.
        //
        // A close, a deadline, a stop of the reactor wake the waiters
        // without readiness (interrupt): each sets its cause first, and the
        // waiter looks at the causes after its publication; both are
        // sequentially consistent, so either the interrupter sees the
        // waiter parked, or the waiter sees the cause and takes itself back
        // (take_back, remove).
        //
        // A plain thread waiting for a descriptor the library owns takes
        // nothing of the word, and its number is not registered with the
        // reactor's queue for it: the thread joins a list of the direction's
        // threads (thread_first, thread_last, under the lock) and blocks in
        // a kernel queue of its own (src/async/thread_wait.h), where the
        // kernel wakes it for the readiness. The list's first two at most
        // have the number registered in their queues; the others sleep on
        // their queues' user events until the last registered one leaves and
        // hands the registration to the first of them. `threads`, the list's
        // length, is the publication: stored under the lock, read without it
        // by an interrupt's first look, sequentially consistent on both
        // sides, against the waiter's look at the causes after its join. An
        // interrupt takes the whole list and triggers each thread's user
        // event under the lock.
        //
        // The look takes back the waiter's own park and no other. A waiter
        // delayed between its publication and its look (a worker preempted
        // under load) may find its park gone, taken by a wake, and the
        // direction parked again, by another waiter or by its own coroutine
        // resumed on another worker and come round to its next wait: that
        // park is not its to take. So a publication gives the waiter a
        // token, the word's count and generation as the publication left
        // them, and take_back takes Parked only while the word still
        // carries the token; every wake of a parked record (fire, interrupt)
        // steps the count, so a park consumed and made again never matches.
        // Without it a waiter took back the later park (its waiter lost its
        // wake) and went on as if its own wait had ended, while its
        // coroutine had run on, or to its end and been destroyed, on
        // another worker: a destroyed frame resumed (DESIGN 776).
        struct alignas(config::cache_line_size) PollSlot {
            static constexpr uint64_t Ready = 1;
            static constexpr uint64_t Claim = 2;
            static constexpr uint64_t Parked = 4;
            static constexpr uint64_t Overflow = 8;
            static constexpr uint64_t Flags = 15;                 // the bits above
            static constexpr uint64_t EdgeOne = 16;               // the wakes' count, bits 4..31: one more per event (fire) and per parked record woken without one (interrupt)
            static constexpr uint64_t EdgeMask = 0xfffffff0;
            static constexpr unsigned GenShift = 32;              // the generation, bits 32..62 (the udata's 31)
            static constexpr uint32_t GenMask = 0x7fffffff;
            static constexpr uint64_t NoEdge = ~uint64_t(0);      // a waiter with no count from before its try (no prepare)

            enum class Claimed {
                ready,   // Ready taken: the call is tried again
                ours,    // the record is this waiter's to fill
                busy     // another waiter holds the direction: the overflow list
            };

            // Per direction: the bits above; the count of the kernel's
            // events (fire), which a waiter read before its try (prepare:
            // reset) compares at its claim and push, so that an edge that
            // came after its try is never lost to it when another waiter
            // took it (the wake, the Ready); and the number's generation,
            // moved by every close of an owned descriptor with this number
            // (clear), the same in both words: an event would have to wait
            // out 2^31 closes of its number to be taken for a later
            // descriptor's.
            std::atomic<uint64_t> state[2] = {{0}, {0}};
            sgcl::detail::ParkLock lock;           // the overflow lists' and the thread lists' (_lock), and the generation's move (clear)
            std::atomic<uint64_t> armed = {0};     // the reactor's incarnation << 2, and a bit per direction registered in it
            PollRoots* roots = nullptr;            // rooted by the chunk
            unsigned index = 0;
            std::atomic<uint32_t> threads[2] = {{0}, {0}};       // the thread lists' lengths: stored under the lock, read without it by an interrupt (seq_cst)
            ThreadWait* thread_first[2] = {nullptr, nullptr};    // the thread lists, first to last, under the lock: records on the waiting threads' stacks, each listed only inside its thread's wait (plain memory, no tracked word)
            ThreadWait* thread_last[2] = {nullptr, nullptr};

            // The generation now (registrations carry it in their udata)
            SGCL_INLINE_HOT uint32_t generation() const noexcept {
                return uint32_t(state[0].load(std::memory_order_acquire) >> GenShift) & GenMask;
            }

            SGCL_INLINE_HOT tracked_ptr<FrameWord>& frame(int dir) noexcept {
                return roots->frame[index][dir];
            }

            SGCL_INLINE_HOT tracked_ptr<PollWaiter>& waiter(int dir) noexcept {
                return roots->waiter[index][dir];
            }

            SGCL_INLINE_HOT tracked_ptr<PollWaiter>& overflow(int dir) noexcept {
                return roots->overflow[index][dir];
            }

            // Before a call's try: a Ready left by an edge that came while
            // nobody waited is dropped, since the try sees what the edge
            // brought (Go's pollReset, in prepareRead); an edge after the
            // try sets it again. Without it a wait after the try's EAGAIN
            // took the stale Ready and made one more call for nothing (a
            // stream 4 per cent slower, measured). Left when a waiter holds
            // the direction: the Ready is its publication's. Returns the
            // edges' count the try comes after, with the generation it was
            // read in (claim, push: counted_since).
            SGCL_API uint64_t reset(int dir) noexcept;

            // Whether the word `s` counts an event since the mark `edge`
            // (reset's count and generation): the counts differ under the
            // same generation. A mark of another generation is no mark: it
            // was read in an earlier descriptor's life on the number (a
            // try that needed no wait left it on its thread, and the
            // number was closed and given again since), whose count says
            // nothing of this life's events; nor is NoEdge, whose top bit
            // no word carries
            SGCL_INLINE_HOT static bool counted_since(uint64_t s, uint64_t edge) noexcept {
                return ((s ^ edge) >> GenShift) == 0 && ((s ^ edge) & EdgeMask) != 0;
            }

            // A waiter comes: Ready taken, or the direction claimed, or
            // held by another. Acquire on the claim: the record was
            // cleared by the last one to read it before it gave up Claim
            // with release, and this waiter's writes come after that.
            // `edge`: the count read before the waiter's try (reset); an
            // event counted since (counted_since) came after the try, and another waiter
            // may have taken it (woken by it, or the Ready): answered
            // ready, the word left as it is (the call is tried again)
            SGCL_API Claimed claim(int dir, uint64_t edge = NoEdge) noexcept;

            // The record filled, published: true when parked (a wake will
            // come), false when Ready came while it was filled, taken here
            // with the claim given up and the waiters behind woken (the
            // call is tried again). Sequentially consistent: the store of
            // Parked releases the record to the waker, and orders the
            // waiter's look at the causes after it (interrupt). `token`:
            // the word's count and generation as the publication left
            // them, which the waiter gives its take_back
            SGCL_API bool publish(int dir, uint64_t& token);

            // A parked waiter taken back by itself (its look after the
            // publication found a cause): true when no wake will come,
            // false when a waker has taken it and the wake is on its way.
            // Only the waiter's own park, the one `token` names (publish):
            // a word that carries another count or generation says the park
            // was taken by a wake (which stepped the count) or the number
            // closed (clear), and whatever is parked there now is another
            // waiter's (or this coroutine's next wait, made on another
            // worker), left as it is
            SGCL_API bool take_back(int dir, uint64_t token);

            // The same for a noexcept caller (io's end of a wait made beside
            // a select, Descriptor::_take_back): the waiters behind, woken to
            // try again, woken quietly (QuietWakes, taken only when they are
            // there), so that a start of the workers that fails queues their
            // tasks for the next start and throws nothing (DESIGN 1151)
            SGCL_API bool take_back_quietly(int dir, uint64_t token) noexcept;

            // A waiter behind the one that holds the direction: on the
            // overflow list, true when it waits there; false when it should
            // try its call again instead (the direction free, or Ready not
            // taken yet), and it is not on the list. On false the waiter
            // looks at the causes first, as one woken from the list does: a
            // close that woke the one ahead freed the direction, and its
            // answer is closed, not another try. A level waiter (the
            // one-shot way on epoll, which looks at the level itself after
            // the push) always stays.
            // An event counted since `edge` (claim) is the same: not listed,
            // the call tried again.
            SGCL_API bool push(int dir, const tracked_ptr<PollWaiter>& w, bool level = false, uint64_t edge = NoEdge) noexcept;

            // A waiter of the overflow list taken off by itself: true when
            // it was still there (no wake will come)
            SGCL_API bool remove(int dir, PollWaiter* w) noexcept;

            // The kernel's event for the direction, on the thread that took
            // it from the queue (the reactor's, or a worker's: two events
            // of one descriptor may be handled at once by two threads, and
            // the second then finds the first's taker between its steps,
            // Claim without Parked, and leaves Ready: one try of the call
            // more, which an edge-triggered wait allows). `gen` is the
            // event's generation: the word is changed only while it is
            // still the word's (the look and the step one compare-exchange),
            // so an event of a descriptor closed meanwhile does nothing.
            SGCL_API void fire(int dir, uint32_t gen, WakeBatch* batch);

            // The same for the generation now: a readiness the library makes
            // itself (a registration the kernel refused)
            SGCL_API void fire(int dir, WakeBatch* batch);

            // The waiters of the direction woken without readiness, their
            // cause set before this (a close, a deadline, the reactor's
            // stop). A waiter between its claim and its publication is
            // left: it looks at the causes after its publication. A parked
            // record woken steps the count, as fire does: the woken
            // waiter's token no longer matches (take_back). The plain
            // threads of the direction's list first (their wakes throw
            // nothing): the list taken whole and each thread's user event
            // triggered under the lock, one system call a thread.
            SGCL_API void interrupt(int dir);

            // The same for a noexcept caller (a descriptor's close, a
            // deadline's change): its wakes quiet (QuietWakes), so that a
            // start of the workers that fails queues the tasks for their
            // next start and throws nothing (DESIGN 1119); the quiet scope
            // only when a waiter is there
            SGCL_API void interrupt_quietly(int dir) noexcept;

            // The number given back to the kernel (an owned descriptor's
            // close, before the ::close): a new generation in both words, so
            // that the kernel's events still on their way for the old one
            // are dropped, even one between its take and its step (fire);
            // nothing registered, so that the next descriptor with the
            // number registers again; no readiness kept. No waiter is there
            // (the close is made by the last operation), and one close of a
            // number at a time: the number is the kernel's to give again
            // only after it. Under the lock: a thread that takes its kept
            // registration of the number out of its own queue does so under
            // the lock while the generation is the one it was made in
            // (src/async/thread_wait.cpp), so its call naming the number comes
            // before this, and before the ::close that follows it
            SGCL_INLINE_HOT void clear() noexcept {
                lock.lock();
                uint64_t g = uint64_t((uint32_t(state[0].load(std::memory_order_relaxed) >> GenShift) + 1) & GenMask) << GenShift;
                armed.store(0, std::memory_order_release);
                state[0].store(g, std::memory_order_release);
                state[1].store(g, std::memory_order_release);
                lock.unlock();
            }

        private:
            SGCL_INLINE_HOT void _clear_record(int dir) noexcept {
                if (frame(dir)) {
                    frame(dir) = nullptr;
                }
                if (waiter(dir)) {
                    waiter(dir) = nullptr;
                }
            }

            // Parked taken by this waker (Claim still set): the record
            // read and cleared, Claim given up (and Overflow taken, the
            // waiters behind woken to try again), then the parked one woken
            SGCL_API void _wake_parked(int dir, bool ready, WakeBatch* batch);

            // The overflow list taken whole and every waiter on it woken
            SGCL_API void _wake_overflow(int dir, bool ready, WakeBatch* batch);

            // take_back's step without its wake: false when the park is not
            // the token's; true when taken back and the claim given up, with
            // `behind` set when the waiters behind are to be woken
            SGCL_API bool _untake(int dir, uint64_t token, bool& behind) noexcept;

            // The library's lock of a short hold (core/detail/park_lock.h):
            // held for a link, an unlink or the take of the whole list,
            // taken only by the waiters behind another (push, remove) and
            // by the ones waking them (_wake_overflow); by a plain thread's
            // join and leave of its list, and an interrupt's take of it,
            // each with a system call or one a listed thread under it (a
            // registration handed on, one taken out of the joiner's own
            // queue, a trigger); and by a
            // close's move of the generation (clear), which a destructor the
            // collector runs makes too: nothing under the lock makes a
            // managed object or waits for one. A taker that finds
            // it held spins a bounded while, then parks until the release:
            // more waiters in one direction than cores, a holder taken off
            // its processor among them, cost each waiter that spin and no
            // more. The compare-exchange loop it replaced only paused: in
            // the optimized build a wait of 1.4 to 7.8 ms behind a hold of a
            // few stores, under the thread sanitizer a holder's release kept
            // waiting by the spinners for minutes (DESIGN 1123, 1430, 1431)
            SGCL_INLINE_HOT void _lock() noexcept {
                lock.lock();
            }

            SGCL_INLINE_HOT void _unlock() noexcept {
                lock.unlock();
            }
        };
        static_assert(sizeof(PollSlot) == config::cache_line_size, "a slot is one line: the thread lists' fields fit beside the words");

        // A chunk of slots, plain memory, never given back; the roots of
        // its tracked words beside it
        struct PollChunk {
            SGCL_API PollChunk() noexcept;

            PollSlot slots[PollChunkSize];
            root_ptr<PollRoots> roots;
        };

        class Reactor {
        public:
            SGCL_API Reactor();

            // The chunks are kept (PollChunk): a descriptor destroyed by the
            // collector at the end of the program may still look at its slot
            SGCL_API ~Reactor();

            // A one-shot registration: the channel signalled and closed when fd is ready
            SGCL_API void watch(int fd, bool write, const tracked_ptr<void>& keep, ChannelState<void>* ch);

            // The same for the exit of a process: the channel signalled
            // when the process with this id has ended (its status still
            // to be collected with waitpid); at once when it has ended
            // already, or never existed (the registration fails with
            // ESRCH). What Go 1.23 does with a pidfd on Linux, done here
            // with kqueue's EVFILT_PROC.
            SGCL_API void watch_exit(int pid, const tracked_ptr<void>& keep, ChannelState<void>* ch);

            // The same for a change of the file or directory fd names, as
            // kqueue's EVFILT_VNODE reports it (`notes` its NOTE_ bits): the
            // channel signalled at the first change after the registration.
            // kqueue only (io::detail::watch_unlisted's second wake on macOS,
            // DESIGN 1051); elsewhere the wait ends with nothing at once.
            // cancel_waits(fd) ends it, as it ends a read's
            SGCL_API void watch_vnode(int fd, unsigned notes, const tracked_ptr<void>& keep, ChannelState<void>* ch);

            // The waits on fd ended with nothing, before it is
            // closed: the kernel drops the registration of a closed
            // descriptor silently, and a node left here would take the
            // waits of the next descriptor with the same number (a pipe
            // closed by a wait_delay, its number reused by the next pipe).
            // The kernel's entry is left to the close: an event it gives
            // meanwhile carries a number that names nothing and is dropped.
            SGCL_API void cancel(int fd);

            // The slot of a descriptor number, its chunk made on the first
            // call; null for a number past the table (a wait on it fails:
            // io::errc::unsupported)
            SGCL_API PollSlot* slot(int fd) noexcept;

            // The slot if its chunk is made, else null
            SGCL_INLINE_HOT PollSlot* find(int fd) const noexcept {
                if (fd < 0 || unsigned(fd) >= PollChunkSize * PollChunkCount) {
                    return nullptr;
                }
                PollChunk* c = _chunks[unsigned(fd) >> PollChunkBits].load(std::memory_order_acquire);
                return c ? &c->slots[unsigned(fd) & (PollChunkSize - 1)] : nullptr;
            }

            // The queue's incarnation, the queue and its thread started when
            // there are none (0: none could be made, or a stop is being
            // joined). Every start is a new incarnation: a registration
            // made in an older one is made again (arm), and a wait parked
            // in an older one ended by the stop sees the number moved.
            SGCL_INLINE_HOT uint64_t running() {
                uint64_t inc = _live.load(std::memory_order_acquire);
                if (inc) [[likely]] {
                    return inc;
                }
                return _running_slow();
            }

            // The incarnation now, 0 when stopped: a waiter's look after its
            // publication (sequentially consistent, with the store of the
            // stop before its sweep)
            SGCL_INLINE_HOT uint64_t live() const noexcept {
                return _live.load(std::memory_order_seq_cst);
            }

            // The descriptor registered for the direction in this
            // incarnation: once, by the first waiter that finds it not, and
            // never again until the number is closed or the reactor
            // restarted. 0, or the errno of a registration the kernel
            // refuses (a descriptor it cannot watch, one closed under the
            // wait), which the wait gives as its error: answered as a
            // readiness, as the one-shot way has it, a call that answers
            // EAGAIN on such a descriptor would be tried again forever.
            SGCL_API int arm(int fd, PollSlot& s, int dir, uint64_t inc);

            // Whether the number is registered for the direction in this
            // incarnation: arm's first look, no system call; a wait that
            // finds it so makes no registration
            SGCL_INLINE_HOT static bool registered(const PollSlot& s, int dir, uint64_t inc) noexcept {
                uint64_t a = s.armed.load(std::memory_order_acquire);
                return (a >> 2) == inc && (a & (uint64_t(1) << dir));
            }

            // The kernel's udata of a slot's registration: the tag, the
            // slot's generation, the number
            SGCL_INLINE_HOT static uint64_t udata(int fd, const PollSlot& s) noexcept {
                return PollTag | (uint64_t(s.generation()) << 32) | uint32_t(fd);
            }

            // An event of a slot's registration, on the thread that took it
            // from the queue: the slot fired for the event's generation
            // (PollSlot::fire drops it when the word has another)
            SGCL_INLINE_HOT void dispatch(uint64_t u, int dir, WakeBatch& batch) {
                if (auto s = find(int(uint32_t(u)))) {
                    s->fire(dir, uint32_t(u >> 32) & PollSlot::GenMask, &batch);
                }
            }

            // An owned descriptor's number given back to the kernel: called
            // right before its ::close, with no wait on it (the slot says
            // why: PollSlot::clear)
            SGCL_API void release(int fd) noexcept;

            // The thread joined and the queue closed; a registration still
            // pending is dropped (its channel closed: a wait ends with
            // nothing), and so is every wait parked in a slot, which sees
            // the incarnation moved (cancelled); a wait registered while
            // the thread is being joined ends the same way. The next wait
            // starts the reactor again. Without `wake`, the end of the
            // program's (runtime_exit): the waits are left as they are,
            // none woken, and no wait starts the reactor again.
            SGCL_API void stop(bool wake = true);

        private:
            static constexpr uint64_t PollTag = uint64_t(1) << 63;   // a udata of a slot's registration, not of a one-shot one

            // No queue running: one started, unless the program is ending
            // (0: a wait ends cancelled; scheduler.h: runtime_exit)
            SGCL_API SGCL_NOINLINE uint64_t _running_slow();


            // Every slot's waiters woken without readiness: the stop, or a
            // queue that failed, after the incarnation was taken back
            SGCL_API void _sweep();

            // Under _m: the queue closed, the incarnation taken back first
            // (sequentially consistent: the waiters' look after their
            // publication, against the sweep that follows)
            SGCL_API void _close_queue() noexcept;

#if SGCL_REACTOR_KQUEUE
            using Key = pair<int, short>;
            using Waits = std::vector<IoWait*>;   // the waits taken out of the table, each still kept by its own root until _end

            // 0, or the errno of the registration
            SGCL_INLINE_HOT int _register(int fd, PollSlot& s, int dir) noexcept {
                struct kevent ev;
                EV_SET(&ev, fd, dir ? EVFILT_WRITE : EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, (void*)(uintptr_t)udata(fd, s));
                return ::kevent(_queue.load(std::memory_order_acquire), &ev, 1, nullptr, 0, nullptr) == 0 ? 0 : errno;
            }

            static constexpr uintptr_t StopIdent = 1;     // the user event of stop(): the reactor's thread woken in the queue
            static constexpr uintptr_t WorkerIdent = 2;   // the user event of a worker asleep in the queue (PollSeat::wake_poller)

            // Under _m: the thread woken for stop(), in the queue or asleep
            // without the seat
            SGCL_INLINE_HOT void _wake_thread() noexcept {
                if (_kq >= 0) {
                    struct kevent ev;
                    EV_SET(&ev, StopIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
                    ::kevent(_kq, &ev, 1, nullptr, 0, nullptr);
                }
#if SGCL_REACTOR_WORKERS_POLL
                _wake_watch();
#endif
            }

#if SGCL_REACTOR_WORKERS_POLL
            // The seat's calls (scheduler.h: PollSeat), from the workers.
            //
            // A wait counts itself in `inside` before it looks at
            // `enabled`, and the close to the workers clears `enabled` before
            // it waits for `inside` to be zero (both sequentially
            // consistent): a wait either sees the queue closed, or is
            // waited for, and the queue's descriptor is never closed under
            // one (its number could be another descriptor's by then)
            SGCL_API static int _seat_wait(void* events, int capacity, bool block) noexcept;

            // The events a worker took, handled as the thread handles its
            // own (_run), with the first task made ready kept for the
            // worker to run, each placed as Scheduler::DispatchScope says
            // (its last worker while that one looks, the first kept here,
            // the rest to the global queue with one wake when nobody looks). The user events are
            // not the worker's: a worker's own wake has done its work by
            // ending the wait; the
            // stop's is the thread's, given back to the queue (the stop
            // closes the queue to the workers before it sends it, so this
            // is a safety, never the path)
            SGCL_API static void _seat_dispatch(void* events, int n, tracked_ptr<FrameWord>& first);

            // The worker asleep in the queue woken: its user event triggered.
            // A trigger that finds nobody asleep stays until the next wait,
            // which returns at once and finds nothing for it. Not excluded
            // against _close_queue (as _register's kevent is not): during a
            // stop a call may still reach the queue's number after it was
            // closed, EBADF, or at worst one spurious wake of another kqueue
            // given that number; excluding it would cost two atomic
            // operations a wake and a registration (audit async 14, kept by
            // the owner's decision, DESIGN 547)
            SGCL_API static void _seat_wake_poller() noexcept;

            // The thread told that the seat is free with every worker busy
            // (Scheduler::_keep_looking): woken into its watch when it is
            // not watching (the program was idle), else nothing: the watch
            // sees the seat at its next look
            SGCL_API static void _seat_wake_backstop() noexcept;

            // The thread's watch woken: told to watch, or stopped
            SGCL_API void _wake_watch() noexcept;

            static constexpr auto WatchPeriod = std::chrono::milliseconds(1);   // the watch's look at the seat (Go's sysmon polls the network after 10 ms)
            static constexpr unsigned WatchIdle = 10;                           // the looks that find the program idle before the watch ends

            // The thread without the seat (SGCL_REACTOR_WORKERS_POLL): it
            // watches the seat, a look every WatchPeriod, and takes it when
            // it finds it free and no worker has read the queue since the
            // look before (PollSeat::polls): every worker is busy, a long
            // task or a block, and the queue's events (a thread's wait, a
            // task to run when a worker comes back) would wait. A seat a
            // worker holds while it comes back to the queue between tasks
            // is left to it: no thread is asleep in the queue beside a busy
            // worker (one worker and a stream: every event woke the thread
            // in the queue, 2 to 2.6 us of CPU per write, measured). The
            // watch ends after WatchIdle looks that found the holder asleep
            // in the queue (the program idle: no look a millisecond for
            // nothing), and the thread sleeps until a worker gives the seat
            // up with nobody to take it (_seat_wake_backstop): the end is a
            // store of `_watching`, a fence and one more look at the holder,
            // against the worker's release, fence and look at `_watching`
            // (Scheduler::_keep_looking): one of the two sees the other.
            // True with the seat, false for a stop
            SGCL_API bool _watch();

            // The queue closed to the workers: no wait starts, and the one
            // in the queue is woken, until none is inside (the stop, a
            // queue that failed). A worker that held the seat finds it so
            // at its next look
            SGCL_API void _close_to_workers() noexcept;
#endif

            // Under _m: the one-shot registrations named by the events,
            // taken (an event whose number is not the number of the node
            // the table holds for its pair is dropped: cancelled, or fired
            // and registered again since)
            SGCL_API void _take_one_shot(const struct kevent* events, int n, Waits& ready) noexcept;

            // One registration for an identifier (a descriptor, a process
            // id) and a filter: a second wait on the pair rides on the
            // first, and renews the kernel's entry with the node's number:
            // a wait registered between cancel_waits and the ::close of a
            // descriptor leaves a node whose entry the close drops, and a
            // later wait on the number that only joined it would never be
            // signalled, nor any wait on the number in that direction after
            // it (an EV_ADD of an entry in place changes nothing, and one
            // fired already is armed again, its number still the node's).
            // The kernel's entry is made under the lock, so that
            // the number it carries is the number of the node the table
            // holds for the pair: an EV_ADD made after the lock would race
            // a cancel and a new wait on the pair, and could leave the
            // kernel naming a node gone and the new one never signalled.
            SGCL_API void _watch(int ident, short filter, unsigned fflags, const tracked_ptr<void>& keep, ChannelState<void>* ch);

            // A wait added to a registration. A wait given up (its channel
            // closed by the one who waited, which is how a wait is given
            // up) stays on the registration until the descriptor is ready,
            // which an idle descriptor read with a short deadline in a loop
            // may never be; so the closed ones are dropped each time the
            // count reaches twice what was left the time before. The
            // registration then holds at most about twice the waits still
            // open, at a constant cost per wait.
            // Under _m: the dropped ones let go of by their roots (a store
            // into the cell, nothing made)
            SGCL_INLINE_HOT static void _join(IoNode& node, IoWait* wait) noexcept {
                if (node.waits.size() >= node.sweep_at) {
                    std::erase_if(node.waits, [](IoWait* w) {
                        if (!w->ch->closed()) {
                            return false;
                        }
                        w->self.reset();
                        return true;
                    });
                    node.sweep_at = std::max<size_t>(8, 2 * node.waits.size());
                }
                node.waits.push_back(wait);
            }

            // Under _m: the node's waits moved out and the node gone (their
            // addresses: the roots stay with the waits)
            template<class It>
            void _take(It it, Waits& out) noexcept {
                out.insert(out.end(), it->second.waits.begin(), it->second.waits.end());
                _pending.erase(it);
            }

            SGCL_API void _take_all(Waits& out) noexcept;

            struct KeyHash {
                SGCL_INLINE_HOT size_t operator()(const Key& k) const noexcept {
                    return std::hash<long>()((long(k.first) << 16) ^ k.second);
                }
            };

            // Under _m: the queue and its thread, made by the first wait;
            // false when there is none. A kqueue() that fails (EMFILE)
            // leaves the reactor as it was, not running, so that the next
            // wait tries again; a queue that failed under the thread
            // (_run) is joined here and made again. A stop being joined
            // takes no new queue: its waits end with nothing, as stop()
            // says.
            SGCL_API bool _start();

            // The kernel's events. A slot's (the tag in its udata) is
            // handled at once, no lock taken, its wakes gathered into one
            // batch for the scheduler. A one-shot registration's, under
            // the lock, for the registration it names: an event whose
            // number is not the number of the node the table holds for its
            // pair (cancelled, or fired and registered again since) is
            // dropped. A wait that joined the registration after the
            // kernel's event and before this is signalled with the others:
            // the descriptor was ready a moment ago. The lock is taken only
            // for such events and for the wake of stop().
            //
            // With the workers reading the queue (SGCL_REACTOR_WORKERS_POLL)
            // the thread reads it only while it holds the seat (PollSeat):
            // from its start, and when its watch finds the seat free with no
            // worker reading the queue for a WatchPeriod (_watch); it
            // watches otherwise, and sleeps when the program is idle. After
            // each return from the queue it gives the seat up when workers
            // look for work, and takes it back at once when none looks after
            // the release (the release's fence against the looker's after
            // its count goes down: one of the two sees the other)
            SGCL_API void _run();

            uint64_t _numbers = 0;   // the last registration's number (under _m)
            std::unordered_map<Key, IoNode, KeyHash> _pending;   // guarded by _m
#if SGCL_REACTOR_WORKERS_POLL
            std::mutex _watch_m;                       // the thread's watch of the seat (_watch)
            std::condition_variable _watch_cv;
            bool _watch_wake = false;                  // under _watch_m: told to watch, or stopped
            std::atomic<bool> _watching = {true};      // the watch looks at the seat every WatchPeriod (false: asleep until told)
#endif
#elif SGCL_REACTOR_EPOLL
            using Waits = std::vector<IoWait*>;   // the waits taken out of the table, each still kept by its own root until _end

            // One entry per descriptor, both directions, edge-triggered
            // (Go's netpollopen); EEXIST: the entry made already (by a
            // waiter of the other direction in an older incarnation's
            // queue number, or a stale entry of a dup), set to this one
            int _register(int fd, PollSlot& s, int dir) noexcept {
                (void)dir;
                struct epoll_event ev = {};
                ev.events = EPOLLIN | EPOLLOUT | EPOLLRDHUP | EPOLLET;
                ev.data.u64 = udata(fd, s);
                int q = _queue.load(std::memory_order_acquire);
                if (::epoll_ctl(q, EPOLL_CTL_ADD, fd, &ev) == 0) {
                    return 0;
                }
                if (errno != EEXIST) {
                    return errno;
                }
                return ::epoll_ctl(q, EPOLL_CTL_MOD, fd, &ev) == 0 ? 0 : errno;
            }

            SGCL_INLINE_HOT void _wake_thread() noexcept {
                if (_wake_fd >= 0) {
                    uint64_t one = 1;
                    (void)!::write(_wake_fd, &one, sizeof(one));
                }
            }

            // The one-shot way on epoll: a channel waiter on the slot's
            // overflow list (never in its record, which is the
            // descriptors'), the level looked at after the push, so that a
            // descriptor ready already signals at once and one that becomes
            // ready after the look wakes the list
            SGCL_API void _watch_level(int fd, int dir, const tracked_ptr<void>& keep, ChannelState<void>* ch);

            SGCL_API bool _start();

            // The kernel's events, no lock but for the wake of stop(): a
            // hang-up or an error is a readiness of both directions (the
            // call says what is)
            SGCL_API void _run();

            int _wake_fd = -1;
#endif
#if SGCL_REACTOR_KQUEUE || SGCL_REACTOR_EPOLL
            // The waits of the one-shot way ended, ready (the ready bit) or
            // with nothing, their channels closed and their roots cleared;
            // outside _m, since a close wakes whoever waits on the channel
            SGCL_API static void _end(std::vector<IoWait*>& waits, bool ready);
#endif

            int _kq = -1;                               // the queue (under _m)
            std::atomic<int> _queue = {-1};             // the same, for the registrations made without the lock
            std::atomic<uint64_t> _live = {0};          // the running queue's incarnation, 0 when there is none
            uint64_t _incarnations = 0;                 // the last one given (under _m)
            std::atomic<PollChunk*> _chunks[PollChunkCount] = {};
            std::mutex _m;
            std::mutex _stop_m;   // held through a whole stop(), taken before _m
            std::thread _thread;
            bool _stop = false;
            bool _running = false;   // the thread started and not yet joined (under _m)
        };

        // The singleton. Its destruction at exit ends the runtime first
        // (scheduler.h: runtime_exit), which joins the thread through the
        // hook set here and wakes no wait: a task parked here stays
        // parked, and one woken would run on into a destroyed singleton
        // (DESIGN 478); the stop of ~Reactor then finds nothing to do
        SGCL_API Reactor& reactor_instance();
    }

    // An event set when fd can be read without blocking (event.h:
    // `co_await async::readable(fd)`, `.wait()` on a thread, `.on_set(f)`
    // in a select), or when the wait is ended with nothing (cancel_waits,
    // a close of the descriptor): a wait woken by it reads, and a read
    // that would block waits again. A wait given up before that (a select
    // lost to a timeout) is ended by setting the event: the reactor holds
    // it until fd is ready, and drops a set one at a later wait on the
    // descriptor.
    SGCL_INLINE_HOT event readable(int fd) {
        tracked_ptr<detail::ChannelState<void>> ch = detail::make_linked_state<void>(1);
        detail::reactor_instance().watch(fd, false, ch, ch.get());
        return detail::EventAccess::make(std::move(ch));
    }

    // The same for a write
    SGCL_INLINE_HOT event writable(int fd) {
        tracked_ptr<detail::ChannelState<void>> ch = detail::make_linked_state<void>(1);
        detail::reactor_instance().watch(fd, true, ch, ch.get());
        return detail::EventAccess::make(std::move(ch));
    }

    // The waits on fd ended with nothing: what a close of the descriptor
    // calls, before the number can be another descriptor's.
    // readable, writable, cancel_waits: a close of fd on one thread while
    // another registers a wait on it is not caught (the registration is
    // under the reactor's lock, not under any hold of the program's): on
    // macOS such a close() can stay asleep in the kernel until the
    // reactor's queue is closed, and the process cannot end meanwhile
    // (DESIGN 930); the program ends its waits before the close. Lifting
    // it would take a hold of the descriptor the registration and the
    // close both take, which only the io and net descriptors have
    SGCL_INLINE_HOT void cancel_waits(int fd) {
        detail::reactor_instance().cancel(fd);
    }

    // An event set when the process with this id has ended: `co_await
    // async::exited(pid)` holds no thread while a child runs, and waitpid
    // after it does not block (its status says how the child ended). A
    // process that has ended already, or that does not exist, sets it at
    // once.
    SGCL_INLINE_HOT event exited(int pid) {
        tracked_ptr<detail::ChannelState<void>> ch = detail::make_linked_state<void>(1);
        detail::reactor_instance().watch_exit(pid, ch, ch.get());
        return detail::EventAccess::make(std::move(ch));
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/delay_queue.h: the heap of times, the slots, the
// one timer (DESIGN 625)
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <src/async/timer_state.h>

#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#if !defined(_WIN32)
#include <sys/mman.h>
#endif
#include <mutex>
#include <stdexcept>
#include <utility>

namespace sgcl::inline v1::async::detail {
    constinit DelayCounter<uint64_t> delay_timer_arms{0};

    namespace {
        // From this room on a table's block is pages of its own
        constexpr size_t OwnPages = size_t(256) << 10;

        void* pages(size_t bytes) noexcept {
#if defined(_WIN32)
            void* p = std::malloc(bytes);
#else
            void* p = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
            if (p == MAP_FAILED) {
                p = nullptr;
            }
#endif
            if (!p) [[unlikely]] {
                sgcl::detail::os::memory_refused("a delay queue's table", bytes);
            }
            return p;
        }

        void let_go(void* p, size_t had) noexcept {
            if (!p) {
                return;
            }
#if defined(_WIN32)
            (void)had;
            std::free(p);
#else
            if (had >= OwnPages) {
                ::munmap(p, had);
            } else {
                std::free(p);
            }
#endif
        }
    }

    constinit DelayCounter<int64_t> delay_table_bytes{0};

    constinit std::atomic<void (*)()> delay_room_test_hook = {nullptr};

    constinit std::atomic<void (*)()> delay_timer_push_test_hook = {nullptr};

    void* delay_resize(void* p, size_t used, size_t had, size_t bytes) noexcept {
        delay_table_bytes.fetch_add(int64_t(bytes) - int64_t(had), std::memory_order_relaxed);
        if (bytes == 0) {
            let_go(p, had);
            return nullptr;
        }
        if (bytes < OwnPages && had < OwnPages) {
            void* q = std::realloc(p, bytes);
            if (!q) [[unlikely]] {
                sgcl::detail::os::memory_refused("a delay queue's table", bytes);
            }
            return q;
        }
        void* q = bytes >= OwnPages ? pages(bytes) : std::malloc(bytes);
        if (!q) [[unlikely]] {
            sgcl::detail::os::memory_refused("a delay queue's table", bytes);
        }
        if (used) {
            sgcl::detail::copy_bytes(q, p, used < bytes ? used : bytes);
        }
        let_go(p, had);
        return q;
    }

    namespace {
        // (when, seq) before another: the earlier time, or the earlier
        // insert of an equal time (serial arithmetic of the 32-bit
        // sequence: two elements 2^31 inserts apart compare wrong)
        inline bool before(const DelayCore::Entry& a, const DelayCore::Entry& b) noexcept {
            if (a.when != b.when) {
                return a.when < b.when;
            }
            return int32_t(a.seq - b.seq) < 0;
        }

        // The 4-ary heap: a node i's children 4i+1 .. 4i+4, its parent (i-1)/4.
        // Each move keeps the slots' positions
        inline void place(DelayCore& c, size_t i, const DelayCore::Entry& e) noexcept {
            c.heap[i] = e;
            c.slots[e.slot].position = uint32_t(i);
        }

        void sift_up(DelayCore& c, size_t i) noexcept {
            const DelayCore::Entry e = c.heap[i];
            while (i > 0) {
                const size_t parent = (i - 1) / 4;
                if (!before(e, c.heap[parent])) {
                    break;
                }
                place(c, i, c.heap[parent]);
                i = parent;
            }
            place(c, i, e);
        }

        void sift_down(DelayCore& c, size_t i) noexcept {
            const size_t n = c.heap.size();
            const DelayCore::Entry e = c.heap[i];
            for (;;) {
                const size_t first = 4 * i + 1;
                if (first >= n) {
                    break;
                }
                size_t best = first;
                const size_t last = first + 4 < n ? first + 4 : n;
                for (size_t k = first + 1; k < last; ++k) {
                    if (before(c.heap[k], c.heap[best])) {
                        best = k;
                    }
                }
                if (!before(c.heap[best], e)) {
                    break;
                }
                place(c, i, c.heap[best]);
                i = best;
            }
            place(c, i, e);
        }

        // The entry at i out of the heap: the last one put in its place
        // and moved up or down to where it belongs
        void take_out(DelayCore& c, size_t i) noexcept {
            const size_t last = c.heap.size() - 1;
            if (i != last) {
                place(c, i, c.heap[last]);
                c.heap.pop_back();
                if (i > 0 && before(c.heap[i], c.heap[(i - 1) / 4])) {
                    sift_up(c, i);
                } else {
                    sift_down(c, i);
                }
            } else {
                c.heap.pop_back();
            }
        }

        // A slot freed: its generation raised (a key of the element that
        // left never names the next one: 0 is skipped, the empty key's)
        void free_slot(DelayCore& c, uint32_t slot) noexcept {
            uint32_t g = c.slots[slot].generation + 1;
            if (g == 0) {
                g = 1;
            }
            c.slots[slot].generation = g;
            c.give_back(slot);
        }
    }

    uint32_t DelayCore::take_slot() {
        if (first_free != NoSlot) {
            const uint32_t slot = first_free;
            first_free = slots[slot].position & ~FreeBit;
            return slot;   // its position set by push
        }
        if (slots.size() >= NoSlot) {
            throw std::length_error("sgcl::async::delay_queue: 2^31 - 1 elements at most");
        }
        const uint32_t slot = uint32_t(slots.size());
        slots.push_back(Slot{FreeBit | NoSlot, generation_base});
        return slot;
    }

    void DelayCore::push(uint32_t slot, int64_t when) {
        heap.push_back(Entry{when, next_seq++, slot});
        slots[slot].position = uint32_t(heap.size() - 1);
        sift_up(*this, heap.size() - 1);
    }

    void DelayCore::move(uint32_t slot, int64_t when) {
        const size_t i = slots[slot].position;
        const int64_t was = heap[i].when;
        heap[i].when = when;
        heap[i].seq = next_seq++;   // a reset is an insert again: after the equal times already there
        if (when < was) {
            sift_up(*this, i);
        } else {
            sift_down(*this, i);   // later, or equal with the newest sequence: after the equal ones
        }
    }

    void DelayCore::erase(uint32_t slot) {
        take_out(*this, slots[slot].position);
        free_slot(*this, slot);
    }

    void DelayCore::erase_later(int64_t now) noexcept {
        size_t kept = 0;
        for (size_t i = 0; i < heap.size(); ++i) {
            const Entry e = heap[i];
            if (e.when > now) {
                free_slot(*this, e.slot);
            } else {
                place(*this, kept++, e);
            }
        }
        heap.truncate(kept);
        // the heap made again over the due ones, from the last parent up
        // (each sift_down sets the positions it moves)
        if (kept > 1) {
            for (size_t i = (kept - 2) / 4 + 1; i-- > 0;) {
                sift_down(*this, i);
            }
        }
    }

    uint32_t DelayCore::pop_first() {
        const uint32_t slot = heap.front().slot;
        take_out(*this, 0);
        free_slot(*this, slot);
        return slot;
    }

    bool DelayCore::shrink() {
        if (heap.empty() && !slots.empty()) {
            // every slot free: the tables let go of, the generations go on
            // from the highest so that no key of before names a slot made
            // after (the table of values goes with them, in the template)
            uint32_t top = generation_base;
            for (const Slot& s : slots) {
                if (s.generation >= top) {
                    top = s.generation + 1;
                }
            }
            generation_base = top == 0 ? 1 : top;
            heap.release();
            slots.release();
            first_free = NoSlot;
            return true;
        }
        if (heap.capacity() > 64 && heap.size() < heap.capacity() / 4) {
            heap.shrink_to(heap.capacity() / 2);
        }
        return false;
    }

    DelayCore::~DelayCore() {
        // the sweep's: the Timer is the timers' heaps' (a root there) or
        // dies in this sweep too, so it is read through if_alive (core
        // README, rule 5); cancelled, it leaves the heaps with the other
        // cancelled ones instead of at its time
        if (tracked_ptr<Timer> t = timer.if_alive()) {
            t->cancelled.store(true, std::memory_order_release);
            timer_cancelled(*t);
        }
    }

    int64_t DelayCore::arm(int64_t now) {
        if (heap.empty()) {
            return NoArm;
        }
        const int64_t when = heap.front().when;
        if (when <= now || when >= armed_at || when == INT64_MAX) {
            return NoArm;
        }
        delay_timer_arms.fetch_add(1, std::memory_order_relaxed);
        // the armed timer moved to the earlier time in its heap: no new
        // Timer, no cancelled one left behind (DESIGN 1046). A timer already
        // out of its heap (fired, its call waiting for this lock) refuses
        // the move: a new one is made after the lock (arm_new), which
        // cancels this one when it publishes itself
        if (timer && timer_in_heap && timers_instance().move_earlier(*timer, time_point(time_point::duration(when)))) {   // a refused start of the thread throws nothing: moved, the timer waits for the next start
            armed_at = when;
            return NoArm;
        }
        return when;
    }

    void DelayCore::arm_new(int64_t when, const weak_ptr<void>& target) noexcept {
        delay_room_hook();
        // made with the lock let go (RULES 3.8): the Timer, its root's cell
        // and the weak pointer's cell are managed allocations
        root_ptr<Timer> t = make_tracked<Timer>();
        t->when = time_point(time_point::duration(when));
        t->weak = target;
        t->weakly = true;
        t->fire = fire;
        tracked_ptr<Timer> made(t);
        {
            std::lock_guard g(lock);
            if (closed.load(std::memory_order_relaxed) || when >= armed_at) {
                return;   // closed, or a timer no later armed meanwhile: this one never enters a heap (its root let go of after the lock)
            }
            cancel_timer();   // the one it replaces: out of its heap (fired, its call waiting for this lock), or later
            timer = made;
            armed_at = when;
        }
        // into the heaps after the lock: a hold meanwhile that finds it in
        // none yet (timer_in_heap false) neither moves it nor reads the
        // fields the push writes (its shard, its place), and a cancel of it
        // marks it alone: it is pushed cancelled, swept out with the others.
        // Never throws for a refused start of the thread: the timer waits
        // for the next start (DESIGN 1090), so the takes, which throw
        // nothing, may arm
        if (auto hook = delay_timer_push_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
            hook();
        }
        // rules-lint: ok E7: add_keeping throws nothing for this timer: its start goes through the noexcept _start_keeping, and _refused closes a channel (whose wake may start the workers) only for a timer with neither a frame nor a fire, while this one carries the queue's fire, set above
        timers_instance().add_keeping(std::move(t));
        std::lock_guard g(lock);
        if (timer == made) {
            timer_in_heap = true;   // the push's writes before this hold: a move or a cancel under the lock may read them now
        }
    }

    void DelayCore::cancel_timer() noexcept {
        if (timer) {
            timer->cancelled.store(true, std::memory_order_release);
            if (timer_in_heap) {
                timer_cancelled(*timer);
            } else {
                timer_cancelled();   // its shard not written yet: counted in this thread's, an estimate (Timers::cancelled)
            }
            timer = nullptr;
        }
        timer_in_heap = false;
    }

    void DelayCore::disarm() noexcept {
        cancel_timer();
        armed_at = INT64_MAX;
    }

    void DelayCore::wait_growth(std::unique_lock<std::mutex>& g) noexcept {
        const uint32_t seen = grown.load(std::memory_order_relaxed);   // under the lock: end_growth raises it under the lock, so no end is missed
        ++growth_waiters;
        g.unlock();
        sgcl::detail::parked([&] { grown.wait(seen, std::memory_order_acquire); });
        g.lock();
        --growth_waiters;
    }

    void DelayCore::end_growth() noexcept {
        growing = false;
        grown.fetch_add(1, std::memory_order_release);
        if (growth_waiters != 0) {   // a growth nobody waited for (the common one) wakes nobody: no system call
            grown.notify_all();
        }
    }
}

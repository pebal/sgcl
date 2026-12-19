//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/semaphore.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        void SemaphoreSignal::close() {
            if (dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            _closed.store(true, std::memory_order_seq_cst);   // before the look at the slot (the select: its push before its look at the flag)
            _closed.notify_one();                             // a thread parked on the flag (semaphore::_block)
            if (!_receivers.waiter.load(std::memory_order_seq_cst)) {
                return;   // a thread's signal, or a case no select waits on
            }
            WaiterPtr w = _receivers.waiter.exchange(nullptr, std::memory_order_seq_cst);
            if (!w) {
                return;
            }
            std::exception_ptr failed;
            ChannelState<value_type>::_close_claimed_case(w, failed);   // claimed and woken, or waited out in another taker's hand, or dead; a select still registering marked Missed and left, never waited for (it looks at the flag again: channel.h, Waiter)
            if (failed) {
                std::rethrow_exception(failed);
            }
        }

        void SemaphoreWaiter::wake(WakeBatch& batch) {
            if (tracked_ptr<FrameWord> f = frame) {
                frame = nullptr;   // before the frame is handed over
                batch.add(std::move(f));
            } else {
                signal.close();
            }
        }

        // The granted after a wake that threw, each woken, their errors
        // (the same refusal) dropped: the first is the caller's
        static void wake_rest(tracked_ptr<SemaphoreWaiter> wakes, WakeBatch& batch) noexcept {
            while (wakes) {
                tracked_ptr<SemaphoreWaiter> next = wakes->next;
                wakes->next = nullptr;
                try {
                    wakes->wake(batch);
                } catch (...) {   // the same refusal, its task queued: the first error is the caller's
                }
                wakes = std::move(next);
            }
            try {
                batch.flush();
            } catch (...) {
            }
        }
    }

    bool semaphore::_enqueue(const tracked_ptr<Waiter>& w) {
        const size_t n = w->n;
        _lock.lock();
        _waiting.fetch_add(1, std::memory_order_seq_cst);   // counted before the look at the permits (release: the permits before the look at the count)
        _drop_cancelled();
        if (!_head && _take(n)) {
            _waiting.fetch_sub(1, std::memory_order_seq_cst);
            _lock.unlock();
            return false;
        }
        if (_tail) {
            _tail->next = w;
        } else {
            _head = w;
        }
        _tail = w;
        _lock.unlock();
        return true;
    }

    void semaphore::_grant() {
        _lock.lock();
        _serve_locked();
    }

    void semaphore::_serve_locked() {
        tracked_ptr<Waiter> wakes, last;   // the granted, in their order
        while (_head) {
            Waiter* h = _head.get();
            if (h->state.load(std::memory_order_relaxed) == Waiter::Cancelled) {
                _pop();
                --_cancelled;
                continue;
            }
            if (!_take(h->n)) {
                break;
            }
            tracked_ptr<Waiter> granted = _head;
            _pop();
            granted->state.store(Waiter::Granted, std::memory_order_release);   // a cancel is made under the lock too: a waiter on the list is Waiting or Cancelled
            if (last) {
                last->next = granted;
            } else {
                wakes = granted;
            }
            last = std::move(granted);
        }
        // The head is live now, or the list empty: the compaction keeps it.
        // It walks at most twice the cancelled it takes out, which were
        // counted one by one: constant a cancel, amortised; the list holds
        // at most twice its live waiters and fifteen more. The sixteen at
        // least make a compaction rare behind a head that waits long (a
        // compaction at every second cancel: 47.5 ns a lost select, 45.0
        // as before the fix with sixteen; coordination semsellost)
        if (_cancelled >= 16 && (2 * (size_t)_cancelled > _waiting.load(std::memory_order_relaxed) || _cancelled == UINT32_MAX)) {
            _compact();
        }
        _lock.unlock();
        detail::WakeBatch batch;
        while (wakes) {
            tracked_ptr<Waiter> next = wakes->next;
            wakes->next = nullptr;
            try {
                wakes->wake(batch);
            } catch (...) {   // a select's wake whose start of the workers failed, its task queued: the granted after it, off the list, are woken here or never (DESIGN 1119)
                detail::wake_rest(std::move(next), batch);
                throw;
            }
            wakes = std::move(next);
        }
        batch.flush();
    }


    void semaphore::_cancel(const tracked_ptr<Waiter>& w) {
        _lock.lock();
        if (w->state.load(std::memory_order_relaxed) == Waiter::Granted) {   // granted after the look: the permits back
            _lock.unlock();
            release(w->n);
            return;
        }
        w->state.store(Waiter::Cancelled, std::memory_order_relaxed);
        ++_cancelled;
        _serve_locked();   // at the head: dropped, and the waiters behind it served
    }

    void semaphore::_compact() noexcept {
        // A walk of raw pointers: under the lock the list keeps every node
        // it still links alive, and each node is read (its state, its next)
        // only while it is linked. Once a cancelled node is unlinked no
        // tracked word may hold it (only its case did, and its case is gone
        // unless it is the one cancelling now), and a raw pointer keeps
        // nothing alive: the collector scans the stacks once at a cycle's
        // start and its barrier marks only what is stored, so the node may
        // be swept and its slot reused by another waiter at once. Nothing
        // is therefore written into it after the unlink (a `next = nullptr`
        // there cut a reused waiter's list: fix-async-m review D1); its
        // `next`, left as it was, is a garbage node's word and keeps
        // nothing alive, and no code reads the next of a node off the list.
        // One store of a tracked word a cancelled node, none for a live one
        Waiter* kept = nullptr;   // the last live node passed
        bool tail_gone = false;
        size_t removed = 0;
        for (Waiter* w = _head.get(); w;) {
            Waiter* next = w->next.get();
            if (w->state.load(std::memory_order_relaxed) == Waiter::Cancelled) {
                if (kept) {
                    kept->next = w->next;
                } else {
                    _head = w->next;
                }
                tail_gone = !next;   // the tail: held by _tail until the end of the walk
                ++removed;           // w not touched again: it may be freed from here on
            } else {
                kept = w;
            }
            w = next;
        }
        if (tail_gone) {
            _tail = tracked_ptr<Waiter>(kept);
        }
        _cancelled = 0;
        _waiting.fetch_sub(removed, std::memory_order_seq_cst);
    }

    bool semaphore::_block(size_t n) {
        if (detail::dies_in_sweep(this) || n > _max) {   // a destructor the sweep runs, on a semaphore that dies with it: false at once, nothing read (README of core, rule 5); past the max: never
            return false;
        }
        if (try_acquire(n)) {
            return true;
        }
        tracked_ptr<Waiter> w = make_tracked<Waiter>(n);
        if (_enqueue(w)) {
            sgcl::detail::parked([&] { w->signal._closed.wait(false, std::memory_order_acquire); });
        }
        return true;
    }
}

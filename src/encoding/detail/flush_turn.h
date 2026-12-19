//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the order of the flushes of the
// json, csv and xml writers (DESIGN 879). One flush at a time, in order: a
// flush that finds the stream's write of an earlier flush in flight waits for
// that write to end and then sends what gathered since it, so every byte
// reaches the stream once, in the order it was written.
#include <sgcl/async/semaphore.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>

#include <atomic>
#include <cstdint>
#include <system_error>

namespace sgcl::inline v1::encoding::detail {
    // The turn of a writer's flushes, in the writer's state (56 bytes, no
    // allocation): a count of the flush that holds the turn and of the
    // flushes waiting for it, and a semaphore the waiters wait on, a task
    // with co_await, a thread parked (semaphore::acquire().wait()). The
    // writer is written by one thread or task at a time, so only a task's
    // flush holds the turn across a wait (its stream's write): a flush that
    // runs on the writing thread or task comes after every flush that began
    // before it. A synchronous flush that finds the count zero (no task's
    // write in flight, the common path) takes nothing: one load of the
    // count, since nothing else can begin a flush while it runs; it takes
    // the turn only when the count says a write is in flight. A task's flush
    // takes the turn (one atomic add) and gives it back at its end (one
    // atomic subtract), a waiter counted handed the semaphore's permit (the
    // permits never pass one: the next give-back comes from the one who
    // took it). The waiters are served in the semaphore's order, the order
    // they came in.
    class FlushTurn {
    public:
        // The turn held by a flush that took it (enter(), and the wait when
        // enter() said it was held), given back at every way out of the
        // flush (a value, an error, what the stream's write throws). Run by
        // the sweep (the frame of a task's flush abandoned with the writer)
        // on a turn that dies with it, the give-back does nothing (leave's
        // test)
        class Held {
        public:
            SGCL_INLINE_HOT explicit Held(FlushTurn& turn) noexcept
            : _turn(&turn) {
            }

            Held(const Held&) = delete;
            Held& operator=(const Held&) = delete;

            SGCL_INLINE_HOT ~Held() {
                _turn->leave();
                *static_cast<FlushTurn* volatile*>(&_turn) = nullptr;   // a dead frame's slot roots nothing (RULES 3.5)
            }

        private:
            FlushTurn* _turn;   // the writer's state's, which the flush keeps (the handle, a task's word)
        };

        FlushTurn() noexcept = default;
        FlushTurn(const FlushTurn&) = delete;
        FlushTurn& operator=(const FlushTurn&) = delete;

        // No flush holds the turn: a synchronous flush goes on without it
        SGCL_INLINE_HOT bool idle() const noexcept {
            return _count.load(std::memory_order_acquire) == 0;
        }

        // The turn taken: true when nobody held it, false when the caller
        // waits for it (wait(), or co_await acquire() in a task)
        SGCL_INLINE_HOT bool enter() noexcept {
            return _count.fetch_add(1, std::memory_order_acquire) == 0;
        }

        // The wait of a thread for the turn enter() found held
        SGCL_NOINLINE void wait() {
            (void)_s.acquire().wait();
        }

        // The wait of a task for the turn enter() found held: co_await it
        SGCL_INLINE_HOT auto acquire() noexcept {
            return _s.acquire();
        }

        // The turn given back: to the next waiter counted, when there is one
        SGCL_INLINE_HOT void leave() noexcept {
            if (::sgcl::detail::dies_in_sweep(this)) [[unlikely]] {   // run by the sweep on a turn that dies with it: nothing (README of core, rule 5)
                return;
            }
            if (_count.fetch_sub(1, std::memory_order_release) != 1) [[unlikely]] {
                _hand_over();
            }
        }

    private:
        // The permit for the next waiter counted; its one throw is the
        // std::system_error of a start of the workers its wake needed and
        // could not make (the workers stopped): the woken task is queued
        // before the start and runs at the next one
        SGCL_NOINLINE void _hand_over() noexcept {
            try {
                _s.release();
            } catch (const std::system_error&) {
            }
        }

        std::atomic<uint32_t> _count{0};   // the flush holding the turn and the flushes waiting for it
        async::semaphore _s{0, 1};         // the permit of the next holder
    };
}

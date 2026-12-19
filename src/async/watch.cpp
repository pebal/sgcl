//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/watch.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/watch.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        WatchLink::~WatchLink() {
            if (tracked_ptr<void> s = stop.if_alive()) [[likely]] {
                try {
                    stop_linked(s.get());
                } catch (...) {   // the workers could not be started: the task ends at their next start
                }
            }
        }

        auto WatchRound::case_channel() -> ChannelState<void>& {
            tracked_ptr<ChannelState<void>> c = cases.load(std::memory_order_seq_cst);
            if (!c) {
                tracked_ptr<ChannelState<void>> fresh = make_linked_state<void>();
                if (cases.compare_exchange_strong(c, fresh, std::memory_order_seq_cst, std::memory_order_seq_cst)) {
                    c = std::move(fresh);
                }
                std::atomic_thread_fence(std::memory_order_seq_cst);
                if (waiters.load(std::memory_order_seq_cst).get() == &mark) {
                    c->close();
                }
            }
            return *c;
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void WatchRound::close() {
            if (dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            tracked_ptr<WatchWaiter> w = waiters.exchange(tracked_ptr<WatchWaiter>(&mark), std::memory_order_acq_rel);
            if (w.get() == &mark) {
                return;
            }
            {
                WakeBatch batch;
                while (w) {
                    tracked_ptr<WatchWaiter> next = w->next;
                    w->next = nullptr;
                    if (tracked_ptr<FrameWord> frame = w->frame) {
                        w->frame = nullptr;   // before the frame is handed over
                        batch.add(std::move(frame));
                    } else {
                        w->park.store(1, std::memory_order_release);
                        w->park.notify_one();
                    }
                    w = std::move(next);
                }
                try {
                    batch.flush();
                } catch (...) {   // a start of the workers refused, the tasks queued: the selects woken all the same, the first error the caller's (DESIGN 1119)
                    try {
                        _close_cases();
                    } catch (...) {
                    }
                    throw;
                }
            }
            _close_cases();
        }

        void WatchRound::_close_cases() {
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the close before the look at the cases' channel (a case: its channel, then the look at the close)
            if (tracked_ptr<ChannelState<void>> c = cases.load(std::memory_order_seq_cst)) {
                c->close();
            }
        }
    }
}

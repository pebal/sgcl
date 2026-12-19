//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/condition_variable.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/condition_variable.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <cassert>
#include <coroutine>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        void ConditionWaiter::notify(WakeBatch& batch) {
            uint32_t was = state.exchange(Notified, std::memory_order_acq_rel);
            if (was == Suspended) {
                tracked_ptr<FrameWord> f = frame;
                frame = nullptr;   // before the frame is handed over
                batch.add(std::move(f));
            } else if (was == Parked) {
                state.notify_one();
            }
        }

        void ConditionWaiter::wait() {
            uint32_t expected = Waiting;
            if (!state.compare_exchange_strong(expected, Parked, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return;   // notified before the wait
            }
            while (state.load(std::memory_order_acquire) == Parked) {
                sgcl::detail::parked([&] { state.wait(Parked, std::memory_order_acquire); });
            }
        }

        void ConditionWaiter::_resume() {
            tracked_ptr<FrameWord> f = frame;
            frame = nullptr;   // before the frame is handed over
            WakeBatch batch;
            batch.add(std::move(f));
            batch.flush();
        }

        namespace {
            // The task's wait: suspended unless notified before; the frame
            // set before the compare-exchange that publishes it, and
            // nothing of the awaiter touched after it (a notify may resume
            // the task at once)
            struct ConditionWait {
                ConditionWaiter* w;   // kept by the caller's tracked word in the frame

                bool await_ready() const noexcept {
                    return w->state.load(std::memory_order_acquire) == ConditionWaiter::Notified;
                }

                template<class P>
                bool await_suspend(std::coroutine_handle<P> h) {
                    ConditionWaiter* me = w;
                    me->frame = frame_of(h);
                    uint32_t expected = ConditionWaiter::Waiting;
                    if (me->state.compare_exchange_strong(expected, ConditionWaiter::Suspended, std::memory_order_acq_rel, std::memory_order_acquire)) {
                        return true;
                    }
                    me->frame = nullptr;   // notified meanwhile: not suspended
                    return false;
                }

                void await_resume() const noexcept {
                }
            };
        }
    }

    void condition_variable::notify_all() {
        if (detail::dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
            return;
        }
        detail::WakeBatch batch;
        while (auto w = _waiters.try_pop()) {
            (*w)->notify(batch);
        }
        batch.flush();
    }

    void condition_variable::_wait(mutex::guard& g) {
        if (detail::dies_in_sweep(this)) [[unlikely]] {   // a destructor the sweep runs, on a condition variable that dies with it: at once, the guard holding its mutex as a spurious wake leaves it, nothing read (README of core, rule 5)
            return;
        }
        assert(g.owner() && "a condition_variable waits with a guard that holds its mutex");
        mutex m = *g.owner();
        tracked_ptr<detail::ConditionWaiter> w = _register();
        m.unlock();
        w->wait();
        m.lock();
    }

    auto condition_variable::_co_wait(mutex::guard& g) -> task<> {
        assert(g.owner() && "a condition_variable waits with a guard that holds its mutex");
        mutex m = *g.owner();
        tracked_ptr<detail::ConditionWaiter> w = _register();
        m.unlock();
        co_await detail::ConditionWait{w.get()};
        co_await ::sgcl::detail::nonnull(m._s)->ch.receive();
    }
}

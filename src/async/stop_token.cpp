//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/stop_token.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>

#include <atomic>
#include <exception>

namespace sgcl::inline v1::async {
    stop_source::stop_source(const stop_token& parent)
    : _s(make_tracked<detail::StopState>()) {
        ::sgcl::detail::nonnull(_s)->link();
        (void)detail::closed_signal();   // made outside a sweep (stop_source())
        if (detail::dies_in_sweep(parent._s.get())) [[unlikely]] {   // a destructor the sweep runs, on a parent that dies with it: a child of a stopped source, stopped at once and not registered, nothing of the parent read (README of core, rule 5)
            ::sgcl::detail::nonnull(_s)->stop();
            return;
        }
        if (parent._s) {
            ::sgcl::detail::nonnull(_s)->parent = parent._s;
            ::sgcl::detail::nonnull(_s)->entry = make_tracked<detail::StopEntry>();
            ::sgcl::detail::nonnull(_s)->entry->weak = weak_ptr<detail::StopState>(_s);
            ::sgcl::detail::nonnull(parent._s)->add_child(_s);
        }
    }

    namespace detail {
        auto StopAccess::deadline(const stop_token& t) noexcept -> time_point {
            time_point when = time_point::max();
            for (tracked_ptr<StopState> s = t._s; s && !dies_in_sweep(s.get()); s = s->parent) {   // a source dying in the sweep in progress, and its parents, not read (README of core, rule 5)
                if (auto d = s->deadline.load()) {
                    if (d->when < when) {
                        when = d->when;
                    }
                }
            }
            return when;
        }
    }
}

namespace sgcl::inline v1::async {
    namespace detail {
        void stop_linked(void* stop_state) {
            static_cast<StopState*>(stop_state)->stop();   // its own dying-state test first: a state dying in this sweep is left as it is
        }

        // A wake that cannot start the workers (std::system_error, from the
        // signal's close or from a child's stop) does not end the stop: the
        // signal is closed (channel::close wakes every waiter before it
        // rethrows, each task queued for the workers' next start), the
        // deadline cancelled and every child stopped all the same, and the
        // first such error is rethrown at the end, as channel::close does.
        // One that ended the stop left the children after it unstopped, and
        // no stop reaches them again: the signal is closed, so a second
        // request returns at once (DESIGN 1070 D1)
        void StopState::stop(const StopDeadline* firing) {
            if (dies_in_sweep(this)) {   // run by the sweep (a destructor of garbage, a local of an abandoned frame): nothing on a state that dies in the same sweep, whose waiters may be dying or destroyed (README of core, rule 5)
                return;
            }
            std::exception_ptr failed;
            try {
                signal.close();
            } catch (...) {
                failed = std::current_exception();
            }
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the close before the look at the children, against a child registering (its push, then its look at the signal): one of the two sees the other (channel.h: _fence); and before the look at the deadline, against one being armed (stop_source::_arm)
            if (auto d = deadline.exchange(nullptr)) {
                if (d.get() != firing) {
                    d->cancel();
                }
            }
            while (auto c = children.try_pop()) {   // the children stopped after the parent: a child waited on through its strong word, the others through the weak one
                tracked_ptr<StopState> child = (*c)->strong.load();
                if (!child) {
                    child = (*c)->weak.lock();
                }
                if (child) {
                    try {
                        child->stop();
                    } catch (...) {
                        if (!failed) {
                            failed = std::current_exception();
                        }
                    }
                }
            }
            if (failed) {
                std::rethrow_exception(failed);
            }
        }

        void StopState::add_child(const tracked_ptr<StopState>& child) {
            // the entries of children gone popped from the head first, so
            // that a long-lived source with a child per request holds no
            // more than the live ones (children die roughly in their order;
            // a live head ends the look and goes back to the tail)
            while (auto c = children.try_pop()) {
                StopEntry& e = **c;
                if (auto alive = e.weak.lock()) {
                    children.push(*c);
                    std::atomic_thread_fence(std::memory_order_seq_cst);
                    if (stopped()) {   // the stop may have passed the list meanwhile: this child is its
                        alive->stop();
                    }
                    break;
                }
            }
            children.push(child->entry);
            std::atomic_thread_fence(std::memory_order_seq_cst);   // the push before the look at the signal (stop: the close before its look at the list)
            if (stopped()) {   // stopped while this child was registering
                child->stop();
            }
        }

        void StopState::held() noexcept {
            // this state's count came up from zero, its entry strong: its
            // parent's count up, and the parent's entry strong when that one
            // comes up from zero, up the chain to a count above zero or a
            // root. Iterative: the depth of the chain is the program's
            for (StopState* p = parent.get(); p->entry; p = p->parent.get()) {
                if (p->holds.fetch_add(1, std::memory_order_seq_cst) != 0) {
                    return;
                }
                p->pin(tracked_ptr<StopState>(p));
            }
        }

        void StopState::released() noexcept {
            // the last wait on this state ended, its parent not a root
            // (release): the parent's count taken back, and its entry's
            // strong word cleared when that reaches zero, up the chain
            for (StopState* p = parent.get(); p->entry; p = p->parent.get()) {
                if (p->holds.fetch_sub(1, std::memory_order_seq_cst) != 1) {
                    return;
                }
                p->unpin();
            }
        }
    }

    void stop_source::_arm(time_point when) {
        if (detail::dies_in_sweep(_s.get())) [[unlikely]] {   // a destructor the sweep runs, on a source that dies with it: nothing armed, nothing read (README of core, rule 5)
            return;
        }
        if (when == time_point::max() || ::sgcl::detail::nonnull(_s)->stopped()) {   // a point at max() never fires (timer.h)
            return;
        }
        auto cur = ::sgcl::detail::nonnull(_s)->deadline.load();
        if (cur && cur->when <= when) {
            return;
        }
        tracked_ptr<detail::StopDeadline> d = make_tracked<detail::StopDeadline>();
        // rules-lint: ok the state stored is the source's own (*this's _s, held through the call); ordered by the seq_cst compare-exchange and fence below before _s's holder can go (a temporary source's included); on the early return d->cancel() stores null over it
        d->state.store(_s, std::memory_order_relaxed);
        d->when = when;
        d->timer = detail::add_timer(when, d, &detail::StopDeadline::fire);
        for (;;) {
            if (cur && cur->when <= when) {   // an earlier one armed meanwhile
                d->cancel();
                return;
            }
            if (::sgcl::detail::nonnull(_s)->deadline.compare_exchange_weak(cur, d)) {
                break;
            }
        }
        if (cur) {
            cur->cancel();
        }
        std::atomic_thread_fence(std::memory_order_seq_cst);   // the publication before the look at the signal (StopState::stop: the close before its look at the deadline)
        if (::sgcl::detail::nonnull(_s)->stopped()) {
            if (auto x = ::sgcl::detail::nonnull(_s)->deadline.exchange(nullptr)) {
                x->cancel();
            }
        }
    }
}

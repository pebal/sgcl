//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the write's idle bound of the
// transports that see their peer's progress exactly, the pair in memory
// (MemoryConn), the simulated network (SimConn) and an SSH channel
// (ChannelConn) (DESIGN 1276); the socket's own (SocketConn, DESIGN 1246)
// shares its test hook
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/weak_ptr.h>
#include <src/async/timer_state.h>   // add_weak_timer_keeping, timer_cancelled

#include <atomic>

namespace sgcl::inline v1::net::detail {
    // A test hook of the write's idle bound (DESIGN 1246, round 3; 1276): a
    // call at each wait of a write that arms the bound, with the wait's
    // point; the socket's between its read of the write deadline and its
    // store (SocketConn::_idle_arm), where a set_deadline of another thread
    // may fall; the tests also count the waits by it and move the clock from
    // the last one's point
    SGCL_API extern constinit std::atomic<void (*)(time_point)> idle_arm_test_hook;

    // What a wait of a write arms of the idle bound under a transport's
    // lock, done once the lock is let go of: the bound's new point, told to
    // the test hook above, and whether the direction's one timer of the
    // bound is to be made at it (none is armed at or before it; a timer is
    // never made under the lock, RULES 3.8)
    struct WriteIdleArm {
        time_point point;   // time_point() for none
        bool timer = false;
    };

    // One direction's idle bound, under its transport's lock: the point at
    // which the waiting write fails, set by its first wait and again by its
    // first wait after each progress of the peer's (the transport clears it
    // there), time_point() while no write waits under it; and the
    // direction's one timer of the bound, armed at or before that point and
    // kept while the point only moves later: it fires, finds the point later
    // and arms the rest, so that a timer is made once a bound at most, never
    // once a wait. The timer holds its transport weakly (RULES 3.4)
    struct WriteIdle {
        // What a fire of the timer asks of its transport
        enum class Fired {
            nothing,   // a timer replaced, or no write waits under the bound
            wake,      // the waiting write's point passed: its waits woken, its look fails it
            again,     // the point is later (progress since): the timer armed there
        };

        time_point end;
        time_point timer_at;
        tracked_ptr<async::detail::Timer> timer;

        // At a wait of a write, its deadline looked at before (that one
        // ends it unmarked): true when the bound's point has passed with no
        // progress since (the transport fails the write ETIMEDOUT, marked
        // for take_write_idle_cut); otherwise the bound armed when it is not
        // yet (`now` read once, the sum saturating, sgcl::duration's; its
        // point in arm, and the timer claimed when none is armed at or
        // before it), or cleared when it was taken away (zero) meanwhile
        template<class Now>
        bool passed(duration idle, Now&& now, WriteIdleArm& arm) noexcept {
            if (idle == duration::zero()) {
                end = time_point();
                return false;
            }
            if (end != time_point()) {
                if (now() < end) {
                    return false;
                }
                end = time_point();
                return true;
            }
            end = now() + idle;
            arm.point = end;
            if (timer_at == time_point() || timer_at > end) {
                timer_at = end;
                arm.timer = true;
            }
            return false;
        }

        // The timer made for arm after the lock, installed under it again
        // when its point is still the one claimed and the writing half is
        // open: the timer to cancel (one armed later, a bound made shorter;
        // or the new one, not installed)
        tracked_ptr<async::detail::Timer> install(const WriteIdleArm& arm, const tracked_ptr<async::detail::Timer>& t, bool open) noexcept {
            if (timer_at != arm.point || !open) {
                return t;
            }
            tracked_ptr<async::detail::Timer> old = timer;
            timer = t;
            return old;
        }

        // The writing half ended (close, close_write): the timer taken out
        // to be cancelled after the lock, the points cleared
        tracked_ptr<async::detail::Timer> drop() noexcept {
            tracked_ptr<async::detail::Timer> t = timer;
            timer = nullptr;
            timer_at = time_point();
            end = time_point();
            return t;
        }

        // A fire of the timer: the claimed one once its point has come (a
        // fire finding a later point claimed is of a timer replaced). The
        // writing half open or not: what the transport does after the lock
        Fired fired(time_point now, bool open, WriteIdleArm& again) noexcept {
            if (timer_at == time_point() || timer_at > now) {
                return Fired::nothing;
            }
            timer = nullptr;
            timer_at = time_point();
            if (end == time_point() || !open) {
                return Fired::nothing;
            }
            if (end <= now) {
                return Fired::wake;
            }
            timer_at = end;
            again.point = end;
            again.timer = true;
            return Fired::again;
        }

        // After the lock: the test hook told of the wait's point (`tell`;
        // a fire's rest is no wait), and the timer claimed made, held
        // weakly (fire is given the target's address); none when nothing
        // was claimed
        template<class T>
        static tracked_ptr<async::detail::Timer> make(const WriteIdleArm& arm, bool tell, const tracked_ptr<T>& target, void (*fire)(void*)) noexcept {
            if (auto hook = idle_arm_test_hook.load(std::memory_order_relaxed); hook && tell) [[unlikely]] {
                hook(arm.point);
            }
            if (!arm.timer) {
                return nullptr;
            }
            // rules-lint: ok E7: add_weak_timer_keeping wakes nothing: _refused closes a channel timer's channel alone, and this timer has a fire (DESIGN 1090, 1151)
            return async::detail::add_weak_timer_keeping(arm.point, weak_ptr<void>(target), fire);
        }

        // A timer taken out, cancelled (a flag and a count: no lock, no
        // allocation)
        static void cancel(const tracked_ptr<async::detail::Timer>& t) noexcept {
            if (t) {
                t->cancelled.store(true, std::memory_order_release);
                async::detail::timer_cancelled(*t);
            }
        }
    };
}

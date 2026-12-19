//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/rate_limiter.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/rate_limiter.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/rate_limiter_state.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <thread>

namespace sgcl::inline v1::async {
    namespace detail {
        double RateEpoch::tokens(int64_t w, int64_t now_t) const noexcept {
            switch (mode) {
                case RateMode::unlimited: return (double)burst;
                case RateMode::zero: return (double)w;
                case RateMode::finite: break;
            }
            return (double)(now_t + capacity - (w > now_t ? w : now_t)) / (double)interval;
        }

        auto RateEpoch::make(double limit, size_t burst, time_point now, double tokens) -> tracked_ptr<RateEpoch> {
            tracked_ptr<RateEpoch> e = make_tracked<RateEpoch>();
            e->limit = limit;
            e->burst = burst;
            e->base = ns_of(now);
            if (std::isinf(limit) && limit > 0) {
                e->mode = RateMode::unlimited;
                e->horizon = std::numeric_limits<int64_t>::max();
                return e;
            }
            if (!(limit > 0)) {   // zero, less, NaN: the burst once, never refilled
                e->mode = RateMode::zero;
                e->horizon = std::numeric_limits<int64_t>::max();
                double k = std::floor(tokens);
                e->word.store(k >= 9e18 ? std::numeric_limits<int64_t>::max() / 2 : k <= -9e18 ? -std::numeric_limits<int64_t>::max() / 2 : (int64_t)k, std::memory_order_relaxed);
                return e;
            }
            // the finest tick under which burst*T fits; whole nanoseconds at the least
            double t_ns = 1e9 / limit;
            int up = 10;
            for (; up > 0; --up) {
                double t = t_ns * (double)(int64_t(1) << up);
                if (t * (double)burst <= (double)RateCapacityMax && t <= (double)RateCapacityMax) {
                    break;
                }
            }
            double t = t_ns * (double)(int64_t(1) << up);
            e->up = up;
            e->interval = t >= (double)RateCapacityMax ? RateCapacityMax : t < 1 ? 1 : (int64_t)std::llround(t);
            double cap = (double)e->interval * (double)burst;
            e->capacity = cap >= (double)RateCapacityMax ? RateCapacityMax : (int64_t)cap;
            e->horizon = RateNowMax >> up;
            // tat = burst*T - tokens*T (now is tick 0): a full bucket at or below 0
            double w = (double)e->capacity - tokens * (double)e->interval;
            e->word.store(w >= (double)RateFar ? RateFar : w <= -(double)RateFar ? -RateFar : (int64_t)std::llround(w), std::memory_order_relaxed);
            return e;
        }
    }

    void rate_limiter::reservation::cancel() noexcept {
        detail::RateState::cancel(_r);
    }

    rate_limiter::rate_limiter(double per_second, size_t burst)
    : _s(make_tracked<detail::RateState>()) {
        _s->epoch.store(detail::RateEpoch::make(per_second, burst, clock::now(), (double)burst));
    }

    namespace {
        // allow()'s long way: an exchange lost to another thread (one
        // pause, then take() with its backoff) or an epoch to renew. Out of
        // line, so that allow() pays neither the renew's thread access nor
        // the backoff's setting on its own way (regress-modules 1: 33 ns a
        // call with them in its frame, base's inline allow 22). noexcept
        // although renew is not: only make_tracked can fail there, and it
        // ends the program rather than throw (the collector's limit)
        SGCL_NOINLINE bool allow_slow(const tracked_ptr<detail::RateState>& s, size_t n, time_point now, bool lost) noexcept {
            if (lost) {
                detail::Backoff<>()();
            }
            for (;;) {
                tracked_ptr<detail::RateEpoch> e = s->current();
                int64_t now_t = e->ticks(now);
                if (now_t >= 0) [[likely]] {
                    int64_t end, need;
                    switch (detail::RateState::take(*e, n, now_t, 0, end, need)) {
                        case detail::RateTry::taken: return true;
                        case detail::RateTry::refused:
                        case detail::RateTry::burst: return false;
                        case detail::RateTry::renew: break;
                    }
                }
                s->renew(e);
            }
        }
    }

    bool rate_limiter::allow(size_t n) noexcept {
        time_point now = clock::now();
        bool lost = false;
        {
            tracked_ptr<detail::RateEpoch> e = _s->current();
            int64_t now_t = e->ticks(now);
            if (now_t >= 0) [[likely]] {
                switch (detail::RateState::take_once(*e, n, now_t, lost)) {
                    case detail::RateTry::taken: return true;
                    case detail::RateTry::refused:
                    case detail::RateTry::burst: return false;
                    case detail::RateTry::renew: break;
                }
            }
        }
        return allow_slow(_s, n, now, lost);
    }

    void rate_limiter::set_limit(double per_second) {
        _s->change([per_second](double& limit, size_t&) { limit = per_second; });
    }

    void rate_limiter::set_burst(size_t burst) {
        _s->change([burst](double&, size_t& b) { b = burst; });
    }

    double rate_limiter::limit() const noexcept {
        double l = _s->current()->limit;
        return l > 0 ? l : 0;
    }

    size_t rate_limiter::burst() const noexcept {
        return _s->current()->burst;
    }

    double rate_limiter::tokens() const noexcept {
        time_point now = clock::now();
        for (;;) {
            tracked_ptr<detail::RateEpoch> e = _s->current();
            int64_t w = e->word.load(std::memory_order_relaxed);
            if (w == detail::RateFrozen) {
                std::this_thread::yield();
                continue;
            }
            int64_t now_t = e->ticks(now);
            if (now_t < 0) {
                now_t = detail::RateNowMax;
            }
            double k = e->tokens(w, now_t);
            return k > (double)e->burst ? (double)e->burst : k;
        }
    }

    auto rate_limiter::_reserve(size_t n, time_point now, duration max_wait, detail::RateTaken& r) const noexcept -> detail::RateTry {
        return _s->reserve(n, now, max_wait, r);
    }

    bool rate_limiter::waiter::_start(const tracked_ptr<detail::RateState>& s, size_t n, const stop_token& stop, reservation& r, result_type& result) {
        duration max_wait = duration::max();
        time_point now = clock::now();
        if (stop.stop_possible()) {
            if (stop.stop_requested()) {
                result = unexpected(rate_error(rate_error::reason::stopped));
                return true;
            }
            time_point d = detail::StopAccess::deadline(stop);
            if (d != time_point::max()) {
                max_wait = d > now ? duration(d - now) : duration::zero();
            }
        }
        switch (s->reserve(n, now, max_wait, r._r)) {
            case detail::RateTry::taken:
                break;
            case detail::RateTry::burst:
                result = unexpected(rate_error(rate_error::reason::burst));
                return true;
            default:
                result = unexpected(rate_error(rate_error::reason::deadline));
                return true;
        }
        return r.time() <= now;
    }
}

namespace sgcl::inline v1::async {
    auto rate_error::message() const noexcept -> string {
        switch (_reason) {
            case reason::stopped: return "stopped";
            case reason::deadline: return "the tokens would come after the deadline";
            case reason::burst: return "more tokens than the burst";
        }
        return "stopped";
    }

    auto rate_limiter::waiter::block(const tracked_ptr<detail::RateState>& s, size_t n, const stop_token& stop) -> result_type {
        reservation r;
        result_type result;
        if (_start(s, n, stop, r, result)) {
            return result;
        }
        if (!stop.stop_possible()) {
            sleep_until(r.time()).wait();
            return {};
        }
        if (select(timeout(r.time(), [] {}), stop.on_stop([] {})).wait() == 1) {
            r.cancel();
            return unexpected(rate_error(rate_error::reason::stopped));
        }
        return {};
    }

    auto rate_limiter::waiter::_sleep(reservation r, stop_token stop) -> task<result_type> {
        if (!stop.stop_possible()) {
            co_await sleep_until(r.time());
            co_return result_type();
        }
        if (co_await select(timeout(r.time(), [] {}), stop.on_stop([] {})) == 1) {
            r.cancel();
            co_return unexpected(rate_error(rate_error::reason::stopped));
        }
        co_return result_type();
    }
}

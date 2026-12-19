//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// load_shed.h: CoDel's control law (RFC 8289 §5) over the queue delay of
// requests
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/http/load_shed.h>
#include <sgcl/core/clock.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/status.h>
#include <src/net/detail/deadline.h>
#include <src/net/http/load_shed_state.h>
#include <src/net/http/request_state.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        constinit std::atomic<int64_t (*)(const request&)> load_shed_test_delay = {nullptr};

        // RFC 8289 §5.2's state of the queue in three words: the time the
        // delay went above target (first_above_time, plus an interval), and
        // in one word the dropping flag, the drops counted in the state
        // (count, 15 bits) and when the next is due (drop_next, in
        // microseconds from the state's start, 48 bits: 8.9 years); the
        // count when the state was entered last (lastcount). Times are the
        // state's own, from `origin`, plus one (0 is "none")
        struct LoadShedState {
            int64_t target_ns = 0;
            int64_t interval_ns = 0;
            function<http::priority(const request&)> priority;
            string retry_after;
            time_point origin;
            std::atomic<int64_t> first_above = 0;
            std::atomic<uint64_t> word = 0;
            std::atomic<uint32_t> lastcount = 0;
            std::atomic<uint64_t> shed = 0;
            // the probe of the scheduler's queue: when the one in flight
            // was spawned (0: none), the delay the last one measured and
            // when it ended
            std::atomic<int64_t> probe_sent = 0;
            std::atomic<int64_t> probe_delay = 0;
            std::atomic<int64_t> probe_done = 0;

            static constexpr uint32_t CountMax = 0x7fff;

            SGCL_INLINE_HOT int64_t at(time_point t) const noexcept {
                return std::chrono::duration_cast<std::chrono::nanoseconds>(t - origin).count() + 1;
            }

            SGCL_INLINE_HOT static uint64_t pack(int64_t next_us, uint32_t count, bool dropping) noexcept {
                return (uint64_t(next_us) << 16) | (uint64_t(count) << 1) | (dropping ? 1u : 0u);
            }

            // control_law(t, count): t + INTERVAL / sqrt(count), microseconds
            SGCL_INLINE_HOT int64_t control_law(int64_t t_us, uint32_t count) const noexcept {
                return t_us + int64_t(double(interval_ns / 1000) / std::sqrt(double(count)));
            }

            // Whether the request at time t (ns), its delay above target or
            // not, is to be dropped: dodequeue's ok_to_drop and dequeue's
            // two branches, one request a dequeue
            bool codel(int64_t t, bool above) noexcept {
                bool ok = false;
                const int64_t fa = first_above.load(std::memory_order_relaxed);
                if (!above) {
                    if (fa) {
                        first_above.store(0, std::memory_order_relaxed);
                    }
                } else if (fa == 0) {
                    int64_t none = 0;
                    first_above.compare_exchange_strong(none, net::detail::deadline_after(t, interval_ns), std::memory_order_relaxed);   // max(): never
                } else if (t >= fa) {
                    ok = true;
                }
                const int64_t t_us = t / 1000;
                uint64_t w = word.load(std::memory_order_relaxed);
                for (;;) {
                    const bool dropping = w & 1;
                    const uint32_t count = uint32_t(w >> 1) & CountMax;
                    const int64_t next_us = int64_t(w >> 16);
                    if (dropping) {
                        if (!ok) {
                            // below target: the dropping state left
                            if (word.compare_exchange_weak(w, pack(next_us, count, false), std::memory_order_relaxed)) {
                                return false;
                            }
                            continue;
                        }
                        if (t_us < next_us) {
                            return false;
                        }
                        const uint32_t c = count < CountMax ? count + 1 : CountMax;
                        if (word.compare_exchange_weak(w, pack(control_law(next_us, c), c, true), std::memory_order_relaxed)) {
                            return true;
                        }
                        continue;
                    }
                    if (!ok) {
                        return false;
                    }
                    // the dropping state entered: the rate of its last cycle
                    // taken again when that was recent (the Linux variant)
                    const int64_t delta = int64_t(count) - int64_t(lastcount.load(std::memory_order_relaxed));
                    uint32_t c = 1;
                    if (delta > 1 && t_us - next_us < 16 * (interval_ns / 1000)) {
                        c = uint32_t(delta);
                    }
                    if (word.compare_exchange_weak(w, pack(control_law(t_us, c), c, true), std::memory_order_relaxed)) {
                        lastcount.store(c, std::memory_order_relaxed);
                        return true;
                    }
                }
            }
        };

        // A task on the scheduler's queue: how long it waited to run is the
        // delay of a task made ready now
        async::task<> shed_probe(tracked_ptr<LoadShedState> s, int64_t sent) {
            const int64_t t = s->at(sgcl::clock::now());
            s->probe_delay.store(t - sent, std::memory_order_relaxed);
            s->probe_done.store(t, std::memory_order_relaxed);
            s->probe_sent.store(0, std::memory_order_release);
            co_return;
        }

        // The queue delay of a request now (ns): its own since its head, or
        // the probe's, the greater; a probe started when one is due
        int64_t queue_delay(const tracked_ptr<LoadShedState>& s, const request& r, int64_t t) {
            if (auto hook = load_shed_test_delay.load(std::memory_order_relaxed)) [[unlikely]] {
                const int64_t d = hook(r);
                if (d >= 0) {
                    return d;
                }
            }
            const RequestImpl& req = *RequestAccess::impl(r);
            int64_t own = req.received == time_point() ? 0 : t - s->at(req.received);
            const int64_t sent = s->probe_sent.load(std::memory_order_acquire);
            const int64_t done = s->probe_done.load(std::memory_order_relaxed);
            int64_t probe = 0;
            if (sent) {
                probe = t - sent;   // still waiting: at least that long
            } else if (t - done >= s->interval_ns / 8) {
                int64_t none = 0;
                if (s->probe_sent.compare_exchange_strong(none, t, std::memory_order_acq_rel)) {
                    async::go(shed_probe(s, t));
                }
            }
            if (done && t - done < s->interval_ns) {
                probe = std::max(probe, s->probe_delay.load(std::memory_order_relaxed));
            }
            return std::max(own, probe);
        }
    }

    load_shed::load_shed(const load_shed_options& o)
    : _s(make_tracked<detail::LoadShedState>()) {
        _s->target_ns = std::max<int64_t>(o.target.nanoseconds(), 0);
        _s->interval_ns = std::max<int64_t>(o.interval.nanoseconds(), 1000);
        _s->priority = o.priority;
        _s->retry_after = string(std::to_string(o.retry_after > 0 ? o.retry_after : 1));
        _s->origin = sgcl::clock::now();
    }

    uint64_t load_shed::shed() const noexcept {
        return _s->shed.load(std::memory_order_relaxed);
    }

    auto load_shed::_wrap(detail::Step next) const -> detail::Step {
        return [s = _s, next = std::move(next)](request& r, response_writer& w) -> optional<async::task<>> {
            const http::priority p = s->priority ? s->priority(r) : http::priority::normal;
            if (p == http::priority::critical) {
                return next(r, w);
            }
            const int64_t t = s->at(sgcl::clock::now());
            const int64_t delay = detail::queue_delay(s, r, t);
            const bool above = delay >= s->target_ns && delay > 0;
            const bool drop = s->codel(t, above) || (p == http::priority::low && above);
            if (!drop) [[likely]] {
                return next(r, w);
            }
            s->shed.fetch_add(1, std::memory_order_relaxed);
            w.set_header("Retry-After", s->retry_after);
            w.problem(status::service_unavailable);
            return nullopt;
        };
    }
}

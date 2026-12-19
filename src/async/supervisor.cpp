//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/supervisor.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/retry.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/supervisor.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <src/async/supervisor_state.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <string>
#include <utility>

namespace sgcl::inline v1::async {
    supervisor::supervisor(supervisor_options options)
    : _s(make_tracked<State>(std::move(options))) {
    }

    size_t supervisor::children() const noexcept {
        return _s->children.size();
    }

    void supervisor::_add(detail::SupervisedChild child) const {
        if (_s->running.load(std::memory_order_acquire)) {
            throw logic_error("sgcl::async::supervisor: a child added while the supervisor runs");
        }
        _s->children.push_back(std::move(child));
    }

    void supervisor::_report(const State& s, const child_exit& e) {
        if (s.options.on_exit) {
            s.options.on_exit(e);
        } else if (e.failed) {
            std::fprintf(stderr, "sgcl::async::supervisor %s: child %s failed: %s; %s\n", s.options.name.c_str(), e.child.c_str(),
                         e.error.c_str(), e.restarting ? "restarting" : "not restarted");
        }
    }

    auto supervisor::_run(tracked_ptr<State> s, stop_token stop) -> task<expected<void, supervisor_error>> {
        bool expected_idle = false;
        if (!s->running.compare_exchange_strong(expected_idle, true, std::memory_order_acq_rel)) {
            throw logic_error("sgcl::async::supervisor: run while it runs");
        }
        struct Done {
            State& s;
            ~Done() {
                if (!detail::dies_in_sweep(&s)) {   // run by the sweep (an abandoned run): nothing of a state that dies with the frame (README, rule 5)
                    s.running.store(false, std::memory_order_release);
                }
            }
        } done{*s};
        const size_t n = s->children.size();
        channel<detail::ChildEnd> ends(n ? n : 1);
        vector<detail::RunningChild> kids(n);
        uint64_t starts = 0;
        size_t up = 0;
        deque<time_point> restarts;
        deque<detail::ChildEnd> deferred;   // ends a group's stop received of children outside the group, for the loop
        duration previous_delay;

        auto start_child = [&](size_t i) {
            detail::RunningChild& k = kids[i];
            k.source.emplace(stop);
            k.start = ++starts;
            k.up = true;
            k.stopping = false;
            ++up;
            try {
                go(s->children[i].start(k.source->token(), ends, i, k.start));
            } catch (const std::exception& e) {
                // the factory threw: an end of its own, failed
                (void)ends.try_send(detail::ChildEnd{i, k.start, true, string(e.what())});
            }
        };
        // The children of [from, n) stopped and their ends received, but the one ended already
        auto stop_from = [&](size_t from, bool restarting) -> task<> {
            for (size_t j = from; j < n; ++j) {
                if (kids[j].up) {
                    kids[j].stopping = true;
                    kids[j].source->request_stop();
                }
            }
            for (;;) {
                bool waiting = false;
                for (size_t j = from; j < n; ++j) {
                    waiting |= kids[j].up;
                }
                if (!waiting) {
                    co_return;
                }
                optional<detail::ChildEnd> e = co_await ends.receive();
                if (e && e->index < from) {
                    deferred.push_back(std::move(*e));   // not of the group: the loop's
                    continue;
                }
                if (e && kids[e->index].up && kids[e->index].start == e->start) {
                    kids[e->index].up = false;
                    --up;
                    _report(*s, child_exit{s->children[e->index].name, e->failed, e->error,
                                           restarting && s->children[e->index].restart != child_restart::temporary});
                }
            }
        };

        for (size_t i = 0; i < n; ++i) {
            start_child(i);
        }
        for (;;) {
            if (up == 0) {
                co_return expected<void, supervisor_error>();
            }
            optional<detail::ChildEnd> got;
            bool stopped = false;
            if (!deferred.empty()) {
                got.emplace(std::move(deferred.front()));
                deferred.pop_front();
            } else if (stop.stop_possible()) {
                co_await select(ends.on_receive([&](detail::ChildEnd e) { got.emplace(std::move(e)); }),
                                stop.on_stop([&] { stopped = true; }));
            } else {
                got = co_await ends.receive();
            }
            if (stopped || stop.stop_requested()) {
                if (got && kids[got->index].up && kids[got->index].start == got->start) {
                    kids[got->index].up = false;
                    --up;
                    _report(*s, child_exit{s->children[got->index].name, got->failed, got->error, false});
                }
                co_await stop_from(0, false);
                co_return expected<void, supervisor_error>();
            }
            if (!got) {
                continue;
            }
            detail::ChildEnd e = std::move(*got);
            detail::RunningChild& k = kids[e.index];
            if (!k.up || k.start != e.start) {
                continue;   // an end of an earlier start
            }
            k.up = false;
            --up;
            const detail::SupervisedChild& c = s->children[e.index];
            bool again = c.restart == child_restart::permanent || (c.restart == child_restart::transient && e.failed);
            // the restarts of the period, this one counted
            time_point now = clock::now();
            if (again) {
                while (!restarts.empty() && now - restarts.front() > s->options.within) {
                    restarts.pop_front();
                }
                restarts.push_back(now);
            }
            bool give_up = again && restarts.size() > s->options.max_restarts;
            _report(*s, child_exit{c.name, e.failed, e.error, again && !give_up});
            if (!again) {
                continue;
            }
            if (give_up) {
                co_await stop_from(0, false);
                co_return unexpected(supervisor_error(c.name, e.error, s->options.max_restarts, s->options.within));
            }
            // the group of the restart
            size_t from = e.index, to = e.index + 1;
            if (s->options.strategy == restart_strategy::one_for_all) {
                from = 0;
                to = n;
            } else if (s->options.strategy == restart_strategy::rest_for_one) {
                to = n;
            }
            if (to - from > 1) {
                co_await stop_from(from, true);
            }
            // the spacing: the n-th restart of the period waits the n-th delay
            duration d = detail::retry_delay(s->options.backoff, restarts.size(), previous_delay, detail::retry_uniform());
            previous_delay = d;
            if (d > duration::zero()) {
                bool cut = false;
                if (stop.stop_possible()) {
                    co_await select(timeout(d, [] {}), stop.on_stop([&] { cut = true; }));
                } else {
                    co_await sleep(d);
                }
                if (cut || stop.stop_requested()) {
                    co_await stop_from(0, false);
                    co_return expected<void, supervisor_error>();
                }
            }
            for (size_t j = from; j < to; ++j) {
                const detail::SupervisedChild& cj = s->children[j];
                // in a group, a temporary sibling that was stopped stays down; one that ended on its own
                // was handled at its end
                if (j != e.index && cj.restart == child_restart::temporary) {
                    continue;
                }
                if (j != e.index && !kids[j].stopping) {
                    continue;   // it was not running: it ended for good before
                }
                start_child(j);
            }
        }
    }
}

namespace sgcl::inline v1::async {
    supervisor_error::supervisor_error(const string& child, const string& error, size_t restarts, duration within)
    : _child(child)
    , _error(error)
    , _restarts(restarts)
    , _within(within) {
    }

    auto supervisor_error::message() const -> string {
        // the child's name and its last error are the program's text: escaped
        std::string s = "the child ";
        sgcl::detail::append_escaped_controls(s, _child.as_string_view());
        s += " ended more than ";
        s += std::to_string(_restarts);
        s += " times within ";
        s += _within.to_string().as_string_view();
        if (!_error.empty()) {
            s += ": ";
            sgcl::detail::append_escaped_controls(s, _error.as_string_view());
        }
        return string(s);
    }
}

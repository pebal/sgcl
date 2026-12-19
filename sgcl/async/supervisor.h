//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/retry.h>
#include <sgcl/async/stop_token.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A supervisor of tasks, Erlang/OTP's: children started in order from
    // their factories and started again when they end, by a strategy, until
    // the restarts come too often. A long-lived consumer (a subscription, a
    // client that keeps a connection, a watcher of files) is a child that
    // gets up after a failure instead of dying quietly; a supervisor's run()
    // is itself a child of another, so the supervisors make a tree, and a
    // subtree that gives up is a failed child of its parent.
    //
    // How it is made: the run is one task. Each child runs under a stop
    // source of its own, a child of the run's token, in a small task that
    // awaits it and sends its end (which child, which start, failed or not,
    // the error's text) on a channel the run receives from. A child stops
    // only through its token (a dropped task runs to its end, DESIGN 302):
    // a restart of several children requests the stop of the ones still
    // running and receives their ends before it starts them again, in
    // order. The restarts of the last `within` are kept; one past
    // max_restarts stops every child, receives their ends and ends the run
    // with supervisor_error. The n-th restart within the period waits the
    // retry policy's n-th delay first (the wait ended by the stop). No
    // root anywhere: the children's tasks hold the run's state by tracked
    // words, so a tree nobody waits for is collected whole once it ends.

    enum class restart_strategy : uint8_t {
        one_for_one,    // the child that ended is started again
        one_for_all,    // every child is stopped and started again
        rest_for_one    // the child and the ones started after it
    };

    enum class child_restart : uint8_t {
        permanent,      // started again whenever it ends
        transient,      // started again only after a failure
        temporary       // never started again
    };

    // The end of a child, as on_exit is told of it
    struct child_exit {
        string child;
        bool failed = false;       // an exception, or an expected holding an error
        string error;              // its what(), or its message()
        bool restarting = false;   // whether it is started again
    };

    // Why a run gave up: the restarts came too often
    class SGCL_TYPE_VISIBLE supervisor_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_API supervisor_error(const string& child, const string& error, size_t restarts, duration within);

        SGCL_API string message() const;

        SGCL_INLINE_HOT const string& child() const noexcept {
            return _child;
        }

        SGCL_INLINE_HOT const string& error() const noexcept {
            return _error;
        }

    private:
        string _child;
        string _error;
        size_t _restarts;
        duration _within;
    };

    struct supervisor_options {
        restart_strategy strategy = restart_strategy::one_for_one;
        size_t max_restarts = 3;                       // more restarts than this ...
        duration within = std::chrono::seconds(5);     // ... within this end the run
        retry_policy backoff;                          // the waits before the restarts (attempts and max_elapsed not read)
        string name;                                   // in the line of a failure
        function<void(const child_exit&)> on_exit;     // told of every end; without it a line on stderr per failure
    };

    namespace detail {
        // What a child gave: nothing, or the text of its failure
        template<class R>
        SGCL_INLINE_HOT optional<string> supervised_failure(const R& r) {
            if constexpr (requires { r.has_value(); r.error(); }) {
                if (!r.has_value()) {
                    if constexpr (requires { string(r.error().message()); }) {
                        return string(r.error().message());
                    } else {
                        return string("an error");
                    }
                }
            }
            return nullopt;
        }

        struct ChildEnd {
            size_t index = 0;
            uint64_t start = 0;
            bool failed = false;
            string error;
        };

        // A child's task awaited, its end sent to the run
        template<class T>
        task<> supervise(task<T> t, channel<ChildEnd> ends, size_t index, uint64_t start) {
            ChildEnd end{index, start, false, string()};
            try {
                if constexpr (std::is_void_v<T>) {
                    co_await t;
                } else {
                    T r = co_await t;
                    if (optional<string> e = supervised_failure(r)) {
                        end.failed = true;
                        end.error = std::move(*e);
                    }
                }
            } catch (const std::exception& e) {
                end.failed = true;
                end.error = string(e.what());
            } catch (...) {
                end.failed = true;
                end.error = string("an exception");
            }
            co_await ends.send(std::move(end));
        }

        struct SupervisedChild {
            string name;
            function<task<>(stop_token, channel<ChildEnd>, size_t, uint64_t)> start;   // the factory called and its task supervised
            child_restart restart;
        };

        struct SupervisorState;   // src/async/supervisor_state.h (the library's alone)

        // A running child: its stop source and its start, for the ends of
        // earlier starts to be told apart
        struct RunningChild {
            optional<stop_source> source;
            uint64_t start = 0;
            bool up = false;
            bool stopping = false;   // stopped by the run for a restart of a group
        };
    }

    class supervisor {
        using State = detail::SupervisorState;

    public:
        SGCL_API explicit supervisor(supervisor_options options = {});

        supervisor(const supervisor&) noexcept = default;
        supervisor(supervisor&&) noexcept = default;
        supervisor& operator=(const supervisor&) noexcept = default;
        supervisor& operator=(supervisor&&) noexcept = default;

        SGCL_INLINE_HOT friend bool operator==(const supervisor& a, const supervisor& b) noexcept {
            return a._s == b._s;
        }

        // A child: `start` a coroutine function taking the child's stop
        // token (or nothing), giving task<> or task<expected<void, E>>.
        // Added before run(); logic_error while a run goes on
        template<class F>
        void add(string name, F start, child_restart restart = child_restart::permanent) const {
            _add(detail::SupervisedChild{std::move(name),
                function<task<>(stop_token, channel<detail::ChildEnd>, size_t, uint64_t)>(
                    [start = std::move(start)](stop_token t, channel<detail::ChildEnd> ends, size_t index, uint64_t n) mutable -> task<> {
                        if constexpr (std::is_invocable_v<F&, stop_token>) {
                            return detail::supervise(start(std::move(t)), std::move(ends), index, n);
                        } else {
                            return detail::supervise(start(), std::move(ends), index, n);
                        }
                    }),
                restart});
        }

        // The children added
        SGCL_API size_t children() const noexcept;

        // Starts the children in order and keeps them up: a value when the
        // token is stopped (every child stopped and its end received) or when
        // every child has ended for good; supervisor_error when the restarts
        // pass max_restarts within `within`, every child stopped first. A
        // task: `co_await s.run(token)`, `s.run(token).wait()` on a thread
        // rules-lint: ok never empty: its one constructor makes the state (src/async/supervisor.cpp), a move copies the word (H3 cannot see that body)
        task<expected<void, supervisor_error>> run(stop_token stop = stop_token()) const {
            return _run(_s, std::move(stop));
        }

    private:
        // A child at the end of the list; logic_error while a run goes on
        SGCL_API void _add(detail::SupervisedChild child) const;

        SGCL_API static void _report(const State& s, const child_exit& e);

        SGCL_API static task<expected<void, supervisor_error>> _run(tracked_ptr<State> s, stop_token stop);

        tracked_ptr<State> _s;
    };
}

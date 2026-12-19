//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/async/coroutine.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A circuit breaker (resilience4j, sony/gobreaker, Polly): calls to a
    // service that is failing are refused for a while instead of piling up
    // on it. Closed, every call goes through and its outcome is counted in a
    // window of the last calls; when the share of failures, or of calls
    // slower than a bound, reaches its threshold (after a minimum of calls)
    // the circuit opens. Open, every call is refused at once with
    // circuit_open, until open_for has passed; then it is half-open and lets
    // a few trial calls through: all of them succeeding closes it, any of
    // them failing opens it again.
    //
    // How it is made: the state, its generation and the half-open state's
    // trials let through in one atomic word, read by every call without a
    // lock, so that a trial is taken only in the generation its caller
    // read; the window, a ring of the last outcomes with the
    // counts of failures and slow calls in it, under a small lock taken once
    // per call's end (gobreaker and resilience4j lock the same way). Every
    // call carries the generation it was let through in: an outcome of an
    // earlier state (a call let through while closed that ends after the
    // circuit opened) is not counted.

    enum class circuit_state : uint8_t {
        closed,      // calls go through, their outcomes counted
        open,        // calls refused
        half_open    // a few trial calls go through
    };

    // The error of a call the breaker refused
    class SGCL_TYPE_VISIBLE circuit_open {
    public:
        using families = sgcl::families<sgcl::family::error>;
        SGCL_INLINE_HOT string message() const noexcept {
            return "the circuit is open";
        }

        friend bool operator==(const circuit_open&, const circuit_open&) noexcept = default;
    };

    struct circuit_options {
        double failure_rate = 0.5;                            // the share of failures in the window that opens it
        double slow_rate = 1.0;                               // the share of slow calls that opens it
        duration slow_call = duration::zero();                // a call that takes longer is slow; 0: none is
        size_t window = 100;                                  // the last calls counted, at least 1
        size_t minimum_calls = 10;                            // the calls in the window before the shares are judged
        duration open_for = std::chrono::seconds(30);         // how long it stays open before trials
        size_t half_open_calls = 1;                           // the trial calls of the half-open state, at least 1, at most 16777215
        function<void(circuit_state)> on_change;              // told of every change of state, outside the lock
    };

    namespace detail {
        // Called by allow() in the half-open state between its look at the
        // word and its compare-exchange, when set: a test's way to change
        // the state under a trial's taking
        SGCL_API extern constinit std::atomic<void (*)()> breaker_trial_test_hook;

        struct BreakerState;   // src/async/circuit_breaker_state.h (the library's alone)

        template<class R>
        inline constexpr bool breaker_is_expected = false;

        template<class V, class E>
        inline constexpr bool breaker_is_expected<expected<V, E>> = true;

        // The failure of a result without a predicate: an expected holding an
        // error; any other result is a success
        struct BreakerOnError {
            template<class R>
            SGCL_INLINE_HOT bool operator()(const R& r) const noexcept {
                if constexpr (breaker_is_expected<R>) {
                    return !r.has_value();
                } else {
                    return false;
                }
            }
        };

        template<class X>
        struct BreakerTaskValue {
            using type = X;
        };

        template<class X>
        struct BreakerTaskValue<task<X>> {
            using type = X;
        };
    }

    class circuit_breaker {
        using State = detail::BreakerState;

    public:
        SGCL_API explicit circuit_breaker(circuit_options options = {});

        circuit_breaker(const circuit_breaker&) noexcept = default;
        circuit_breaker(circuit_breaker&&) noexcept = default;
        circuit_breaker& operator=(const circuit_breaker&) noexcept = default;
        circuit_breaker& operator=(circuit_breaker&&) noexcept = default;

        SGCL_INLINE_HOT friend bool operator==(const circuit_breaker& a, const circuit_breaker& b) noexcept {
            return a._s == b._s;
        }

        // f called through the breaker: refused with circuit_open when the
        // circuit is open (or the half-open state's trials are taken), else
        // called, timed and counted. A failure is an expected holding an
        // error, an exception (rethrown), or what is_failure says of the
        // result. f returns R: the call gives expected<R, circuit_open>; f is
        // a coroutine function giving task<R>: the call gives a task of it
        template<class F, class P = detail::BreakerOnError>
        auto call(F f, P is_failure = {}) const {
            if constexpr (detail::TaskFactory<F>) {
                using R = typename detail::BreakerTaskValue<std::remove_cvref_t<std::invoke_result_t<F&>>>::type;
                static_assert(!std::is_void_v<R>, "a call through a circuit breaker gives a result to judge: a task of a value");
                return _co_call<R>(_s, std::move(f), std::move(is_failure));
            } else {
                using R = std::remove_cvref_t<std::invoke_result_t<F&>>;
                static_assert(!std::is_void_v<R>, "a call through a circuit breaker gives a result to judge");
                uint64_t gen;
                if (!_allow(_s, gen)) {
                    return expected<R, circuit_open>(unexpected(circuit_open()));
                }
                time_point start = clock::now();
                optional<expected<R, circuit_open>> r;
                bool failed = true;
                try {
                    r.emplace(std::in_place, f());
                    failed = is_failure(**r);
                } catch (...) {
                    _end(_s, gen, start, true);
                    throw;
                }
                _end(_s, gen, start, failed);   // outside the try: an on_change that throws comes out, the call counted once
                return std::move(*r);
            }
        }

        // Whether a call would go through now (the half-open state's trials
        // are not taken by the look)
        SGCL_API bool allows() const noexcept;

        SGCL_API circuit_state state() const noexcept;

        // Closed now, the window cleared
        void reset() const {
            _force(circuit_state::closed);
        }

        // Open now, for open_for from now
        void trip() const {
            _force(circuit_state::open);
        }

        SGCL_API const circuit_options& options() const noexcept;

    private:
        SGCL_API static circuit_options _checked(circuit_options o);

        // A call let through or not (the state's allow), and its end
        // recorded: the templates' two calls into the library
        SGCL_API static bool _allow(const tracked_ptr<State>& s, uint64_t& gen);

        SGCL_API static void _end(const tracked_ptr<State>& s, uint64_t gen, time_point start, bool failed);

        SGCL_API void _force(circuit_state to) const;

        template<class R, class F, class P>
        static task<expected<R, circuit_open>> _co_call(tracked_ptr<State> s, F f, P is_failure) {
            uint64_t gen;
            if (!_allow(s, gen)) {
                co_return unexpected(circuit_open());
            }
            time_point start = clock::now();
            optional<R> r;
            bool failed = true;
            try {
                r.emplace(co_await f());
                failed = is_failure(*r);   // a predicate that throws: a failure, counted, as f's own throw is
            } catch (...) {
                _end(s, gen, start, true);
                throw;
            }
            _end(s, gen, start, failed);
            co_return expected<R, circuit_open>(std::in_place, std::move(*r));
        }

        tracked_ptr<State> _s;
    };
}

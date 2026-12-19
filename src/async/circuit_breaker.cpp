//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/circuit_breaker.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/circuit_breaker.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <src/async/circuit_breaker_state.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail {
        constinit std::atomic<void (*)()> breaker_trial_test_hook = {nullptr};
    }

    circuit_breaker::circuit_breaker(circuit_options options)
    : _s(make_tracked<State>(_checked(std::move(options)))) {
    }

    bool circuit_breaker::allows() const noexcept {
        uint64_t w = _s->word.load(std::memory_order_acquire);   // one look: the state and its trials together
        switch (State::state_of(w)) {
            case circuit_state::closed: return true;
            case circuit_state::half_open: return State::trials_of(w) < _s->options.half_open_calls;
            case circuit_state::open: break;
        }
        int64_t since = clock::now().time_since_epoch().count() - _s->opened_at.load(std::memory_order_acquire);
        return since >= std::chrono::duration_cast<time_point::duration>(std::chrono::nanoseconds(_s->options.open_for)).count();
    }

    auto circuit_breaker::state() const noexcept -> circuit_state {
        return _s->state();
    }

    auto circuit_breaker::options() const noexcept -> const circuit_options& {
        return _s->options;
    }

    auto circuit_breaker::_checked(circuit_options o) -> circuit_options {
        if (o.window == 0 || o.half_open_calls == 0) {
            throw invalid_argument("sgcl::async::circuit_breaker: window and half_open_calls at least 1");
        }
        if (o.half_open_calls > State::MaxTrials) {
            throw invalid_argument("sgcl::async::circuit_breaker: half_open_calls at most 16777215");
        }
        return o;
    }

    bool circuit_breaker::_allow(const tracked_ptr<State>& s, uint64_t& gen) {
        return s->allow(gen);
    }

    void circuit_breaker::_end(const tracked_ptr<State>& s, uint64_t gen, time_point start, bool failed) {
        bool slow = s->options.slow_call > duration::zero() && clock::now() - start > std::chrono::nanoseconds(s->options.slow_call);
        s->record(gen, failed, slow);
    }

    void circuit_breaker::_force(circuit_state to) const {
        optional<circuit_state> changed;
        _s->lock.lock();
        uint64_t w = _s->word.load(std::memory_order_acquire);
        circuit_state from = State::state_of(w);
        if (_s->change_to(State::gen_of(w), from, to) && from != to) {   // the same state: the window, the trials and the open time anew
            changed = to;
        }
        _s->lock.unlock();
        if (changed) {
            _s->told(*changed);
        }
    }
}

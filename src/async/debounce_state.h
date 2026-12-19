//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>

#include <atomic>
#include <cstdint>
#include <utility>

// The library's own (src/, never installed): the state of the types of
// sgcl/async/debounce.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)

namespace sgcl::inline v1::async {
    namespace detail {
        struct PaceState {
            PaceState(duration period, function<task<>()> f, const stop_token& stop)
            : period(period)
            , f(std::move(f))
            , stop(stop) {
            }

            const duration period;
            function<task<>()> f;
            const stop_token stop;
            std::atomic<int64_t> deadline = {0};     // the clock's ticks: when the call pending fires
            std::atomic<uint64_t> calls = {0};       // calls made, a round's look
            std::atomic<uint64_t> fired = {0};       // calls covered by a run of f
            std::atomic<bool> running = {false};     // a timer task runs
            std::atomic<int64_t> next_free = {INT64_MIN};   // throttle: the earliest a leading call runs again
        };
    }
}

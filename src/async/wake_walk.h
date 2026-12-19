//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A walk of wakes on a caller that is not quiet (DESIGN 1119, 1130): rule 5
// of async keeps a wake potentially throwing (a start of the workers the
// system refuses is std::system_error, the woken task queued for their next
// start), and a walk that stopped at the first throw would leave the waiters
// after it unwoken for good. Every step of the walk runs in a try; the first
// error is kept and rethrown after the walk, the later ones dropped (the same
// refusal, their tasks queued as well). A cold path's helper: one
// exception_ptr on the caller's stack, made only on an error
#pragma once

#include <exception>
#include <utility>

namespace sgcl::inline v1::async::detail {
    class WakeWalk {
    public:
        WakeWalk() noexcept = default;
        WakeWalk(const WakeWalk&) = delete;
        WakeWalk& operator=(const WakeWalk&) = delete;

        // One step of the walk: what it throws kept when it is the first
        template<class F>
        void operator()(F&& step) noexcept {
            try {
                std::forward<F>(step)();
            } catch (...) {
                if (!_first) {
                    _first = std::current_exception();
                }
            }
        }

        // After the walk: the first error rethrown, if a step threw
        void rethrow() {
            if (_first) {
                std::rethrow_exception(_first);
            }
        }

    private:
        std::exception_ptr _first;
    };
}

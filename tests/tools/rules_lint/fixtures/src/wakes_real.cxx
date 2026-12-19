// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W4 and W5 over the library's own wakes (DESIGN 1130),
// src/wakes.cxx's codes on the real headers: a channel's close and try_send, an event's set, a coroutine whose loop
// wakes (a task runs on a worker, where a wake starts no thread: W5 leaves it out) and a QuietWakes scope. Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/event.h>
#include <sgcl/core/vector.h>

namespace sgcl::fixture_w3_real {
    void ends(const async::channel<int>& ch) noexcept {
        ch.close();  // expect: W4: a channel's close
    }

    void ends_quietly(const async::channel<int>& ch) noexcept {
        async::detail::QuietWakes quiet;
        ch.close();  // expect: none: quiet
    }

    bool offers(const async::channel<int>& ch) noexcept {
        return ch.try_send(1);  // expect: W4: a channel's try_send
    }

    void walks(const vector<async::event>& all) {
        for (const auto& e : all) {
            e.set();  // expect: W5: a walk of sets
        }
    }

    async::task<> walks_on_a_worker(vector<async::event> all) {
        for (const auto& e : all) {
            e.set();  // expect: none: a coroutine's, on a worker
        }
        co_return;
    }
}

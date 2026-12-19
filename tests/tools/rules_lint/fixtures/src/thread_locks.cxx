// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W9 (information, package 1506; RULES 3.10): in a
// coroutine, a std guard or a lock() of a thread lock whose hold spans a co_await; none where the hold ends before
// the suspension (an unlock, the block's end) and none for a lock of sgcl::async. Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include <coroutine>
#include <mutex>

namespace sgcl::async {
    struct gate {  // a lock of sgcl::async (async::mutex's form, by its namespace)
        void lock();
        void unlock();
    };
}

namespace sgcl::fixture_tlocks {
    struct Job {
        struct promise_type {
            Job get_return_object() noexcept {
                return {};
            }
            std::suspend_never initial_suspend() noexcept {
                return {};
            }
            std::suspend_never final_suspend() noexcept {
                return {};
            }
            void return_void() noexcept {
            }
            void unhandled_exception() noexcept {
            }
        };
    };
    struct Holder {
        std::mutex m;
        async::gate g;
        int n = 0;
    };
    Job holds_across(Holder& h) {
        std::lock_guard lock(h.m);
        co_await std::suspend_always{};  // expect: W9: a std::mutex's guard across the suspension
        ++h.n;
    }
    Job releases_before(Holder& h) {
        std::unique_lock lock(h.m);
        ++h.n;
        lock.unlock();
        co_await std::suspend_always{};
    }
    Job scoped_before(Holder& h) {
        {
            std::lock_guard lock(h.m);
            ++h.n;
        }
        co_await std::suspend_always{};
    }
    Job async_held(Holder& h) {
        std::lock_guard lock(h.g);
        co_await std::suspend_always{};
    }
    Job locked_across(Holder& h) {
        h.m.lock();
        co_await std::suspend_always{};  // expect: W9: lock() held to its unlock()
        h.m.unlock();
    }
    // a guard made by a functional cast (fix round 1)
    Job cast_guard(Holder& h) {
        auto lock = std::unique_lock(h.m);
        co_await std::suspend_always{};  // expect: W9: a guard made by a functional cast, held across the suspension
        ++h.n;
    }
    Job braced_guard(Holder& h) {
        auto lock = std::unique_lock{h.m};
        co_await std::suspend_always{};  // expect: W9: the braced form of the same
        ++h.n;
    }
    Job cast_guard_released(Holder& h) {
        auto lock = std::unique_lock(h.m);
        ++h.n;
        lock.unlock();
        co_await std::suspend_always{};
    }
}

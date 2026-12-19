//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The workers' start refused, as std::thread refuses one in a process at its
// limit of threads (the scheduler's test hook, async::detail::
// scheduler_start_test_hook), and the hook cleared on every way out of a
// test (DESIGN 1130). A test stops the workers alone (detail::
// scheduler_instance().stop()), with its tasks suspended in their waits,
// refuses their start, makes the call that wakes, clears the hook and starts
// the workers again (scheduler::workers()): a wake that cannot start them
// queues its task for that start. The reactor's start refused the same way
// (RefusedReactorStart, the reactor's hook, DESIGN 1151). A hook answers
// true to refuse and throws nothing; the start then throws the
// std::system_error std::thread gives for a refused thread (DESIGN 1500)
#pragma once

#include <sgcl/async/scheduler.h>
#include <src/async/scheduler_hooks.h>   // reactor_start_test_hook

#include <atomic>
#include <system_error>   // what the tests that include this catch

namespace sgcl_test {
    inline std::atomic<int> refused_starts = {0};

    inline bool refuse_start(unsigned) noexcept {
        refused_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The workers stopped and their start refused until the end of the
    // scope (or allow()), the count of refusals from zero
    class RefusedStart {
    public:
        RefusedStart() {
            sgcl::async::detail::scheduler_instance().stop();
            refused_starts = 0;
            sgcl::async::detail::scheduler_start_test_hook.store(&refuse_start);
        }

        RefusedStart(const RefusedStart&) = delete;
        RefusedStart& operator=(const RefusedStart&) = delete;

        ~RefusedStart() {
            allow();
        }

        // The hook cleared: the next wake (or scheduler::workers()) starts them
        void allow() noexcept {
            sgcl::async::detail::scheduler_start_test_hook.store(nullptr);
        }
    };
    inline bool refuse_reactor_start() noexcept {
        refused_starts.fetch_add(1);
        return true;   // refused: the start throws what std::thread throws
    }

    // The reactor's thread stopped (scheduler::stop() stops it with the
    // workers and the timers) and its start refused until the end of the
    // scope (or allow()), as std::thread refuses one: a wait served by the
    // reactor that has to start it throws std::system_error. The count of
    // refusals from zero (DESIGN 1151)
    class RefusedReactorStart {
    public:
        RefusedReactorStart() {
            sgcl::async::scheduler::stop();
            refused_starts = 0;
            sgcl::async::detail::reactor_start_test_hook.store(&refuse_reactor_start);
        }

        RefusedReactorStart(const RefusedReactorStart&) = delete;
        RefusedReactorStart& operator=(const RefusedReactorStart&) = delete;

        ~RefusedReactorStart() {
            allow();
        }

        // The hook cleared: the next wait on the reactor starts it
        void allow() noexcept {
            sgcl::async::detail::reactor_start_test_hook.store(nullptr);
        }
    };
}

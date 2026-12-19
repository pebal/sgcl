//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/io/exec.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/reactor.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/io/exec.h>
#include <sgcl/core/detail/park.h>

#include <atomic>
#include <cerrno>
#include <signal.h>

namespace sgcl::inline v1::io {
    namespace detail {
    // A test's hook in the child of the forked start (command::Spawn::
    // _spawn_forked): called before the exec (0) and after the report of a
    // failure, before the exit (1), so that a test holds the parent in its
    // wait for the child for as long as it needs (tests/io/parked_calls.cpp).
    // It runs in the child of a fork: system calls only. Null in a program
    SGCL_API extern constinit std::atomic<void (*)(int)> spawn_child_test_hook;

    class ProcessState final {
    public:
        SGCL_INLINE_HOT explicit ProcessState(int pid) noexcept
        : _pid(pid) {
        }

        SGCL_INLINE_HOT int pid() const noexcept {
            return _pid;
        }

        // A signal to the process: errc::process_done once it was waited
        // for or released (its id may be another process's by then); a
        // signal while a wait is in progress is what ends the wait
        SGCL_INLINE_HOT expected<void, error> signal(int sig) noexcept {
            if (_done.load(std::memory_order_acquire)) {
                return detail::fail(error(errc::process_done, "signal"));
            }
            if (::kill(_pid, sig) != 0) {
                return detail::fail(last_error("signal"));
            }
            return {};
        }

        // SIGKILL: the process ends, now
        SGCL_INLINE_HOT expected<void, error> kill() noexcept {
            return signal(SIGKILL);
        }

        // The process's end and how it ended (waitpid); a second wait, or
        // one after release(), is errc::process_done. `p.wait()` on this
        // thread, `co_await p.async_wait()` in a task
        SGCL_INLINE_HOT expected<process_state, error> wait() noexcept {
            return _block_wait();
        }

        SGCL_INLINE_HOT async::task<expected<process_state, error>> async_wait() noexcept {
            return _co_wait();
        }

        // The process let go of without a wait: its resources are the
        // system's once it ends, and this object answers nothing more
        SGCL_INLINE_HOT expected<void, error> release() noexcept {
            if (_waited.exchange(true, std::memory_order_acq_rel)) {
                return detail::fail(error(errc::process_done, "release"));
            }
            _done.store(true, std::memory_order_release);
            return {};
        }

    private:
        // `block`: the wait for a process that may still run, parked for its
        // time (DESIGN 598); the task's wait reaps one that has ended
        expected<process_state, error> _reap(int options, bool block = false) noexcept {
            for (;;) {
                int status = 0;
                rusage usage{};
                int r;
                if (block) {
                    sgcl::detail::parked([&] { r = ::wait4(_pid, &status, options, &usage); });
                } else {
                    r = ::wait4(_pid, &status, options, &usage);
                }
                if (r == _pid) {
                    return process_state(_pid, status, usage);
                }
                if (r < 0 && errno == EINTR) {
                    continue;
                }
                return detail::fail(last_error("wait"));
            }
        }

        int _pid;
        std::atomic<bool> _waited{false};   // a wait or a release begun: no second one
        std::atomic<bool> _done{false};     // the wait or the release complete: the id is no longer this process's

        // the two halves of the operations above: a thread's and a task's
        SGCL_INLINE_HOT expected<process_state, error> _block_wait() noexcept {
            if (_waited.exchange(true, std::memory_order_acq_rel)) {
                return detail::fail(error(errc::process_done, "wait"));
            }
            auto r = _reap(0, true);
            _done.store(true, std::memory_order_release);
            return r;
        }

        // The same from a task: the end waited for on the reactor, no
        // thread held meanwhile, the status collected once it came
        async::task<expected<process_state, error>> _co_wait() noexcept {
            if (_waited.exchange(true, std::memory_order_acq_rel)) {
                co_return detail::fail(error(errc::process_done, "wait"));
            }
            co_await async::exited(_pid);
            auto r = _reap(0);
            _done.store(true, std::memory_order_release);
            co_return r;
        }
    };
    }
}

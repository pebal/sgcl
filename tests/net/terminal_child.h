//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program a test starts on an io::pty, outside the time cap of
// tests/common/capped_run.h (DESIGN 1603): the shell on the terminal is
// what the test drives (the library's start of a program on a pty, its
// session and job control), not a query to a reference, and the cap's
// wrapper would put it in a background group of the terminal's session.
// What the cap gives a reference this guard gives such a child:
//
// - a net: past `net` a thread of the guard kills the child's session group
//   (the pty's child leads a session of its own, so its group id is its
//   pid) with SIGKILL, so the terminal closes, a read of the test on it
//   ends and the test fails on what it awaited instead of waiting for as
//   long as the shell hangs (RULES section 7, "Under load"); fired() says
//   whether it did;
// - an end on every way out (RULES section 14, pitfall 29): release()
//   once the test has waited for the child; a guard that goes before
//   that (a failed ASSERT's return, an exception) kills the group and
//   waits for the child itself.
//
// The thread holds the child's pid and the guard's plain control block
// (std::unique_ptr: never the guard itself, which may lie in a coroutine's
// frame), no handle of the library; it sleeps on a condition variable
// until the net or the release. A test releases the guard at once after
// its wait for the child, so the signal never reaches a pid the system
// handed out again, but for the instant between the two.
#pragma once

#include <sgcl/io/exec.h>

#include <chrono>
#include <condition_variable>
#include <csignal>
#include <memory>
#include <mutex>
#include <thread>

#include <sys/types.h>

namespace test_helpers {
    class terminal_child {
    public:
        // c: started on the terminal (c.process set)
        terminal_child(sgcl::io::command& c, std::chrono::steady_clock::duration net)
        : _c(c) {
            const int pid = c.process ? c.process.pid() : 0;
            if (pid <= 0) {
                _k->released = true;
                return;
            }
            Control* k = _k.get();
            _thread = std::thread([k, pid, net] {
                std::unique_lock<std::mutex> l(k->lock);
                if (!k->wake.wait_for(l, net, [k] { return k->released; })) {
                    k->fired = true;
                    kill_group(pid);
                }
            });
        }

        terminal_child(const terminal_child&) = delete;
        terminal_child& operator=(const terminal_child&) = delete;

        // The test waited for the child: the net stands down
        void release() {
            {
                std::lock_guard<std::mutex> l(_k->lock);
                _k->released = true;
            }
            _k->wake.notify_all();
            if (_thread.joinable()) {
                _thread.join();
            }
        }

        // Whether the net killed the child
        bool fired() {
            std::lock_guard<std::mutex> l(_k->lock);
            return _k->fired;
        }

        ~terminal_child() {
            const bool waited = _c.state.has_value();
            const int pid = _c.process ? _c.process.pid() : 0;
            release();
            if (!waited && pid > 0) {
                kill_group(pid);
                (void)_c.wait();
            }
        }

    private:
        static void kill_group(int pid) {
            if (::kill(-pid_t(pid), SIGKILL) != 0) {
                (void)::kill(pid_t(pid), SIGKILL);
            }
        }

        struct Control {
            std::mutex lock;
            std::condition_variable wake;
            bool released = false;
            bool fired = false;
        };

        sgcl::io::command& _c;
        std::unique_ptr<Control> _k = std::make_unique<Control>();
        std::thread _thread;
    };
}

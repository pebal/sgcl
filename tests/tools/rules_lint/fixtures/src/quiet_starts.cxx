// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): E7 and E4 over the five starts of the library's
// threads under a QuietWakes scope (package 1506). Of the five, only the workers' start (the scheduler's _start_for)
// reads the scope's count in the handler that lets the refusal out, so only on its way does a quiet scope above take
// a refused start; the blocking pool's, the reactor's two and the timers' let it out inside a quiet scope as outside
// one, and a noexcept function above them ends the program. Each shape both ways, the thread's start (E7's table of
// std) and a plain throw standing beside it inside the start's try (the form of throw_refused_thread, read by the
// handlers around it), in this unit and across units (src/quiet_starts_defs.cxx). Each line with an "expect:"
// comment says what the lint must find on it; a line without one must give nothing.
#include "quiet_starts.hxx"

namespace sgcl::fixture_quiet {
    [[noreturn]] void throw_refused() {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again), "refused");
    }

    // (1) the workers' start: a handler of all that rethrows, under a handler of std::system_error that rethrows
    // only outside a quiet scope (it reads the count)
    struct Workers {
        std::vector<WorkerThread> all;
        bool refuse = false;
        void start() {
            try {
                if (refuse) {
                    throw_refused();
                }
                all.emplace_back([] {});
            } catch (...) {
                throw;
            }
        }
        bool start_for(bool quiet) {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (!quiet && quiet_count == 0) {
                    throw;
                }
                return false;
            }
        }
        // the same handler with no read of the count: a quiet scope above does not take what it lets out
        bool start_for_unread(bool quiet) {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (!quiet) {
                    throw;
                }
                return false;
            }
        }
    };
    void workers_quietly(Workers& w) noexcept {
        QuietWakes quiet;
        (void)w.start_for(false);  // expect: none: the handler that lets the refusal out reads the quiet scope
    }
    void workers_loudly(Workers& w) noexcept {
        (void)w.start_for(false);  // expect: E4: outside a quiet scope the handler's throw; leaves the function
    }
    void workers_unread_quietly(Workers& w) noexcept {
        QuietWakes quiet;
        (void)w.start_for_unread(false);  // expect: E4: the handler reads no count, the plain throw passes
    }

    // (1a) the count's test decides only the `throw;` it lets run where the count is zero (fix round 1): a handler
    // that rethrows only inside a quiet scope, one that reads the count and rethrows anyway, the else-branch of a
    // test that fails where the count is zero, and a `throw;` after an early return (not read: listed, the safe side)
    struct Tests {
        bool refuse = false;
        void start() {
            if (refuse) {
                throw_refused();
            }
        }
        bool start_inverted() {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (quiet_count != 0) {
                    throw;
                }
                return false;
            }
        }
        bool start_counted_then_thrown(int& seen) {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (quiet_count == 0) {
                    ++seen;
                }
                throw;
            }
        }
        bool start_else(bool quiet) {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (quiet || quiet_count > 0) {
                    return false;
                } else {
                    throw;
                }
            }
        }
        bool start_returned_first() {
            try {
                start();
                return true;
            } catch (const std::system_error&) {
                if (quiet_count != 0) {
                    return false;
                }
                throw;
            }
        }
    };
    void inverted_quietly(Tests& s) noexcept {
        QuietWakes quiet;
        (void)s.start_inverted();  // expect: E4: the handler rethrows only inside a quiet scope
    }
    void counted_quietly(Tests& s) noexcept {
        QuietWakes quiet;
        int seen = 0;
        (void)s.start_counted_then_thrown(seen);  // expect: E4: the throw; stands outside the count's branch
    }
    void counted_loudly(Tests& s) noexcept {
        int seen = 0;
        (void)s.start_counted_then_thrown(seen);  // expect: E4: no quiet scope
    }
    void else_quietly(Tests& s) noexcept {
        QuietWakes quiet;
        (void)s.start_else(false);  // expect: none: the else-branch runs only where the count is zero
    }
    void returned_first_quietly(Tests& s) noexcept {
        QuietWakes quiet;
        (void)s.start_returned_first();  // expect: E4: a test that returns first is not read (the safe side)
    }

    // (2) the blocking pool's start: a handler of all that rethrows where the job stood alone, no count read
    struct Pool {
        std::list<std::thread> threads;
        bool alone = true;
        void start() {
            try {
                threads.emplace_back([] {});
            } catch (...) {
                if (alone) {
                    throw;
                }
            }
        }
        void start_hooked() {
            try {
                if (alone) {
                    throw_refused();
                }
                threads.emplace_back([] {});
            } catch (...) {
                if (alone) {
                    throw;
                }
            }
        }
    };
    void pool_quietly(Pool& p) noexcept {
        QuietWakes quiet;
        p.start();  // expect: E7: the pool's handler reads no quiet scope, the thread's refusal passes
    }
    void pool_hooked_quietly(Pool& p) noexcept {
        QuietWakes quiet;
        p.start_hooked();  // expect: E4: the plain throw beside the thread passes the same handler
    }
    void pool_caught(Pool& p) noexcept {
        QuietWakes quiet;
        try {
            p.start();
        } catch (const std::system_error&) {
        }
    }

    // (3) the reactor's two starts: a handler of all that rethrows, no count read
    struct Reactor {
        std::thread loop;
        std::thread waker;
        void start() {
            try {
                loop = std::thread([] {});
            } catch (...) {
                throw;
            }
        }
        void start_waker() {
            try {
                waker = std::thread([] {});
            } catch (...) {
                throw;
            }
        }
    };
    void reactor_quietly(Reactor& r) noexcept {
        QuietWakes quiet;
        r.start();  // expect: E7: the reactor's handler rethrows inside a quiet scope too
    }
    void reactor_waker_quietly(Reactor& r) noexcept {
        QuietWakes quiet;
        r.start_waker();  // expect: E7: the second start, the same
    }
    void reactor_caught(Reactor& r) noexcept {
        QuietWakes quiet;
        try {
            r.start();
        } catch (...) {
        }
    }

    // (4) the timers' start: no try; its callers decide
    struct Timers {
        std::thread keeper;
        void launch() {
            keeper = std::thread([] {});
        }
        void launch_for() {  // cancels and rethrows
            try {
                launch();
            } catch (...) {
                throw;
            }
        }
        void add() {  // the first start lets the refusal out to the add's caller
            launch();
        }
        bool start_keeping() noexcept {
            try {
                launch();
                return true;
            } catch (const std::system_error&) {
                return false;
            }
        }
    };
    void timers_quietly(Timers& t) noexcept {
        QuietWakes quiet;
        t.add();  // expect: E7: no handler on the way, the quiet scope takes nothing
    }
    void timers_for_quietly(Timers& t) noexcept {
        QuietWakes quiet;
        t.launch_for();  // expect: E7: a handler of all that rethrows reads no quiet scope
    }
    bool timers_keeping_quietly(Timers& t) noexcept {
        QuietWakes quiet;
        return t.start_keeping();
    }

    // (5) across units: the workers' start lets out a typed rethrow a quiet scope takes, the pool's its type
    void far_workers_quietly(FarWorkers& w) noexcept {
        QuietWakes quiet;
        (void)w.start_for(false);  // expect: none: another unit's handler reads the quiet scope
    }
    void far_workers_loudly(FarWorkers& w) noexcept {
        (void)w.start_for(false);  // expect: E7: outside a quiet scope, another unit's rethrow
    }
    void far_pool_quietly(FarPool& p) noexcept {
        QuietWakes quiet;
        p.start();  // expect: E7: another unit's pool lets the refusal out with its type
    }
}

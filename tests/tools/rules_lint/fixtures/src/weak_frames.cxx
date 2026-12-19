// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a word into an object locked from a weak_ptr, in the
// frame across a co_await (RULES 3.5, DESIGN 938), code F1 — a coroutine that holds its object by a weak_ptr and locks
// it at each turn keeps a local made from the locked object (a reference, a raw pointer, a view, an iterator, a
// range-for's hidden variables, a lock guard of its mutex) on a path to a co_await where nothing holds the object: the
// frame's word, never cleared, keeps the object alive and every later lock succeeds. The shapes the library had (the
// HTTP/2 ticker of DESIGN 935, the reverse proxy's health checks and the uploads' sweeper of DESIGN 938) and their
// fixes. Each line with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/async/coroutine.h>

#include <mutex>

using namespace sgcl;

namespace {
    async::task<int> pause() {
        co_return 1;
    }

    struct Backend {
        string url;
        bool healthy = true;
    };
    struct Conn {
        std::mutex lock;
        bool closed = false;
        int ticks = 0;
        string name;
        vector<tracked_ptr<Backend>> backends;
        sorted_map<int, tracked_ptr<Backend>> table;
    };

    async::task<bool> check(const tracked_ptr<Backend>& b) {
        co_await pause();
        co_return !b->url.empty();
    }

    // the plain step of the fixed shapes, out of line: its guard lies on the stack of the call
    bool tick(const weak_ptr<Conn>& weak) {
        auto c = weak.lock();
        if (!c) {
            return false;
        }
        std::lock_guard g(c->lock);
        return !c->closed && ++c->ticks > 0;
    }
}

// the HTTP/2 ticker before DESIGN 935: the guard of the connection's lock in a loop that sleeps first
async::task<> fixture_old_ticker(weak_ptr<Conn> weak) {
    for (;;) {
        co_await pause();
        auto c = weak.lock();
        if (!c) {
            co_return;
        }
        std::lock_guard g(c->lock);                                      // expect: F1: the guard of its mutex
        ++c->ticks;
    }
}

// its fix: the tick a plain function, the frame keeping the weak_ptr and the awaiter alone
async::task<> fixture_new_ticker(weak_ptr<Conn> weak) {
    do {
        co_await pause();
    } while (tick(weak));
}

// the health checks before DESIGN 938: the range-for over the backends keeps __range/__begin/__end and the loop's
// reference in the frame through the sleep at the loop's top
async::task<> fixture_old_health(weak_ptr<Conn> weak) {
    for (;;) {
        co_await pause();
        auto p = weak.lock();
        if (!p || p->closed) {
            co_return;
        }
        for (auto& b : p->backends) {                                    // expect: F1: the range-for's hidden variables
            b->healthy = co_await check(b);                              // expect: none: inside the hold of p
        }
    }
}

// its fix: a child task per round holds the state and ends with the round
async::task<bool> fixture_round(weak_ptr<Conn> weak) {
    auto p = weak.lock();
    if (!p || p->closed) {
        co_return false;
    }
    for (auto& b : p->backends) {                                        // expect: none: every co_await inside the hold
        b->healthy = co_await check(b);
    }
    co_return true;
}
async::task<> fixture_new_health(weak_ptr<Conn> weak) {
    do {
        co_await pause();
    } while (co_await fixture_round(weak));
}

// the other fix the shape allows: a walk by index over tracked_ptrs, nothing that addresses the state
async::task<> fixture_index_walk(weak_ptr<Conn> weak) {
    for (;;) {
        co_await pause();
        auto p = weak.lock();
        if (!p) {
            co_return;
        }
        for (size_t i = 0; i < p->backends.size(); ++i) {
            tracked_ptr<Backend> b = p->backends[i];                     // expect: none: a tracked_ptr, cleared when it ends
            b->healthy = co_await check(b);
        }
    }
}

// the uploads' sweeper before DESIGN 938: the guard and the table's iterator, a block before the next wait
async::task<> fixture_old_sweeper(weak_ptr<Conn> weak) {
    for (;;) {
        int id = co_await pause();
        tracked_ptr<Conn> s = weak.lock();
        if (!s) {
            co_return;
        }
        {
            std::lock_guard g(s->lock);                                  // expect: F1: the guard
            if (auto it = s->table.find(id); it != s->table.end()) {     // expect: F1: the iterator
                it->second->healthy = false;
            }
        }
    }
}

// a holder assigned, not initialized: it may be null at the wait, and the reference stays
async::task<> fixture_assigned(weak_ptr<Conn> weak) {
    tracked_ptr<Conn> s;
    for (int i = 0; i < 3; ++i) {
        s = weak.lock();
        if (!s) {
            co_return;
        }
        string& name = s->name;                                          // expect: F1: a reference into the state
        Conn* raw = s.get();                                             // expect: F1: a raw pointer to it
        string_view text = s->name.as_string_view();                     // expect: F1, V3: a view into it
        s = nullptr;
        co_await pause();
        (void)name;
        (void)raw;
        (void)text;
    }
}

// a word whose own initializer locks: the tracked_ptr lock() made ends with the statement, the word stays
async::task<> fixture_own_lock(weak_ptr<Conn> weak) {
    for (int i = 0; i < 3; ++i) {
        string& name = weak.lock()->name;                                // expect: F1: a reference through the temporary
        Conn* raw = weak.lock().get();                                   // expect: F1: a raw pointer from it
        std::lock_guard g(weak.lock()->lock);                            // expect: F1: a guard of its mutex
        const auto& kept = weak.lock();                                  // expect: none: the tracked_ptr's life extended
        (void)name;
        (void)raw;
        (void)kept;
        co_await pause();  // expect: W9: a std::mutex guard held across the suspension (package 1506)
    }
}

// a holder kept for the coroutine's whole life: every wait inside its hold, the object alive by design
async::task<> fixture_held_for_life(weak_ptr<Conn> weak) {
    auto s = weak.lock();
    if (!s) {
        co_return;
    }
    for (int i = 0; i < 3; ++i) {
        std::lock_guard g(s->lock);                                      // expect: none: inside the hold
        co_await pause();  // expect: W9: a std::mutex guard held across the suspension (package 1506)
    }
}

// a lock in a block of its own with nothing made from the object: the holder alone, cleared when it ends
async::task<> fixture_block_only(weak_ptr<Conn> weak) {
    for (;;) {
        bool open = false;
        {
            tracked_ptr<Conn> c = weak.lock();
            open = c && !c->closed;
        }
        if (!open) {
            break;
        }
        co_await pause();
    }
}

// a lock after the last wait: no co_await follows what is made from it
async::task<int> fixture_after_last(weak_ptr<Conn> weak) {
    co_await pause();
    auto s = weak.lock();
    if (!s) {
        co_return 0;
    }
    std::lock_guard g(s->lock);                                          // expect: none: no co_await after it
    co_return s->ticks;
}

// a lambda whose body is a coroutine, its weak_ptr a capture
void fixture_lambda(weak_ptr<Conn> weak) {
    auto loop = [weak]() -> async::task<> {
        for (;;) {
            co_await pause();
            auto c = weak.lock();
            if (!c) {
                co_return;
            }
            std::lock_guard g(c->lock);                                  // expect: F1: in the lambda's coroutine
        }
    };
    (void)loop;
}

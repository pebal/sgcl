// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W8 (information, package 1506; RULES 3.8): a managed
// allocation, or a root_ptr made, copied or moved, under a lock that a destructor the collector runs takes (~Item, a
// class this unit makes managed, takes Shared::lock through a function of the unit), directly or through a function
// of the unit; none before the lock, none under a lock no such destructor takes. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include "sweep_locks.hxx"

#include <vector>

namespace sgcl::fixture_sweep_locks {
    void leave() {
        std::lock_guard g(Shared::lock);
        --Shared::count;
    }
    struct Item {
        int id = 0;
        ~Item() {
            leave();
        }
    };
    void make_items() {
        auto item = make_tracked<Item>();
    }

    void allocates_under_lock() {
        std::lock_guard g(Shared::lock);
        auto n = make_tracked<Node>();  // expect: W8: make_tracked under a lock ~Item takes
        ++Shared::count;
    }
    void allocates_before_lock() {
        auto n = make_tracked<Node>();
        std::lock_guard g(Shared::lock);
        ++Shared::count;
    }
    tracked_ptr<Node> made() {
        return make_tracked<Node>();
    }
    void calls_under_lock() {
        std::lock_guard g(Shared::lock);
        tracked_ptr<Node> n = made();  // expect: W8: through a function of the unit
    }
    void roots_under_lock(const root_ptr<Node>& r) {
        std::lock_guard g(Shared::lock);
        root_ptr<Node> copy(r);  // expect: W8: a root copied takes a cell
    }
    void roots_after_unlock(const root_ptr<Node>& r) {
        Shared::lock.lock();
        ++Shared::count;
        Shared::lock.unlock();
        root_ptr<Node> copy(r);
    }
    void allocates_under_other() {
        std::lock_guard g(Other::lock);
        auto n = make_tracked<Node>();
        ++Other::count;
    }
    // a root moved or copied into a std container constructs one there (RULES 3.8's own example; fix round 1)
    void root_into_vector(std::vector<root_ptr<Node>>& all, root_ptr<Node>& r) {
        std::lock_guard g(Shared::lock);
        all.push_back(std::move(r));  // expect: W8: the move into the vector constructs a root
    }
    void root_into_other_vector(std::vector<root_ptr<Node>>& all, root_ptr<Node>& r) {
        std::lock_guard g(Other::lock);
        all.push_back(std::move(r));
    }
    // a lambda made under the lock and called after it is let go of
    void lambda_after() {
        std::unique_lock lk(Shared::lock);
        auto make = [] { return make_tracked<Node>(); };
        ++Shared::count;
        lk.unlock();
        auto n = make();
        (void)n;
    }
    // a member lock the destructor takes on the dying object alone: no thread can hold a dying object's own lock, so
    // the allocation under another object's hold of it is no deadlock; W8 compares the lock by its member, not its
    // object, and lists it (the page says so)
    struct Own {
        std::mutex m;
        int count = 0;
        ~Own() {
            std::lock_guard g(m);
            --count;
        }
        void grow() {
            std::lock_guard g(m);
            auto n = make_tracked<Node>();  // expect: W8: listed though no breach, the lock read by its member
            ++count;
        }
    };
    void make_own() {
        auto o = make_tracked<Own>();
        tracked_ptr<Own> t(std::move(o));
        t->grow();
    }
}

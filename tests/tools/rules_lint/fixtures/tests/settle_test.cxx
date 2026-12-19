// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of the fixture tree's tests: W3, a test's
// settle helper in a frame of its own, for a caller that counts (RULES 7 "Counting objects", DESIGN 1115, 1121).
// The finding stands at the helper's definition. Each line with an "expect:" comment says what the lint must find
// on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <atomic>

using namespace sgcl;

namespace {
    struct Node {
        int value = 0;
    };
    std::atomic<int> made{0};
    int reports = 0;
    bool armed = false;
    struct Counts {
        int freed = 0;
    };

    void settle() {  // expect: W3: clears and collects, then the caller reads a static counter
        collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
    }
    SGCL_ALWAYS_INLINE void settle_inline() {  // expect: none: forced inline, its code runs in the caller's frame
        collector::clear_stack();
        for (int i = 0; i < 3; ++i) {
            collector::force_collect(true);
        }
    }
    void collect_only() {  // expect: W3: collects only, then the caller locks a weak pointer
        collector::force_collect(true);
        collector::force_collect(true);
    }
    void before_query() {  // expect: none: the caller's query clears below its frame and collects itself
        collector::force_collect(true);
    }
    void before_plain_query() {  // expect: W3: the query lies in a plain function, which clears only below its own frame
        collector::force_collect(true);
    }
    size_t plain_query() {
        return collector::get_live_object_count();
    }
    void before_inline_query() {  // expect: none: the query of a forced-inline function runs from the caller's frame
        collector::force_collect(true);
    }
    SGCL_ALWAYS_INLINE size_t inline_query() {
        return collector::get_live_object_count();
    }
    void clear_only() {  // expect: W3: clears only, then the caller counts through a function of the unit
        collector::clear_stack();
    }
    void wraps_inline() {  // expect: W3: the forced-inline helper's code runs in this frame
        settle_inline();
    }
    void wakes_only() {  // expect: none: a collection not waited for is W1's
        collector::force_collect();
    }
    void counts_itself(int& out) {  // expect: none: it counts in its own frame after the collection
        collector::force_collect(true);
        out = made.load();
    }
    void nothing_after() {  // expect: none: its callers count nothing after it
        collector::force_collect(true);
    }
    void marked() {  // expect: W3/marked // rules-lint: ok a fixture of a deliberate exception
        collector::force_collect(true);
    }
    template<class T>
    void settle_for() {  // expect: W3: one finding for the template and its instantiations
        collector::force_collect(true);
    }
    void plain_inner() {  // expect: W3: called from a forced-inline function, its frame lies below the caller's
        collector::force_collect(true);
    }
    SGCL_ALWAYS_INLINE void inline_outer() {  // expect: none: forced inline
        plain_inner();
    }
    size_t measured() {  // expect: none: it gives back what it measured, it works for itself
        collector::force_collect(true);
        return 0;
    }
    void flag_after() {  // expect: none: its caller reads a flag, no count
        collector::force_collect(true);
    }
    void settled_again() {  // expect: none: its caller settles again from its own frame before it counts
        collector::force_collect(true);
    }
    template<class F>
    void run_in_frame(F&& f) {  // expect: none: the callable it is given belongs to its caller (off_frame's form)
        f();
    }
    template<class F>
    void clear_then_run(F&& f) {  // expect: none: what its caller counts is the work it runs, inside the call
        collector::clear_stack();
        f();
    }
    int counted() {
        return made.load();
    }
    struct Fixture {
        void settle() {  // expect: W3: a member function called through this
            collector::clear_stack();
            collector::force_collect(true);
        }
        int live_nodes = 0;
    };
}

int reads_counter() {
    settle();
    return made.load();
}

int inline_then_counter() {
    settle_inline();
    return made.load();
}

bool locks(const weak_ptr<Node>& w) {
    collect_only();
    return bool(w.lock());
}

size_t queries() {
    before_query();
    return collector::get_live_object_count();
}

size_t through_plain_query() {
    before_plain_query();
    return plain_query();
}

size_t through_inline_query() {
    before_inline_query();
    return inline_query();
}

int through_function() {
    clear_only();
    return counted();
}

int wrapped() {
    wraps_inline();
    return made.load();
}

int woken() {
    wakes_only();
    return made.load();
}

int self_counted() {
    int n = 0;
    counts_itself(n);
    return n + made.load();
}

int count_before() {
    int n = made.load();
    nothing_after();
    return n;
}

void writes_after() {
    nothing_after();
    made.store(0);
    made.fetch_add(1);
    reports = 2;
    ++reports;
}

int via_inline() {
    inline_outer();
    return made.load();
}

size_t measures() {
    size_t n = measured();
    return n + made.load();
}

bool flagged() {
    flag_after();
    return armed;
}

int again() {
    settled_again();
    settle_inline();
    return made.load();
}

int given() {
    run_in_frame([] { collector::force_collect(true); });
    return made.load();
}

void counted_inside() {
    clear_then_run([] { (void)made.load(); });
}

int marked_caller() {
    marked();
    return made.load();
}

int templates() {
    settle_for<int>();
    settle_for<long>();
    return made.load();
}

bool lambda_helper(const Counts& c) {
    auto settle_here = [] {  // expect: W3: a lambda's call operator is a function of its own
        collector::force_collect(true);
    };
    settle_here();
    return c.freed == 0;
}

struct FixtureTest : Fixture {
    int body() {
        settle();
        return live_nodes;
    }
};

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of the fixture tree's tests: W1, a check of
// what a collection freed or kept after a force_collect that does not wait (RULES pitfall 33, DESIGN 848). Each line
// with an "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <mutex>
#include <thread>

using namespace sgcl;

// the comparison gtest's EXPECT_EQ expands to, as the lint knows it by name
namespace testing::internal {
    struct EqHelper {
        template<class A, class B>
        static bool Compare(const char*, const char*, const A& a, const B& b) {
            return a == b;
        }
    };
}

namespace {
    struct Node {
        int value = 0;
    };
    int alive = 0;
    int destroyed_count = 0;
    int delivered = 0;
    int counter = 0;
    struct Counts {
        int freed = 0;
    };

    void settle() {
        collector::force_collect(true);
    }
    void settle_twice() {  // expect: W3: a settle helper of its own (W3, DESIGN 1121): waited_by_helper counts after it
        settle();
    }
}

bool check_lock(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: W1: the check below runs before any cycle
    return bool(w.lock());
}

bool check_expired(const weak_ptr<Node>& w) {
    collector::force_collect(false);  // expect: W1
    return w.expired();
}

bool check_count() {
    collector::force_collect();  // expect: W1: a comparison of a variable named as a live count
    return alive == 0;
}

bool check_count_gtest(const Counts& c) {
    collector::force_collect();  // expect: W1: through gtest's comparison helper
    return testing::internal::EqHelper::Compare("c.freed", "0", c.freed, 0);
}

bool check_camel() {
    collector::force_collect();  // expect: W1: destroyed_count's word destroyed
    return destroyed_count != 1;
}

bool check_two_calls(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: W1: each call not waited for before the check
    collector::force_collect();  // expect: W1
    return w.expired();
}

bool check_worker(const weak_ptr<Node>& w) {
    std::thread worker([] {
        collector::force_collect();  // expect: W1: the worker's call, then the check after the join
    });
    worker.join();
    return w.expired();
}

bool waited(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: a waited collection comes before the check
    collector::force_collect(true);
    return w.expired() && alive == 0;
}

bool waited_by_query(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: get_live_object_count runs a full cycle and waits
    (void)collector::get_live_object_count();
    return w.expired();
}

bool waited_by_helper(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: settle() waits, two calls deep
    settle_twice();
    return w.expired();
}

bool not_a_check(std::mutex& m) {
    collector::force_collect();  // expect: none: a mutex's lock(), a count named for no life, a word inside a word
    m.lock();
    m.unlock();
    return counter == 0 && delivered == 0;
}

bool check_before(const weak_ptr<Node>& w) {
    bool e = w.expired();
    collector::force_collect();  // expect: none: the check comes before the call
    return e;
}

bool unknown_wait(const weak_ptr<Node>& w, int i) {
    collector::force_collect(i % 2 == 0);  // expect: none: an argument that is no constant starts no watch
    return w.expired();
}

void wake_only() {
    collector::force_collect();  // expect: none: a wake with nothing checked after it
}

template<class T>
bool check_template(const weak_ptr<T>& w) {
    collector::force_collect();  // expect: W1: one finding for the template and both instantiations
    return w.expired();
}

struct Other {
    int value = 0;
};

bool instantiate(const weak_ptr<Node>& a, const weak_ptr<Other>& b) {
    return check_template(a) && check_template(b);
}

// a member function that waits ends the watch as a function does: a fixture's settle(), called on the object or,
// as in a TEST_F body, through this
struct Fixture {
    void settle() {  // expect: W3: waited_by_method counts after it
        collector::force_collect(true);
    }
    void touch() {
        ++touched;
    }
    int touched = 0;
};

bool waited_by_method(Fixture& f, const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: the fixture's settle() waits
    f.settle();
    return w.expired();
}

bool method_that_does_not_wait(Fixture& f, const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: W1: the fixture's touch() waits for nothing
    f.touch();
    return w.expired();
}

struct FixtureTest : Fixture {
    bool body(const weak_ptr<Node>& w) {
        collector::force_collect();  // expect: none: settle() through this
        settle();
        return w.expired();
    }
    bool body_touch(const weak_ptr<Node>& w) {
        collector::force_collect();  // expect: W1: touch() through this waits for nothing
        touch();
        return w.expired();
    }
};

// helpers defined after their use: a chain first reaches deep_3 near the limit, a later call from the test itself
// looks further; and a ring of two helpers, one of which waits
void deep_1();
void deep_3();
void ring_a(int n);
void ring_b(int n);
void loop_a(int n);

bool late_deep(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: W1: the wait lies five calls down, beyond the limit
    deep_1();
    return w.expired();
}

bool late_mid(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: deep_3 waits two calls down
    deep_3();
    return w.expired();
}

bool waited_through_ring(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: ring_a waits
    ring_a(2);
    return w.expired();
}

bool waited_through_ring_b(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: none: ring_b calls ring_a, which waits
    ring_b(2);
    return w.expired();
}

bool ring_without_wait(const weak_ptr<Node>& w) {
    collector::force_collect();  // expect: W1: a ring of two helpers that waits for nothing
    loop_a(2);
    return w.expired();
}

void deep_5() {
    collector::force_collect(true);
}
void deep_4() {
    deep_5();
}
void deep_3() {  // expect: W3: late_mid counts after it
    deep_4();
}
void deep_2() {
    deep_3();
}
void deep_1() {  // expect: W3: late_deep counts after it
    deep_2();
}
void ring_b(int n) {  // expect: W3: waited_through_ring_b counts after it
    if (n > 0) ring_a(n - 1);
}
void ring_a(int n) {  // expect: W3: waited_through_ring counts after it
    ring_b(n);
    settle();
}
void loop_b(int n) {
    if (n > 0) loop_a(n - 1);
}
void loop_a(int n) {
    loop_b(n);
}

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a tracked word handed to a std callable owner
// (RULES 3.1, 3.10a), code C4 (the seven cases of the coordinator's probe, and std::packaged_task), and a lambda
// capturing this or by reference handed to a deferred call, T1 (information). Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <functional>
#include <future>
#include <thread>
#include <vector>

using namespace sgcl;

struct Functor {
    string s;
    void operator()() const {}
};

void use(const string&) {}
void use_int(int) {}
void keep(function<void()> f);

// a fields struct with a std::function member: the lambda becomes the std::function only in the semantic form of
// the braced list
struct Options {
    int n = 0;
    std::function<void()> callback;
};
void take(const Options& o);

void callables() {
    string s("x");
    std::function<void()> f1 = [s] { use(s); };  // expect: C4
    std::function<void()> f2 = Functor{s};       // expect: C4
    std::function<void()> f3;
    f3 = [s] { use(s); };    // expect: C4
    std::thread t1(use, s);  // expect: C4
    t1.join();
    std::vector<std::thread> threads;
    threads.emplace_back([s] { use(s); });  // expect: C4
    threads[0].join();
    auto fu = std::async(std::launch::async, [s] { use(s); });  // expect: C4
    fu.wait();  // expect: W2: a future's wait outside parked
    auto bound = std::bind(use, s);  // expect: C4
    bound();
    std::packaged_task<void()> job([s] { use(s); });  // expect: C4
    std::function<void()> empty = [] {};               // expect: none
    std::thread t2(use_int, 1);                         // expect: none
    t2.join();
    root_ptr<int> r = make_tracked<int>(1);
    std::function<void()> rooted = [r] { (void)r; };  // expect: none: a root lies anywhere
    function<void()> managed = [s] { use(s); };       // expect: none: sgcl::function keeps it managed
}

void braced() {
    string s("x");
    Options designated{.n = 1, .callback = [s] { use(s); }};  // expect: C4
    Options aggregate{1, [s] { use(s); }};                     // expect: C4
    take({.n = 2, .callback = [s] { use(s); }});               // expect: C4
    std::vector<std::function<void()>> listed{[s] { use(s); }};       // expect: C4
    std::vector<std::function<void()>> assigned = {[s] { use(s); }};  // expect: C4
    std::function<void()> array[] = {[s] { use(s); }};                // expect: C4
    Options clean{.n = 3, .callback = [] {}};                          // expect: none
}

struct Worker {
    int n = 0;
    void start() {
        std::thread t([this] { ++n; });  // expect: T1
        t.join();
        keep([this] { ++n; });  // expect: T1
        int local = 0;
        auto now = [&local] { ++local; };
        now();
        std::vector<int> v{1, 2, 3};
        std::for_each(v.begin(), v.end(), [&local](int x) { local += x; });  // expect: none: a synchronous call
    }
};

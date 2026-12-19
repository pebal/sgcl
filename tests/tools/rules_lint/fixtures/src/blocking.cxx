// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a blocking call parks (RULES 3.15a, DESIGN 598), code
// W2. A library thread that blocks waits inside detail::parked(lambda) or detail::park_call(fn, arg), so that the
// collector reads its stack from the pointer it published; a function the park calls, or one whose address it is
// given, is parked too, and so is a lambda handed to a function that parks it. A registration with kevent (no event to
// receive), a kevent or a poll with a timeout of 0 and a wait for a child with WNOHANG do not block; a wait whose
// options a caller sets is not known and not listed. Each line with an "expect:" comment says what the lint must find on it; a line
// without one must give nothing.
#include <sgcl/core/detail/park.h>
#include "../sgcl/core/detail/maker.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <poll.h>
#include <pwd.h>
#include <semaphore>
#include <sys/event.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace {
    std::atomic<int> word{0};
    std::mutex m;
    std::condition_variable cv;
    std::counting_semaphore<4> slots{0};
}

void unparked(int kq, struct kevent* ev, pid_t child) {
    word.wait(0);                                                     // expect: W2: an atomic wait
    std::unique_lock<std::mutex> lock(m);
    cv.wait(lock);                                                    // expect: W2
    cv.wait_for(lock, std::chrono::milliseconds(1));                  // expect: W2
    lock.unlock();
    slots.acquire();                                                  // expect: W2
    std::this_thread::sleep_for(std::chrono::milliseconds(1));        // expect: W2
    ::usleep(10);                                                     // expect: W2
    struct pollfd p {};
    (void)::poll(&p, 1, -1);                                          // expect: W2
    (void)::kevent(kq, ev, 1, ev, 1, nullptr);                        // expect: W2: it waits for an event
    (void)::kevent(kq, ev, 1, nullptr, 0, nullptr);                   // expect: none: a registration
    (void)::poll(&p, 1, 0);                                           // expect: none: a timeout of 0
    int status = 0;
    (void)::waitpid(child, &status, 0);                               // expect: W2
    (void)::waitpid(child, &status, WNOHANG);                         // expect: none: WNOHANG
    static constexpr struct timespec zero = {0, 0};
    (void)::kevent(kq, nullptr, 0, ev, 1, &zero);                     // expect: none: a timeout of 0
    static constexpr struct timespec second = {1, 0};
    (void)::kevent(kq, nullptr, 0, ev, 1, &second);                   // expect: W2: a timeout of a second
    (void)::getpwnam("root");                                         // expect: W2: a user lookup
    auto later = [] { std::this_thread::sleep_for(std::chrono::milliseconds(1)); };  // expect: W2: a lambda's body too
    later();
}

// what a park calls is parked
static void wait_for_word() {
    word.wait(1);  // expect: none: reached from a park
}
static void two_deep() {
    wait_for_word();
}
static void waits_by_pointer(void*) {
    word.wait(2);  // expect: none: its address is given to park_call
}

void parked_forms(pid_t child) {
    sgcl::detail::parked([&] { word.wait(0); });                          // expect: none
    sgcl::detail::parked([&] {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock);                                                     // expect: none: inside the park's lambda
    });
    sgcl::detail::parked([&] { two_deep(); });
    sgcl::detail::park_call(&waits_by_pointer, nullptr);
    int status = 0;
    sgcl::detail::parked([&] { (void)::waitpid(child, &status, 0); });    // expect: none
}

// a lambda handed to a function that parks it: its body is parked
template<class F>
static int parked_lookup(F call) noexcept {
    int r = 0;
    sgcl::detail::parked([&] { r = call(); });
    return r;
}
int lookups(pid_t child, int options, bool block) {
    int status = 0;
    (void)::waitpid(child, &status, options);                             // expect: none: the caller's options
    if (block) (void)::waitpid(child, &status, 0);                        // expect: W2
    return parked_lookup([&] { return ::getpwnam("root") ? 1 : 0; });     // expect: none: parked by its callee
}

void engine_wait() {
    fixture_engine_wait();
}

// package 1341 (review D3): a function two parks reach, one three calls away and one a single call away, is parked
// where the near one reaches it, whatever the order of the seeds' addresses: the near seed is declared first (the
// lower address), so a walk that kept the first sight met the shared function at the far seed's depth and stopped
static void w2_blocks() {
    word.wait(3);  // expect: none: two calls from the near park
}
static void w2_shared() {
    w2_blocks();
}
static void w2_near() {
    w2_shared();
}
static void w2_far3() {
    w2_shared();
}
static void w2_far2() {
    w2_far3();
}
static void w2_far1() {
    w2_far2();
}
void parked_twice() {
    sgcl::detail::parked([&] { w2_near(); });
    sgcl::detail::parked([&] { w2_far1(); });
}

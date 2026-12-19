// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of tools/coro_stack_spill.py (tests/tools/coro_stack_spill_test.py),
// the program of the LLVM report (LLVM issue 236815, DESIGN 824) in the
// shape of the UDP socket's receive (DESIGN 823): a coroutine calls an inline
// helper that turns a stack buffer into a value after a co_await. At -O2 the
// address of the buffer's first activation is kept in the coroutine frame and
// used after the coroutine is resumed on a different stack. The program prints
// OK or WRONG and is the oracle of the tool's verdict on its object.
#include <coroutine>
#include <cstdio>
#include <exception>
#include <string>
#include <string_view>

// HELPER: `inline` (the defect's shape) or, built with -DHELPER_NOINLINE, out
// of line (the fix of DESIGN 819 and 823: the buffer lives in the helper's
// frame, on the stack of each call)
#ifdef HELPER_NOINLINE
#define HELPER __attribute__((noinline))
#else
#define HELPER inline
#endif

// Out of line (a separate TU behaves the same)
__attribute__((noinline)) size_t fill(int v, char* out) noexcept {
    return size_t(std::snprintf(out, 64, "_type%d._tcp.", v));
}
__attribute__((noinline)) std::string make_string(std::string_view v) noexcept {
    return std::string(v);
}

HELPER std::string describe(int v) noexcept {
    char text[64];
    size_t n = fill(v, text);
    return n == 0 ? std::string() : make_string(std::string_view(text, n));
}

struct task {
    struct promise_type {
        task get_return_object() noexcept { return task{std::coroutine_handle<promise_type>::from_promise(*this)}; }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(std::string v) noexcept { result = std::move(v); }
        void unhandled_exception() noexcept { std::terminate(); }
        std::string result;
    };
    std::coroutine_handle<promise_type> h;
};

struct sock {
    int state = 0;    // 0: would block, 1: data, 2: error, 3: interrupted
    int wait = 0;     // what the wait reports: 0 ready, else an error
    std::coroutine_handle<> waiter;
    int recv(std::string& out) { if (state == 1) { out = "data"; return 0; } return state == 3 ? 4 : state == 2 ? 5 : 35; }
};

struct wait_for {
    sock* s;
    bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<> h) noexcept { s->waiter = h; }
    int await_resume() const noexcept { return s->wait; }
};

struct datagram {
    std::string bytes;   // a destructor in the loop's scope
};

task receive(sock* s, int who) {
    for (;;) {
        datagram d;
        int e = s->recv(d.bytes);
        if (e == 0) {
            co_return d.bytes;
        }
        if (e == 4) {
            continue;
        }
        if (e != 35) {
            co_return "read " + describe(who);
        }
        int r = co_await wait_for{s};
        if (r != 0) {
            co_return "wait " + describe(who + r);
        }
    }
}

__attribute__((noinline)) void first_run_deep(std::coroutine_handle<> h) {
    volatile char pad[32 * 1024];
    pad[0] = 0;
    h.resume();
    pad[sizeof(pad) - 1] = 0;
}

__attribute__((noinline)) void scribble() {
    volatile char pad[64 * 1024];
    for (size_t i = 0; i < sizeof(pad); ++i) pad[i] = char(0xA5);
}

int main() {
    sock s;
    task t = receive(&s, 7);
    first_run_deep(t.h);   // to its wait
    scribble();
    s.wait = 1;            // the wait fails: the error text is made after the resume
    s.waiter.resume();     // a different stack depth (another thread fails the same way)
    const std::string& r = t.h.promise().result;
    bool ok = r == "wait _type8._tcp.";
    std::printf("%s\n", ok ? "OK" : "WRONG: the text was read from the first activation's stack");
    t.h.destroy();
    return ok ? 0 : 1;
}

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of tools/coro_stack_spill.py (tests/tools/coro_stack_spill_test.py):
// a coroutine, resumed on another thread, that calls an inline function
// turning a stack buffer into a value (the shape of dns_sd::browser::_co_next,
// DESIGN 819), its parts in browse_parts.cpp. Homebrew's clang keeps the
// buffer's address in the frame at -O2 and -O3, Apple's clang 21 does not; the
// program prints OK or WRONG and is the oracle of the tool's verdict.
#include <coroutine>
#include <cstdio>
#include <deque>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

// HELPER: `inline` (the defect's shape) or, built with -DHELPER_NOINLINE, out
// of line (the fix of DESIGN 819 and 823: the buffer lives in the helper's
// frame, on the stack of each call)
#ifdef HELPER_NOINLINE
#define HELPER __attribute__((noinline))
#else
#define HELPER inline
#endif

size_t fill(int v, char* out) noexcept;                 // browse_parts.cpp: writes "_type<v>._tcp."
std::string make_string(std::string_view v) noexcept;   // browse_parts.cpp: the view taken by value

HELPER std::string name_string(int v) noexcept {
    char text[1024];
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

struct item {
    int kind;
    int v;
    std::string label;   // a destructor: the loop's cleanup joins continue and co_return
};

struct inbox {
    std::deque<item> items;
    std::coroutine_handle<> waiter;
    bool closed = false;
    std::optional<item> pop() {
        if (items.empty()) return std::nullopt;
        item x = std::move(items.front());
        items.pop_front();
        return x;
    }
};

struct wait_for {
    inbox* in;
    bool await_ready() const noexcept { return !in->items.empty(); }
    void await_suspend(std::coroutine_handle<> h) noexcept { in->waiter = h; }
    void await_resume() const noexcept {}
};

task browse(inbox* in) {
    for (;;) {
        if (in->closed) {
            co_return name_string(0);
        }
        while (auto ch = in->pop()) {
            if (ch->kind != 12) {
                continue;
            }
            if (ch->label == "_services") {
                std::string t(name_string(ch->v + 2));
                std::string d(name_string(ch->v + 3));
                co_return t + "/" + d;
            }
            std::string t(name_string(ch->v));
            std::string d(name_string(ch->v + 1));
            co_return t + "|" + d;
        }
        if (in->closed) {
            co_return name_string(1);
        }
        co_await wait_for{in};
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
    inbox in;
    task t = browse(&in);
    first_run_deep(t.h);          // the first run, deep on this stack, to its wait
    scribble();
    in.items.push_back(item{12, 7, "x"});
    std::thread([&] { in.waiter.resume(); }).join();   // resumed on another thread
    const std::string& r = t.h.promise().result;
    bool ok = r == "_type7._tcp.|_type8._tcp.";
    std::printf("%s %zu bytes, first byte 0x%02x\n", ok ? "OK" : "WRONG", r.size(), r.empty() ? 0 : (unsigned char)r[0]);
    t.h.destroy();
    return ok ? 0 : 1;
}

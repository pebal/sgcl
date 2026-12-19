// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a job sent to another thread holds everything it
// touches (RULES 3.9), code T2 — a lambda given to spawn_blocking, go_blocking, async's go or spawn of a callable or
// sgcl::thread that captures a raw this, a string_view, a span, a raw buffer or a pointer to a managed record (or one
// holding a tracked word). It captures tracked_ptr<T>(this) and owners of its data instead; a pointer to a plain
// record its owner keeps (RULES 3.2) is not listed; a capture by reference is T1's list (information), and std::thread is C4's and
// RULES 3.10a's. Each line with an "expect:" comment says what the lint must find on it; a line without one must give
// nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/thread.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>

#include <span>
#include <string_view>
#include <thread>

using namespace sgcl;

struct Plain {
    int n = 0;
};
struct Kept {
    int n = 0;
};
struct Holder {
    tracked_ptr<int> p;
};

struct Job {
    int n = 0;

    void pointers(Plain* plain, Kept* kept, Holder* holder) {
        (void)make_tracked<Kept>();
        (void)async::spawn_blocking([plain] { return plain->n; });            // expect: T1: plain memory its owner keeps, T1's list alone
        (void)async::spawn_blocking([kept] { return kept->n; });              // expect: T1, T2: a managed record
        (void)async::spawn_blocking([holder] { return bool(holder->p); });    // expect: T1, T2: a record holding a tracked word
    }

    void send(std::string_view text, std::span<const byte> data, const char* raw, string owned) {
        (void)async::spawn_blocking([this] { return n; });                    // expect: T1, T2: a raw this
        (void)async::spawn_blocking([text] { return text.size(); });          // expect: T2, V1: a view
        (void)async::spawn_blocking([data] { return data.size(); });          // expect: T2, V2: a span
        (void)async::spawn_blocking([raw] { return raw[0]; });                // expect: T2: a raw buffer
        async::go_blocking([this] { ++n; });                                  // expect: T2: go_blocking
        async::go([this]() -> async::task<> { ++n; co_return; });             // expect: T2: a task of the callable runs on a worker
        auto t = async::spawn([raw]() -> async::task<int> { co_return raw[0]; });  // expect: T2
        (void)t;
        sgcl::thread worker([this] { ++n; });                                 // expect: T1, T2: sgcl::thread
        worker.join();
        (void)async::spawn_blocking([self = make_tracked<Job>()] { return self->n; });  // expect: none: an owner
        (void)async::spawn_blocking([owned] { return owned.size(); });        // expect: none: the text owned
        int local = 0;
        (void)async::spawn_blocking([&local] { return local; });              // expect: T1: by reference, T1's list
        std::thread plain([this] { ++n; });                                   // expect: T1: std::thread, the library's own threads
        plain.join();
    }
};

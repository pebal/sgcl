// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: a callable handed on is read as a
// lambda written in the argument is (V1, V2, T1, T2, R3): a lambda named first (a local of the closure's type, its
// initializer the lambda; handed on as it is, by std::move or by std::forward), an object of a class of the program
// with operator() (its fields are what it captures by copy; a braced or constructed temporary), and a call of
// std::bind_front, std::bind or std::bind_back (its bound arguments are what it captures by copy, `this` a raw this,
// std::ref a reference). Such a row stands at the argument and says which road found it; a row of a gate code that
// only these roads find is information until its rows are read ("/road", DESIGN 1459). A view field of a callable
// object is V1's and V2's at the field already, and a callable that is only called, or handed to a call that keeps
// nothing, is no finding. Each line with an "expect:" comment says what the lint must find on it; a line without
// one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/every.h>
#include <chrono>
#include <functional>
#include <span>
#include <string_view>
#include <utility>

namespace sgcl::fixture_roads {
    void keep(function<void()> f);
    void use_text(std::string_view text);
    void use_data(std::span<const int> data);
    template<class F>
    void run_now(F&& f) { f(); }

    // ---- V1 and V2: a view captured by a callable a deferred call keeps -----------------------------------------
    void text_written(std::string_view text) {
        keep([text] { use_text(text); });  // expect: V1
    }
    void text_named(std::string_view text) {
        auto job = [text] { use_text(text); };
        keep(job);  // expect: V1/road
    }
    void text_moved(std::string_view text) {
        auto job = [text] { use_text(text); };
        keep(std::move(job));  // expect: V1/road
    }
    void text_bound(std::string_view text) {
        keep(std::bind_front(&use_text, text));  // expect: V1/road
    }
    void text_bound_back(std::string_view text) {
        keep(std::bind(&use_text, text));  // expect: V1/road
    }
    void text_called(std::string_view text) {
        auto job = [text] { use_text(text); };
        job();
        run_now(job);  // a call that keeps nothing
    }
    void data_written(std::span<const int> data) {
        keep([data] { use_data(data); });  // expect: V2
    }
    void data_named(std::span<const int> data) {
        auto job = [data] { use_data(data); };
        keep(job);  // expect: V2/road
    }
    void data_bound(std::span<const int> data) {
        keep(std::bind_front(&use_data, data));  // expect: V2/road
    }

    // ---- T2: a raw this in a job sent to another thread ---------------------------------------------------------
    struct Job;
    struct Work {
        Job* self;  // expect: P1
        int operator()() const;
    };
    struct Job {
        tracked_ptr<int> p;
        int n = 0;
        int work() { return n; }
        void send() {
            (void)async::spawn_blocking([this] { return n; });  // expect: T1, T2
            auto job = [this] { return n; };
            (void)async::spawn_blocking(job);                                // expect: T1, T2/road
            (void)async::spawn_blocking(Work{this});                         // expect: T1, T2/road
            (void)async::spawn_blocking(std::bind_front(&Job::work, this));  // expect: T1, T2/road
            auto own = [self = tracked_ptr<Job>(this)] { return self->n; };
            (void)async::spawn_blocking(own);
        }
    };
    int Work::operator()() const { return self->n; }

    // ---- R3: a ticker keeping the object that made it -----------------------------------------------------------
    struct Ticker;
    struct Tick {
        tracked_ptr<Ticker> self;
        void operator()() const;
    };
    struct Ticker {
        int ticks = 0;
        void tick() { ++ticks; }
        static void tick_of(const tracked_ptr<Ticker>& t) { t->tick(); }
        async::stop_source start_written() {
            return async::every(std::chrono::milliseconds(5), [self = tracked_ptr<Ticker>(this)] { self->tick(); });  // expect: R3
        }
        async::stop_source start_named() {
            auto fn = [self = tracked_ptr<Ticker>(this)] { self->tick(); };
            return async::every(std::chrono::milliseconds(5), fn);  // expect: R3/road
        }
        async::stop_source start_functor() {
            return async::every(std::chrono::milliseconds(5), Tick{tracked_ptr<Ticker>(this)});  // expect: R3/road
        }
        async::stop_source start_bound() {
            return async::every(std::chrono::milliseconds(5), std::bind_front(&Ticker::tick_of, tracked_ptr<Ticker>(this)));  // expect: R3/road, C4
        }
    };
    void Tick::operator()() const { self->tick(); }
}

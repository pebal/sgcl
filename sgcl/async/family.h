//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The families of async (DESIGN 651, 734, 786, 791, MIXINS.md §2–§3): a class
// is a member by one line in its body, `using families =
// sgcl::families<async::family::receiver>;`, and its contract met, checked
// where it is passed (req::declares<T, async::family::x>). Membership is
// nominal: a type with the methods and no line is refused — std::mutex
// included, which has lockable's three operations and lists nothing (a
// program that wants it in writes the one specialization
// sgcl::family_traits<std::mutex>). Every family is static — a completion is
// awaited, a lock taken, a value received, a task spawned one at a time, and
// the members are the library's —, so a function takes the full class,
// `const req::declares<async::family::x> auto&` (`req::declares<async::
// family::x> auto&` where it waits, receives, locks or spawns); no interface
// value exists. The shared code is two providers, mixin::pacer<D> and
// mixin::task_queue<D> (async/mixin/); the other five families have none. No
// family implies another.
//
// The contracts name the module's types by their declarations only (the
// forward declarations below): a contract is checked where the member's
// header, which defines what it returns, is in.
#pragma once

#include <sgcl/core/family.h>

#include <concepts>
#include <utility>

namespace sgcl::inline v1::async {
    class stop_token;

    template<class T>
    class task;
}

namespace sgcl::inline v1::async::detail {
    // A function of any arguments, for the case a receiver's on_receive
    // makes (a value of the stream, or none for a stream of signals)
    struct AnyCallback {
        template<class... A>
        void operator()(A&&...) const noexcept {}
    };

    // The contracts, each a concept (a compound requirement left unsatisfied
    // in a constexpr variable's initializer crashes Apple clang's AST dump,
    // which tools/header_budget.py and tools/inline_audit.py read; DESIGN 763
    // point 1)
    template<class T>
    concept CompletionContract = requires(T& t) {
        { t.wait() };   // and `co_await t`: the member's own awaiter
    };

    template<class T>
    concept ReceiverContract = requires(T& t, const T& c) {
        { t.receive() };                  // an operation: co_await it, or .wait()
        { t.try_receive() };              // never waits: optional<T>, a bool for a stream of signals
        { t.on_receive(AnyCallback()) };  // a case of select
        { c.closed() } -> std::same_as<bool>;
    };

    template<class T>
    concept LockableContract = requires(T& m) {
        m.lock();
        { m.try_lock() } -> std::same_as<bool>;
        m.unlock();
    };

    template<class T>
    concept LockGuardContract = requires(T& g, const T& c) {
        { c.owner() };
        { g.release() };
    };

    template<class T>
    concept PacerContract = requires(const T& p) {
        { p() };
        { p.pending() } -> std::same_as<bool>;
        { p.cancel() };
    };

    template<class T>
    concept StoppableSourceContract = requires(T& s) {
        { s.token() } -> std::same_as<stop_token>;
        { s.request_stop() };
        { s.stop_requested() } -> std::same_as<bool>;
    };

    template<class T>
    concept TaskQueueContract = requires(T& q, task<int>&& t) {
        { q.spawn(std::move(t)) } -> std::same_as<task<int>>;
    };
}

// The tags, each with its contract over the full class: what a function
// over `req::declares<async::family::x> auto&` may call by name
namespace sgcl::inline v1::async::family {
    // What is waited for by itself until it completes: wait() blocks a
    // thread, `co_await x` suspends a task (task<T>, task<>, promise<T>,
    // promise<void>, blocking_task<T>, wait_group, event, task_group)
    struct completion {
        template<class T>
        static constexpr bool contract = detail::CompletionContract<T>;
    };

    // A stream of values taken from its receiving end: receive() (an
    // operation, waiting for a value; nothing once closed and drained),
    // try_receive(), on_receive(f) (a case of a select), closed()
    // (channel<T>, channel<void>, receive_channel<T>, receive_channel<void>,
    // broadcast<T>::subscription, delay_queue<T>, stop_channel)
    struct receiver {
        template<class T>
        static constexpr bool contract = detail::ReceiverContract<T>;
    };

    // The standard's Lockable: lock() blocks until it holds the lock,
    // try_lock() takes it when it is free, unlock() gives it back (mutex,
    // shared_mutex; std::mutex only through a program's family_traits)
    struct lockable {
        template<class T>
        static constexpr bool contract = detail::LockableContract<T>;
    };

    // A lock held for a scope and given back at its end: owner() names the
    // mutex held, release() gives it up still locked (mutex::guard,
    // shared_mutex::guard, shared_mutex::shared_guard)
    struct lock_guard {
        template<class T>
        static constexpr bool contract = detail::LockGuardContract<T>;
    };

    // A call paced on the module's clock: a call, pending(), cancel()
    // (debounce, throttle)
    struct pacer {
        template<class T>
        static constexpr bool contract = detail::PacerContract<T>;
    };

    // The side of cancellation that requests the stop: token(),
    // request_stop(), stop_requested(); C++26's stoppable_source
    // (stop_source, task_group)
    struct stoppable_source {
        template<class T>
        static constexpr bool contract = detail::StoppableSourceContract<T>;
    };

    // A queue of tasks run by its own rule: spawn(t) starts a task there and
    // gives its handle (executor, strand); the free spawn and go take any
    // member, `co_await on(q)` the library's two
    struct task_queue {
        template<class T>
        static constexpr bool contract = detail::TaskQueueContract<T>;
    };
}

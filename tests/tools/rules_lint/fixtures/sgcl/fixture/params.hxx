// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a public header of the fixture tree: the parameter
// forms of tracked_ptr (RULES 4 "Parameters"), code A2. A public synchronous function takes const tracked_ptr<T>&
// (a by-value copy is a barrier store, and a move of a tracked_ptr is a copy); a coroutine, whose frame outlives the
// call, takes a tracked_ptr and every type that holds one by value. A function that returns a task is the coroutine
// form or a plain entry handing the pointer on to one: its by-value parameter is a sink. Which functions are
// coroutines src/params.cxx says, which defines them. Each line with an "expect:" comment says what the lint must find
// on it; a line without one must give nothing.
#pragma once
#include <sgcl/core/core.h>
#include <sgcl/async/coroutine.h>

namespace sgcl::fixture {
    struct item {
        int n = 0;
    };

    class registry {
    public:
        explicit registry(tracked_ptr<item> first);                    // expect: A2: a constructor too
        void add(tracked_ptr<item> one);                               // expect: A2
        void add_ref(const tracked_ptr<item>& one);                    // expect: none: the synchronous form
        async::task<> async_add(tracked_ptr<item> one);                // expect: none: the coroutine form
        async::task<> async_bad(const tracked_ptr<item>& one);         // expect: A2: a coroutine by reference
        async::task<> async_text(const string& text);                  // expect: A2, S2: a type holding a tracked word
        async::task<> async_entry(const tracked_ptr<item>& one);       // expect: none: a plain entry, synchronous
        async::task<> async_count(const int& n);                       // expect: none: no tracked word

    private:
        void _keep(tracked_ptr<item> one);                             // expect: none: not public
        tracked_ptr<item> _first;
    };

    void free_add(tracked_ptr<item> one);                              // expect: A2
    template<class T> void generic(T value);                           // expect: none: a template parameter, its user's
    template<class T> void typed(tracked_ptr<T> p);                    // expect: A2: as the template writes it
    using item_ptr = tracked_ptr<item>;
    void aliased(item_ptr one);                                        // expect: A2: through an alias

    namespace detail {
        void internal(tracked_ptr<item> one);                          // expect: none: detail
    }
}

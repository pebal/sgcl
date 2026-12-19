// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: a generic lambda's body is read in
// each instantiation the unit makes (a generic lambda outside a template; one in a template, in each of the
// template's instantiations), so what depends on its parameters reaches the placement codes, A1, B1 and X1 as a
// function's body reaches them. What depends on nothing is found in the lambda as written and stays a row of the old
// road; what only an instantiation shows is a row of the new road ("/road": information until its rows are read,
// DESIGN 1459). A generic lambda no call instantiates gives nothing. Each line with an "expect:" comment says what
// the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <algorithm>
#include <cstring>
#include <new>
#include <vector>

namespace sgcl::fixture_roads {
    struct Held {
        string name;
        int n = 0;
    };
    bool by_n(const Held& a, const Held& b) { return a.n < b.n; }

    size_t generic_static() {
        auto keep = [](auto v) {
            static decltype(v) kept = v;  // expect: C2/road
            return kept.name.size();
        };
        return keep(Held{});
    }
    Held* generic_new() {
        auto clone = [](auto proto) { return new decltype(proto)(proto); };  // expect: C3/road
        return clone(Held{});
    }
    void generic_throw() {
        auto raise = [](auto e) { throw e; };  // expect: C5/road
        raise(Held{});
    }
    void generic_bad_alloc() {
        auto raise = [](auto e) { throw e; };  // expect: X1/road
        raise(std::bad_alloc());
    }
    void generic_sort(Held* first, Held* last) {
        std::stable_sort(first, last, &by_n);  // expect: A1
        auto sorter = [](auto b, auto e) { std::stable_sort(b, e, &by_n); };  // expect: A1/road
        sorter(first, last);
    }
    void generic_copy(char* d, const char* s) {
        auto copy = [](auto n, char* to, const char* from) { std::memcpy(to, from, n); };  // expect: B1/road
        copy(size_t(3), d, s);
    }
    size_t generic_plain() {
        auto f = [](auto n) {
            std::vector<Held> v(n);  // expect: C1
            return v.size();
        };
        return f(size_t(1)) + f(2);
    }
    void generic_unused() {
        auto raise = [](auto e) { throw e; };
        (void)raise;
    }
    template<class T>
    size_t in_template(T t) {
        auto keep = [](auto v) {
            static decltype(v) kept = v;  // expect: C2/road
            return sizeof kept;
        };
        return keep(t);
    }
    size_t in_template_use() { return in_template(Held{}); }
}

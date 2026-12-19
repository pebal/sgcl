// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), package 1459: C1 and C6 read a type through the
// elements of a template argument pack (std::tuple's types, std::variant's alternatives) and through the bases of a
// class of the program, as they read it through a template's type arguments: a std container of tracked elements or
// a std::variant holding a tracked word inside a pack, as a base class, or as a base of the type of a field or a
// variable. A class is listed at its base and at every field and variable of its type. What a pack or a base alone
// shows is a row of the new road ("/road": information until its rows are read, DESIGN 1459). Each line with an
// "expect:" comment says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <tuple>
#include <variant>
#include <vector>

namespace sgcl::fixture_roads {
    struct Names : std::vector<string> {  // expect: C1/road
        int version = 0;
    };
    struct Either : std::variant<int, string> {  // expect: C6/road
        int tag = 0;
    };
    struct Further : Names {};  // expect: C1/road
    struct Plain : std::vector<int> {};
    struct PackField {
        std::tuple<std::vector<string>, int> packed;  // expect: C1/road
    };

    size_t packs() {
        std::vector<string> plain;                                // expect: C1
        std::tuple<std::vector<string>, int> packed;              // expect: C1/road
        std::variant<int, std::vector<string>> alternative;       // expect: C1/road
        std::variant<int, string> either;                         // expect: C6
        std::tuple<std::variant<int, string>, int> inner;         // expect: C6/road
        Names names;                                              // expect: C1/road
        Further further;                                          // expect: C1/road
        Either e;                                                 // expect: C6/road
        Plain numbers;
        std::tuple<int, std::vector<int>> nothing;
        return plain.size() + std::get<0>(packed).size() + alternative.index() + either.index() + std::get<0>(inner).index() +
               names.size() + further.size() + e.index() + numbers.size() + std::get<1>(nothing).size();
    }
}

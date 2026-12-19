// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py), a unit of the fixture tree's tests: what H4 and H5
// (DESIGN 1052) read of the handles of sgcl/fixture/seven.hxx — a default construction used, a temporary, a variable
// assigned before its first use, the assertions of sgcl::req::handle, one through a concept of the tests, one
// negated. The findings stand at the handles' classes; the lines here give none.
#include "../sgcl/fixture/seven.hxx"

#include <cstddef>

using namespace sgcl;
using namespace sgcl::fixture;

// a concept of the tests that asserts the protocol of its parameter
template<class T>
concept fixture_handle = sgcl::req::handle<T> && sizeof(T) == sizeof(void*);

static_assert(sgcl::req::handle<tested_handle>);
static_assert(fixture_handle<temporary_handle>);
static_assert(sgcl::req::handle<assigned_handle> && sgcl::req::handle<template_handle<int>>);
static_assert(!sgcl::req::handle<refused_handle>);

// a field of the tests with a brace initializer: constructed outside a function's body, no test of the empty handle
// (D2 of the review); untested_handle stays H4
struct FixtureHolder {
    untested_handle h{};
};

int test_empty_handles() {
    tested_handle t;            // a test of the empty handle: its method called
    int n = t.size();
    n += temporary_handle{}.size();
    assigned_handle a;          // assigned before its first use: no test of the empty handle
    a = assigned_handle::make();
    n += a.size();
    refused_handle r;
    n += r.size();
    template_handle<int> h;
    n += h.size();
    handle_owner<int>::member_handle m;   // serves handle_owner<long>'s too
    n += m.size();
    return n;
}

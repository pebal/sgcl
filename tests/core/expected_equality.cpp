//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Whether == of expected and unexpected is there, asked by a
// requires-expression (DESIGN 1650): true where the values and the errors
// compare, false where either has no == (it was an error inside the
// library). Decided when this file compiles, so a file of its own: on the
// code before, it does not compile.
#include <tests/types.h>
#include <sgcl/core/expected.h>

#include <string>
#include <string_view>

using namespace sgcl;

namespace expected_equality_test {
    struct plain {};   // no ==

    // == whose answer is no bool and does not become one
    struct answer {};
    struct odd {
        friend answer operator==(const odd&, const odd&) { return {}; }
    };

    template<class A, class B>
    concept equal_to = requires(const A& a, const B& b) { a == b; };
}

using namespace expected_equality_test;

static_assert(equal_to<expected<int, int>, expected<int, int>>);
static_assert(equal_to<expected<int, std::string>, expected<long, std::string_view>>);
static_assert(equal_to<expected<void, int>, expected<void, long>>);
static_assert(equal_to<expected<int, int>, unexpected<long>>);
static_assert(equal_to<expected<void, int>, unexpected<int>>);
static_assert(equal_to<unexpected<int>, unexpected<long>>);
static_assert(equal_to<expected<plain, int>, unexpected<int>>);   // the errors alone

static_assert(!equal_to<expected<int, plain>, expected<int, plain>>);
static_assert(!equal_to<expected<void, plain>, expected<void, plain>>);
static_assert(!equal_to<expected<int, plain>, unexpected<plain>>);
static_assert(!equal_to<expected<void, plain>, unexpected<plain>>);
static_assert(!equal_to<unexpected<plain>, unexpected<plain>>);
static_assert(!equal_to<expected<int, odd>, expected<int, odd>>);
static_assert(!equal_to<unexpected<odd>, unexpected<odd>>);
static_assert(!equal_to<expected<plain, int>, expected<plain, int>>);   // the values too
static_assert(!equal_to<expected<int, int>, expected<int, std::string>>);
static_assert(!equal_to<expected<void, int>, expected<int, int>>);

// The value against a value needs no == of the errors
static_assert(equal_to<expected<int, plain>, int>);

TEST(ExpectedEquality, ComparesAsBefore) {
    const expected<int, int> one = 1, two = 2, failed = unexpected(1);
    EXPECT_TRUE(one == one && one != two && one != failed && failed == failed);
    EXPECT_TRUE(failed == unexpected(1L) && failed != unexpected(2) && one != unexpected(1));
    const expected<void, int> done, broken = unexpected(3);
    EXPECT_TRUE(done == done && done != broken && broken == unexpected(3));
    EXPECT_TRUE((expected<int, plain>(4) == 4));
}

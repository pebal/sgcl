//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector of an element that is trivially copyable and trivially
// default constructible but cannot be assigned (DESIGN 1650): the vector is
// made, copied and read, at run time and in a constant expression, as of
// any other plain element. A file of its own: on the code before, which
// assigned T() into each slot of a constant evaluation, it does not compile.
#include <tests/types.h>
#include <sgcl/core/inplace_vector.h>

#include <type_traits>

using namespace sgcl;

namespace inplace_vector_unassignable_test {
    struct fixed {
        int value;

        fixed() = default;
        constexpr explicit fixed(int v) noexcept : value(v) {}
        fixed(const fixed&) = default;
        fixed& operator=(const fixed&) = delete;

        friend constexpr bool operator==(const fixed& a, const fixed& b) noexcept { return a.value == b.value; }
    };

    // Its default constructor is explicit: T() makes it, `= {}` does not
    struct careful {
        int value;

        explicit careful() = default;
        constexpr explicit careful(int v) noexcept : value(v) {}
        careful(const careful&) = default;
        careful& operator=(const careful&) = delete;
    };

    static_assert(std::is_trivially_copyable_v<fixed> && std::is_trivially_default_constructible_v<fixed>);
    static_assert(!std::is_copy_assignable_v<fixed> && !std::is_move_assignable_v<fixed>);
    static_assert(std::is_trivially_copyable_v<careful> && std::is_trivially_default_constructible_v<careful>);

    // The sum of the digits of what the members that assign nothing give
    constexpr int walk() {
        inplace_vector<fixed, 4> v;
        bool right = v.empty() && v.capacity() == 4;
        v.emplace_back(5);
        v.push_back(fixed(7));
        v.unchecked_emplace_back(1);
        const inplace_vector<fixed, 4> copy = v;   // every slot read, the last never given an element
        v.pop_back();
        right = right && copy.size() == 3 && copy[2].value == 1 && v.size() == 2 && v != copy;
        v.clear();
        v.emplace_back(9);
        return right ? copy[0].value * 100 + copy[1].value * 10 + v[0].value : -1;
    }
}

using namespace inplace_vector_unassignable_test;

static_assert(walk() == 579);
static_assert([] {
    inplace_vector<fixed, 3> v(2, fixed(6));
    return v.size() == 2 && v.front() == fixed(6) && v.back() == fixed(6);
}());
static_assert([] {
    inplace_vector<careful, 2> v;
    v.emplace_back(3);
    return v.size() == 1 && v[0].value == 3;
}());

TEST(InplaceVectorUnassignable, TheSameAtRunTime) {
    EXPECT_EQ(walk(), 579);
    inplace_vector<careful, 2> v;
    v.emplace_back(3);
    EXPECT_EQ(v.back().value, 3);
    EXPECT_EQ(static_cast<const void*>(v.data()), static_cast<const void*>(&v));
}

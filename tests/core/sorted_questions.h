//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Which forms of the sorted-range questions of mixin::container_ops a class
// takes (DESIGN 1463): binary_search, sorted_index_of, lower_bound and
// upper_bound, each with sgcl::less and with a comparator, the two bounds on
// a non-const and on a const object. Asked by requires-expressions, so a test
// learns at compile time and asserts the answer at run time: on the old code,
// where a hash container took every form, the test compiles and fails rather
// than stopping the build. Used by tests/core/families_containers.cpp and
// tests/txt/families.cpp.
#pragma once

namespace sgcl_test::sorted_questions {
    // A comparator every element and value take, so that a form with a
    // comparator asks nothing of the element; never called
    struct AnyOrder {
        bool operator()(const auto&, const auto&) const noexcept { return false; }
    };

    enum : unsigned {
        BinarySearch = 1u << 0,
        BinarySearchBy = 1u << 1,
        SortedIndexOf = 1u << 2,
        SortedIndexOfBy = 1u << 3,
        LowerBound = 1u << 4,
        LowerBoundConst = 1u << 5,
        LowerBoundBy = 1u << 6,
        LowerBoundByConst = 1u << 7,
        UpperBound = 1u << 8,
        UpperBoundConst = 1u << 9,
        UpperBoundBy = 1u << 10,
        UpperBoundByConst = 1u << 11,
        Every = (1u << 12) - 1,
        // the forms with a comparator alone (a class whose element has no <)
        EveryBy = BinarySearchBy | SortedIndexOfBy | LowerBoundBy | LowerBoundByConst | UpperBoundBy | UpperBoundByConst,
        // the provider's binary_search and sorted_index_of, and a container's
        // own lower_bound and upper_bound by the key (the sorted and the flat
        // sets and maps hide the provider's bounds, every overload with them)
        OwnBoundsByKey = BinarySearch | BinarySearchBy | SortedIndexOf | SortedIndexOfBy | LowerBound | LowerBoundConst | UpperBound | UpperBoundConst,
    };

    // The forms C takes: V the value of binary_search and sorted_index_of
    // (an element), K the value of the bounds (an element, or a map's key)
    template<class C, class V, class K = V>
    constexpr unsigned forms() {
        unsigned m = 0;
        m |= requires(const C& c, const V& v) { c.binary_search(v); } ? BinarySearch : 0u;
        m |= requires(const C& c, const V& v, AnyOrder o) { c.binary_search(v, o); } ? BinarySearchBy : 0u;
        m |= requires(const C& c, const V& v) { c.sorted_index_of(v); } ? SortedIndexOf : 0u;
        m |= requires(const C& c, const V& v, AnyOrder o) { c.sorted_index_of(v, o); } ? SortedIndexOfBy : 0u;
        m |= requires(C& c, const K& k) { c.lower_bound(k); } ? LowerBound : 0u;
        m |= requires(const C& c, const K& k) { c.lower_bound(k); } ? LowerBoundConst : 0u;
        m |= requires(C& c, const K& k, AnyOrder o) { c.lower_bound(k, o); } ? LowerBoundBy : 0u;
        m |= requires(const C& c, const K& k, AnyOrder o) { c.lower_bound(k, o); } ? LowerBoundByConst : 0u;
        m |= requires(C& c, const K& k) { c.upper_bound(k); } ? UpperBound : 0u;
        m |= requires(const C& c, const K& k) { c.upper_bound(k); } ? UpperBoundConst : 0u;
        m |= requires(C& c, const K& k, AnyOrder o) { c.upper_bound(k, o); } ? UpperBoundBy : 0u;
        m |= requires(const C& c, const K& k, AnyOrder o) { c.upper_bound(k, o); } ? UpperBoundByConst : 0u;
        return m;
    }

    // The forms of a class whose value and key are its value_type
    template<class C>
    constexpr unsigned forms() {
        return forms<C, typename C::value_type>();
    }
}

//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/skip_list.h>
#include <sgcl/core/detail/nothrow_function.h>   // IWYU pragma: keep (detail::nothrow_function_object of a static_assert over the class's template arguments, which the tool does not attribute)
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/less.h>
#include <sgcl/concurrent/family.h>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A lock-free ordered set shared by any number of threads: the skip
    // list of sorted_map (sorted_map.h has the account of the
    // algorithm and the rules) with the key as the element. find,
    // contains, lower_bound and upper_bound are lock-free; insert,
    // emplace and erase lock-free and linearizable; the iteration in key
    // order and weakly consistent, an iterator holding its node and, on
    // an erased one, what its frozen links reach: keys erased after it
    // that lay after it, at most all of those (sorted_map.h, skip_list.h:
    // Iterator). The elements are const, as in std::set.
    template<class Key, class Compare = sgcl::less<Key>>
    class sorted_set
    : public detail::SkipList<detail::ConcurrentSortedSetTraits<Key, Compare>> {
        using Base = detail::SkipList<detail::ConcurrentSortedSetTraits<Key, Compare>>;
        static_assert(detail::nothrow_function_object<Compare, const Key&, const Key&>, "sgcl::concurrent::sorted_set: Compare must be noexcept");

    public:
        using families = sgcl::families<family::associative<Key>>;

        using typename Base::value_type;
        using typename Base::iterator;

        using Base::Base;
        using Base::insert;

        sorted_set() = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::sorted_set<int>) == 16);
    static_assert(alignof(sgcl::concurrent::sorted_set<int>) == 8);
}
#endif
// ABI layout end

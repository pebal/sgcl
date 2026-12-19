//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/concurrent/detail/split_list.h>
#include <sgcl/concurrent/family.h>
#include <sgcl/core/detail/nothrow_function.h>   // IWYU pragma: keep (detail::nothrow_function_object of a static_assert over the class's template arguments, which the tool does not attribute)
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>

#include <functional>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A lock-free hash set shared by any number of threads: the
    // split-ordered list of map
    // (map.h has the account of the algorithm and the
    // rules) with the key as the element. find, contains and count are
    // lock-free, writing nothing of the set once the key's bucket has its
    // dummy node but the dead dummies a lookup takes out after passing
    // eight of them (map.h); insert, emplace and erase lock-free and linearizable; the
    // iteration weakly consistent, an iterator holding its node. The
    // elements are const, as in std::unordered_set.
    template<class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class set
    : public detail::SplitList<detail::ConcurrentSetTraits<Key, Hash, KeyEqual>> {
        using Base = detail::SplitList<detail::ConcurrentSetTraits<Key, Hash, KeyEqual>>;
        static_assert(detail::nothrow_function_object<Hash, const Key&>, "sgcl::concurrent::set: Hash must be noexcept");
        static_assert(detail::nothrow_function_object<KeyEqual, const Key&, const Key&>, "sgcl::concurrent::set: KeyEqual must be noexcept");

    public:
        using families = sgcl::families<family::associative<Key>>;

        using typename Base::value_type;
        using typename Base::iterator;

        using Base::Base;
        using Base::insert;

        set() = default;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::set<int>) == 24);
    static_assert(alignof(sgcl::concurrent::set<int>) == 8);
}
#endif
// ABI layout end

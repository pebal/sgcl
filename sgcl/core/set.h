//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/hash_table.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/mixin/mixin.h>

#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::unordered_set over managed nodes (detail/hash_table.h). The set
    // and its node handles hold tracked pointers: they live on a stack or
    // inside a managed object, never in unmanaged memory. An iterator is
    // one raw node pointer and may live anywhere (a std::vector of
    // iterators is fine): its node is rooted by the set while the element
    // is in it, and an iterator to an erased element is invalid as in std.
    template<class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class set
    : public detail::HashTable<detail::HashSetTraits<Key, Hash, KeyEqual, true>>
    , public mixin::container_ops<set<Key, Hash, KeyEqual>, Key> {
        using Base = detail::HashTable<detail::HashSetTraits<Key, Hash, KeyEqual, true>>;

        static_assert(detail::nothrow_function_object<Hash, const Key&>, "sgcl::set: Hash must be noexcept");
        static_assert(detail::nothrow_function_object<KeyEqual, const Key&, const Key&>, "sgcl::set: KeyEqual must be noexcept");

    public:
        using key_type = Key;
        using value_type = typename Base::value_type;
        using families = sgcl::families<family::enumerable<value_type>>;
        using size_type = typename Base::size_type;

        using typename Base::insert_return_type;

        using Base::Base;

        // By the key, the container's own, in place of mixin::container_ops's walk
        using Base::contains;

        SGCL_INLINE_HOT set& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }

    private:
        SGCL_INLINE_HOT friend bool operator==(const set& lhs, const set& rhs) {
            return lhs._equal_to(rhs);
        }

        SGCL_INLINE_HOT friend void swap(set& lhs, set& rhs) noexcept(noexcept(lhs.swap(rhs))) {
            lhs.swap(rhs);
        }

        template<class K, class H, class E, class Pred>
        friend size_t erase_if(set<K, H, E>& c, Pred pred);
    };

    template<std::input_iterator InputIt, class Hash = std::hash<typename std::iterator_traits<InputIt>::value_type>, class KeyEqual = std::equal_to<typename std::iterator_traits<InputIt>::value_type>> set(InputIt, InputIt, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual()) -> set<typename std::iterator_traits<InputIt>::value_type, Hash, KeyEqual>;

    template<std::ranges::input_range R, class Hash = std::hash<std::ranges::range_value_t<R>>, class KeyEqual = std::equal_to<std::ranges::range_value_t<R>>> set(from_range_t, R&&, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual()) -> set<std::ranges::range_value_t<R>, Hash, KeyEqual>;

    template<class Key, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    set(std::initializer_list<Key>, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual())
        -> set<Key, Hash, KeyEqual>;

    template<class Key, class Hash, class KeyEqual, class Pred>
    SGCL_INLINE_HOT size_t erase_if(set<Key, Hash, KeyEqual>& c, Pred pred) {
        return c._erase_if(pred);
    }
}

namespace std {
    using sgcl::erase_if;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::set<int>) == 56);
    static_assert(alignof(sgcl::set<int>) == 8);
}
#endif
// ABI layout end

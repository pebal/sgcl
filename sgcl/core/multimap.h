//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/hash_table.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/mixin/mixin.h>

#include <cstddef>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <ranges>

namespace sgcl::inline v1 {
    // std::unordered_multimap over managed nodes (detail/hash_table.h).
    // Elements with equal keys are adjacent in the iteration order. The map
    // and its node handles hold tracked pointers: they live on a stack or
    // inside a managed object, never in unmanaged memory. An iterator is
    // one raw node pointer and may live anywhere (a std::vector of
    // iterators is fine): its node is rooted by the map while the element
    // is in it, and an iterator to an erased element is invalid as in std.
    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    class multimap
    : public detail::HashTable<detail::HashMapTraits<Key, T, Hash, KeyEqual, false>>
    , public mixin::container_ops<multimap<Key, T, Hash, KeyEqual>, pair<const Key, T>>
    , public mixin::lookup<multimap<Key, T, Hash, KeyEqual>> {
        using Base = detail::HashTable<detail::HashMapTraits<Key, T, Hash, KeyEqual, false>>;

        static_assert(detail::nothrow_function_object<Hash, const Key&>, "sgcl::multimap: Hash must be noexcept");
        static_assert(detail::nothrow_function_object<KeyEqual, const Key&, const Key&>, "sgcl::multimap: KeyEqual must be noexcept");

    public:
        using key_type = Key;
        using mapped_type = T;
        using value_type = typename Base::value_type;
        using families = sgcl::families<family::lookup<value_type>>;
        using size_type = typename Base::size_type;

        using Base::Base;

        // By the key, the container's own, in place of mixin::container_ops's walk
        using Base::contains;

        SGCL_INLINE_HOT multimap& operator=(std::initializer_list<value_type> ilist) {
            Base::operator=(ilist);
            return *this;
        }

    private:
        SGCL_INLINE_HOT friend bool operator==(const multimap& lhs, const multimap& rhs) {
            return lhs._equal_to(rhs);
        }

        SGCL_INLINE_HOT friend void swap(multimap& lhs, multimap& rhs) noexcept(noexcept(lhs.swap(rhs))) {
            lhs.swap(rhs);
        }

        template<class K, class V, class H, class E, class Pred>
        friend size_t erase_if(multimap<K, V, H, E>& c, Pred pred);
    };

    template<std::input_iterator InputIt, class Hash = std::hash<detail::IterKey<InputIt>>, class KeyEqual = std::equal_to<detail::IterKey<InputIt>>> multimap(InputIt, InputIt, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual()) -> multimap<detail::IterKey<InputIt>, detail::IterMapped<InputIt>, Hash, KeyEqual>;

    template<std::ranges::input_range R, class Hash = std::hash<detail::RangeKey<R>>, class KeyEqual = std::equal_to<detail::RangeKey<R>>> multimap(from_range_t, R&&, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual()) -> multimap<detail::RangeKey<R>, detail::RangeMapped<R>, Hash, KeyEqual>;

    template<class Key, class T, class Hash = std::hash<Key>, class KeyEqual = std::equal_to<Key>>
    multimap(std::initializer_list<pair<Key, T>>, size_t = 0, Hash = Hash(), KeyEqual = KeyEqual())
        -> multimap<Key, T, Hash, KeyEqual>;

    template<class Key, class T, class Hash, class KeyEqual, class Pred>
    SGCL_INLINE_HOT size_t erase_if(multimap<Key, T, Hash, KeyEqual>& c, Pred pred) {
        return c._erase_if(pred);
    }
}

namespace std {
    using sgcl::erase_if;
}

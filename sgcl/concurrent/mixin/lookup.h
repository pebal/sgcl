//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/transparent.h>

#include <concepts>
#include <type_traits>

namespace sgcl::inline v1::concurrent::detail {
    // The maps whose lookups take a key of another type: the hash and
    // the equality transparent (map), or the order (sorted_map)
    template<class D>
    concept TransparentKeys = sgcl::detail::TransparentLookup<typename D::hasher, typename D::key_equal>
                           || sgcl::detail::TransparentCompare<typename D::key_compare>;
}

namespace sgcl::inline v1::concurrent::mixin {
    // lookup<D>: the provider of family::lookup, a lock-free map read by its
    // key (map, sorted_map), the concurrent counterpart of core's
    // mixin::lookup, whose try_get gives a pointer into the map: here a
    // pointer into an element keeps nothing alive once another thread
    // erases it, so the value comes out as a copy. try_emplace, D's own,
    // builds the element only when the key is absent, with one search (the
    // bodies differ by structure). D gives find(key) and end(); what the
    // members write the same over them is carried here: value_or, by the
    // key type and, where the map's hash and equality or its order are
    // transparent, by a key of another type. In the form of MIXINS.md §6: D
    // is the final class, reached by self(); a public default constructor,
    // a protected copy; the class's own method of a name hides the
    // provider's. The forms name D's key_type and mapped_type through a
    // template parameter that is D (E = D): a signature is instantiated with
    // the class, when D is not yet complete. What D gives is checked in a
    // helper the default constructor calls, which every constructor of D
    // runs but a defaulted copy or move (and the first object of D is never
    // one): find and end by the key type, so a class that lacks them is
    // refused at its first object, not at the first call; by a key of
    // another type at the call that passes one. The helper is not constexpr
    // and the constructor calls it only outside constant evaluation, so its
    // body, and the check in it, is instantiated at the end of the
    // translation unit, where D is complete with the return types it
    // deduces: a class which is not a template and defines a constructor in
    // its body before an auto find() still compiles, as it did with the
    // check in the method (the constexpr constructor itself is instantiated
    // in that body)
    template<class D>
    class lookup {
    public:
        // Constant evaluation skips the call, never the check: the call
        // names the helper, so its body is instantiated either way
        constexpr lookup() noexcept {
            if (!std::is_constant_evaluated()) {
                _check();
            }
        }

        // The value under the key, or fallback when the key is absent: a
        // copy (one word for a tracked value), read wait-free as find is;
        // an element erased meanwhile is read as it was when found
        template<class E = D> requires std::same_as<E, D>
        SGCL_INLINE_HOT typename E::mapped_type value_or(const typename E::key_type& key, const typename E::mapped_type& fallback) const noexcept(std::is_nothrow_copy_constructible_v<typename E::mapped_type>) {
            auto it = self().find(key);
            return it != self().end() ? it->second : fallback;
        }

        // The same by a key of another type, where the lookups take one;
        // a key of the key type itself takes the form above
        template<class K, class E = D> requires std::same_as<E, D> && (!std::same_as<K, typename E::key_type>) && detail::TransparentKeys<E>
        SGCL_INLINE_HOT typename E::mapped_type value_or(const K& key, const typename E::mapped_type& fallback) const noexcept(std::is_nothrow_copy_constructible_v<typename E::mapped_type>) {
            static_assert(requires(const E& d, const K& k) { d.find(k) != d.end(); }, "sgcl::concurrent::mixin::lookup: the class gives no find(key) and end() (the contract of family::associative)");
            auto it = self().find(key);
            return it != self().end() ? it->second : fallback;
        }

    protected:
        lookup(const lookup&) noexcept = default;
        lookup& operator=(const lookup&) noexcept = default;

    private:
        // The one check of what the class gives by the key type (the
        // contract of family::associative)
        static void _check() noexcept {
            static_assert(requires(const D& d, const typename D::key_type& k) { d.find(k) != d.end(); }, "sgcl::concurrent::mixin::lookup: the class gives no find(key) and end() (the contract of family::associative)");
        }

        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}

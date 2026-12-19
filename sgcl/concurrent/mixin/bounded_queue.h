//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>

#include <concepts>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::concurrent::mixin {
    // bounded_queue<D>: the provider of family::bounded_queue, a queue of a
    // fixed number of cells, a ring (bounded_queue, spsc_queue). D gives
    // try_emplace(value), the element made in the cell at its position or
    // false when the ring is full, capacity(), the number of cells, and
    // size(); push and the pops are D's own too. What the members write the
    // same over them is carried here: try_push of a copy and of a moved
    // value (try_emplace of it), empty() (size() == 0) and full() (size()
    // == capacity()), each as noexcept as what it calls. In the form of
    // MIXINS.md §6: D is the final class, reached by self(); a public
    // default constructor, a protected copy; the class's own method of a
    // name hides the provider's. The forms with an element name D's
    // value_type through a template parameter that is D (E = D): a
    // signature is instantiated with the class, when D is not yet complete.
    // What D gives is checked in a helper the default constructor calls,
    // which every constructor of D runs but a defaulted copy or move (and
    // the first object of D is never one): a class that lacks it is refused
    // at its first object, not at the first call. The helper is not
    // constexpr and the constructor calls it only outside constant
    // evaluation, so its body, and the check in it, is instantiated at the
    // end of the translation unit, where D is complete with the return
    // types it deduces: a class which is not a template and defines a
    // constructor in its body before an auto size() still compiles, as it
    // did with the check in the methods (the constexpr constructor itself
    // is instantiated in that body)
    template<class D>
    class bounded_queue {
    public:
        // Constant evaluation skips the call, never the check: the call
        // names the helper, so its body is instantiated either way
        constexpr bounded_queue() noexcept {
            if (!std::is_constant_evaluated()) {
                _check();
            }
        }

        // The element appended, or false when the ring is full at the
        // moment of the look; a failed try leaves the value as it was
        template<class E = D> requires std::same_as<E, D>
        SGCL_INLINE_HOT bool try_push(const typename E::value_type& value) noexcept(std::is_nothrow_copy_constructible_v<typename E::value_type>) {
            return self().try_emplace(value);
        }

        template<class E = D> requires std::same_as<E, D>
        SGCL_INLINE_HOT bool try_push(typename E::value_type&& value) noexcept(std::is_nothrow_move_constructible_v<typename E::value_type>) {
            return self().try_emplace(std::move(value));
        }

        // Whether the ring holds no element, or every cell holds one, at
        // some moment (size() under concurrent modification)
        SGCL_INLINE_HOT bool empty() const noexcept(noexcept(std::declval<const D&>().size())) {
            return self().size() == 0;
        }

        SGCL_INLINE_HOT bool full() const noexcept(noexcept(std::declval<const D&>().size()) && noexcept(std::declval<const D&>().capacity())) {
            return self().size() == self().capacity();
        }

    protected:
        bounded_queue(const bounded_queue&) noexcept = default;
        bounded_queue& operator=(const bounded_queue&) noexcept = default;

    private:
        // The one check of what the class gives (the contract of
        // family::bounded_queue)
        static void _check() noexcept {
            static_assert(requires(D& d, const typename D::value_type& copied, typename D::value_type&& moved) {
                              { d.try_emplace(copied) } -> std::same_as<bool>;
                              { d.try_emplace(std::move(moved)) } -> std::same_as<bool>;
                          }, "sgcl::concurrent::mixin::bounded_queue: the class gives no try_emplace(value) -> bool (the contract of family::bounded_queue)");
            static_assert(requires(const D& d) { d.size(); d.capacity(); }, "sgcl::concurrent::mixin::bounded_queue: the class gives no size() and capacity() (the contract of family::bounded_queue)");
        }

        SGCL_INLINE_HOT D& self() noexcept {
            return static_cast<D&>(*this);
        }

        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }
    };
}

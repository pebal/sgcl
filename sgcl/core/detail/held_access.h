//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <concepts>
#include <cstddef>
#include <type_traits>
#include <utility>

// How detail::ValueOps reaches what a container keeps of its elements, for a
// walk that keeps an element across the program's code (DESIGN 1510, 1511).
// A container whose elements live one to a node (list, forward_list, the
// red-black trees, the hash tables, the concurrent maps and sets) declares
// this struct its friend and gives two private members:
// _sgcl_for_each_held(f), which calls f(element, word) for each element with
// a tracked_ptr<const void> to the node it lies in, inside one iteration that
// runs no code of the program (f stores what it keeps and returns; false
// stops), and static _sgcl_held_in(c, node), whether the element of a node
// held so is alive and linked: false once an erase destroyed it (or, in a
// concurrent container, marked it erased). A true answer is a promise that
// the element is not destroyed; a node moved with its element into another
// container (a swap, a move, a splice) may answer either way. A contiguous
// container whose count and first element's address are words of its object
// gives their offsets (_sgcl_count_at, _sgcl_data_at) and names itself
// (SgclContiguous: a derived class is not taken for it), so that a walk finds
// an element's place again with no call; an immutable one gives the words
// that hold its version whole (_sgcl_hold_version).
namespace sgcl::inline v1::detail {
    struct HeldAccess {
        template<class C>
        static constexpr bool held = requires(const C& c, const void* node) {
            { C::_sgcl_held_in(c, node) } -> std::same_as<bool>;
        };

        template<class C, class F>
        static bool for_each(const C& c, F&& f) {
            return c._sgcl_for_each_held(std::forward<F>(f));
        }

        template<class C>
        static bool held_in(const C& c, const void* node) noexcept {
            return C::_sgcl_held_in(c, node);
        }

        // A container other threads change while it is walked (concurrent's)
        template<class C>
        static constexpr bool concurrent = requires { { C::_sgcl_concurrent } -> std::convertible_to<bool>; };

        // The offsets are of the class that gives them, never of one derived
        // from it (its base may lie elsewhere in the object)
        template<class C>
        static constexpr bool contiguous_of_itself() noexcept {
            if constexpr (requires { typename C::SgclContiguous; }) {
                return std::is_same_v<typename C::SgclContiguous, C>;
            } else {
                return false;
            }
        }

        template<class C>
        static constexpr bool contiguous = requires { C::_sgcl_count_at(); C::_sgcl_data_at(); } && contiguous_of_itself<C>();

        template<class C>
        static constexpr signed char count_at() noexcept {
            return C::_sgcl_count_at();
        }

        template<class C>
        static constexpr signed char data_at() noexcept {
            return C::_sgcl_data_at();
        }

        // An immutable container: the words that keep every node of its
        // version (at most two), written to out; how many
        template<class C, class W>
        static constexpr bool version = requires(const C& c, W* out) {
            { c._sgcl_hold_version(out) } -> std::same_as<size_t>;
        };

        template<class C, class W>
        static size_t hold_version(const C& c, W* out) noexcept {
            return c._sgcl_hold_version(out);
        }
    };
}

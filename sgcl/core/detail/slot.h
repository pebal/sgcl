//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/thread.h>   // IWYU pragma: keep (sweeping)

#include <new>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::detail {
    // Storage for one element inside a managed node. The element is stored
    // by value and its owner (the container, a node handle, any, function,
    // thread) constructs and destroys it, at once, as the standard
    // containers do: at insertion and at erase, clear, assignment, the
    // owner's own end. The node is the collector's: a node type declares
    // its destructor deleted, so the engine has no destroy function for it
    // (page_info.h: get_destroy_function) and frees a dead node in any
    // order, at any time, running nothing: neither the element (in a
    // union, never destroyed by the slot) nor the links (the owner nulls
    // them when it lets the node go, as a destroyed element nulls its own
    // tracked words; forward_list links an erased node to itself instead,
    // the mark a holder of its word reads, a word that names only the node
    // and keeps nothing else alive: DESIGN 1511). Nothing records whether
    // the element is alive: an element whose constructor threw was never
    // made and nobody destroys it; the node is dropped as it is. The
    // engine's per-object state is never written here (the marking relies
    // on a state the barrier stored staying until the cycle ends).
    // A union with the element as its only member keeps the element's
    // pointers at fixed offsets, which the pointer maps require (each node
    // type is a type of its own per element type: the maps are per type);
    // the page is zeroed when the node's type takes it from the heap and a
    // destroyed element leaves its pointers null (maker.h: _init), so an
    // unconstructed element holds null pointers only.
    template<class T>
    struct Slot {
        union {
            T value;
        };

        SGCL_INLINE_HOT Slot() noexcept {
        }

        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;

        // Never the element's: its owner destroys it (destroy below)
        SGCL_INLINE_HOT ~Slot() {
        }

        template<class... A>
        SGCL_INLINE_HOT T& construct(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A&&...>) {
            ::new (static_cast<void*>(&value)) T(std::forward<A>(a)...);
            return value;
        }

        SGCL_INLINE_HOT void destroy() noexcept {
            if constexpr(!std::is_trivially_destructible_v<T>) {
                // rules-lint: ok E1: an element stored by value in a managed node, ended once by the container that owns it, never by the collector (RULES 3.7)
                value.~T();
            }
        }
    };

    // A node type keeps its destructor deleted (the guard each owner
    // asserts where the element type is complete, in its destructor): with
    // one, the engine would have a destroy function for it, and the sweep
    // would null the links of a dying node while the walk of a container
    // dying in the same sweep still reads them
    template<class N>
    inline constexpr bool NoDestroyFunction = !std::is_destructible_v<N>;

    // Before an owner touches, on a sweeping thread, a node that may be
    // garbage of the same sweep (a container or a handle dying inside a
    // dead object): the engine acquires what the drops of a dying object
    // released only for objects with a destroy function and for buffers
    // (collector.cpp: _tsan_acquire_dropped), and a node is neither. In a
    // thread sanitizer build only: elsewhere nothing, not even the test of
    // `sweeping`.
    SGCL_INLINE_HOT void acquire_dying(const void* node) noexcept {
#if defined(SGCL_TSAN)
        if (sweeping) {
            SGCL_TSAN_ACQUIRE(tsan::key(node));
        }
#else
        (void)node;
#endif
    }

    // A managed node holding one value and nothing else (any's and
    // function's values, thread's closure: value_storage.h, thread.h): a
    // type of its own per value type, without a destroy function (Slot)
    template<class T>
    struct ValueNode : Slot<T> {
        ValueNode() noexcept = default;
        ~ValueNode() = delete;
    };
}

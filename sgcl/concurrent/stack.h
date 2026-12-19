//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/backoff.h>
#include <sgcl/core/detail/park.h>
#include <sgcl/concurrent/family.h>

#include <atomic>
#include <cstddef>
#include <ranges>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::concurrent {
    namespace detail { using namespace sgcl::detail; }
    // A lock-free stack shared by any number of threads: the Treiber stack,
    // a compare-exchange on the head and nothing else, the textbook
    // algorithm as it is written for a runtime with a collector (Java's
    // ConcurrentLinkedDeque at one end). What makes it that short here is
    // what the collector guarantees: a node is never reused while a thread
    // holds it, so there is no ABA, no hazard pointer to publish, no epoch
    // to enter and no reclamation scheme of any kind in this file. The
    // container holds the atomic head and a count of the waiting
    // threads; it lives where a tracked_ptr may (on a stack or inside a managed object). The nodes
    // are managed objects, linked
    // by plain tracked_ptrs: a node's link is written once, before the node
    // is published by the compare-exchange, and read after an acquire load
    // of the head. An element is moved out of its node by the thread that
    // popped it and destroyed there and then, as std::stack's pop destroys
    // it; the node is garbage from that moment and the collector reclaims
    // it. Every operation is lock-free; push and try_pop are linearizable
    // at their compare-exchange. pop() blocks on an empty stack, on the
    // atomic's wait, and a push notifies only when a waiter is counted
    // (the gate on _waiters, explained in emplace). A failed compare-exchange
    // backs off before the retry, exponentially up to config::backoff_max
    // pauses (the backoff stack of Herlihy and Shavit): on one contended
    // word the retries of many threads otherwise cost more than the
    // operations, and the backoff turns the storm back into a queue of
    // near-serial exchanges.
    template<class T>
    class stack {
        struct Node {
            template<class... A>
            SGCL_INLINE_HOT explicit Node(std::in_place_t, A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>)
            : value(std::in_place, std::forward<A>(a)...) {
            }

            tracked_ptr<Node> next;
            optional<T> value;   // disengaged once popped: the node dies without an element
        };

    public:
        using families = sgcl::families<family::queue<T>>;

        using value_type = T;
        using size_type = size_t;

        stack() noexcept = default;

        // The elements of a range pushed in its order (the last on top), on
        // the thread that makes the stack, before anyone shares it
        template<std::ranges::input_range R>
        requires std::is_constructible_v<T, std::ranges::range_reference_t<R>>
        explicit stack(R&& r)
        : stack() {
            for (auto&& e : r) {
                emplace(std::forward<decltype(e)>(e));
            }
        }

        stack(const stack&) = delete;
        stack& operator=(const stack&) = delete;

        SGCL_INLINE_HOT void push(const T& value) noexcept(std::is_nothrow_copy_constructible_v<T>) {
            emplace(value);
        }

        SGCL_INLINE_HOT void push(T&& value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            emplace(std::move(value));
        }

        template<class... A>
        void emplace(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            tracked_ptr<Node> node = make_tracked<Node>(std::in_place, std::forward<A>(a)...);
            node->next = _head.load(std::memory_order_relaxed);
            detail::Backoff backoff;
            while (!_head.compare_exchange_weak(node->next, node, std::memory_order_seq_cst, std::memory_order_relaxed)) {
                backoff();
            }
            // A notify with nobody waiting is not free (the library pools
            // the waits on a word: a fetch-add on a line every atomic in
            // the process shares), so it is gated on the count of waiters,
            // and the gate loses no wakeup: the exchange above and the load
            // here, the increment and the wait's load in pop(), are seq_cst,
            // so that either the waiter sees the head or the pusher sees
            // the waiter (a store then a load on each side)
            if (_waiters.load(std::memory_order_seq_cst)) {
                _head.notify_one();
            }
        }

        // The top element, or nothing when the stack is empty at the
        // moment of the load.
        optional<T> try_pop() noexcept(std::is_nothrow_move_constructible_v<T>) {
            tracked_ptr<Node> node = _head.load(std::memory_order_acquire);
            detail::Backoff backoff;
            // rules-lint: ok the next stored stays reachable from the head either way: as the new head, or through the popped node the old head names, which holds it
            while (node && !_head.compare_exchange_weak(node, node->next, std::memory_order_acquire, std::memory_order_acquire)) {
                backoff();
            }
            if (!node) {
                return nullopt;
            }
            optional<T> value(std::in_place, std::move(*node->value));
            node->value.reset();
            return value;
        }

        // The top element, waiting for one when the stack is empty
        T pop() noexcept(std::is_nothrow_move_constructible_v<T>) {
            for (;;) {
                if (auto value = try_pop()) {
                    return std::move(*value);
                }
                _waiters.fetch_add(1, std::memory_order_seq_cst);
                sgcl::detail::parked([&] { _head.wait(nullptr, std::memory_order_seq_cst); });
                _waiters.fetch_sub(1, std::memory_order_relaxed);
            }
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_head.load(std::memory_order_acquire);
        }

        // The number of elements at some moment of the walk: a count of
        // the nodes, linear, as std::forward_list::size would be
        size_type size() const noexcept {
            size_type n = 0;
            for (tracked_ptr<Node> node = _head.load(std::memory_order_acquire); node; node = node->next) {
                ++n;
            }
            return n;
        }

        // Pops every element there is: the head is taken whole and the
        // elements behind it are destroyed here, the nodes reclaimed by
        // the collector
        void clear() noexcept {
            tracked_ptr<Node> node = _head.load(std::memory_order_acquire);
            while (node && !_head.compare_exchange_weak(node, nullptr, std::memory_order_acquire, std::memory_order_acquire)) {
            }
            for (; node; node = node->next) {
                node->value.reset();
            }
        }

    private:
        atomic<tracked_ptr<Node>> _head;
        atomic<unsigned> _waiters = {0};   // the threads in pop() waiting for an element: the gate of the notify
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::concurrent::stack<int>) == 16);
    static_assert(alignof(sgcl::concurrent::stack<int>) == 8);
}
#endif
// ABI layout end

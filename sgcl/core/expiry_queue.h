//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/expiry_list.h>
#include <sgcl/core/detail/expiry_node.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/weak_ptr.h>

#include <cassert>
#include <concepts>
#include <cstddef>

namespace sgcl::inline v1 {
    // The expiry queue as a list of the expired alone (DESIGN 1407, 1410).
    // watch(object) makes a node for the object, two words, and drops its
    // pointer: nothing of the queue holds the node, the queue keeps no
    // table of what it watches, and nothing is kept alive for it. The
    // collector keeps a watching node while it keeps the queue's container,
    // and in the cycle that sweeps the object, after that cycle's weak
    // cells are settled, links the node into the container's list
    // (collector.cpp: _publish_expired): every weak pointer of the object
    // is expired then. pop() hands out the oldest published node as an
    // expired weak pointer whose cell is the node's own (no allocation):
    // it equals every other expired weak pointer of the object, so it
    // erases the entries a program made for the object in the containers
    // keyed by weak pointers (a weak_map, a map of weak pointers), and
    // nothing else. drain(f) calls f with each, on the calling thread.
    // The publication stands before the sweep: a pop() between them hands
    // out a key whose object's destructor has not run yet.
    // What it costs: watch() a managed allocation of 16 bytes and the
    // barrier's test of the container's state and of the object's; the collector reads every
    // watching node once a cycle, young or full, as it reads every weak
    // cell; pop() reads the published alone, one exchange for a whole
    // cycle's list, and an idle pop() is one read of a word.
    // watch() may run on any threads at once, also beside the one thread
    // that reads the queue (pop, drain, empty) and beside the collector;
    // moving, assigning or clearing the queue needs the program's own
    // synchronization. The queue lives where a tracked_ptr may: on a stack
    // or in a managed object. When the queue is gone, its container and
    // the nodes still watching are freed by the next cycle that finds the
    // container unreachable; nothing is called. An array type is refused
    // as weak_ptr refuses it (types.h: detail::NotArray).
    template<detail::NotArray T>
    class expiry_queue {
    public:
        using element_type = typename tracked_ptr<T>::element_type;
        using weak_type = weak_ptr<T>;
        using size_type = size_t;

        // An empty queue: its container, a managed object of 40 bytes, is
        // made here (RULES 3.14: no lazy state)
        expiry_queue() noexcept
        : _list(make_tracked<detail::ExpiryList>()) {
        }

        // A move takes the container and what was taken from it and not
        // handed out yet; the source is left a new empty queue, as a
        // default-constructed one
        expiry_queue(expiry_queue&& other) noexcept
        : _list(other._list)
        , _taken(other._taken) {
            other._list = make_tracked<detail::ExpiryList>();
            other._taken = nullptr;
        }

        expiry_queue& operator=(expiry_queue&& other) noexcept {
            if (this != &other) {
                _list = other._list;
                _taken = other._taken;
                other._list = make_tracked<detail::ExpiryList>();
                other._taken = nullptr;
            }
            return *this;
        }

        expiry_queue(const expiry_queue&) = delete;
        expiry_queue& operator=(const expiry_queue&) = delete;

        // The object watched: a node made for it and let go of. A null
        // pointer makes none. After the node is made, the container and
        // the object are given the state a copy of a pointer gives, as the
        // making of a weak cell gives it to its target and for its reason
        // (weak_ptr.h: _make_cell): a node the cycle in progress did not
        // register is neither read nor swept by that cycle, so what it
        // names must survive that cycle too. The object, for the next
        // cycle's walk to find it. The container, because the queue may
        // let go of it (clear(), a move, the queue's end) before that
        // cycle reaches the queue's holder: swept beside a node it did not
        // sweep, the container would leave the node a link to a freed
        // slot, which the next cycles' walks publish into (DESIGN 1381,
        // round 2: expiry_node.h says why the shade closes every case).
        SGCL_INLINE_HOT void watch(const tracked_ptr<T>& object) noexcept {
            auto p = static_cast<element_type*>(object.get());
            if (!p) {
                return;
            }
            assert(!detail::Page::is_unique(p) && "an expiry_queue cannot watch an object a unique_ptr owns");
            auto list = _list.get();
            {
                // released to a tracked_ptr and let go of: nothing holds
                // the node but the collector's walk
                tracked_ptr<detail::ExpiryNode> node = make_tracked<detail::ExpiryNode>(list, (void*)p);
            }
            SGCL_DEBUG_CHECK_SHADE(list);
            detail::Page::set_state<detail::State::Reachable>(list);
            SGCL_DEBUG_CHECK_SHADE(p);
            detail::Page::set_state<detail::State::Reachable>(p);
        }

        // The oldest expired weak pointer not handed out yet, or a null
        // one: its object is dead (no lock() of any weak pointer returns
        // it), and it equals every expired weak pointer of that object.
        // The node's link is cleared before the weak pointer leaves, so a
        // weak pointer a program keeps holds its own node and no other.
        weak_type pop() noexcept {
            auto node = _pop();
            return node ? weak_type(node, typename weak_type::FromNode{}) : weak_type();
        }

        // f(w) for every expired weak pointer not handed out yet, oldest
        // first; returns how many were handed out. f may watch, pop or
        // drain. An exception of f leaves drain(): the weak pointer it was
        // given was handed out, the rest wait.
        template<class F>
            requires std::invocable<F&, const weak_type&>
        size_type drain(F&& f) {
            size_type count = 0;
            while (auto node = _pop()) {
                weak_type w(node, typename weak_type::FromNode{});
                ++count;
                f(w);
            }
            return count;
        }

        // No expired weak pointer waits (one published a moment ago by a
        // cycle still running may not be seen yet)
        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_taken && _list->empty();
        }

        // Every observation dropped, the expired not handed out too: a new
        // container; the old one and its nodes go with the next cycle that
        // finds it unreachable
        void clear() noexcept {
            _list = make_tracked<detail::ExpiryList>();
            _taken = nullptr;
        }

    private:
        // The oldest node not handed out, its link cleared; null when
        // there is none. What was taken from the container and not handed
        // out yet stays under _taken, a tracked pointer of this object,
        // read first; each store of the reader is a tracked word's store
        // with its barrier, so a root scan that reads the words one by one
        // never misses a node between two of them
        tracked_ptr<detail::ExpiryNode> _pop() noexcept {
            if (!_taken) {
                _taken = _list->take();
                if (!_taken) {
                    return {};
                }
            }
            tracked_ptr<detail::ExpiryNode> node = _taken;
            _taken = tracked_ptr<detail::ExpiryNode>((detail::ExpiryNode*)node->link.load());
            node->link.store(nullptr);
            return node;
        }

        tracked_ptr<detail::ExpiryList> _list;
        tracked_ptr<detail::ExpiryNode> _taken;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::expiry_queue<int>) == 16);
    static_assert(alignof(sgcl::expiry_queue<int>) == 8);
}
#endif
// ABI layout end

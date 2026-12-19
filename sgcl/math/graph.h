//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/family.h>

#include <cstddef>
#include <initializer_list>

// A directed graph of named nodes, the order of dependencies: an edge from
// a to b says a comes before b (b depends on a), as Python's graphlib has
// it, add(node, predecessors). What a program orders this way: the
// migrations of a database, the steps of a build, the modules to start,
// the tasks of a DAG.
//
// order() is a topological order (Kahn's algorithm: the nodes with no
// predecessor left, taken in the order they were first named, so the
// result is the same for the same graph); a cycle is a cycle_error that
// names the nodes of one. components() are the strongly connected
// components (Tarjan's algorithm, without recursion), in a topological
// order of the graph they make: a component comes before every one it has
// an edge to. topological_sorter is the incremental form, Python's
// TopologicalSorter after prepare(): ready() hands out the nodes whose
// predecessors are all done, done() marks one finished, and the work goes
// on while active() — the shape of a pool of workers running a DAG.
//
// A graph and a sorter are handles of one word: copies share the state
// and compare == (the same state), clone() copies a graph; an
// atomic<graph> (atomic<topological_sorter>) is the word's atomic. Not synchronized: one thread (or task) at a time
// changes them; a sorter driven by several tasks is behind the program's
// mutex, as graphlib's is.
namespace sgcl::inline v1::math {
    // A cycle the graph has: its nodes in the order of its edges, the last
    // one's edge going back to the first
    struct SGCL_TYPE_VISIBLE cycle_error {
        using families = sgcl::families<sgcl::family::error>;
        vector<string> cycle;

        SGCL_API string message() const;
    };

    class graph;
    class topological_sorter;
}

namespace sgcl::inline v1::math::detail {
    struct GraphState;   // src/math/graph_state.h (the library's alone)

    struct SorterState;   // src/math/graph_state.h (the library's alone)
}

namespace sgcl::inline v1::math {
    class graph {
        friend class topological_sorter;

    public:
        SGCL_API graph();

        // The node, after each of its predecessors (an edge from each of
        // them to it); every name met is a node. A node or an edge named
        // again is not added twice; the node among its own predecessors is
        // an edge to itself, a cycle. The list is read, the names kept.
        // O(the predecessors): past 16 successors a node's edges are found
        // through an index
        SGCL_API void add(const string& node, span<const string> predecessors = {});

        // The same, for a list in braces: g.add("app", {"db", "cache"})
        void add(const string& node, std::initializer_list<string> predecessors) {
            add(node, span<const string>(predecessors.begin(), predecessors.size()));
        }

        SGCL_API bool contains(string_view node) const noexcept;

        SGCL_API size_t size() const noexcept;

        SGCL_API bool empty() const noexcept;

        // The nodes in the order they were first named
        SGCL_API vector<string> nodes() const;

        // The nodes before this one, and after it; none for a node that is not there
        SGCL_API vector<string> predecessors(string_view node) const;

        SGCL_API vector<string> successors(string_view node) const;

        // Every node after all of its predecessors; of the nodes free at
        // once, the one named first goes first. A cycle: its nodes
        SGCL_API expected<vector<string>, cycle_error> order() const;

        // The strongly connected components: sets of nodes each reachable
        // from each, every node in one; a component before the components it
        // has edges to, its nodes in the order they were first named. A graph
        // with no cycle has a component of one node each, in a topological order
        SGCL_API vector<vector<string>> components() const;

        // A graph of the same nodes and edges that changes on its own
        SGCL_API graph clone() const;

        // The same graph: the same state (a copy is the same graph, a
        // clone() another)
        SGCL_INLINE_HOT friend bool operator==(const graph& a, const graph& b) noexcept {
            return a._s == b._s;
        }

    private:
        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT graph(sgcl::detail::FromWord, const tracked_ptr<detail::GraphState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::GraphState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::GraphState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::GraphState> _s;
    };

    class topological_sorter {
    public:
        // The sorter of the graph as it is now (later changes of the graph
        // are not its), Python's prepare(); a cycle: its nodes
        SGCL_API static expected<topological_sorter, cycle_error> of(const graph& g);

        // The nodes ready now and not handed out before: all their
        // predecessors done; each node once, in the order they became
        // ready. Empty when nothing is ready until something is done
        SGCL_API vector<string> ready();

        // The node finished: its successors whose predecessors are all done
        // become ready. A node not handed out by ready(), or done before, is
        // the program's mistake: std::invalid_argument
        SGCL_API void done(string_view node);

        // Whether there is work left: a node not done yet
        SGCL_API bool active() const noexcept;

        // The nodes not done yet
        SGCL_API size_t remaining() const noexcept;

        // The same sorter: the same state (a copy shares it)
        SGCL_INLINE_HOT friend bool operator==(const topological_sorter& a, const topological_sorter& b) noexcept {
            return a._s == b._s;
        }

    private:
        SGCL_API topological_sorter();

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT topological_sorter(sgcl::detail::FromWord, const tracked_ptr<detail::SorterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::SorterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::SorterState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::SorterState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::math::cycle_error) == 24);
    static_assert(alignof(sgcl::math::cycle_error) == 8);
    static_assert(offsetof(sgcl::math::cycle_error, cycle) == 0);
    static_assert(sizeof(sgcl::math::graph) == 8);
    static_assert(alignof(sgcl::math::graph) == 8);
    static_assert(sizeof(sgcl::math::topological_sorter) == 8);
    static_assert(alignof(sgcl::math::topological_sorter) == 8);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end

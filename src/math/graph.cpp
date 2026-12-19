//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/graph.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/math/graph.h>
#include <sgcl/core/detail/text_checks.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <algorithm>
#include <stdexcept>
#include <string>
#include <vector>
#include <src/math/graph_state.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <utility>

namespace sgcl::inline v1::math {
    auto cycle_error::message() const -> string {
        // the names are the program's input: escaped (RULES §4 "Errors")
        std::string s = "math: the graph has a cycle:";
        for (const auto& n : cycle) {
            s += ' ';
            sgcl::detail::append_escaped_controls(s, n.as_string_view());
            s += " ->";
        }
        if (!cycle.empty()) {
            s += ' ';
            sgcl::detail::append_escaped_controls(s, cycle[0].as_string_view());
        }
        return string(s);
    }

    graph::graph()
    : _s(make_tracked<detail::GraphState>()) {
    }

    void graph::add(const string& node, span<const string> predecessors) {
        const uint32_t b = _s->node(node);
        for (const auto& p : predecessors) {
            const uint32_t a = _s->node(p);
            _s->edge(a, b);
        }
    }

    bool graph::contains(string_view node) const noexcept {
        return bool(_s->find(node));
    }

    size_t graph::size() const noexcept {
        return _s->names.size();
    }

    bool graph::empty() const noexcept {
        return _s->names.empty();
    }

    auto graph::nodes() const -> vector<string> {
        return _s->names;
    }

    auto graph::predecessors(string_view node) const -> vector<string> {
        auto i = _s->find(node);
        return i ? _s->names_of(_s->predecessors[*i]) : vector<string>();
    }

    auto graph::successors(string_view node) const -> vector<string> {
        auto i = _s->find(node);
        return i ? _s->names_of(_s->successors[*i]) : vector<string>();
    }

    auto graph::order() const -> expected<vector<string>, cycle_error> {
        const auto& g = *_s;
        const size_t n = g.names.size();
        std::vector<uint32_t> left(n);
        for (size_t i = 0; i < n; ++i) {
            left[i] = uint32_t(g.predecessors[i].size());
        }
        // a min-heap of the free nodes by their number: the first named first
        std::vector<uint32_t> free;
        for (uint32_t i = 0; i < n; ++i) {
            if (!left[i]) {
                free.push_back(i);
            }
        }
        std::make_heap(free.begin(), free.end(), std::greater<>());
        std::vector<uint32_t> out;
        out.reserve(n);
        while (!free.empty()) {
            std::pop_heap(free.begin(), free.end(), std::greater<>());
            const uint32_t v = free.back();
            free.pop_back();
            out.push_back(v);
            for (uint32_t s : g.successors[v]) {
                if (--left[s] == 0) {
                    free.push_back(s);
                    std::push_heap(free.begin(), free.end(), std::greater<>());
                }
            }
        }
        if (out.size() < n) {
            return unexpected<cycle_error>(g.cycle(left));
        }
        return g.names_of(out);
    }

    auto graph::components() const -> vector<vector<string>> {
        const auto& g = *_s;
        const uint32_t n = uint32_t(g.names.size());
        constexpr uint32_t None = UINT32_MAX;
        std::vector<uint32_t> index(n, None), low(n, 0), stack;
        std::vector<bool> on(n, false);
        std::vector<std::vector<uint32_t>> found;   // sinks first, as Tarjan's finds them
        uint32_t next = 0;
        struct Frame {
            uint32_t v;
            uint32_t edge;
        };
        std::vector<Frame> call;
        for (uint32_t root = 0; root < n; ++root) {
            if (index[root] != None) {
                continue;
            }
            call.push_back({root, 0});
            index[root] = low[root] = next++;
            stack.push_back(root);
            on[root] = true;
            while (!call.empty()) {
                Frame& f = call.back();
                const auto& succ = g.successors[f.v];
                if (f.edge < succ.size()) {
                    const uint32_t w = succ[f.edge++];
                    if (index[w] == None) {
                        index[w] = low[w] = next++;
                        stack.push_back(w);
                        on[w] = true;
                        call.push_back({w, 0});
                    } else if (on[w]) {
                        low[f.v] = std::min(low[f.v], index[w]);
                    }
                    continue;
                }
                const uint32_t v = f.v;
                call.pop_back();
                if (!call.empty()) {
                    low[call.back().v] = std::min(low[call.back().v], low[v]);
                }
                if (low[v] == index[v]) {
                    std::vector<uint32_t> c;
                    uint32_t w;
                    do {
                        w = stack.back();
                        stack.pop_back();
                        on[w] = false;
                        c.push_back(w);
                    } while (w != v);
                    std::sort(c.begin(), c.end());
                    found.push_back(std::move(c));
                }
            }
        }
        vector<vector<string>> out;
        out.reserve(found.size());
        for (size_t i = found.size(); i-- > 0;) {
            out.push_back(g.names_of(found[i]));
        }
        return out;
    }

    graph graph::clone() const {
        graph c;
        c._s->index = _s->index;
        c._s->names = _s->names;
        c._s->successors = _s->successors;
        c._s->predecessors = _s->predecessors;
        c._s->wide = _s->wide;
        c._s->wide_count = _s->wide_count;
        return c;
    }

    expected<topological_sorter, cycle_error> topological_sorter::of(const graph& g) {
        auto order = g.order();   // the cycle, if there is one, found as order() finds it
        if (!order) {
            return unexpected<cycle_error>(order.error());
        }
        topological_sorter t;
        auto& s = *t._s;
        s.graph = g.clone()._s;
        const auto& gs = *s.graph;
        const size_t n = gs.names.size();
        s.waiting.resize(n);
        s.state.assign(n, 0);
        for (uint32_t i = 0; i < n; ++i) {
            s.waiting[i] = uint32_t(gs.predecessors[i].size());
            if (!s.waiting[i]) {
                s.state[i] = 1;
                s.ready.push_back(i);
            }
        }
        return t;
    }

    auto topological_sorter::ready() -> vector<string> {
        auto& s = *_s;
        for (uint32_t i : s.ready) {
            s.state[i] = 2;
        }
        auto out = s.graph->names_of(s.ready);
        sgcl::detail::clear_buffer(s.ready);
        return out;
    }

    void topological_sorter::done(string_view node) {
        auto& s = *_s;
        auto i = s.graph->find(node);
        if (!i || s.state[*i] != 2) {
            throw std::invalid_argument("sgcl::math::topological_sorter::done: " + sgcl::detail::escape_controls(node) +
                                        (i ? " was not handed out by ready(), or is done already" : " is not a node of the graph"));
        }
        s.state[*i] = 3;
        ++s.done;
        for (uint32_t w : s.graph->successors[*i]) {
            if (--s.waiting[w] == 0) {
                s.state[w] = 1;
                s.ready.push_back(w);
            }
        }
        if (s.done == s.state.size()) {
            sgcl::detail::CountedVector<uint32_t>().swap(s.ready);   // the work ended: nothing more becomes ready
        }
    }

    bool topological_sorter::active() const noexcept {
        return _s->done < _s->state.size();
    }

    size_t topological_sorter::remaining() const noexcept {
        return _s->state.size() - _s->done;
    }

    topological_sorter::topological_sorter()
    : _s(make_tracked<detail::SorterState>()) {
    }
}

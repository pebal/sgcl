//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/math/graph.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/graph.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/map.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math::detail {
    struct GraphState {
        map<string, uint32_t> index;
        vector<string> names;
        // the edges in managed memory, as the state that holds them (DESIGN 886)
        vector<vector<uint32_t>> successors;
        vector<vector<uint32_t>> predecessors;

        uint32_t node(const string& name) {
            auto it = index.find(name);
            if (it != index.end()) {
                return it->second;
            }
            const uint32_t i = uint32_t(names.size());
            index.emplace(name, i);
            names.push_back(name);
            successors.emplace_back();
            predecessors.emplace_back();
            return i;
        }

        optional<uint32_t> find(string_view name) const noexcept {
            auto it = index.find(name);
            if (it == index.end()) {
                return nullopt;
            }
            return it->second;
        }

        // The edges (a << 32 | b) of the nodes with more than WideAfter
        // successors: past that a node's edge named again is found here, not
        // by a scan of its successors, so a node with k successors costs
        // O(k) and not O(k²) (DESIGN 1015). Open addressing over a managed
        // array of the keys (Empty in a free slot, at most half full,
        // doubled), the slot from the keyed hash, as the edges are the
        // input's: sgcl::set made a node per edge, 10 % on an add of four
        // predecessors (bench_math gadd 185 -> 204 ns) and twice the memory
        // of a hub (ghub)
        static constexpr size_t WideAfter = 16;
        static constexpr uint64_t Empty = ~uint64_t(0);   // no edge: a and b below 2^32 - 1
        vector<uint64_t> wide;
        size_t wide_count = 0;
        // The steps edge() took: the successors it compared and the
        // lookups of the index (the tests count the work by it)
        uint64_t steps = 0;

        // An edge from a to b, once; the successors keep their order. The
        // scan of a short list inline, the index's work out of line
        void edge(uint32_t a, uint32_t b) {
            auto& s = successors[a];
            if (s.size() > WideAfter) {
                ++steps;
                if (!wide_insert(uint64_t(a) << 32 | b)) {
                    return;
                }
            } else {
                steps += s.size();
                if (std::find(s.begin(), s.end(), b) != s.end()) {
                    return;
                }
                if (s.size() == WideAfter) {
                    for (uint32_t c : s) {
                        wide_insert(uint64_t(a) << 32 | c);
                    }
                    wide_insert(uint64_t(a) << 32 | b);
                }
            }
            s.push_back(b);
            predecessors[b].push_back(a);
        }

        // Whether the key is new; put into the index if so
        SGCL_NOINLINE bool wide_insert(uint64_t key) {
            if ((wide_count + 1) * 2 > wide.size()) {
                vector<uint64_t> old = std::move(wide);
                wide = vector<uint64_t>(std::max<size_t>(64, old.size() * 2), Empty);
                for (uint64_t k : old) {
                    if (k != Empty) {
                        wide[slot_of(k)] = k;
                    }
                }
            }
            const size_t i = slot_of(key);
            if (wide[i] == key) {
                return false;
            }
            wide[i] = key;
            ++wide_count;
            return true;
        }

        // The slot of the key, or the free one where it would go
        size_t slot_of(uint64_t key) const noexcept {
            const size_t mask = wide.size() - 1;
            size_t i = sgcl::detail::KeyedHash{}(key) & mask;
            while (wide[i] != Empty && wide[i] != key) {
                i = (i + 1) & mask;
            }
            return i;
        }

        vector<string> names_of(span<const uint32_t> v) const {
            vector<string> out;
            out.reserve(v.size());
            for (uint32_t i : v) {
                out.push_back(names[i]);
            }
            return out;
        }

        // A cycle among the nodes whose count of predecessors left is not
        // 0 (each has a predecessor among them): walked back from one of
        // them until a node comes again
        cycle_error cycle(const std::vector<uint32_t>& left) const {
            const size_t n = names.size();
            uint32_t at = 0;
            while (left[at] == 0) {
                ++at;
            }
            std::vector<uint32_t> seen(n, UINT32_MAX);
            std::vector<uint32_t> path;
            while (seen[at] == UINT32_MAX) {
                seen[at] = uint32_t(path.size());
                path.push_back(at);
                for (uint32_t p : predecessors[at]) {
                    if (left[p]) {
                        at = p;
                        break;
                    }
                }
            }
            // path from seen[at] on is the cycle, walked backwards
            std::vector<uint32_t> c(path.begin() + std::ptrdiff_t(seen[at]), path.end());
            std::reverse(c.begin(), c.end());
            cycle_error e;
            e.cycle = names_of(c);
            return e;
        }
    };
}
namespace sgcl::inline v1::math::detail {
    struct SorterState {
        tracked_ptr<GraphState> graph;
        vector<uint32_t> waiting;           // predecessors not done, a node
        vector<uint8_t> state;              // 0 waiting, 1 ready (not handed out), 2 handed out, 3 done
        // ready, not handed out, in order: grows as done() frees nodes and is
        // emptied by ready(), its room given back past BufferKeep (64 KiB)
        // there and whole once every node is done; counted plain memory
        // (RULES 3.6 e), the sorter's own working list, so that a sorter let
        // go of mid-work is counted by the collector's trigger
        // (Math_Graph.ASorterLetGoOfMidWorkIsCounted; DESIGN 1419)
        sgcl::detail::CountedVector<uint32_t> ready;
        size_t done = 0;
    };
}

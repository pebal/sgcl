//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/hash/consistent.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/hash/consistent.h>
#include <sgcl/core/map.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/detail/xxh3.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace sgcl::inline v1::hash::detail {
    SGCL_INLINE_HOT uint64_t key_hash(string_view key) noexcept {
        return xxh3_64(reinterpret_cast<const unsigned char*>(key.data()), key.size(), 0);
    }

    // A node's name hashed with a seed: its identity in the scores and on the ring
    SGCL_INLINE_HOT uint64_t node_hash(string_view node, uint64_t seed) noexcept {
        return xxh3_64(reinterpret_cast<const unsigned char*>(node.data()), node.size(), seed);
    }

    // The two hashes mixed into one well spread word (the finalizer of
    // SplitMix64 over their XOR): a key's score with a node
    SGCL_INLINE_HOT uint64_t mix(uint64_t a, uint64_t b) noexcept {
        uint64_t z = a ^ (b + 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }

    struct RendezvousNode {
        string name;
        double weight = 1.0;
        uint64_t id = 0;   // node_hash(name, 0)
    };

    struct RingNode {
        string name;
        unsigned weight = 1;
    };

    struct RingPoint {
        uint64_t point;
        uint32_t node;   // an index into nodes
    };

    // The most points a ring holds, replicas times the sum of the weights:
    // 16 777 216 (256 MB of points), far past ketama's 160 a node for
    // hundreds of nodes, and a refusal for a weight that would ask for
    // billions (or wrap the product) instead of the end of the program in
    // the layout
    inline constexpr uint64_t RingMaxPoints = uint64_t(1) << 24;

    // -w / ln u, u the mixed hash taken into (0, 1): the weighted score
    SGCL_INLINE_HOT double rendezvous_score(uint64_t key, const RendezvousNode& n) noexcept {
        const double u = (double(mix(key, n.id) >> 11) + 0.5) * 0x1.0p-53;
        return -n.weight / std::log(u);
    }
}

namespace sgcl::inline v1::hash::detail {
    struct RendezvousState {
        vector<RendezvousNode> nodes;      // in the order they were added
        map<string, uint32_t> index;       // a node's place in nodes, by its name (DESIGN 1015)
        uint64_t steps = 0;                // the names looked up and the places renumbered: the tests count the work by it

        // A node's place in nodes, nothing when it is not there
        optional<uint32_t> find(string_view name) noexcept {
            ++steps;
            auto it = index.find(name);
            return it == index.end() ? nullopt : optional<uint32_t>(it->second);
        }

        // Node i gone: the places of the ones after it one lower
        void erase(uint32_t i) noexcept {
            index.erase(nodes[i].name);
            nodes.erase(nodes.begin() + std::ptrdiff_t(i));
            for (uint32_t j = i; j < nodes.size(); ++j) {
                index.find(nodes[j].name)->second = j;
                ++steps;
            }
        }
    };
}
namespace sgcl::inline v1::hash::detail {
    struct RingState {
        size_t replicas = 160;
        vector<RingNode> nodes;          // in the order they were added: a point names its node by the place here
        vector<RingPoint> points;        // sorted by point (then node: equal points are rare and break the same way); managed, as the state (DESIGN 886)
        map<string, uint32_t> index;     // a node's place in nodes, by its name (DESIGN 1015)
        uint64_t units = 0;              // the sum of the weights: the ring holds replicas × units points
        uint64_t hashes = 0;             // the points hashed: the tests count the work by it

        // A node's place in nodes, nothing when it is not there
        optional<uint32_t> find(string_view name) const noexcept {
            auto it = index.find(name);
            return it == index.end() ? nullopt : optional<uint32_t>(it->second);
        }

        static bool before(const RingPoint& a, const RingPoint& b) noexcept {
            return a.point != b.point ? a.point < b.point : a.node < b.node;
        }

        // The points of node i (replicas × its weight, node_hash(name, r)
        // for r from 1) merged into the sorted points: O(points + its points
        // · log), only its own hashed, the array the one every node's
        // points sorted together gives (DESIGN 1015)
        void add_points(uint32_t i) {
            const size_t k = replicas * nodes[i].weight;
            std::vector<RingPoint> fresh(k);   // plain, freed before the return
            for (size_t r = 0; r < k; ++r) {
                fresh[r] = {node_hash(nodes[i].name, r + 1), i};
            }
            hashes += k;
            std::sort(fresh.begin(), fresh.end(), before);
            size_t old = points.size();
            points.resize(old + k);
            RingPoint* p = points.data();
            size_t out = old + k;
            size_t a = old;
            size_t b = k;
            while (b > 0) {
                if (a > 0 && before(fresh[b - 1], p[a - 1])) {
                    p[--out] = p[--a];
                } else {
                    p[--out] = fresh[--b];
                }
            }
        }

        // The points of node i dropped in one pass; with `renumber` the
        // nodes after it are one place lower (it leaves nodes): the order
        // of what stays is unchanged
        void drop_points(uint32_t i, bool renumber) noexcept {
            RingPoint* p = points.data();
            size_t kept = 0;
            for (size_t j = 0; j < points.size(); ++j) {
                RingPoint q = p[j];
                if (q.node == i) {
                    continue;
                }
                if (renumber && q.node > i) {
                    --q.node;
                }
                p[kept++] = q;
            }
            points.resize(kept);
        }
    };
}

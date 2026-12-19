//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the module review of math, time and hash found in hash (DESIGN 1015):
// ring::add hashed and sorted every point of the ring per call, and ring and
// rendezvous found a node by a scan of the names (D2: 2 000 nodes of a ring
// took 18.6 s to add one by one). Now an index of the names, and a ring
// merges only the new node's points into its sorted array; the points, and
// so every answer, are those of the old layout from scratch, which the test
// keeps as its oracle. ring and rendezvous compare == by their state (D7).
#include <tests/hash/common.h>

#include <sgcl/core/atomic.h>
#include <src/hash/consistent_state.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {
    using namespace hash_test;
    using sgcl::string;

    string node_name(size_t i) {
        return string("node-" + std::to_string(i));
    }

    // The old code's layout of the ring, from its nodes alone: every node's
    // replicas × weight points hashed, then all of them sorted by (point,
    // node)
    std::vector<hash::detail::RingPoint> rebuilt(const hash::detail::RingState& s) {
        std::vector<hash::detail::RingPoint> points;
        for (uint32_t i = 0; i < s.nodes.size(); ++i) {
            const size_t k = s.replicas * s.nodes[i].weight;
            for (size_t r = 0; r < k; ++r) {
                points.push_back({hash::detail::node_hash(s.nodes[i].name, r + 1), i});
            }
        }
        std::sort(points.begin(), points.end(), [](const auto& a, const auto& b) {
            return a.point != b.point ? a.point < b.point : a.node < b.node;
        });
        return points;
    }

    bool same_points(const hash::detail::RingState& s) {
        auto want = rebuilt(s);
        if (want.size() != s.points.size()) {
            return false;
        }
        for (size_t i = 0; i < want.size(); ++i) {
            if (want[i].point != s.points[i].point || want[i].node != s.points[i].node) {
                return false;
            }
        }
        return true;
    }

    uint64_t ring_hashes(size_t n) {
        hash::ring r;
        for (size_t i = 0; i < n; ++i) {
            r.add(node_name(i));
        }
        for (size_t i = 0; i < n; ++i) {
            r.add(node_name(i));   // named again, the same weight: nothing to do
        }
        return sgcl::detail::HandleWord::word(r)->hashes;
    }

    uint64_t rendezvous_steps(size_t n) {
        hash::rendezvous r;
        for (size_t i = 0; i < n; ++i) {
            r.add(node_name(i));
        }
        for (size_t i = 0; i < n; ++i) {
            r.add(node_name(i), 2.0);   // named again: found by the index
        }
        for (size_t i = 0; i < n / 2; ++i) {
            r.remove(node_name(n - 1 - i));   // the last each time: no place after it to renumber
        }
        return sgcl::detail::HandleWord::word(r)->steps;
    }
}

TEST(HashModuleReview_Tests, ARingHashesOnlyTheNewNodesPoints) {
    const uint64_t n = ring_hashes(100), n4 = ring_hashes(400);
    // the old code hashed the whole ring per add: 160·n(n+1)/2 points
    // (808 000 at n = 100, 12 832 000 at 4n)
    EXPECT_EQ(n, 160u * 100u);
    EXPECT_EQ(n4, 160u * 400u);
}

TEST(HashModuleReview_Tests, ARendezvousFindsANodeByItsName) {
    const uint64_t n = rendezvous_steps(1000), n4 = rendezvous_steps(4000);
    // the old code scanned the names: about n²/2 comparisons per pass
    EXPECT_LE(double(n4) / double(n), 4.5) << n << " " << n4;
    EXPECT_LE(n4, 3u * 4000u);
}

TEST(HashModuleReview_Tests, ThePointsAreTheOldLayouts) {
    std::mt19937_64 rng(5);
    for (size_t replicas : {size_t(1), size_t(3), size_t(160)}) {
        hash::ring r(replicas);
        auto& s = *sgcl::detail::HandleWord::word(r);
        for (int step = 0; step < 400; ++step) {
            const size_t which = rng() % 40;
            const int op = int(rng() % 4);
            if (op == 0 && !r.empty()) {
                r.remove(node_name(which));
            } else {
                r.add(node_name(which), unsigned(1 + rng() % 3));
            }
            ASSERT_TRUE(same_points(s)) << replicas << " " << step;
            uint64_t units = 0;
            for (const auto& [name, weight] : r.nodes()) {
                units += weight;
            }
            ASSERT_EQ(s.units, units);
            ASSERT_EQ(s.index.size(), s.nodes.size());
            for (uint32_t i = 0; i < s.nodes.size(); ++i) {
                ASSERT_EQ(s.index.find(s.nodes[i].name)->second, i);
            }
        }
        // a clone answers as the ring, and adds as one
        hash::ring c = r.clone();
        for (int k = 0; k < 200; ++k) {
            const std::string key = "key-" + std::to_string(k);
            EXPECT_EQ(c.pick(key), r.pick(key));
            EXPECT_EQ(c.pick(key, 3), r.pick(key, 3));
        }
        c.add(node_name(1000));
        EXPECT_TRUE(same_points(*sgcl::detail::HandleWord::word(c)));
        EXPECT_EQ(c.size(), r.size() + 1);
    }
}

TEST(HashModuleReview_Tests, ARendezvousKeepsItsOrderAndIndex) {
    std::mt19937_64 rng(9);
    hash::rendezvous r;
    std::vector<std::pair<std::string, double>> model;   // the old code's list: in the order added, a weight replaced in place
    for (int step = 0; step < 2000; ++step) {
        const std::string name = "n" + std::to_string(rng() % 60);
        auto at = std::find_if(model.begin(), model.end(), [&](const auto& e) { return e.first == name; });
        if (rng() % 3 == 0) {
            EXPECT_EQ(r.remove(name), at != model.end());
            if (at != model.end()) {
                model.erase(at);
            }
        } else {
            const double w = double(1 + rng() % 5);
            r.add(string(name), w);
            if (at != model.end()) {
                at->second = w;
            } else {
                model.push_back({name, w});
            }
        }
        auto nodes = r.nodes();
        ASSERT_EQ(nodes.size(), model.size());
        for (size_t i = 0; i < nodes.size(); ++i) {
            ASSERT_EQ(std::string(nodes[i].first.as_string_view()), model[i].first);
            ASSERT_EQ(nodes[i].second, model[i].second);
        }
    }
    // a clone has the index too: a name it holds takes the new weight
    const bool held = std::any_of(model.begin(), model.end(), [](const auto& e) { return e.first == "n0"; });
    auto c = r.clone();
    c.add(string("n0"), 9.0);
    EXPECT_EQ(c.size(), r.size() + (held ? 0 : 1));
}

// The memory of a ring and of a rendezvous per node (DESIGN 1015 added the
// index of the names): a rendezvous keeps the node (its name, its weight)
// and its entry in the index; a ring the same and replicas × weight points
// of 16 B (160 at the default: 2560 B), the array doubled as it grows and
// the node's own points sorted apart while they are merged; managed memory
// is counted in Debug builds, so these run there
namespace {
    sgcl::vector<string> nodes_of(size_t n) {
        sgcl::vector<string> out;
        for (size_t i = 0; i < n; ++i) {
            out.push_back(node_name(i));
        }
        return out;
    }
}

TEST(HashModuleReviewMemory, ARendezvousCostsItsNodes) {
    auto build = [](const sgcl::vector<string>& names) {
        hash::rendezvous r;
        for (const auto& n : names) {
            r.add(n);
        }
        return r.size();
    };
    // measured 124 B a node (Debug, n = 1024 and 4n): the node's name and
    // weight in a doubled array, the name's text, its entry in the index;
    // the bound a third above it
    EXPECT_MEMORY_LINEAR(nodes_of, build, memory_linearity::Options{.n = 1024, .factor = 4, .peak_per_unit = 160, .allocated_per_unit = 160});
}

TEST(HashModuleReviewMemory, ARingCostsItsPoints) {
    auto build = [](const sgcl::vector<string>& names) {
        hash::ring r;
        for (const auto& n : names) {
            r.add(n);
        }
        return r.size();
    };
    // the points, 2560 B a node, in an array doubled (x2) whose large blocks
    // the managed heap gives pages of their own (up to x2, as linalg's
    // memory tests found): 10240 B; allocated, the doublings' sum (twice
    // the last) and the node's own sorted points: 12800 B. Measured (Debug,
    // n = 64 and 4n) 8309 B peak and 10869 B allocated a node
    EXPECT_MEMORY_LINEAR(nodes_of, build, memory_linearity::Options{.n = 64, .factor = 4, .peak_per_unit = 10240, .allocated_per_unit = 12800});
}

// D7: == by the state; the protocol kept
static_assert(sgcl::req::handle<hash::ring>);
static_assert(sgcl::req::handle<hash::rendezvous>);

TEST(HashModuleReview_Tests, RingAndRendezvousCompareByTheirState) {
    hash::ring a;
    a.add(string("x"));
    hash::ring b = a;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a.clone() == a);
    EXPECT_FALSE(hash::ring() == hash::ring());
    sgcl::atomic<hash::ring> at(a);
    EXPECT_TRUE(at.load() == a);
    hash::rendezvous r;
    hash::rendezvous q = r;
    EXPECT_TRUE(q == r);
    EXPECT_FALSE(r.clone() == r);
    hash::rendezvous moved = std::move(q);   // a move copies the word
    EXPECT_TRUE(moved == r && q == r);
}

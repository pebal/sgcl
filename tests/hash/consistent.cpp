//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Consistent hashing: jump against the paper's algorithm written in Go
// (tools/jump_oracle.go) and its two properties (balance: every bucket
// about 1/n of the keys; monotonicity: n to n + 1 moves keys only to the new
// bucket, about 1/(n + 1) of them); the ring and rendezvous for the same
// properties (balance by weight, a node's going or coming moving only its
// keys), pick(key, n) (distinct, the first the one pick(key) gives, all the
// nodes when there are fewer), the empty set, the arguments refused, copies
// and clones.
#include <tests/hash/common.h>
#include <tests/hash/jump_vectors.h>
#include <tests/common/plain_per_object.h>

#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>

namespace {
    using namespace hash_test;
    using sgcl::string;

    string key(int i) {
        return string("key:" + std::to_string(i));
    }

    template<class R>
    std::map<std::string, int> shares(const R& r, int keys) {
        std::map<std::string, int> out;
        for (int i = 0; i < keys; ++i) {
            ++out[std::string(r.pick(key(i))->as_string_view())];
        }
        return out;
    }
}

TEST(Hash_Jump, GoVectors) {
    for (const auto& r : jump_vectors::rows) {
        EXPECT_EQ(hash::jump(r.key, r.buckets), r.bucket) << r.key << " " << r.buckets;
    }
    static_assert(hash::jump(12345, 1) == 0);
    EXPECT_EQ(hash::jump(42, 0), 0u);
}

TEST(Hash_Jump, BalanceAndMonotonicity) {
    constexpr int keys = 100000;
    for (uint32_t n : {2u, 10u, 37u, 100u}) {
        std::vector<int> count(n + 1, 0);
        int moved = 0;
        for (uint64_t k = 0; k < uint64_t(keys); ++k) {
            const uint64_t h = hash::xxh3_64::of(sgcl::span<const byte>(reinterpret_cast<const byte*>(&k), 8));
            const uint32_t a = hash::jump(h, n), b = hash::jump(h, n + 1);
            ASSERT_LT(a, n);
            ASSERT_LT(b, n + 1);
            ++count[a];
            if (a != b) {
                ++moved;
                ASSERT_EQ(b, n) << "a key moved to an old bucket";
            }
        }
        for (uint32_t i = 0; i < n; ++i) {
            EXPECT_NEAR(double(count[i]) / keys, 1.0 / n, 0.15 / n) << n << " " << i;
        }
        EXPECT_NEAR(double(moved) / keys, 1.0 / (n + 1), 0.2 / (n + 1)) << n;
    }
    // the text form is the 64-bit form of the key's XXH3-64
    EXPECT_EQ(hash::jump(string("user:42"), 1000), hash::jump(hash::xxh3_64::of("user:42"), 1000));
}

// The two node sets, the same tests
template<class R>
void balance_and_movement(R make()) {
    R r = make();
    std::vector<std::string> nodes = {"n0", "n1", "n2", "n3", "n4", "n5", "n6", "n7"};
    for (const auto& n : nodes) {
        r.add(string(n));
    }
    constexpr int keys = 40000;
    auto before = shares(r, keys);
    for (const auto& n : nodes) {
        EXPECT_NEAR(double(before[n]) / keys, 1.0 / 8, 0.25 / 8) << n;
    }
    std::vector<std::string> at(keys);
    for (int i = 0; i < keys; ++i) {
        at[size_t(i)] = std::string(r.pick(key(i))->as_string_view());
    }
    // one leaves: only its keys move
    EXPECT_TRUE(r.remove(string("n3")));
    EXPECT_FALSE(r.remove(string("n3")));
    int moved = 0;
    for (int i = 0; i < keys; ++i) {
        std::string now(r.pick(key(i))->as_string_view());
        ASSERT_NE(now, "n3");
        if (now != at[size_t(i)]) {
            ASSERT_EQ(at[size_t(i)], "n3") << "a key of another node moved";
            ++moved;
        }
    }
    EXPECT_EQ(moved, before["n3"]);
    // it comes back: the same keys go back to it, and only they move
    r.add(string("n3"));
    for (int i = 0; i < keys; ++i) {
        ASSERT_EQ(std::string(r.pick(key(i))->as_string_view()), at[size_t(i)]);
    }
    // a new one: keys move only to it
    r.add(string("n8"));
    for (int i = 0; i < keys; ++i) {
        std::string now(r.pick(key(i))->as_string_view());
        if (now != at[size_t(i)]) {
            ASSERT_EQ(now, "n8");
        }
    }
}

template<class R>
void picks_of_n(R r) {
    EXPECT_FALSE(r.pick(string("k")).has_value());
    EXPECT_TRUE(r.pick(string("k"), 3).empty());
    EXPECT_TRUE(r.empty());
    for (auto n : {"a", "b", "c", "d", "e"}) {
        r.add(string(n));
    }
    EXPECT_EQ(r.size(), 5u);
    for (int i = 0; i < 1000; ++i) {
        auto three = r.pick(key(i), 3);
        ASSERT_EQ(three.size(), 3u);
        EXPECT_EQ(three[0], *r.pick(key(i)));
        std::set<std::string> distinct;
        for (auto& s : three) {
            distinct.insert(std::string(s.as_string_view()));
        }
        EXPECT_EQ(distinct.size(), 3u);
        // a prefix of the longer list
        auto five = r.pick(key(i), 5);
        for (size_t j = 0; j < 3; ++j) {
            EXPECT_EQ(five[j], three[j]);
        }
    }
    EXPECT_EQ(r.pick(string("k"), 50).size(), 5u);
    EXPECT_EQ(r.pick(string("k"), 0).size(), 0u);
    // copies share, clones copy
    auto shared = r;
    auto own = r.clone();
    r.add(string("f"));
    EXPECT_EQ(shared.size(), 6u);
    EXPECT_EQ(own.size(), 5u);
    auto list = own.nodes();
    ASSERT_EQ(list.size(), 5u);
    EXPECT_EQ(list[0].first, string("a"));
    EXPECT_EQ(list[4].first, string("e"));
}

TEST(Hash_Ring, BalanceAndMovement) {
    balance_and_movement<hash::ring>([] { return hash::ring(); });
}

TEST(Hash_Rendezvous, BalanceAndMovement) {
    balance_and_movement<hash::rendezvous>([] { return hash::rendezvous(); });
}

TEST(Hash_Ring, PicksOfN) {
    picks_of_n(hash::ring());
}

TEST(Hash_Rendezvous, PicksOfN) {
    picks_of_n(hash::rendezvous());
}

TEST(Hash_Ring, WeightsAndReplicas) {
    hash::ring r(100);
    EXPECT_EQ(r.replicas(), 100u);
    r.add(string("small"), 1);
    r.add(string("large"), 3);
    auto s = shares(r, 40000);
    EXPECT_NEAR(double(s["large"]) / 40000, 0.75, 0.06);
    r.add(string("small"), 3);   // a new weight
    s = shares(r, 40000);
    EXPECT_NEAR(double(s["small"]) / 40000, 0.5, 0.06);
    auto nodes = r.nodes();
    ASSERT_EQ(nodes.size(), 2u);
    EXPECT_EQ(nodes[0].second, 3u);
    EXPECT_THROW(hash::ring(0), std::invalid_argument);
    EXPECT_THROW(r.add(string("x"), 0), std::invalid_argument);
    // the same nodes, the same ring, in any order of adding
    hash::ring a, b;
    for (auto n : {"x", "y", "z"}) {
        a.add(string(n));
    }
    for (auto n : {"z", "x", "y"}) {
        b.add(string(n));
    }
    for (int i = 0; i < 2000; ++i) {
        EXPECT_EQ(*a.pick(key(i)), *b.pick(key(i)));
    }
}

TEST(Hash_Rendezvous, WeightsAndArguments) {
    hash::rendezvous r;
    r.add(string("a"), 1);
    r.add(string("b"), 2);
    r.add(string("c"), 3);
    auto s = shares(r, 60000);
    EXPECT_NEAR(double(s["a"]) / 60000, 1.0 / 6, 0.02);
    EXPECT_NEAR(double(s["b"]) / 60000, 2.0 / 6, 0.02);
    EXPECT_NEAR(double(s["c"]) / 60000, 3.0 / 6, 0.02);
    r.add(string("a"), 0.5);
    EXPECT_EQ(r.nodes()[0].second, 0.5);
    EXPECT_THROW(r.add(string("x"), 0), std::invalid_argument);
    EXPECT_THROW(r.add(string("x"), -1), std::invalid_argument);
    EXPECT_THROW(r.add(string("x"), std::numeric_limits<double>::infinity()), std::invalid_argument);
    EXPECT_THROW(r.add(string("x"), std::nan("")), std::invalid_argument);
    EXPECT_EQ(r.size(), 3u);
    // the same nodes, the same picks, in any order of adding
    hash::rendezvous a, b;
    for (auto n : {"x", "y", "z"}) {
        a.add(string(n));
    }
    for (auto n : {"z", "x", "y"}) {
        b.add(string(n));
    }
    for (int i = 0; i < 2000; ++i) {
        EXPECT_EQ(*a.pick(key(i)), *b.pick(key(i)));
    }
}

// math-hash 9 (audit 2026-10): replicas times a weight had no bound, so
// add("a", 4000000000) asked the noexcept layout for 6.4·10^11 points and
// ended the program. The ring now holds at most 2^24 points and refuses
// more before anything changes.
TEST(Hash_Ring, PointsPastTheLimitRefused) {
    hash::ring r;
    EXPECT_THROW(r.add(string("a"), 4'000'000'000u), std::invalid_argument);
    EXPECT_TRUE(r.empty());
    EXPECT_FALSE(r.pick(string("k")).has_value());
    // a node that is there keeps its weight when its new one is refused
    r.add(string("a"), 2);
    EXPECT_THROW(r.add(string("a"), 4'000'000'000u), std::invalid_argument);
    EXPECT_THROW(r.add(string("b"), 104'857u), std::invalid_argument);   // 160·(2 + 104857) > 2^24
    auto nodes = r.nodes();
    ASSERT_EQ(nodes.size(), 1u);
    EXPECT_EQ(nodes[0].second, 2u);
    EXPECT_EQ(*r.pick(string("k")), string("a"));
    // a product far past the limit, at the most replicas
    hash::ring wide(size_t(1) << 24);
    EXPECT_THROW(wide.add(string("x"), 2), std::invalid_argument);
    EXPECT_THROW(wide.add(string("x"), UINT32_MAX), std::invalid_argument);
    EXPECT_TRUE(wide.empty());
    // replicas past the limit cannot hold one node of weight 1
    EXPECT_THROW(hash::ring((size_t(1) << 24) + 1), std::invalid_argument);
    EXPECT_THROW(hash::ring(SIZE_MAX), std::invalid_argument);
    EXPECT_EQ(hash::ring(size_t(1) << 24).replicas(), size_t(1) << 24);
}

// A ring keeps its points in managed memory (DESIGN 886): the plain memory
// a ring keeps, held, of 10 nodes of 160 points each (on the base,
// ef05910dd, its 1600 points of 16 B in a std::vector, 25.6 KB)
TEST(RingMemory, ARingKeepsItsPointsInManagedMemory) {
    EXPECT_LT(plain_bytes_per_object("ring of 10 nodes", 50, [](size_t i) {
        sgcl::hash::ring r;
        for (size_t k = 0; k < 10; ++k) {
            r.add(sgcl::string(std::string_view("node" + std::to_string(k + i))));
        }
        return r;
    }), 512.0);
}

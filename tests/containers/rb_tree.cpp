//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The red-black tree under the sorted containers (sgcl/core/detail/rb_tree.h,
// src/core/detail/rb_tree.cpp): every case of the repair after an insertion
// and after an erase, with the shapes derived by hand from the textbook
// algorithm (Cormen et al., "Introduction to Algorithms", ch. 13); the
// invariants after every operation of every insertion order of small trees
// and of long random sequences; the in-order steps at the header.
#include <tests/types.h>

#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_multiset.h>
#include <sgcl/core/sorted_set.h>

#include <algorithm>
#include <numeric>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {
    // The keys in order, walked forward and backward; both must give the
    // same sequence
    template<class S>
    std::vector<int> forward(const S& s) {
        return std::vector<int>(s.begin(), s.end());
    }

    template<class S>
    std::vector<int> backward(const S& s) {
        std::vector<int> out;
        for (auto it = s.end(); it != s.begin();) {
            --it;
            out.push_back(*it);
        }
        std::reverse(out.begin(), out.end());
        return out;
    }
}

// Ascending insertions: the outer case (one rotation at the grandparent)
// and the red uncle (recolouring), each shape derived by hand
TEST(RbTree_Test, InsertAscendingShapes) {
    sgcl::sorted_set<int> s;
    const char* expected[] = {
        "1B",
        "1B(.,2R)",
        "2B(1R,3R)",                        // right-right: rotation at 1
        "2B(1B,3B(.,4R))",                  // red uncle 1: recoloured, the root stays black
        "2B(1B,4B(3R,5R))",                 // right-right: rotation at 3
        "2B(1B,4R(3B,5B(.,6R)))",           // red uncle 3: 4 red, its parent black
    };
    for (int k = 1; k <= 6; ++k) {
        s.insert(k);
        EXPECT_EQ(tree_shape(s), expected[k - 1]) << "after inserting " << k;
        ASSERT_TRUE(tree_is_valid(s));
    }
}

// The mirror image: left-left rotations and recolouring on the left side
TEST(RbTree_Test, InsertDescendingShapes) {
    sgcl::sorted_set<int> s;
    const char* expected[] = {
        "6B",
        "6B(5R,.)",
        "5B(4R,6R)",
        "5B(4B(3R,.),6B)",
        "5B(3B(2R,4R),6B)",
        "5B(3R(2B(1R,.),4B),6B)",
    };
    for (int k = 6; k >= 1; --k) {
        s.insert(k);
        EXPECT_EQ(tree_shape(s), expected[6 - k]) << "after inserting " << k;
        ASSERT_TRUE(tree_is_valid(s));
    }
}

// The inner cases: the new node is first rotated to the outside, on either
// side
TEST(RbTree_Test, InsertInnerGrandchild) {
    sgcl::sorted_set<int> a;
    for (int k : {3, 1, 2}) {   // left-right
        a.insert(k);
    }
    EXPECT_EQ(tree_shape(a), "2B(1R,3R)");
    EXPECT_TRUE(tree_is_valid(a));

    sgcl::sorted_set<int> b;
    for (int k : {1, 3, 2}) {   // right-left
        b.insert(k);
    }
    EXPECT_EQ(tree_shape(b), "2B(1R,3R)");
    EXPECT_TRUE(tree_is_valid(b));
}

// Erase repairs on the left side and their mirrors: a red sibling, a black
// sibling with black children, the near child red, the far child red
TEST(RbTree_Test, EraseShapes) {
    sgcl::sorted_set<int> s;
    for (int k = 1; k <= 6; ++k) {
        s.insert(k);
    }
    ASSERT_EQ(tree_shape(s), "2B(1B,4R(3B,5B(.,6R)))");
    s.erase(6);   // a red leaf: nothing to repair
    EXPECT_EQ(tree_shape(s), "2B(1B,4R(3B,5B))");
    s.erase(1);   // left: red sibling 4 rotated up, then black sibling 3 with black children
    EXPECT_EQ(tree_shape(s), "4B(2B(.,3R),5B)");
    ASSERT_TRUE(tree_is_valid(s));
    s.erase(5);   // right: the near child 3 red, two rotations
    EXPECT_EQ(tree_shape(s), "3B(2B,4B)");
    ASSERT_TRUE(tree_is_valid(s));
    s.insert(5);
    EXPECT_EQ(tree_shape(s), "3B(2B,4B(.,5R))");
    s.erase(2);   // left: the far child 5 red, one rotation
    EXPECT_EQ(tree_shape(s), "4B(3B,5B)");
    ASSERT_TRUE(tree_is_valid(s));
    s.erase(4);   // two children, the successor its right child; the deficit reaches the root
    EXPECT_EQ(tree_shape(s), "5B(3R,.)");
    ASSERT_TRUE(tree_is_valid(s));
    s.erase(5);   // the root with one child
    EXPECT_EQ(tree_shape(s), "3B");
    s.erase(3);   // the last node: the header's extremes are the header again
    EXPECT_EQ(tree_shape(s), "");
    EXPECT_TRUE(s.empty());
    EXPECT_TRUE(s.begin() == s.end());
    EXPECT_TRUE(tree_is_valid(s));
    s.insert(7);   // and the tree grows again from the header
    EXPECT_EQ(tree_shape(s), "7B");
    EXPECT_TRUE(tree_is_valid(s));
}

TEST(RbTree_Test, EraseShapesMirror) {
    sgcl::sorted_set<int> s;
    for (int k = 6; k >= 1; --k) {
        s.insert(k);
    }
    ASSERT_EQ(tree_shape(s), "5B(3R(2B(1R,.),4B),6B)");
    s.erase(6);   // right: red sibling 3 rotated up, then black sibling 4 with black children
    EXPECT_EQ(tree_shape(s), "3B(2B(1R,.),5B(4R,.))");
    ASSERT_TRUE(tree_is_valid(s));
    s.erase(1);
    EXPECT_EQ(tree_shape(s), "3B(2B,5B(4R,.))");
    s.erase(2);   // left: the near child 4 red, two rotations
    EXPECT_EQ(tree_shape(s), "4B(3B,5B)");
    ASSERT_TRUE(tree_is_valid(s));

    sgcl::sorted_set<int> t;
    for (int k : {3, 2, 4, 1}) {
        t.insert(k);
    }
    ASSERT_EQ(tree_shape(t), "3B(2B(1R,.),4B)");
    t.erase(4);   // right: the far child 1 red, one rotation
    EXPECT_EQ(tree_shape(t), "2B(1B,3B)");
    EXPECT_TRUE(tree_is_valid(t));
}

// Two children: the successor deeper in the right subtree takes the place
// and colour of the erased node; the deficit at its old place repaired
TEST(RbTree_Test, EraseWithDeepSuccessor) {
    sgcl::sorted_set<int> s;
    for (int k = 1; k <= 6; ++k) {
        s.insert(k);
    }
    s.erase(2);   // the root; successor 3 from below 4
    EXPECT_EQ(tree_shape(s), "3B(1B,5R(4B,6B))");
    EXPECT_TRUE(tree_is_valid(s));
    EXPECT_EQ(forward(s), (std::vector<int>{1, 3, 4, 5, 6}));
}

// A deficit pushed up to the root through black nodes
TEST(RbTree_Test, EraseDeficitReachesRoot) {
    sgcl::sorted_set<int> s;
    for (int k : {4, 2, 6, 1, 3, 5, 7}) {
        s.insert(k);
    }
    ASSERT_EQ(tree_shape(s), "4B(2B(1R,3R),6B(5R,7R))");
    for (int k : {1, 3, 5, 7}) {
        s.erase(k);
    }
    ASSERT_EQ(tree_shape(s), "4B(2B,6B)");
    s.erase(2);
    EXPECT_EQ(tree_shape(s), "4B(.,6R)");
    EXPECT_TRUE(tree_is_valid(s));
}

// Every insertion order of 1..7: the invariants after each insertion, then
// after each erase in the same order, in the reverse order and from the
// middle out; and from every tree of 1..6, each key erased alone
TEST(RbTree_Test, EveryInsertionOrderOfSmallTrees) {
    for (int n = 1; n <= 7; ++n) {
        std::vector<int> order(n);
        std::iota(order.begin(), order.end(), 1);
        std::vector<int> all = order;
        do {
            for (int variant = 0; variant < 3; ++variant) {
                sgcl::sorted_set<int> s;
                for (int k : order) {
                    s.insert(k);
                    ASSERT_TRUE(tree_is_valid(s));
                }
                ASSERT_EQ(forward(s), all);
                ASSERT_EQ(backward(s), all);
                std::vector<int> erase_order = order;
                if (variant == 1) {
                    std::reverse(erase_order.begin(), erase_order.end());
                } else if (variant == 2) {
                    std::rotate(erase_order.begin(), erase_order.begin() + n / 2, erase_order.end());
                }
                std::set<int> model(all.begin(), all.end());
                for (int k : erase_order) {
                    ASSERT_EQ(s.erase(k), 1u);
                    model.erase(k);
                    ASSERT_TRUE(tree_is_valid(s));
                    ASSERT_TRUE(std::equal(s.begin(), s.end(), model.begin(), model.end()));
                }
                ASSERT_TRUE(s.empty());
            }
            if (n <= 6) {
                for (int victim = 1; victim <= n; ++victim) {
                    sgcl::sorted_set<int> s;
                    for (int k : order) {
                        s.insert(k);
                    }
                    s.erase(victim);
                    ASSERT_TRUE(tree_is_valid(s));
                    std::vector<int> rest;
                    for (int k : all) {
                        if (k != victim) {
                            rest.push_back(k);
                        }
                    }
                    ASSERT_EQ(forward(s), rest);
                    ASSERT_EQ(backward(s), rest);
                }
            }
        } while (std::next_permutation(order.begin(), order.end()));
    }
}

// Long random sequences of insertions and erasures against std::set and
// std::multiset, the invariants checked after every operation; the multi
// tree with many equal keys
TEST(RbTree_Test, RandomSequencesKeepInvariants) {
    std::mt19937 rng(20261014);
    for (int round = 0; round < 4; ++round) {
        sgcl::sorted_set<int> s;
        std::set<int> ms;
        sgcl::sorted_multiset<int> m;
        std::multiset<int> mm;
        const int range = round % 2 ? 64 : 1024;   // few distinct keys: many equal ones in the multi tree
        for (int op = 0; op < 6000; ++op) {
            int k = static_cast<int>(rng() % range);
            bool insert = rng() % 100 < (op < 3000 ? 65 : 35);   // grow, then shrink
            if (insert) {
                s.insert(k);
                ms.insert(k);
                m.insert(k);
                mm.insert(k);
            } else {
                ASSERT_EQ(s.erase(k), ms.erase(k));
                auto it = m.find(k);   // one of the equal keys, by iterator
                auto mit = mm.find(k);
                ASSERT_EQ(it == m.end(), mit == mm.end());
                if (it != m.end()) {
                    m.erase(it);
                    mm.erase(mit);
                }
            }
            ASSERT_TRUE(tree_is_valid(s)) << "op " << op;
            ASSERT_TRUE(tree_is_valid(m)) << "op " << op;
            ASSERT_EQ(s.size(), ms.size());
            ASSERT_EQ(m.size(), mm.size());
        }
        ASSERT_TRUE(std::equal(s.begin(), s.end(), ms.begin(), ms.end()));
        ASSERT_TRUE(std::equal(m.begin(), m.end(), mm.begin(), mm.end()));
        ASSERT_TRUE(std::equal(s.rbegin(), s.rend(), ms.rbegin(), ms.rend()));
        ASSERT_TRUE(std::equal(m.rbegin(), m.rend(), mm.rbegin(), mm.rend()));
    }
}

// The steps at the header: the successor of the maximum is end(), the
// predecessor of end() the maximum, with the root as the maximum, as the
// minimum, and as the only node
TEST(RbTree_Test, StepsAtTheHeader) {
    sgcl::sorted_set<int> one;
    one.insert(5);
    EXPECT_TRUE(std::next(one.begin()) == one.end());
    EXPECT_EQ(*std::prev(one.end()), 5);
    EXPECT_TRUE(std::prev(one.end()) == one.begin());

    sgcl::sorted_set<int> root_max;   // 2B(1R,.): the root has no right child
    root_max.insert(2);
    root_max.insert(1);
    ASSERT_EQ(tree_shape(root_max), "2B(1R,.)");
    EXPECT_EQ(*std::next(root_max.begin()), 2);
    EXPECT_TRUE(std::next(root_max.begin(), 2) == root_max.end());
    EXPECT_EQ(*std::prev(root_max.end()), 2);
    EXPECT_EQ(*std::prev(root_max.end(), 2), 1);

    sgcl::sorted_set<int> root_min;   // 1B(.,2R): the root has no left child
    root_min.insert(1);
    root_min.insert(2);
    ASSERT_EQ(tree_shape(root_min), "1B(.,2R)");
    EXPECT_EQ(*std::next(root_min.begin()), 2);
    EXPECT_TRUE(std::next(root_min.begin(), 2) == root_min.end());
    EXPECT_EQ(*std::prev(root_min.end()), 2);
    EXPECT_EQ(*std::prev(root_min.end(), 2), 1);

    // A step up through several right links ends at the header
    sgcl::sorted_set<int> s;
    for (int k = 1; k <= 31; ++k) {
        s.insert(k);
    }
    auto last = std::prev(s.end());
    EXPECT_EQ(*last, 31);
    EXPECT_TRUE(std::next(last) == s.end());
    EXPECT_EQ(forward(s), backward(s));
}

// Nodes relinked from another tree carry their old links (merge) or were
// cleared (extract); either way both trees stay valid
TEST(RbTree_Test, RelinkedNodes) {
    sgcl::sorted_set<int> a;
    sgcl::sorted_set<int> b;
    for (int k = 0; k < 200; ++k) {
        (k % 3 ? a : b).insert(k);
    }
    for (int k = 0; k < 200; k += 7) {
        b.insert(k);   // some already in a: they stay in b
    }
    a.merge(b);
    EXPECT_TRUE(tree_is_valid(a));
    EXPECT_TRUE(tree_is_valid(b));
    EXPECT_EQ(a.size(), 200u);
    for (int k : b) {
        EXPECT_TRUE(a.contains(k));
    }

    sgcl::sorted_map<int, int> m;
    for (int k = 0; k < 64; ++k) {
        m.emplace(k, k * 2);
    }
    for (int k = 0; k < 64; k += 2) {
        auto node = m.extract(k);
        ASSERT_TRUE(tree_is_valid(m));
        node.key() = k + 1000;
        m.insert(std::move(node));
        ASSERT_TRUE(tree_is_valid(m));
    }
    EXPECT_EQ(m.size(), 64u);
    EXPECT_EQ(m.at(1000), 0);
    EXPECT_EQ(m.at(1062), 124);
}

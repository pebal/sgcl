//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The HAMT's chains of keys of one full hash (DESIGN 540, package P17,
// .agent/review-code-concurrent-immutable.md 2 and 4): insert, erase,
// replace and update_if walked a chain by recursion as deep as the chain,
// and a hash that drops bits (or keys an attacker chose for an unseeded
// hash) ended a thread of 512 KB of stack at a few thousand keys; walked
// once now, the copied part built from its end. And intersect and subtract
// of an element whose chain only partly stays built a subtrie one level
// past the last (shift 65): an assertion in Debug, a shift past the word
// in Release.
#include <tests/common/small_stack.h>
#include <tests/types.h>

#include <cstdint>
#include <map>

using small_stack::on_stack;

namespace {
    // Every key of one hash: one chain
    struct ConstHash {
        size_t operator()(int) const noexcept {
            return 0;
        }
    };

    using CM = sgcl::immutable::map<int, int, ConstHash>;

    // The keys' hashes agree on the low 60 bits for 2 and 2 + 2^61
    struct HalfHash {
        size_t operator()(uint64_t k) const noexcept {
            return size_t(k >> 1);
        }
    };

    using HM = sgcl::immutable::map<uint64_t, int, HalfHash>;

    constexpr int Keys = 20000;   // the chain: 20 000 frames of recursion before, past 512 KB
}

// insert, find, replace, erase and update_if of a chain of 20 000 keys, on
// a thread of 512 KB of stack
TEST(HamtChains_Tests, LongChainOnASmallStack) {
    on_stack([] {
        CM m;
        for (int k = 0; k < Keys; ++k) {
            m = m.set(k, k);
        }
        EXPECT_EQ(m.size(), size_t(Keys));
        for (int k : {0, 1, Keys / 2, Keys - 1}) {
            auto it = m.find(k);
            ASSERT_NE(it, m.end()) << k;
            EXPECT_EQ(it->second, k);
        }
        EXPECT_EQ(m.find(Keys), m.end());
        // the first key is the last of the chain (each new one goes in
        // front): replaced and erased through the whole chain
        CM replaced = m.set(0, -1);
        EXPECT_EQ(replaced.size(), size_t(Keys));
        EXPECT_EQ(replaced.find(0)->second, -1);
        EXPECT_EQ(m.find(0)->second, 0);   // the old map unchanged
        CM erased = m.erase(0);
        EXPECT_EQ(erased.size(), size_t(Keys - 1));
        EXPECT_EQ(erased.find(0), erased.end());
        EXPECT_EQ(erased.find(1)->second, 1);
        EXPECT_EQ(m.erase(Keys).size(), size_t(Keys));   // not there: nothing erased
        // update_if over the chain: every value, and only the even ones
        CM doubled = m.update_if([](const auto&) { return true; }, [](int v) { return v * 2; });
        EXPECT_EQ(doubled.find(Keys - 1)->second, 2 * (Keys - 1));
        EXPECT_EQ(doubled.find(0)->second, 0);
        CM even = m.update_if([](const auto& e) { return e.first % 2 == 0; }, [](int v) { return -v; });
        EXPECT_EQ(even.find(4)->second, -4);
        EXPECT_EQ(even.find(5)->second, 5);
        CM none = m.update_if([](const auto&) { return false; }, [](int v) { return v; });
        EXPECT_EQ(none.size(), size_t(Keys));
        EXPECT_EQ(none.find(Keys - 1)->second, Keys - 1);
        // the builder's chain in place
        auto b = CM().thaw();
        for (int k = 0; k < Keys; ++k) {
            EXPECT_TRUE(b.set(k, k));
        }
        EXPECT_FALSE(b.set(0, 7));
        EXPECT_TRUE(b.erase(0));
        EXPECT_FALSE(b.erase(0));
        CM frozen = b.freeze();
        EXPECT_EQ(frozen.size(), size_t(Keys - 1));
        EXPECT_EQ(frozen.find(Keys - 1)->second, Keys - 1);
    });
}

// The chain's order and contents against a model through replace, erase
// and update_if at every place of a short chain (the helpers' boundaries:
// the first, a middle and the last node, a key not there)
TEST(HamtChains_Tests, ChainEditsAtEveryPlace) {
    CM m;
    std::map<int, int> model;
    for (int k = 0; k < 6; ++k) {
        m = m.set(k, k);
        model[k] = k;
    }
    auto same = [](const CM& x, const std::map<int, int>& o) {
        if (x.size() != o.size()) {
            return false;
        }
        for (const auto& [k, v] : o) {
            auto it = x.find(k);
            if (it == x.end() || it->second != v) {
                return false;
            }
        }
        return true;
    };
    for (int k = 0; k < 6; ++k) {
        auto o = model;
        o[k] = 100 + k;
        EXPECT_TRUE(same(m.set(k, 100 + k), o)) << k;
        o = model;
        o.erase(k);
        EXPECT_TRUE(same(m.erase(k), o)) << k;
        o = model;
        o[k] = -k;
        EXPECT_TRUE(same(m.update_if([k](const auto& e) { return e.first == k; }, [](int v) { return -v; }), o)) << k;
    }
    EXPECT_TRUE(same(m, model));
}

// intersect and subtract where a's element and its chain only partly stay,
// at the last level (shift 60): the kept made the element and its chain
TEST(HamtChains_Tests, SieveAtTheLastLevel) {
    const uint64_t far = 2 + (uint64_t(1) << 61);   // its hash agrees with 2's on the low 60 bits
    HM a = HM().set(2, 1).set(3, 2).set(far, 3);    // 2 and 3: one full hash, a chain
    HM b = HM().set(2, 0).set(far, 0);
    HM only = a.subtract(b);
    EXPECT_EQ(only.size(), 1u);
    EXPECT_EQ(only.find(3)->second, 2);
    HM both = a.intersect(b);
    EXPECT_EQ(both.size(), 2u);
    EXPECT_EQ(both.find(2)->second, 1);
    EXPECT_EQ(both.find(far)->second, 3);
    EXPECT_EQ(both.find(3), both.end());
    // the chain's other end kept: 3 stays when b has 3
    HM b3 = HM().set(3, 0);
    EXPECT_EQ(a.intersect(b3).size(), 1u);
    EXPECT_EQ(a.intersect(b3).find(3)->second, 2);
    EXPECT_EQ(a.subtract(b3).size(), 2u);
    // the same one level up (shift 55): as before
    const uint64_t near = 2 + (uint64_t(1) << 56);
    HM c = HM().set(2, 1).set(3, 2).set(near, 3);
    HM d = HM().set(2, 0).set(near, 0);
    EXPECT_EQ(c.subtract(d).size(), 1u);
    EXPECT_EQ(c.intersect(d).size(), 2u);
}

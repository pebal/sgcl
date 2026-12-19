//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// immutable::vector as an RRB tree: concat, take, drop, subrange, insert,
// erase and push_front at their boundaries (DESIGN 408) — the empty vector,
// one element, the edges of a leaf, of the tail and of a level, positions
// past the end, a vector joined with itself — the relaxed vectors these
// make read, iterated, changed and cut again, the versions they came from
// unchanged, the subtrees shared, the depth bounded, and a random sequence
// of operations against std::vector.
#include <tests/types.h>
#include <tests/throwing.h>

#include <algorithm>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    using V = sgcl::immutable::vector<int>;

    V counted(int n, int from = 0) {
        V v;
        for (int i = 0; i < n; ++i) {
            v = v.push_back(from + i);
        }
        return v;
    }

    std::vector<int> model(int n, int from = 0) {
        std::vector<int> m(static_cast<size_t>(n));
        std::iota(m.begin(), m.end(), from);
        return m;
    }

    // Every way to read the vector agrees with the model: the walk, the
    // walk backwards, every position, front and back
    // The tree's invariants (detail::VectorCheck): sizes, ends, the
    // words beside the children, the kinds of the branches
    template<class T>
    ::testing::AssertionResult valid(const sgcl::immutable::vector<T>& v) {
        auto why = sgcl::immutable::detail::VectorCheck::check(v);
        if (!why.empty()) {
            return ::testing::AssertionFailure() << why;
        }
        return ::testing::AssertionSuccess();
    }

    template<class T>
    ::testing::AssertionResult same(const sgcl::immutable::vector<T>& v, const std::vector<T>& m) {
        if (auto ok = valid(v); !ok) {
            return ok;
        }
        if (v.size() != m.size() || v.empty() != m.empty()) {
            return ::testing::AssertionFailure() << "size " << v.size() << " for " << m.size();
        }
        size_t i = 0;
        for (const auto& e : v) {
            if (!(e == m[i])) {
                return ::testing::AssertionFailure() << "walk at " << i;
            }
            ++i;
        }
        i = m.size();
        for (auto it = v.rbegin(); it != v.rend(); ++it) {
            if (!(*it == m[--i])) {
                return ::testing::AssertionFailure() << "walk backwards at " << i;
            }
        }
        for (i = 0; i < m.size(); ++i) {
            if (!(v[i] == m[i]) || !(v.at(i) == m[i])) {
                return ::testing::AssertionFailure() << "position " << i;
            }
        }
        if (!m.empty() && (!(v.front() == m.front()) || !(v.back() == m.back()))) {
            return ::testing::AssertionFailure() << "front or back";
        }
        return ::testing::AssertionSuccess();
    }

    // The sizes at the edges: empty, one, a leaf, the tail, a level of
    // leaves, two levels
    const int Sizes[] = {0, 1, 2, 31, 32, 33, 63, 64, 65, 100, 1023, 1024, 1025, 1056, 1057, 3000, 32 * 1024 + 33};

    std::vector<int> positions(int n) {
        std::vector<int> out;
        for (int p : {0, 1, 2, 30, 31, 32, 33, 63, 64, 1023, 1024, 1025, 1055, 1056}) {
            if (p <= n) {
                out.push_back(p);
            }
        }
        for (int p : {n / 2, n - 33, n - 32, n - 31, n - 1, n}) {
            if (p >= 0 && p <= n) {
                out.push_back(p);
            }
        }
        return out;
    }

    // The bound on the depth of a vector of n elements made of joins and
    // cuts: the levels a full trie needs and two more
    unsigned depth_bound(size_t n) {
        unsigned levels = 0;
        for (size_t cap = 32; cap < n; cap *= 32) {
            ++levels;
        }
        return levels + 2;
    }
}

TEST(ImVectorRrb_Tests, TakeAndDropAtEveryEdge) {
    for (int n : Sizes) {
        V v = counted(n);
        auto m = model(n);
        for (int p : positions(n)) {
            ASSERT_TRUE(same(v.take(size_t(p)), std::vector<int>(m.begin(), m.begin() + p))) << n << " take " << p;
            ASSERT_TRUE(same(v.drop(size_t(p)), std::vector<int>(m.begin() + p, m.end()))) << n << " drop " << p;
        }
        // past the end: all, nothing
        EXPECT_TRUE(same(v.take(size_t(n) + 5), m));
        EXPECT_TRUE(same(v.drop(size_t(n) + 5), std::vector<int>()));
        EXPECT_TRUE(same(v.take(npos), m));
        EXPECT_TRUE(same(v, m));   // the version cut is as it was
    }
}

TEST(ImVectorRrb_Tests, ConcatOfEverySize) {
    for (int a : Sizes) {
        for (int b : Sizes) {
            if (a > 2000 && b > 2000) {
                continue;
            }
            V x = counted(a), y = counted(b, 100000);
            auto m = model(a);
            auto mb = model(b, 100000);
            m.insert(m.end(), mb.begin(), mb.end());
            V z = x.concat(y);
            ASSERT_TRUE(same(z, m)) << a << " + " << b;
            EXPECT_LE(z.depth(), depth_bound(z.size()));
            EXPECT_TRUE(same(x, model(a)));
            EXPECT_TRUE(same(y, mb));
        }
    }
}

TEST(ImVectorRrb_Tests, ConcatWithItselfAndEmpty) {
    V v = counted(1000);
    auto m = model(1000);
    V twice = v.concat(v);
    auto mm = m;
    mm.insert(mm.end(), m.begin(), m.end());
    EXPECT_TRUE(same(twice, mm));
    EXPECT_EQ(V().concat(v), v);
    EXPECT_EQ(v.concat(V()), v);
    EXPECT_TRUE(V().concat(V()).empty());
    // a version joined with itself again and again: doubling
    V d = counted(5);
    std::vector<int> md = model(5);
    for (int i = 0; i < 12; ++i) {
        d = d.concat(d);
        auto copy = md;
        md.insert(md.end(), copy.begin(), copy.end());
    }
    EXPECT_TRUE(same(d, md));
    EXPECT_LE(d.depth(), depth_bound(d.size()));
}

TEST(ImVectorRrb_Tests, ManySmallPiecesStayShallow) {
    // a thousand pieces of 1..60 joined left to right and right to left:
    // the depth stays within the bound, every element where it belongs
    std::mt19937 rng(7);
    V left, right;
    std::vector<int> ml, mr;
    int next = 0;
    for (int i = 0; i < 1000; ++i) {
        int k = int(rng() % 60) + 1;
        V piece = counted(k, next);
        auto mp = model(k, next);
        next += k;
        left = left.concat(piece);
        ml.insert(ml.end(), mp.begin(), mp.end());
        right = piece.concat(right);
        mr.insert(mr.begin(), mp.begin(), mp.end());
    }
    EXPECT_TRUE(same(left, ml));
    EXPECT_TRUE(same(right, mr));
    EXPECT_LE(left.depth(), depth_bound(left.size()));
    EXPECT_LE(right.depth(), depth_bound(right.size()));
}

TEST(ImVectorRrb_Tests, InsertAndEraseAtEveryPosition) {
    for (int n : {0, 1, 31, 32, 33, 100, 1056}) {
        V v = counted(n);
        auto m = model(n);
        for (int p = 0; p <= n; p += (n > 200 ? 7 : 1)) {
            auto mi = m;
            mi.insert(mi.begin() + p, -1);
            ASSERT_TRUE(same(v.insert(size_t(p), -1), mi)) << n << " insert at " << p;
            if (p < n) {
                auto me = m;
                me.erase(me.begin() + p);
                ASSERT_TRUE(same(v.erase(size_t(p)), me)) << n << " erase at " << p;
                auto mr = m;
                int last = std::min(n, p + 40);
                mr.erase(mr.begin() + p, mr.begin() + last);
                ASSERT_TRUE(same(v.erase(size_t(p), size_t(last)), mr)) << n << " erase range at " << p;
            }
        }
        EXPECT_THROW(v.insert(size_t(n) + 1, 0), std::out_of_range);
        EXPECT_THROW(v.erase(size_t(n)), std::out_of_range);
        EXPECT_THROW(v.erase(1, 0), std::out_of_range);
        EXPECT_THROW(v.erase(0, size_t(n) + 1), std::out_of_range);
        EXPECT_EQ(v.erase(size_t(n) / 2, size_t(n) / 2), v);   // nothing: the same version
        EXPECT_TRUE(same(v, m));
    }
}

TEST(ImVectorRrb_Tests, InsertAVector) {
    V v = counted(100);
    V w = counted(50, 1000);
    auto m = model(100);
    auto mw = model(50, 1000);
    for (int p : {0, 1, 32, 50, 99, 100}) {
        auto mi = m;
        mi.insert(mi.begin() + p, mw.begin(), mw.end());
        ASSERT_TRUE(same(v.insert(size_t(p), w), mi)) << p;
    }
    EXPECT_EQ(v.insert(10, V()), v);
    EXPECT_THROW(v.insert(101, w), std::out_of_range);
    // the vector into itself
    auto mi = m;
    mi.insert(mi.begin() + 40, m.begin(), m.end());
    EXPECT_TRUE(same(v.insert(40, v), mi));
}

TEST(ImVectorRrb_Tests, Subrange) {
    V v = counted(3000);
    auto m = model(3000);
    EXPECT_TRUE(same(v.subrange(100, 50), std::vector<int>(m.begin() + 100, m.begin() + 150)));
    EXPECT_TRUE(same(v.subrange(2990), std::vector<int>(m.begin() + 2990, m.end())));
    EXPECT_TRUE(same(v.subrange(2990, 1000), std::vector<int>(m.begin() + 2990, m.end())));
    EXPECT_TRUE(v.subrange(3000).empty());
    EXPECT_TRUE(v.subrange(5, 0).empty());
    EXPECT_THROW(v.subrange(3001), std::out_of_range);
    EXPECT_THROW(V().subrange(1), std::out_of_range);
    EXPECT_TRUE(V().subrange(0).empty());
}

TEST(ImVectorRrb_Tests, PushFront) {
    V v;
    std::vector<int> m;
    for (int i = 0; i < 2000; ++i) {
        v = v.push_front(i);
        m.insert(m.begin(), i);
    }
    EXPECT_TRUE(same(v, m));
    EXPECT_LE(v.depth(), depth_bound(v.size()));
    sgcl::immutable::vector<std::string> s;
    std::string moved = "moved";
    s = s.push_front(std::move(moved)).push_front(std::string("first"));
    EXPECT_EQ(s.front(), "first");
    EXPECT_EQ(s.back(), "moved");
}

TEST(ImVectorRrb_Tests, RelaxedVectorsChangeLikeAnyOther) {
    // a relaxed vector (a drop made it so) pushed, popped, set, updated,
    // cut and joined again, every step against the model
    V v = counted(5000).drop(17);
    auto m = model(5000);
    m.erase(m.begin(), m.begin() + 17);
    for (int i = 0; i < 100; ++i) {
        v = v.push_back(-i);
        m.push_back(-i);
    }
    ASSERT_TRUE(same(v, m));
    for (int i = 0; i < 1000; ++i) {
        v = v.pop_back();
        m.pop_back();
    }
    ASSERT_TRUE(same(v, m));
    for (size_t p : {size_t(0), size_t(1), size_t(500), m.size() - 1, m.size() / 3}) {
        v = v.set(p, 7);
        m[p] = 7;
        v = v.update(p, [](int x) { return x + 1; });
        m[p] += 1;
    }
    ASSERT_TRUE(same(v, m));
    // popped down to nothing
    V w = counted(200).drop(3).concat(counted(70));
    auto mw = model(200);
    mw.erase(mw.begin(), mw.begin() + 3);
    auto m70 = model(70);
    mw.insert(mw.end(), m70.begin(), m70.end());
    while (!mw.empty()) {
        ASSERT_TRUE(same(w, mw));
        w = w.pop_back();
        mw.pop_back();
    }
    EXPECT_TRUE(w.empty());
    EXPECT_EQ(w.depth(), 0u);
}

TEST(ImVectorRrb_Tests, EqualityAcrossShapes) {
    // the same elements in a regular and in a relaxed tree
    V regular = counted(2000);
    V relaxed = counted(1000).concat(counted(1000, 1000));
    V cut = counted(2100).take(2000);
    EXPECT_EQ(regular, relaxed);
    EXPECT_EQ(regular, cut);
    EXPECT_EQ(relaxed.drop(1000), counted(1000, 1000));
    EXPECT_NE(regular, relaxed.set(5, -5));
    EXPECT_TRUE(relaxed < relaxed.set(1999, 5000));
}

TEST(ImVectorRrb_Tests, JoinsShareTheSubtrees) {
    // two vectors of 32 K elements joined: the new nodes are the two
    // edges and what the merge of the edges makes, not the leaves
    off_frame([] {
        V a = counted(32 * 1024);
        V b = counted(32 * 1024, 100000);
        settle_heap();
        auto before = collector::get_live_object_count();
        V c = a.concat(b);
        settle_heap();
        auto made = collector::get_live_object_count() - before;
        EXPECT_LE(made, 40u);
        EXPECT_EQ(c.size(), a.size() + b.size());
        EXPECT_EQ(c[32 * 1024], 100000);
        // a cut in the middle makes the path to the cut
        before = collector::get_live_object_count();
        V d = c.drop(12345).take(30000);
        settle_heap();
        EXPECT_LE(collector::get_live_object_count() - before, 30u);
        EXPECT_EQ(d[0], 12345);
    });
}

TEST(ImVectorRrb_Tests, TrackedElementsLiveThroughCuts) {
    sgcl::immutable::vector<tracked_ptr<Baz>> v;
    off_frame([&] {
        for (int i = 0; i < 300; ++i) {
            v = v.push_back(make_tracked<Baz>(i));
        }
        v = v.drop(10).concat(v.take(50)).insert(5, make_tracked<Baz>(-1));
    });
    settle_heap();
    ASSERT_EQ(v.size(), 290u + 50u + 1u);
    EXPECT_EQ(v[0]->value, 10);
    EXPECT_EQ(v[5]->value, -1);
    EXPECT_EQ(v[6]->value, 15);
    EXPECT_EQ(v.back()->value, 49);
    sgcl::immutable::vector<sgcl::string> s = {"a", "b", "c"};
    s = s.concat(s).erase(1).push_front("z");
    settle_heap();
    EXPECT_EQ(s.size(), 6u);
    EXPECT_EQ(s[0], "z");
    EXPECT_EQ(s[2], "c");
}

TEST(ImVectorRrb_Tests, AThrowingCopyChangesNothing) {
    using throwing::Val;
    sgcl::immutable::vector<Val> v;
    for (int i = 0; i < 100; ++i) {
        v = v.push_back(Val(i));
    }
    sgcl::immutable::vector<Val> w = v.drop(7);
    throwing::Disarm disarm;
    int threw = 0;
    for (int k = 1; k < 200; ++k) {
        throwing::countdown.copy = k;
        try {
            auto x = w.concat(v.take(45)).insert(33, Val(-1)).erase(60);
            (void)x;
        } catch (const throwing::Error&) {
            ++threw;
        }
        throwing::countdown = {};
        ASSERT_EQ(v.size(), 100u);
        for (int i = 0; i < 100; ++i) {
            ASSERT_EQ(v[size_t(i)].v, i);
        }
        ASSERT_EQ(w.size(), 93u);
        ASSERT_EQ(w[0].v, 7);
    }
    EXPECT_GT(threw, 0);
}

TEST(ImVectorRrb_Tests, NoexceptFollowsTheElements) {
    static_assert(!noexcept(V().concat(V())));   // length_error past max_size() (DESIGN 1008)
    static_assert(noexcept(V().take(1)));
    static_assert(noexcept(V().drop(1)));
    static_assert(!noexcept(V().push_front(1)));   // length_error, through concat
    static_assert(!noexcept(V().insert(0, 1)));   // out_of_range
    static_assert(!noexcept(sgcl::immutable::vector<throwing::Val>().concat({})));
}

// DESIGN 1008, C3: concat added the sizes unchecked; sharing reaches 2^64
// with a few KB of nodes (a vector concatenated with itself doubles at the
// cost of its two edges), so the size wrapped and the reads went wrong (a
// vector of 33 joined with itself 58 times: 9511602413006487552 elements,
// then 576460752303423488). Every operation that adds elements refuses a
// result past max_size(), 2^47 - 1 (what the count beside a relaxed
// branch's child holds), with length_error before anything is made.
TEST(ImVectorRrb_Tests, MaxSizeIsWhatARelaxedBranchCounts) {
    EXPECT_EQ(V().max_size(), (size_t(1) << 47) - 1);   // at run time: a vector is no literal type
    static_assert(noexcept(V().max_size()));
    EXPECT_EQ(sgcl::immutable::vector<std::string>().max_size(), (size_t(1) << 47) - 1);
}

TEST(ImVectorRrb_Tests, AVectorJoinedWithItselfStopsAtMaxSize) {
    V v = counted(33, 1);   // the element at i is i % 33 + 1
    size_t joins = 0;
    bool threw = false;
    for (int i = 0; i < 64; ++i) {
        const size_t before = v.size();
        try {
            v = v.concat(v);
        } catch (const std::length_error&) {
            threw = true;
            EXPECT_GT(before * 2, v.max_size());   // refused only past the limit
            EXPECT_EQ(v.size(), before);   // the vector it was called on as it was
            break;
        }
        ++joins;
        ASSERT_EQ(v.size(), before * 2);
        ASSERT_LE(v.size(), v.max_size());
    }
    EXPECT_TRUE(threw);
    EXPECT_EQ(joins, 41u);   // 33 * 2^41 = 72567767433216 < 2^47 - 1 < 33 * 2^42
    EXPECT_EQ(v.size(), size_t(33) << 41);
    for (size_t i : {size_t(0), size_t(32), size_t(33), v.size() / 2 - 1, v.size() / 2, (size_t(1) << 40) + 5, v.size() - 34, v.size() - 1}) {
        EXPECT_EQ(v[i], int(i % 33) + 1) << i;
    }
    EXPECT_THROW((void)v.push_front(0).concat(v), std::length_error);
}

namespace {
    // A vector of `n` elements, every one `value`, made of a vector of one
    // by doubling and joining: log n joins, a few KB of nodes at any n
    V shared_run(size_t n, int value) {
        V out;
        V power = V().push_back(value);
        for (size_t bit = 1; n != 0; bit <<= 1, n >>= 1) {
            if (n & 1) {
                out = out.concat(power);
            }
            if (n > 1) {
                power = power.concat(power);
            }
        }
        return out;
    }
}

// At the limit: a vector of exactly max_size() elements is made and read;
// every operation that would pass it throws length_error, those that stay
// within it work
TEST(ImVectorRrb_Tests, AtMaxSize) {
    const size_t max = V().max_size();
    const size_t half = size_t(1) << 46;
    const V a = shared_run(half, 1);   // the first 2^46 elements are 1
    const V b = shared_run(max - half, 2);   // the 2^46 - 1 after them are 2
    const V full = a.concat(b);
    ASSERT_EQ(full.size(), max);
    EXPECT_EQ(full[0], 1);
    EXPECT_EQ(full[half - 1], 1);
    EXPECT_EQ(full[half], 2);
    EXPECT_EQ(full[max - 1], 2);
    EXPECT_EQ(full.back(), 2);
    EXPECT_EQ(*(full.end() - 1), 2);

    EXPECT_THROW((void)full.push_back(3), std::length_error);
    EXPECT_THROW((void)full.emplace_back(3), std::length_error);
    EXPECT_THROW((void)full.push_front(3), std::length_error);
    EXPECT_THROW((void)full.insert(0, 3), std::length_error);
    EXPECT_THROW((void)full.insert(half, 3), std::length_error);
    EXPECT_THROW((void)full.insert(max, 3), std::length_error);
    EXPECT_THROW((void)full.concat(V().push_back(3)), std::length_error);
    EXPECT_THROW((void)V().push_back(3).concat(full), std::length_error);
    EXPECT_THROW((void)full.insert(1, V().push_back(3)), std::length_error);
    EXPECT_THROW((void)a.concat(b.push_back(3)), std::length_error);
    EXPECT_THROW((void)full.insert(5, 7), std::length_error);
    EXPECT_THROW((void)full.insert(max + 1, 7), std::out_of_range);   // the position first

    EXPECT_EQ(full.concat(V()).size(), max);   // nothing added
    EXPECT_EQ(V().concat(full).size(), max);
    EXPECT_EQ(full.insert(3, V()).size(), max);
    const V shorter = full.pop_back();
    const V again = shorter.push_back(9);   // back to the limit, not past it
    EXPECT_EQ(again.size(), max);
    EXPECT_EQ(again.back(), 9);
    EXPECT_EQ(shorter.insert(0, 8)[0], 8);
    EXPECT_EQ(full.drop(1).push_front(7).size(), max);
    EXPECT_EQ(full.take(max - 1).insert(1, V().push_back(6))[1], 6);
    EXPECT_EQ(full.size(), max);   // every version as it was
    EXPECT_EQ(full[max - 1], 2);
}

TEST(ImVectorRrb_Tests, RandomOperationsAgainstStd) {
    std::mt19937 rng(20261006);
    for (int round = 0; round < 60; ++round) {
        V v;
        std::vector<int> m;
        V kept;
        std::vector<int> kept_model;
        for (int step = 0; step < 300; ++step) {
            int x = int(rng() % 100000);
            switch (rng() % 10) {
            case 0:
            case 1: {
                int k = int(rng() % 100);
                for (int t = 0; t < k; ++t) {
                    v = v.push_back(x + t);
                    m.push_back(x + t);
                }
                break;
            }
            case 2: {
                size_t n = rng() % (m.size() + 2);
                v = v.take(n);
                m.resize(std::min(n, m.size()));
                break;
            }
            case 3: {
                size_t n = rng() % (m.size() + 2);
                v = v.drop(n);
                m.erase(m.begin(), m.begin() + std::ptrdiff_t(std::min(n, m.size())));
                break;
            }
            case 4:
                v = v.concat(kept);
                m.insert(m.end(), kept_model.begin(), kept_model.end());
                break;
            case 5: {
                size_t p = rng() % (m.size() + 1);
                v = v.insert(p, x);
                m.insert(m.begin() + std::ptrdiff_t(p), x);
                break;
            }
            case 6:
                if (!m.empty() && rng() % 2) {
                    size_t p = rng() % m.size();
                    v = v.erase(p);
                    m.erase(m.begin() + std::ptrdiff_t(p));
                } else if (!m.empty()) {
                    size_t p = rng() % m.size();
                    size_t q = std::min(m.size(), p + rng() % 70);
                    v = v.erase(p, q);
                    m.erase(m.begin() + std::ptrdiff_t(p), m.begin() + std::ptrdiff_t(q));
                }
                break;
            case 7:
                if (!m.empty()) {
                    for (int t = int(rng() % 40); t > 0 && !m.empty(); --t) {
                        v = v.pop_back();
                        m.pop_back();
                    }
                }
                break;
            case 8:
                v = v.push_front(x);
                m.insert(m.begin(), x);
                break;
            default:
                kept = v;
                kept_model = m;
                if (!m.empty()) {
                    size_t p = rng() % m.size();
                    v = v.set(p, -x);
                    m[p] = -x;
                }
                break;
            }
            ASSERT_EQ(v.size(), m.size());
            ASSERT_TRUE(valid(v)) << "round " << round << " step " << step;
            if (!m.empty()) {
                size_t p = rng() % m.size();
                ASSERT_EQ(v[p], m[p]) << "round " << round << " step " << step;
            }
            if (m.size() > 5000) {
                v = v.drop(m.size() - 2000);
                m.erase(m.begin(), m.end() - 2000);
            }
        }
        ASSERT_TRUE(same(v, m));
        ASSERT_TRUE(same(kept, kept_model));
        EXPECT_LE(v.depth(), depth_bound(v.size()) + 1);
    }
}

// Single insertions and erasures at the edges a B-tree's path has (a
// full leaf split or handed on, a branch of 33 split, a leaf under half
// merged), joins of very different sizes and cuts to one element: every
// version passes the tree's invariants (detail::VectorCheck)

namespace {
    // A relaxed vector of n elements: pieces of 1..60 joined
    V joined(int n, std::vector<int>& m, unsigned seed) {
        std::mt19937 rng(seed);
        V v;
        m.clear();
        int next = 0;
        while (next < n) {
            int k = std::min(n - next, int(rng() % 60) + 1);
            v = v.concat(counted(k, next));
            auto mp = model(k, next);
            m.insert(m.end(), mp.begin(), mp.end());
            next += k;
        }
        return v;
    }
}

TEST(ImVectorRrb_Tests, RandomSingleEditsKeepTheTreeValid) {
    std::vector<int> m;
    V v = joined(100000, m, 3);
    ASSERT_TRUE(same(v, m));
    std::mt19937 rng(5);
    for (int i = 0; i < 20000; ++i) {
        size_t p = rng() % (m.size() + 1);
        v = v.insert(p, -i);
        m.insert(m.begin() + std::ptrdiff_t(p), -i);
        size_t q = rng() % m.size();
        v = v.erase(q);
        m.erase(m.begin() + std::ptrdiff_t(q));
        if (i % 1000 == 0) {
            ASSERT_TRUE(valid(v)) << i;
        }
    }
    ASSERT_TRUE(same(v, m));
    EXPECT_LE(v.depth(), depth_bound(v.size()) + 1);   // B-tree splits: half-full branches at worst
}

TEST(ImVectorRrb_Tests, ErasedDownToNothingFromEveryEnd) {
    // every element erased one by one, from the front, the back and the
    // middle: the underfull branches merged on the way, every version valid
    for (int where = 0; where < 3; ++where) {
        std::vector<int> m;
        V v = joined(3000, m, 11 + where);
        while (!m.empty()) {
            size_t p = where == 0 ? 0 : where == 1 ? m.size() - 1 : m.size() / 2;
            v = v.erase(p);
            m.erase(m.begin() + std::ptrdiff_t(p));
            ASSERT_TRUE(valid(v)) << where << " at " << m.size();
            if (m.size() % 97 == 0) {
                ASSERT_TRUE(same(v, m)) << where << " at " << m.size();
            }
        }
        EXPECT_TRUE(v.empty());
        EXPECT_EQ(v.depth(), 0u);
    }
}

TEST(ImVectorRrb_Tests, AnUnderfullBranchAfterErase) {
    // a branch over leaves taken down to a few leaves by erasures inside
    // it: its leaves merged on the way, the tree valid
    std::vector<int> m;
    V v = joined(40000, m, 21);
    std::mt19937 rng(9);
    size_t from = 5000;
    for (int i = 0; i < 1500; ++i) {   // a block of positions in one region emptied
        size_t p = from + rng() % 400;
        v = v.erase(p);
        m.erase(m.begin() + std::ptrdiff_t(p));
    }
    ASSERT_TRUE(same(v, m));
}

TEST(ImVectorRrb_Tests, RepeatedInsertAtTheFrontTheBackAndTheMiddle) {
    for (int where = 0; where < 3; ++where) {
        std::vector<int> m;
        V v = joined(2000, m, 31 + where);
        for (int i = 0; i < 6000; ++i) {
            size_t p = where == 0 ? 0 : where == 1 ? m.size() : m.size() / 2;
            v = v.insert(p, -i);
            m.insert(m.begin() + std::ptrdiff_t(p), -i);
            if (i % 250 == 0) {
                ASSERT_TRUE(valid(v)) << where << " " << i;
            }
        }
        ASSERT_TRUE(same(v, m)) << where;
        EXPECT_LE(v.depth(), depth_bound(v.size()) + 1);
    }
}

TEST(ImVectorRrb_Tests, ConcatOfTinyAndHuge) {
    std::vector<int> mh;
    V huge = joined(100000, mh, 41);
    V regular = counted(70000);
    auto mr = model(70000);
    for (int k : {1, 2, 5, 31, 32, 33, 64, 65}) {
        V tiny = counted(k, -1000);
        auto mt = model(k, -1000);
        for (auto* big : {&huge, &regular}) {
            auto& mb = big == &huge ? mh : mr;
            std::vector<int> a = mt, b = mb;
            a.insert(a.end(), mb.begin(), mb.end());
            b.insert(b.end(), mt.begin(), mt.end());
            V front = tiny.concat(*big);
            V back = big->concat(tiny);
            ASSERT_TRUE(same(front, a)) << k;
            ASSERT_TRUE(same(back, b)) << k;
            ASSERT_TRUE(same(front.insert(1, 7).erase(0), [&] { auto c = a; c.insert(c.begin() + 1, 7); c.erase(c.begin()); return c; }())) << k;
            EXPECT_LE(front.depth(), depth_bound(front.size()));
            EXPECT_LE(back.depth(), depth_bound(back.size()));
        }
    }
}

TEST(ImVectorRrb_Tests, SliceToOneElement) {
    std::vector<int> m;
    V v = joined(50000, m, 51);
    for (size_t k : {size_t(0), size_t(1), size_t(31), size_t(32), size_t(1024), size_t(25000), m.size() - 33, m.size() - 1}) {
        V one = v.subrange(k, 1);
        ASSERT_TRUE(same(one, std::vector<int>{m[k]})) << k;
        ASSERT_TRUE(same(v.take(k + 1).drop(k), std::vector<int>{m[k]})) << k;
        ASSERT_TRUE(same(one.insert(0, 1).insert(2, 3).erase(1), std::vector<int>{1, 3})) << k;
        ASSERT_TRUE(same(one.erase(0), std::vector<int>{})) << k;
    }
    ASSERT_TRUE(same(v.take(1), std::vector<int>{m[0]}));
    ASSERT_TRUE(same(v.drop(m.size() - 1), std::vector<int>{m.back()}));
}

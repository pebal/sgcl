//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// deep_hash of values with cycles: equal for values of the same shape
// whatever order a map's or a set's elements come in. The walk hashed an
// object once and a pointer back into an object being hashed as a mark, so
// an object's hash depended on where its cycle was entered, which the
// order of a map (its insertion history) or of a set of pointers (their
// addresses) chose: a map {k1: A, k2: B} with A <-> B, its keys inserted in
// the other order, hashed apart 200 times in 200, a set of pointers about
// half the time, clone(v) 3 to 10 % of random graphs with cycles, and
// graph_fuzz stopped on deep_hash(back) != deep_hash(v) (the review of
// fix-perf-describe, 2026-10-12). Values without cycles hash as before.
#include <tests/encoding/common.h>
#include <tests/source_root.h>
#include <sgcl/core/sorted_set.h>
#include <tests/common/memory_meter.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace sgcl::encoding;

namespace {
    struct gnode {
        string name;
        sgcl::map<string, tracked_ptr<gnode>> named;
        sgcl::set<tracked_ptr<gnode>> linked;
        tracked_ptr<gnode> back;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("named", named);
            f.add("linked", linked);
            f.add("back", back);
        }
    };

    tracked_ptr<gnode> named_node(const char* name) {
        tracked_ptr<gnode> n = make_tracked<gnode>();
        n->name = string(name);
        return n;
    }

    // A <-> B, the pair returned
    std::pair<tracked_ptr<gnode>, tracked_ptr<gnode>> two_cycle() {
        tracked_ptr<gnode> a = named_node("A");
        tracked_ptr<gnode> b = named_node("B");
        a->back = b;
        b->back = a;
        return {a, b};
    }
}

// root -> {k1: A, k2: B} by a map, A <-> B; the keys inserted in one order
// and in the other: the map's order differs (its history), the values are
// the same. 200 key pairs; the old hash differed for all 200
TEST(GraphHash_Tests, MapOfACycleInEitherInsertionOrder) {
    int orders_differ = 0;
    for (int i = 0; i < 200; ++i) {
        const std::string k1 = "k" + std::to_string(i), k2 = "j" + std::to_string(i * 7);
        auto build = [&](bool k1_first) {
            tracked_ptr<gnode> r = named_node("root");
            auto [a, b] = two_cycle();
            if (k1_first) {
                r->named.insert_or_assign(string(k1.c_str()), a);
                r->named.insert_or_assign(string(k2.c_str()), b);
            } else {
                r->named.insert_or_assign(string(k2.c_str()), b);
                r->named.insert_or_assign(string(k1.c_str()), a);
            }
            return r;
        };
        const tracked_ptr<gnode> p = build(true), q = build(false);
        if (p->named.begin()->second->name.as_string_view() != q->named.begin()->second->name.as_string_view()) {
            ++orders_differ;
        }
        ASSERT_TRUE(deep_equal(p, q)) << i;
        EXPECT_EQ(deep_hash(p), deep_hash(q)) << i;
        EXPECT_EQ(deep_hash(*p), deep_hash(*q)) << i;   // the root by value
        // A's name changed: unequal, another hash
        q->named.at(string(k1.c_str()))->name = string("C");
        EXPECT_NE(deep_hash(p), deep_hash(q)) << i;
    }
    EXPECT_GT(orders_differ, 0);   // the case: the maps walked their entries in different orders
}

// root -> set {A, B} of pointers, A <-> B: the set's order is the
// pointers' addresses, which each build chooses anew. Equal hashes for
// every build, and for the set of one cycle reached from both of its
// objects (the cycle entered at A or at B)
TEST(GraphHash_Tests, SetOfPointersIntoACycleInAnyAddressOrder) {
    auto build = [](bool a_first) {
        tracked_ptr<gnode> r = named_node("root");
        auto [a, b] = two_cycle();
        r->linked.insert(a_first ? a : b);
        r->linked.insert(a_first ? b : a);
        return r;
    };
    const tracked_ptr<gnode> ref = build(true);
    const size_t h = deep_hash(ref);
    std::vector<std::string> orders;
    for (int i = 0; i < 200; ++i) {
        const tracked_ptr<gnode> q = build(i % 2 != 0);
        std::string order;
        for (const auto& v : q->linked) {
            order += v->name.as_string_view();
        }
        orders.push_back(order);
        ASSERT_TRUE(deep_equal(ref, q)) << i;
        EXPECT_EQ(deep_hash(q), h) << i << " " << order;
    }
    // both orders were met (addresses of separate objects)
    EXPECT_NE(std::find(orders.begin(), orders.end(), "AB"), orders.end());
    EXPECT_NE(std::find(orders.begin(), orders.end(), "BA"), orders.end());
    // a cycle of three entered by a pointer to each of its objects: the
    // value at the root differs (another object first), the shapes alike
    // by rotation: each entry hashes as its rotation built apart
    auto ring = [](const char* first, const char* second, const char* third) {
        tracked_ptr<gnode> x = named_node(first), y = named_node(second), z = named_node(third);
        x->back = y;
        y->back = z;
        z->back = x;
        return x;
    };
    const tracked_ptr<gnode> abc = ring("A", "B", "C");
    EXPECT_EQ(deep_hash(abc), deep_hash(ring("A", "B", "C")));
    EXPECT_EQ(deep_hash(abc->back), deep_hash(ring("B", "C", "A")));
    EXPECT_EQ(deep_hash(abc->back->back), deep_hash(ring("C", "A", "B")));
    EXPECT_NE(deep_hash(abc), deep_hash(ring("A", "C", "B")));
}

// A large set (past 8 elements: deep_equal looks its elements up by their
// deep_hash, one hasher for the set) of pointers into cycles: each element
// a node in a two-cycle of its own; equal sets built apart, deep_equal by
// the hash's candidates, and one hash
TEST(GraphHash_Tests, LargeSetOfCyclesFindsItsCandidatesByHash) {
    auto build = [](int n, int changed) {
        tracked_ptr<gnode> r = named_node("root");
        for (int i = 0; i < n; ++i) {
            auto [a, b] = two_cycle();
            a->name = string(("a" + std::to_string(i)).c_str());
            b->name = string(i == changed ? "changed" : ("b" + std::to_string(i)).c_str());
            r->linked.insert(i % 2 ? a : b);
        }
        return r;
    };
    const tracked_ptr<gnode> x = build(40, -1);
    const tracked_ptr<gnode> y = build(40, -1);
    EXPECT_TRUE(deep_equal(x, y));
    EXPECT_EQ(deep_hash(x), deep_hash(y));
    const tracked_ptr<gnode> z = build(40, 17);
    EXPECT_FALSE(deep_equal(x, z));
    EXPECT_NE(deep_hash(x), deep_hash(z));
    // a hasher used for many values in turn (the set's): an object hashed
    // in one call (its cycle met there) keeps the final hash for the
    // next; every element's hash as the hash of the element alone
    for (const auto& e : y->linked) {
        bool found = false;
        for (const auto& f : x->linked) {
            found |= deep_hash(e) == deep_hash(f);
        }
        EXPECT_TRUE(found) << e->name.as_string_view();
    }
}

namespace {
    // The shapes of the reviewer's differential probe (every kind a
    // pointer may hide in: a variant, an optional, a map's value, a set, a
    // sequence, a record's last field), graphs of 1 to 6 nodes with
    // pointers chosen at random: cycles of every length, objects shared
    enum class lv { a, b, c };

    struct inner_rec {
        int32_t x = 0;
        string s;
        lv e = lv::a;
        sgcl::vector<int32_t> v;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("s", s);
            f.add("e", e).names({"A", "B", "C"});
            f.add("v", v);
        }
    };

    struct rnode;

    struct tail_rec {
        int32_t a = 0;
        sgcl::vector<tracked_ptr<rnode>> last;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("last", last);
        }
    };

    struct rnode {
        string name;
        int64_t n = 0;
        inner_rec ir;
        optional<int32_t> oi;
        variant<int32_t, string, inner_rec> var;
        variant<int32_t, tracked_ptr<rnode>> vptr;
        optional<tracked_ptr<rnode>> optr;
        sgcl::map<string, int32_t> mflat;
        sgcl::map<string, tracked_ptr<rnode>> mptr;
        sgcl::map<string, variant<int32_t, tracked_ptr<rnode>>> mmix;
        sgcl::set<tracked_ptr<rnode>> sptr;
        sgcl::set<string> sflat;
        sgcl::vector<tracked_ptr<rnode>> next;
        tail_rec tr;
        tracked_ptr<rnode> back;

        void describe(field_list& f) {
            f.add("name", name);
            f.add("n", n);
            f.add("ir", ir);
            f.add("oi", oi);
            f.add("var", var);
            f.add("vptr", vptr);
            f.add("optr", optr);
            f.add("mflat", mflat);
            f.add("mptr", mptr);
            f.add("mmix", mmix);
            f.add("sptr", sptr);
            f.add("sflat", sflat);
            f.add("next", next);
            f.add("tr", tr);
            f.add("back", back);
        }
    };

    struct rng {
        uint64_t s;

        uint32_t operator()(uint32_t n) {
            s = s * 6364136223846793005ull + 1442695040888963407ull;
            return n ? uint32_t((s >> 33) % n) : 0;
        }
    };

    string word(rng& r) {
        static const char* w[] = {"", "a", "b", "ab", "q"};
        return string(w[r(5)]);
    }

    // The graph of a seed; its first node returned. Built twice from one
    // seed: the same shape at other addresses (a set of pointers in
    // another order)
    tracked_ptr<rnode> random_graph(uint64_t seed) {
        rng r{seed};
        const int k = 1 + int(r(6));
        sgcl::vector<tracked_ptr<rnode>> all;
        for (int i = 0; i < k; ++i) {
            all.push_back(make_tracked<rnode>());
        }
        auto pick = [&]() -> tracked_ptr<rnode> {
            const uint32_t c = r(uint32_t(k) + 2);
            return c < uint32_t(k) ? all[c] : tracked_ptr<rnode>();
        };
        for (int i = 0; i < k; ++i) {
            rnode& x = *all[size_t(i)];
            if (r(2)) {
                x.name = word(r);
            }
            x.n = int64_t(r(3));
            if (r(2)) {
                x.ir.x = int32_t(r(3));
                x.ir.s = word(r);
                x.ir.e = lv(r(3));
            }
            if (r(2)) {
                x.oi = int32_t(r(3));
            }
            switch (r(3)) {
                case 0: x.var = int32_t(r(3)); break;
                case 1: x.var = word(r); break;
                default: { inner_rec q; q.x = int32_t(r(3)); x.var = q; }
            }
            if (r(2)) {
                x.vptr = pick();
            } else {
                x.vptr = int32_t(r(3));
            }
            if (r(2)) {
                x.optr = pick();
            }
            for (uint32_t j = r(3); j > 0; --j) {
                x.mflat.insert_or_assign(word(r), int32_t(r(3)));
            }
            for (uint32_t j = r(4); j > 0; --j) {
                x.mptr.insert_or_assign(word(r), pick());
            }
            for (uint32_t j = r(3); j > 0; --j) {
                if (r(2)) {
                    x.mmix.insert_or_assign(word(r), variant<int32_t, tracked_ptr<rnode>>(pick()));
                } else {
                    x.mmix.insert_or_assign(word(r), variant<int32_t, tracked_ptr<rnode>>(int32_t(r(3))));
                }
            }
            for (uint32_t j = r(3); j > 0; --j) {
                tracked_ptr<rnode> t = pick();
                if (t) {
                    x.sptr.insert(t);
                }
            }
            for (uint32_t j = r(3); j > 0; --j) {
                x.sflat.insert(word(r));
            }
            for (uint32_t j = r(4); j > 0; --j) {
                x.next.push_back(pick());
            }
            x.tr.a = int32_t(r(2));
            for (uint32_t j = r(3); j > 0; --j) {
                x.tr.last.push_back(pick());
            }
            if (r(3)) {
                x.back = pick();
            }
        }
        return all[0];
    }
}

// Random graphs of up to 6 nodes (most with cycles): a graph built twice
// from its seed and its clone are deep_equal and hash alike; a field
// changed in a node the root reaches changes the hash. The old hash
// differed for clone(v) in 3 to 10 % of such graphs
TEST(GraphHash_Tests, RandomGraphsHashAsTheirClonesAndCopies) {
    int differ_clone = 0, differ_copy = 0;
    for (uint64_t s = 0; s < 1500; ++s) {
        const tracked_ptr<rnode> a = random_graph(s * 7919 + 1);
        const tracked_ptr<rnode> b = random_graph(s * 7919 + 1);
        const tracked_ptr<rnode> c = clone(a);
        ASSERT_TRUE(deep_equal(a, b)) << s;
        ASSERT_TRUE(deep_equal(a, c)) << s;
        const size_t h = deep_hash(a);
        differ_copy += deep_hash(b) != h;
        differ_clone += deep_hash(c) != h;
        if (deep_hash(c) != h || deep_hash(b) != h) {
            ADD_FAILURE() << "seed " << s << ": " << debug_string(a).as_string_view();
        }
        // the root's own number changed: another hash
        c->n += 7;
        EXPECT_NE(deep_hash(c), h) << s;
    }
    EXPECT_EQ(differ_copy, 0);
    EXPECT_EQ(differ_clone, 0);
}

namespace {
    // graph_fuzz's node (tests/encoding/fuzz/graph_fuzz.cpp), to read its
    // regression inputs
    struct fnode;

    struct by_name {
        bool operator()(const tracked_ptr<fnode>& a, const tracked_ptr<fnode>& b) const noexcept;
    };

    struct fnode {
        string name;
        int64_t n = 0;
        sgcl::vector<tracked_ptr<fnode>> next;
        tracked_ptr<fnode> back;
        sgcl::map<string, tracked_ptr<fnode>> named;
        sgcl::set<tracked_ptr<fnode>> linked;
        sgcl::sorted_set<tracked_ptr<fnode>, by_name> ordered;

        void describe(field_list& f) {
            f.add("name", name).number(1).length(0, 8);
            f.add("n", n).number(2).min(-5).max(5);
            f.add("next", next).number(3);
            f.add("back", back).number(4);
            f.add("named", named).number(5);
            f.add("linked", linked).number(6);
            f.add("ordered", ordered).number(7);
        }
    };

    bool by_name::operator()(const tracked_ptr<fnode>& a, const tracked_ptr<fnode>& b) const noexcept {
        if (!a || !b) {
            return !a && b;
        }
        return a->name.as_string_view() < b->name.as_string_view();
    }
}

// graph_fuzz's input that stopped it: a graph read from CBOR, encoded and
// read again (a hash set's or map's elements in another order) is
// deep_equal to it and now hashes alike, as does its clone. The input as
// the fuzzer found it holds a map's key of bytes, which the reader took
// for the map's end, reading what followed as the record's fields; it is
// refused since package 1493, and the graph it was read as then (written
// by the old reader's encode, regression-cyclic-hash-read) is the input
TEST(GraphHash_Tests, FuzzInputReadBackHashesAlike) {
    {
        std::ifstream found(source_root() / "tests/encoding/fuzz/seeds/graph/regression-cyclic-hash", std::ios::binary);
        ASSERT_TRUE(found.good());
        const std::vector<char> data((std::istreambuf_iterator<char>(found)), std::istreambuf_iterator<char>());
        ASSERT_GT(data.size(), 1u);
        auto refused = cbor::decode<tracked_ptr<fnode>>(sgcl::span<const byte>(reinterpret_cast<const byte*>(data.data()) + 1, data.size() - 1));
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), errc::type_mismatch);
        EXPECT_EQ(refused.error().offset(), 18u);
    }
    std::ifstream in(source_root() / "tests/encoding/fuzz/seeds/graph/regression-cyclic-hash-read", std::ios::binary);
    ASSERT_TRUE(in.good());
    const std::vector<char> data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_GT(data.size(), 1u);
    ASSERT_EQ(uint8_t(data[0]) & 15, 0);   // the mode: a graph of nodes, max_depth 512
    const sgcl::span<const byte> bytes(reinterpret_cast<const byte*>(data.data()) + 1, data.size() - 1);
    cbor::options o;
    o.max_depth = 512;
    auto v = cbor::decode<tracked_ptr<fnode>>(bytes, o);
    ASSERT_TRUE(bool(v)) << v.error().message();
    auto encoded = cbor::encode(*v);
    ASSERT_TRUE(bool(encoded));
    const sgcl::vector<byte> again = *encoded;
    cbor::options wide = o;
    wide.max_depth = 4096;
    auto back = cbor::decode<tracked_ptr<fnode>>(sgcl::span<const byte>(again.data(), again.size()), wide);
    ASSERT_TRUE(bool(back));
    ASSERT_TRUE(deep_equal(*back, *v));
    EXPECT_EQ(deep_hash(*back), deep_hash(*v));
    const tracked_ptr<fnode> c = clone(*v);
    EXPECT_EQ(deep_hash(c), deep_hash(*v));
}

// Values without cycles hash as the walk alone hashed them: an object 8
// mixed with its value's hash, the same through a pointer and as the
// value under it, a shared object as an equal copy
TEST(GraphHash_Tests, ValuesWithoutCyclesAsBefore) {
    tracked_ptr<gnode> leaf = named_node("L");
    tracked_ptr<gnode> r1 = named_node("R");
    r1->back = leaf;
    r1->named.insert_or_assign(string("x"), leaf);
    tracked_ptr<gnode> r2 = named_node("R");
    r2->back = named_node("L");
    r2->named.insert_or_assign(string("x"), named_node("L"));
    EXPECT_EQ(deep_hash(r1), deep_hash(r2));
    EXPECT_EQ(deep_hash(*r1), deep_hash(*r2));
    EXPECT_NE(deep_hash(r1), deep_hash(*r1));   // a pointer to it is another value
    // the same value in a cycle: another hash than without it
    auto [a, b] = two_cycle();
    tracked_ptr<gnode> c = named_node("A");
    c->back = named_node("B");
    EXPECT_FALSE(deep_equal(a, c));
    EXPECT_NE(deep_hash(a), deep_hash(c));
}

namespace {
    // n nodes, each the back of the one before: a walk n levels deep
    tracked_ptr<gnode> chain_of(size_t n) {
        tracked_ptr<gnode> head = named_node("N");
        tracked_ptr<gnode> at = head;
        for (size_t i = 1; i < n; ++i) {
            at->back = named_node("N");
            at = at->back;
        }
        return head;
    }
}

// The walk's memory a level of a deep value (its frames and parts, the
// stacks doubling), with the views over the parts kept apart and none held
// when no view is in force (GraphHash::_part_views): measured 163.8 B of
// peak and 213.0 B allocated a level (Release, n = 4000 and 16000). With the
// views in each part and each frame (the c1-mapper merge fb13ef80b up to
// c6e7c7b25) 180.2 and 237.6: the bounds lie between
TEST(GraphHash_Tests, DeepValueTakesAFrameAndAPartALevel) {
    auto f = [](const tracked_ptr<gnode>& v) { return deep_hash(v); };
    EXPECT_MEMORY_LINEAR(chain_of, f, memory_linearity::Options{.n = 4000, .peak_per_unit = 172, .allocated_per_unit = 225, .which = memory_linearity::memory::unmanaged});
}

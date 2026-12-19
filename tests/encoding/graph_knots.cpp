//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tools over describe where one address is several objects, and where
// sets of pointers lead back to what is being compared (DESIGN 1653, round 1)
#include <sgcl/concurrent.h>
#include <tests/encoding/common.h>
#include <tests/encoding/graph_knots.h>
#include <tests/types.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace graph_knots_tests {
    using namespace sgcl;
    using namespace sgcl::encoding;
    using sgcl::map;
    using sgcl::pair;
    using sgcl::set;
    using sgcl::vector;

    struct shape {
        int id = 1;

        void describe(field_list& f) {
            f.add("id", id).number(1);
        }
    };

    struct circle : shape {
        int r = 5;
        string name;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("r", r).number(2).max(5);
            f.add("name", name).number(3);
        }
    };

    // A base whose text is long
    struct titled {
        string title;

        void describe(field_list& f) {
            f.add("title", title);
        }
    };

    struct page : titled {
        int r = 5;

        void describe(field_list& f) {
            f.add("title", title);
            f.add("r", r);
        }
    };

    struct part {
        int n = 3;

        void describe(field_list& f) {
            f.add("n", n).number(1);
        }
    };

    struct owner {
        part first;
        int v = 5;

        void describe(field_list& f) {
            f.add("first", first).number(1);
            f.add("v", v).number(2).max(5);
        }
    };

    // Two fields that lead to one address by pointers of two types, in
    // either order
    template<class A, class B>
    struct two {
        A a;
        B b;

        void describe(field_list& f) {
            f.add("a", a).number(1);
            f.add("b", b).number(2);
        }
    };

    tracked_ptr<circle> round_of(int r) {
        tracked_ptr<circle> c = make_tracked<circle>();
        c->r = r;
        return c;
    }

    tracked_ptr<owner> owner_of(int v) {
        tracked_ptr<owner> o = make_tracked<owner>();
        o->v = v;
        return o;
    }

    tracked_ptr<part> part_of(const tracked_ptr<owner>& o) {
        return tracked_ptr<part>(&o->first);
    }

    // Objects of a number and a set of pointers to others of them
    struct ringed {
        int v = 0;
        set<tracked_ptr<ringed>> s;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("s", s);
        }
    };

    using ringeds = vector<tracked_ptr<ringed>>;

    // The shapes: two links each at random, a ring of the next two, each of
    // all the others
    enum class linked { random, ring, all };

    ringeds graph(linked as, size_t n, unsigned seed) {
        std::mt19937 r(seed);
        ringeds a;
        for (size_t i = 0; i < n; ++i) {
            a.push_back(make_tracked<ringed>());
        }
        for (size_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < (as == linked::all ? n : 2); ++j) {
                const size_t to = as == linked::random ? r() % n : as == linked::ring ? (i + 1 + j) % n : j;
                if (as != linked::all || to != i) {
                    a[i]->s.insert(a[to]);
                }
            }
        }
        return a;
    }

    // The largest relation no difference refutes, by classes (as
    // graph_knots::model has them), over both graphs
    bool equal_by_classes(const ringeds& a, const ringeds& b) {
        std::map<const ringed*, size_t> of;
        for (const ringeds* g : {&a, &b}) {
            for (const auto& x : *g) {
                of[x.get()] = 0;
            }
        }
        for (size_t had = 0;;) {
            std::map<std::vector<size_t>, size_t> classes;
            std::map<const ringed*, size_t> next;
            for (const auto& [x, c] : of) {
                std::vector<size_t> k;
                for (const auto& e : x->s) {
                    k.push_back(of[e.get()]);
                }
                std::sort(k.begin(), k.end());
                k.push_back(size_t(x->v));
                next[x] = classes.emplace(k, classes.size()).first->second;
            }
            of = next;
            if (classes.size() == had) {
                return of[a[0].get()] == of[b[0].get()];
            }
            had = classes.size();
        }
    }

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    template<class T>
    std::string changes(const T& a, const T& b) {
        std::string s;
        for (const field_change& c : diff_fields(a, b)) {
            s += text(c.path) + ": " + text(c.before) + " -> " + text(c.after) + "\n";
        }
        return s;
    }

    // One value's fields equal but for what the derived (the owner's) own
    // field holds: the field that reaches it differs, the other does not
    template<class A, class B>
    void one_differs(const two<A, B>& x, const two<A, B>& y, const std::string& expected) {
        EXPECT_FALSE(deep_equal(x, y)) << expected;
        EXPECT_EQ(changes(x, y), expected);
        EXPECT_TRUE(deep_equal(x, x));
    }
}

// A pointer to a base and one to the derived object, a pointer to a first
// member and one to its owner: two objects each, whatever comes first
TEST(GraphKnots, TwoTypesAtOneAddressAreTwoObjects) {
    using namespace graph_knots_tests;
    using base = tracked_ptr<shape>;
    using derived = tracked_ptr<circle>;
    const derived x = round_of(5), y = round_of(6);
    one_differs<base, derived>({x, x}, {y, y}, "/b/r: 5 -> 6\n");
    one_differs<derived, base>({x, x}, {y, y}, "/a/r: 5 -> 6\n");
    one_differs<set<base>, set<derived>>({{x}, {x}}, {{y}, {y}}, "/b: [{id: 1, r: 5, name: \"\"}] -> [{id: 1, r: 6, name: \"\"}]\n");
    one_differs<pair<base, int>, pair<derived, int>>({{x, 1}, {x, 1}}, {{y, 1}, {y, 1}}, "/b: ({id: 1, r: 5, name: \"\"}, 1) -> ({id: 1, r: 6, name: \"\"}, 1)\n");
    const tracked_ptr<owner> o = owner_of(5), p = owner_of(6);
    using member = tracked_ptr<part>;
    using whole = tracked_ptr<owner>;
    one_differs<member, whole>({part_of(o), o}, {part_of(p), p}, "/b/v: 5 -> 6\n");
    one_differs<set<member>, set<whole>>({{part_of(o)}, {o}}, {{part_of(p)}, {p}}, "/b: [{first: {n: 3}, v: 5}] -> [{first: {n: 3}, v: 6}]\n");
    // a number that is the first member of a first member
    using number = tracked_ptr<int>;
    one_differs<set<number>, set<whole>>({{number(&o->first.n)}, {o}}, {{number(&p->first.n)}, {p}},
                                         "/b: [{first: {n: 3}, v: 5}] -> [{first: {n: 3}, v: 6}]\n");
    // the hashes: one memo for both
    EXPECT_NE(deep_hash(two<base, derived>{x, x}), deep_hash(two<base, derived>{y, y}));
    EXPECT_EQ(deep_hash(two<base, derived>{x, x}), deep_hash(two<base, derived>{round_of(5), round_of(5)}));
    // the texts: each written whole, a mark where one type is met twice
    EXPECT_EQ(text(debug_string(two<base, derived>{x, x})), "{a: {id: 1}, b: {id: 1, r: 5, name: \"\"}}");
    EXPECT_EQ(text(debug_string(two<vector<base>, vector<derived>>{{x, x}, {x, x}})), "{a: [#1={id: 1}, #1#], b: [#2={id: 1, r: 5, name: \"\"}, #2#]}");
    EXPECT_EQ(text(debug_string(two<whole, member>{o, part_of(o)})), "{a: {first: {n: 3}, v: 5}, b: {n: 3}}");
}

// A set that is the first member of the object its pointer leads to lies at
// the object's address, and is another value
TEST(GraphKnots, AValueAtAnObjectsAddressIsNotThatObject) {
    using namespace graph_knots_tests;
    using graph_knots::knot;
    const tracked_ptr<knot> a = make_tracked<knot>(), b = make_tracked<knot>();
    a->links.insert(a);
    b->links.insert(b);
    b->v = 1;
    ASSERT_EQ(static_cast<const void*>(&a->links), static_cast<const void*>(a.get()));
    EXPECT_EQ(text(debug_string(a->links)), "[#1={links: [#1#], id: 0, v: 0, next: null, tie: null, all: [], tags: [], rows: []}]");
    EXPECT_EQ(changes(*a, *b), "/links: [#1={links: [#1#], id: 0, v: 0, next: null, tie: null, all: [], tags: [], rows: []}] -> "
                               "[#1={links: [#1#], id: 0, v: 1, next: null, tie: null, all: [], tags: [], rows: []}]\n/v: 0 -> 1\n");
}

// Past the bound of the characters written again a text refers to an earlier
// change by the object of its own type
TEST(GraphKnots, AReferenceNamesTheObjectOfItsType) {
    using namespace graph_knots_tests;
    using row = two<pair<tracked_ptr<titled>, int>, pair<tracked_ptr<page>, int>>;
    const tracked_ptr<page> x = make_tracked<page>(), y = make_tracked<page>();
    x->title = string(std::string(40'000, 'n'));
    y->title = string(std::string(40'000, 'm'));
    vector<row> a, b;
    for (int i = 0; i < 4; ++i) {
        a.push_back(row{{x, 0}, {x, 0}});
        b.push_back(row{{y, 0}, {y, 0}});
    }
    const auto d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 8u);
    size_t references = 0;
    for (const field_change& c : d) {
        const std::string after = text(c.after);
        if (after.find('#') == std::string::npos) {
            EXPECT_EQ(after.find("r: ") != std::string::npos, c.path.as_string_view().ends_with("/b")) << c.path;
            continue;
        }
        ++references;
        const size_t from = after.find("#(") + 2;
        const std::string named = after.substr(from, after.find(")#") - from);
        EXPECT_EQ(named.substr(named.size() - 2), text(c.path).substr(c.path.size() - 2)) << text(c.path) << " " << after;
    }
    EXPECT_GT(references, 0u);
}

TEST(GraphKnots, ValidateChecksEachType) {
    using namespace graph_knots_tests;
    const tracked_ptr<circle> x = round_of(9);
    const tracked_ptr<owner> o = owner_of(9);
    auto paths = [](const auto& v) {
        std::string s;
        for (const auto& e : validate(v)) {
            s += text(e.path()) + " ";
        }
        return s;
    };
    EXPECT_EQ(paths(two<tracked_ptr<shape>, tracked_ptr<circle>>{x, x}), "/b/r ");
    EXPECT_EQ(paths(two<tracked_ptr<circle>, tracked_ptr<shape>>{x, x}), "/a/r ");
    EXPECT_EQ(paths(two<tracked_ptr<part>, tracked_ptr<owner>>{part_of(o), o}), "/b/v ");
    EXPECT_EQ(paths(two<vector<tracked_ptr<circle>>, int>{{x, x}, 0}), "/a/0/r ");   // one of a type checked once
}

// Both written whole, a reference only to an object of the same type; read
// back to what was written
TEST(GraphKnots, CborWritesEachType) {
    using namespace graph_knots_tests;
    auto back = [](const auto& v, const std::string& expected) {
        const auto b = cbor::encode(v);
        ASSERT_TRUE(b.has_value());
        EXPECT_EQ(text(hex::encode(*b)), expected);
        const auto r = cbor::decode<std::remove_cvref_t<decltype(v)>>(*b);
        ASSERT_TRUE(r.has_value()) << text(r.error().message());
        EXPECT_TRUE(deep_equal(v, *r)) << text(debug_string(v)) << "\n" << text(debug_string(*r));
    };
    const tracked_ptr<circle> x = round_of(9);
    back(two<tracked_ptr<shape>, tracked_ptr<circle>>{x, x}, "a201a1010102a30101020903" "60");
    back(two<tracked_ptr<circle>, tracked_ptr<shape>>{x, x}, "a201a3010102090360" "02a10101");
    const tracked_ptr<owner> o = owner_of(9);
    back(two<tracked_ptr<part>, tracked_ptr<owner>>{part_of(o), o}, "a201a1010302a201a101030209");
    back(two<tracked_ptr<owner>, tracked_ptr<part>>{o, part_of(o)}, "a201a201a10103020902a10103");
    // one type twice (28 and 29 its mark), the other once
    back(two<vector<tracked_ptr<shape>>, tracked_ptr<circle>>{{x, x}, x}, "a20182d81ca10101d81d0002a3010102090360");
}

// A pointer to a base or to a first member shares the copy of the whole
// object where that copy stands when it is met; met first, it has a copy of
// what it leads to, and the whole object one of its own
TEST(GraphKnots, CloneCopiesTheWholeObject) {
    using namespace graph_knots_tests;
    const tracked_ptr<circle> x = round_of(9);
    {
        auto c = clone(two<tracked_ptr<circle>, tracked_ptr<shape>>{x, x});
        EXPECT_TRUE(c.a.type() == typeid(circle));
        EXPECT_TRUE(c.b.type() == typeid(circle));
        ASSERT_EQ(static_cast<shape*>(c.a.get()), c.b.get());
        c.b->id = 17;
        EXPECT_EQ(c.a->id, 17);
        EXPECT_EQ(x->id, 1);
    }
    {
        auto c = clone(two<tracked_ptr<shape>, tracked_ptr<circle>>{x, x});
        EXPECT_TRUE(c.a.type() == typeid(shape));
        EXPECT_TRUE(c.b.type() == typeid(circle));
        EXPECT_NE(static_cast<shape*>(c.b.get()), c.a.get());
        EXPECT_EQ(c.b->r, 9);
        c.b->r = 8;
        EXPECT_EQ(x->r, 9);
    }
    const tracked_ptr<owner> o = owner_of(9);
    {
        auto c = clone(two<tracked_ptr<owner>, tracked_ptr<part>>{o, part_of(o)});
        EXPECT_TRUE(c.a.type() == typeid(owner));
        EXPECT_TRUE(c.b.type() == typeid(owner));
        ASSERT_EQ(&c.a->first, c.b.get());
        c.b->n = 17;
        EXPECT_EQ(c.a->first.n, 17);
        EXPECT_EQ(o->first.n, 3);
    }
    {
        auto c = clone(two<tracked_ptr<part>, tracked_ptr<owner>>{part_of(o), o});
        EXPECT_TRUE(c.a.type() == typeid(part));
        EXPECT_TRUE(c.b.type() == typeid(owner));
        EXPECT_NE(&c.b->first, c.a.get());
        EXPECT_EQ(c.b->v, 9);
    }
    // elements of a set: filled at once; past the stack: kept by their objects
    for (const bool places : {false, true}) {
        sgcl::encoding::detail::graph_walks_by_places = places;
        auto c = clone(two<set<tracked_ptr<circle>>, set<tracked_ptr<shape>>>{{x}, {x}});
        auto d = clone(two<set<tracked_ptr<shape>>, set<tracked_ptr<circle>>>{{x}, {x}});
        sgcl::encoding::detail::graph_walks_by_places = false;
        EXPECT_EQ(static_cast<shape*>(c.a.begin()->get()), c.b.begin()->get()) << places;
        EXPECT_TRUE(c.b.begin()->type() == typeid(circle)) << places;
        EXPECT_TRUE(d.a.begin()->type() == typeid(shape)) << places;
        EXPECT_TRUE(d.b.begin()->type() == typeid(circle)) << places;
        EXPECT_EQ((*d.b.begin())->r, 9) << places;
    }
}

// Random graphs whose addresses are several objects, with cycles through
// sets (of pointers, of values that hold them), pointers and lists, and a
// second value of the same bytes but one bit, or two whose fields lead into
// one graph: deep_equal is the model's answer, diff_fields compares each field
// as deep_equal of it alone does, whatever it compared before; they read no
// more than the objects allow; a set changed meanwhile is never read
// where an element left it
TEST(GraphKnots, EveryAnswerIsTheModels) {
    using namespace graph_knots;
    const tracked_ptr<counted> view = make_tracked<counted>();
    std::mt19937 rnd(1653);
    size_t equal = 0, unequal = 0, refused = 0;
    for (int round = 0; round < 1200; ++round) {
        uint8_t data[400];
        const size_t size = 8 + rnd() % (sizeof data - 8);
        const bool few = rnd() % 2, alike = rnd() % 2;
        for (uint8_t& x : data) {
            x = uint8_t(rnd());
            x &= few && rnd() % 3 ? 0x0f : 0xff;   // few links
        }
        for (size_t i = 2; alike && i < MostObjects + 2; ++i) {
            data[i] &= rnd() % 8 ? 0xf9 : 0xff;   // objects alike but for a few
        }
        bytes in{data, size};
        const made a = build(in);
        in.changed = 1 + rnd() % (a.objects + 3 * a.links);
        in.by = uint8_t(1u << (rnd() % 8));
        const made b = build(in);
        ASSERT_EQ(work_is_wrong(a, b.d, *view), "") << round;
        ASSERT_EQ(work_is_wrong(a, a.other, *view), "") << round;
        ASSERT_EQ(work_is_wrong(a, clone(a.other), *view), "") << round;   // its sets' elements in another order
        ASSERT_EQ(diff_is_wrong(a.d, b.d), "") << round;
        ASSERT_EQ(diff_is_wrong(a.d, a.other), "") << round;
        if (round % 4 == 0) {
            ASSERT_EQ(value_is_wrong(a.d), "") << round;
            ASSERT_EQ(limit_is_wrong(a.d, a.d.one), "") << round;
        }
        for (const bool by_value : {false, true}) {
            outcome what;
            ASSERT_EQ(change_is_wrong(a.d, a.other, uint8_t(rnd()), rnd(), by_value, what), "") << round;
            refused += what == outcome::refused;
        }
        (deep_equal(a.d, b.d) ? equal : unequal) += 1;
    }
    EXPECT_GT(equal, 150u);
    EXPECT_GT(unequal, 150u);
    EXPECT_GT(refused, 15u);
}

// The answers of the code before the classes (DESIGN 1656), which compared
// pair by pair, over graphs of at most 24 objects, what it could compare in
// time: deep_equal of two, and diff_fields' paths, by calls and by places,
// summed as that code gave them
TEST(GraphKnots, EveryAnswerIsTheOneBeforeClasses) {
    using namespace graph_knots;
    std::mt19937 rnd(1656);
    uint64_t sum = 14695981039346656037ull;   // FNV-1a
    auto add = [&](std::string_view s) {
        for (const char c : s) {
            sum = (sum ^ uint8_t(c)) * 1099511628211ull;
        }
    };
    for (int round = 0; round < 3000; ++round) {
        uint8_t data[200];
        const bool few = rnd() % 2;
        for (uint8_t& x : data) {
            x = uint8_t(rnd());
            x &= few && rnd() % 3 ? 0x0f : 0xff;
        }
        bytes in{data, sizeof data};
        const made a = build(in, 24);
        in.changed = 1 + rnd() % (a.objects + 3 * a.links);
        in.by = uint8_t(1u << (rnd() % 8));
        const made b = build(in, 24);
        sgcl::encoding::detail::graph_walks_by_places = round % 2;
        for (const drawing* y : {&b.d, &a.other}) {
            add(deep_equal(a.d, *y) ? "equal\n" : "unequal\n");
            for (const field_change& c : diff_fields(a.d, *y)) {
                add(c.path.as_string_view());
                add("\n");
            }
        }
        sgcl::encoding::detail::graph_walks_by_places = false;
    }
    EXPECT_EQ(sum, 9990573901575830355ull);
}

// Sets of pointers that lead back to what is being compared: the objects read
// are linear in their number, whatever the shape (most_reads_of, n of each
// graph), and so are the candidates looked at in the links: each pair opened
// looks at its set's elements, and the failed are at most 8 times those. The
// parting of the classes steps once through a link each time the class it
// leads to has halved, and sorts what it met. The code before DESIGN 1656 read
// 2 991 506 objects at 100 of the random graphs, the one before DESIGN 1653
// more than 3 000 000 at 12
TEST(GraphKnots, WorkOverSetsInCyclesIsBounded) {
    using namespace graph_knots_tests;
    static size_t reads, most;
    const mapper_view<ringed> view({{"v", [](const ringed& x) {
                                         if (++reads > most) {
                                             throw std::runtime_error("more objects read than the bound");
                                         }
                                         return x.v;
                                     }},
                                    {"s", &ringed::s}});
    size_t equal = 0, unequal = 0;
    for (const linked as : {linked::random, linked::ring, linked::all}) {
        for (const size_t n : {size_t(12), size_t(25), size_t(100), size_t(400)}) {
            const size_t links = n * (as == linked::all ? n - 1 : 2), one = links / n;
            most = graph_knots::most_reads_of(2 * n, 2 * n);
            for (unsigned seed = 0; seed < (as != linked::random ? 1u : n < 400 ? 100u : 20u); ++seed) {
                for (const bool differ : {false, true}) {
                    const ringeds a = graph(as, n, seed), b = graph(as, n, seed);
                    b[n - 1]->v = differ;
                    const bool truth = equal_by_classes(a, b);
                    for (const bool places : {false, true}) {
                        sgcl::encoding::detail::graph_walks_by_places = places;
                        reads = 0;
                        bool same = false;
                        std::string ended;
                        const graph_knots::looks did = graph_knots::looked_in([&] {
                            try {
                                same = deep_equal(a[0], b[0], view);
                            } catch (const std::runtime_error& e) {
                                ended = e.what();
                            }
                        });
                        sgcl::encoding::detail::graph_walks_by_places = false;
                        ASSERT_EQ(ended, "") << int(as) << " " << n << " " << seed;
                        ASSERT_EQ(same, truth) << int(as) << " " << n << " " << seed;
                        (same ? equal : unequal) += 1;
                        EXPECT_LE(did.candidates, 9 * one * (4 * 2 * n + 320) + 256) << int(as) << " " << n << " " << seed;
                        EXPECT_LE(did.steps, 4 * (links + n) * size_t(std::bit_width(2 * n))) << int(as) << " " << n << " " << seed;
                        if (!differ && as != linked::all) {
                            EXPECT_LE(reads, 2 * n);   // equal, of one shape: each object once
                        }
                    }
                }
            }
        }
    }
    EXPECT_GT(equal, 400u);
    EXPECT_GT(unequal, 200u);
}

// A ring of p objects and one of q, of one value, are equal, and by pairs
// each object of one meets each of the other where p and q have no common
// divisor: p * q pairs, with no set at all. Linear now
TEST(GraphKnots, RingsOfTwoLengthsAreLinear) {
    using namespace graph_knots;
    static size_t count, most;
    const mapper_view<knot> view{{"id", [](const knot& k) {
                                      if (++count > most) {
                                          throw std::runtime_error("more objects read than the bound");
                                      }
                                      return k.id;
                                  }},
                                 {"next", &knot::next}};
    auto ring = [](size_t n, int last) {
        const tracked_ptr<knot> first = make_tracked<knot>();
        tracked_ptr<knot> at = first;
        for (size_t i = 1; i < n; ++i) {
            at->next = make_tracked<knot>();
            at = at->next;
        }
        at->id = last;
        at->next = first;
        return first;
    };
    for (const size_t n : {size_t(100), size_t(400), size_t(1600)}) {
        most = most_reads_of(2 * n + 1, 2 * n + 1);
        for (const bool differ : {false, true}) {
            const auto a = ring(n, 0), b = ring(n + 1, differ);
            count = 0;
            EXPECT_EQ(deep_equal(a, b, view), !differ) << n;
            // and as fields that diff_fields compares whole
            const pair<tracked_ptr<knot>, int> x{a, 1}, y{b, 1};
            count = 0;
            EXPECT_EQ(diff_fields(x, y, view).empty(), !differ) << n;
            if (!differ) {
                // and gone through field by field
                count = 0;
                EXPECT_TRUE(diff_fields(a, b, view).empty()) << n;
            }
        }
    }
    // A difference is met under each object of the other ring, as ever: at
    // the steps that end at b's last object, each with its path
    const size_t p = 40;
    const auto a = ring(p, 0), b = ring(p + 1, 1);
    std::string expected, got;
    for (size_t step = p; step < p * (p + 1); step += p + 1) {
        for (size_t i = 0; i < step; ++i) {
            expected += "/next";
        }
        expected += "/id\n";
    }
    most = SIZE_MAX;
    for (const field_change& c : diff_fields(a, b, view)) {
        got += std::string(c.path.as_string_view()) + "\n";
    }
    EXPECT_EQ(got, expected);
}

// Trees whose objects hold their children in sets of two, the leaves' numbers
// apart: an object is unequal to its twin's sibling only at the leaves, so by
// pairs all under it is read again at each level above, and the work grows
// with the levels, with no cycle. Linear now
TEST(GraphKnots, TreesOfSmallSetsAreLinear) {
    using namespace graph_knots;
    static size_t count, most;
    const mapper_view<knot> view{{"id", [](const knot& k) {
                                      if (++count > most) {
                                          throw std::runtime_error("more objects read than the bound");
                                      }
                                      return k.id;
                                  }},
                                 {"links", &knot::links}};
    auto tree = [](int levels, std::mt19937 order) {
        vector<tracked_ptr<knot>> here;
        for (int i = 0; i < 1 << levels; ++i) {
            here.push_back(make_tracked<knot>());
        }
        std::shuffle(here.begin(), here.end(), order);   // the sets' order is their addresses'
        for (size_t i = 0; i < here.size(); ++i) {
            here[i]->id = int(i);
        }
        while (here.size() > 1) {
            vector<tracked_ptr<knot>> above;
            for (size_t i = 0; i < here.size() / 2; ++i) {
                above.push_back(make_tracked<knot>());
            }
            std::shuffle(above.begin(), above.end(), order);
            for (size_t i = 0; i < here.size(); ++i) {
                above[i / 2]->links.insert(here[i]);
            }
            here = above;
        }
        return here[0];
    };
    for (const int levels : {6, 10, 14}) {
        const size_t n = size_t(2) << levels;
        most = most_reads_of(2 * n, 2 * n);
        const auto a = tree(levels, std::mt19937(1)), b = tree(levels, std::mt19937(2));
        for (const bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            count = 0;
            bool same = false;
            EXPECT_NO_THROW(same = deep_equal(a, b, view)) << levels;
            sgcl::encoding::detail::graph_walks_by_places = false;
            EXPECT_TRUE(same) << levels << " " << places;
        }
    }
}

// Two objects that differ, each holding a set that leads back to it: while
// they are taken as equal a set's element may take the candidate another
// needs, and the sets, equal by themselves, seem to differ. What the first
// field found must not stand for the second. The elements' order is their
// addresses', so over many graphs
TEST(GraphKnots, ADifferenceFoundUnderAFalsePairDoesNotStay) {
    using namespace graph_knots;
    for (int round = 0; round < 200; ++round) {
        const tracked_ptr<knot> a = make_tracked<knot>(), b = make_tracked<knot>(), p = make_tracked<knot>(), q = make_tracked<knot>();
        auto fill = [&](const tracked_ptr<knot>& k, bool a_first) {
            for (const bool first : {true, false}) {
                const tracked_ptr<knot> leaf = make_tracked<knot>();
                leaf->next = first == a_first ? a : b;
                k->links.insert(leaf);
            }
        };
        fill(p, round & 1);
        fill(q, round & 2);
        a->links.insert(p);
        b->links.insert(q);
        a->v = 1;   // read after the links
        drawing x, y;
        x.knots = {{a, 0}, {p, 1}};
        y.knots = {{b, 0}, {q, 1}};
        ASSERT_FALSE(deep_equal(a, b)) << round;
        ASSERT_TRUE(deep_equal(p, q)) << round;
        ASSERT_EQ(diff_is_wrong(x, y), "") << round;
    }
}

// A field that differs behind a pointer back, reached by n fields: what one
// found is not looked for again by the next. Objects read by the comparisons
// alone, at n and at 4n: the hub has n objects, so at most 5 times as many
TEST(GraphKnots, AHubComparedOnce) {
    using namespace graph_knots;
    const tracked_ptr<counted> view = make_tracked<counted>();
    auto hub = [](size_t n, int last) {
        const tracked_ptr<knot> h = make_tracked<knot>(), k = make_tracked<knot>(), e = make_tracked<knot>(), x = make_tracked<knot>();
        h->next = k;
        k->links.insert(e);
        e->next = h;
        e->all.push_back(x);   // after the pointer back
        x->v = last;
        for (size_t i = 0; i < n; ++i) {
            const tracked_ptr<knot> leaf = make_tracked<knot>();
            leaf->next = h;
            h->all.push_back(leaf);
        }
        drawing d;
        for (size_t i = 0; i < n; ++i) {
            d.knots.push_back({h, int(i)});
        }
        return d;
    };
    size_t had = 0;
    for (const size_t n : {size_t(100), size_t(400)}) {
        const drawing a = hub(n, 1), b = hub(n, 2);
        const size_t read = whole_reads(a, b, view->of_knot).whole;
        EXPECT_LE(read, had ? 5 * had : 10 * n);
        had = read;
        EXPECT_EQ(diff_fields(a, b).size(), n);
    }
}

// The classes read a set's elements again: one the program's code
// cleared meanwhile is refused, or the comparison answers
TEST(GraphKnots, ASetChangedWhileItIsCompared) {
    using namespace graph_knots_tests;
    static size_t reads, at;
    static root_ptr<ringed> victim;
    const mapper_view<ringed> view({{"v", [](const ringed& x) {
                                         if (++reads == at) {
                                             victim->s.clear();
                                         }
                                         return x.v;
                                     }},
                                    {"s", &ringed::s}});
    size_t threw = 0, answered = 0;
    for (unsigned seed = 0; seed < 8; ++seed) {
        for (at = 1; at < 60; at += 2) {
            for (const bool places : {false, true}) {
                const ringeds a = graph(linked::random, 12, seed), b = graph(linked::random, 12, seed);
                b[11]->v = 1;
                victim = a[at % 12];
                reads = 0;
                sgcl::encoding::detail::graph_walks_by_places = places;
                try {
                    (void)deep_equal(a[0], b[0], view);
                    ++answered;
                } catch (const std::logic_error&) {
                    ++threw;
                }
                sgcl::encoding::detail::graph_walks_by_places = false;
            }
        }
    }
    victim = nullptr;
    EXPECT_GT(threw, 0u);
    EXPECT_GT(answered, 0u);
}

namespace graph_knots_tests {
    // Records by value that hold a pointer, in a set of an object or of a
    // concurrent one; each marks its place when it ends
    template<bool Concurrent>
    struct keeper;

    template<bool Concurrent>
    struct kept {
        tracked_ptr<keeper<Concurrent>> up;
        int key = 0;
        int v = 0;
        int alive = 1;

        kept() = default;
        kept(const tracked_ptr<keeper<Concurrent>>& u, int k, int x)
            : up(u)
            , key(k)
            , v(x) {}
        kept(const kept&) = default;
        kept& operator=(const kept&) = default;
        ~kept() {
            *static_cast<volatile int*>(&alive) = 0;
        }

        bool operator==(const kept& o) const {
            return key == o.key;
        }

        struct hash {
            size_t operator()(const kept& x) const noexcept {
                return size_t(x.key);
            }
        };

        void describe(field_list& f) {
            f.add("up", up);
            f.add("v", v);
        }
    };

    template<bool Concurrent>
    struct keeper {
        using values = std::conditional_t<Concurrent, sgcl::concurrent::set<kept<Concurrent>, typename kept<Concurrent>::hash>, sgcl::set<kept<Concurrent>, typename kept<Concurrent>::hash>>;
        using pointers = std::conditional_t<Concurrent, sgcl::concurrent::set<tracked_ptr<keeper>>, sgcl::set<tracked_ptr<keeper>>>;
        values s;
        pointers in;
        tracked_ptr<keeper> up;
        int v = 0;

        void describe(field_list& f) {
            f.add("up", up);
            f.add("v", v);
            f.add("in", in);
            f.add("s", s);
        }
    };

    // Five records whose second and third differ in their order, so that one
    // may take another's candidate; at the read of one, the others go, and
    // where added as many come. Runs that answered, refused, read an ended one
    struct seen {
        size_t answered = 0, refused = 0, ended = 0;
    };

    template<bool Concurrent>
    seen change_values(bool added) {
        using K = keeper<Concurrent>;
        using R = kept<Concurrent>;
        seen out;
        for (int seed = 0; seed < 10; ++seed) {
            for (size_t at = 1; at < 60; ++at) {
                const tracked_ptr<K> a = make_tracked<K>(), b = make_tracked<K>(), ra = make_tracked<K>(), rb = make_tracked<K>();
                for (int i = 0; i < 5; ++i) {
                    a->s.insert(R(a, i + seed * 7, i == 2));
                    b->s.insert(R(b, i + seed * 5, i == 2 ? 1 : i == 3 ? 9 : 0));
                }
                ra->in.insert(a);
                rb->in.insert(b);
                size_t reads = 0;
                const mapper_view<R> view{{"up", &R::up}, {"v", [&](const R& x) {
                                               out.ended += *static_cast<const volatile int*>(&x.alive) != 1;
                                               const int v = x.v;
                                               if (++reads == at) {
                                                   const int key = x.key;
                                                   for (int i = 0; i < 5; ++i) {
                                                       if (i + seed * 7 != key) {
                                                           a->s.erase(R(a, i + seed * 7, 0));
                                                           if (added) {
                                                               a->s.insert(R(a, 1000 + i, 0));
                                                           }
                                                       }
                                                   }
                                               }
                                               return v;
                                           }}};
                try {
                    (void)deep_equal(ra, rb, view);
                    ++out.answered;
                } catch (const std::logic_error&) {
                    ++out.refused;
                }
            }
        }
        return out;
    }

    // n pointers that lead back to their owner, all but one of them changed
    // for others at a read: the count stays.
    template<bool Concurrent>
    seen change_pointers(int n) {
        using K = keeper<Concurrent>;
        seen out;
        for (int round = 0; round < 20; ++round) {
            for (size_t at = 1; at < 40; ++at) {
                const tracked_ptr<K> a = make_tracked<K>(), b = make_tracked<K>(), ra = make_tracked<K>(), rb = make_tracked<K>();
                vector<tracked_ptr<K>> had, spare;
                for (int i = 0; i < n; ++i) {
                    for (const tracked_ptr<K>& o : {a, b, tracked_ptr<K>()}) {
                        const tracked_ptr<K> x = make_tracked<K>();
                        x->up = o ? o : a;
                        if (o) {
                            o->in.insert(x);
                        }
                        if (o == a) {
                            had.push_back(x);
                        } else if (!o) {
                            spare.push_back(x);
                        }
                    }
                }
                ra->in.insert(a);
                rb->in.insert(b);
                size_t reads = 0;
                const mapper_view<K> view{{"up", &K::up}, {"v", [&](const K& x) {
                                               if (++reads == at) {
                                                   for (int i = 0; i + 1 < n; ++i) {
                                                       a->in.erase(had[size_t(i)]);
                                                       a->in.insert(spare[size_t(i)]);
                                                   }
                                               }
                                               return x.v;
                                           }},
                                          {"in", &K::in}};
                try {
                    (void)deep_equal(ra, rb, view);
                    ++out.answered;
                } catch (const std::logic_error&) {
                    ++out.refused;
                }
            }
        }
        return out;
    }
}

// Elements by value the program's code erases behind the walk, others in
// their place or none: no element is read after its destructor, by the classes'
// reading either (a second search of DESIGN 1653's round 1 read 507 of them)
TEST(GraphKnots, AValueErasedBehindTheWalkIsNotRead) {
    using namespace graph_knots_tests;
    for (const bool added : {false, true}) {
        const seen plain = change_values<false>(added), shared = change_values<true>(added);
        EXPECT_EQ(plain.ended, 0u) << added;
        EXPECT_EQ(shared.ended, 0u) << added;
        EXPECT_GT(plain.answered, 0u) << added;
        EXPECT_GT(plain.refused, 0u) << added;
    }
}

// A set of pointers whose count stays while its elements change: the
// comparison answers or refuses. A concurrent one's walk gives those that came
// too, more than were counted: an element with no candidate left. Round 1 of
// DESIGN 1653 numbered a second reading by the first one's count and read a
// word past it as an object: a crash where that was no object's address, an
// answer out of nothing where it was; the classes read the set anew, and
// number nothing of the reading before
TEST(GraphKnots, ASetChangedThatKeepsItsCount) {
    using namespace graph_knots_tests;
    for (const int n : {4, 7}) {
        const seen plain = change_pointers<false>(n), shared = change_pointers<true>(n);
        EXPECT_EQ(plain.answered + plain.refused, 780u) << n;
        EXPECT_EQ(shared.answered + shared.refused, 780u) << n;
        EXPECT_GT(plain.answered, 0u) << n;
        EXPECT_GT(shared.answered, 0u) << n;
    }
}

// Sets of values that hold a pointer, two objects a level, each with a
// {pointer, number} to both of the next and a pointer to the first: a
// candidate fails by its number after its object was found equal, and what
// was found under it stays; read again for the next candidate it doubled a
// level (262 144 objects at 34 of them in round 1 of DESIGN 1653). Two equal
// graphs of some 100 and 400 objects
TEST(GraphKnots, WorkOverSetsOfValuesInCyclesIsBounded) {
    using namespace graph_knots;
    static size_t count, most;
    const mapper_view<knot> view{{"id", [](const knot& k) {
                                      if (++count > most) {
                                          throw std::runtime_error("more objects read than the bound");
                                      }
                                      return k.id;
                                  }},
                                 {"next", &knot::next}, {"links", &knot::links}, {"tags", &knot::tags}, {"rows", &knot::rows}};
    auto graph = [](int levels, bool turned, bool nested) {
        const tracked_ptr<knot> root = make_tracked<knot>(), top = make_tracked<knot>();
        vector<tracked_ptr<knot>> below;
        auto fill = [&](const tracked_ptr<knot>& k) {
            row r;
            for (size_t i = 0; i < below.size(); ++i) {
                const size_t j = turned ? below.size() - 1 - i : i;
                (nested ? r.tags : k->tags).insert(tag(below[j], int(j)));
            }
            if (nested) {
                k->rows.insert(r);
                r.mark = 1;
                k->rows.insert(r);
            }
        };
        for (int l = 0; l < levels; ++l) {
            vector<tracked_ptr<knot>> here;
            for (int i = 0; i < 2; ++i) {
                const tracked_ptr<knot> k = make_tracked<knot>();
                k->next = root;
                fill(k);
                here.push_back(k);
            }
            below = here;
        }
        fill(root);
        top->links.insert(root);
        return top;
    };
    for (const bool nested : {false, true}) {
        for (const bool places : {false, true}) {
            size_t had = 0;
            for (const int levels : {49, 199}) {
                const size_t n = size_t(2 * levels + 2);
                const tracked_ptr<knot> a = graph(levels, false, nested), b = graph(levels, true, nested);
                count = 0;
                most = most_reads_of(2 * n, 2 * n);
                sgcl::encoding::detail::graph_walks_by_places = places;
                bool same = false;
                try {
                    same = deep_equal(a, b, view);
                } catch (const std::runtime_error& e) {
                    ADD_FAILURE() << e.what() << ": " << levels << " " << nested << " " << places;
                }
                sgcl::encoding::detail::graph_walks_by_places = false;
                EXPECT_TRUE(same) << levels << " " << nested << " " << places;
                if (had) {
                    EXPECT_LE(count, 5 * had) << nested << " " << places;
                }
                had = count;
            }
        }
    }
}

namespace graph_knots_tests {
    struct led;

    // A value that holds a pointer, and a set of such whose iterator gives
    // each by value
    struct lead {
        tracked_ptr<led> to;

        void describe(field_list& f) {
            f.add("to", to);
        }
    };

    struct by_value_set {
        using key_type = lead;
        using value_type = lead;

        struct iterator {
            using iterator_category = std::forward_iterator_tag;
            using value_type = lead;
            using difference_type = std::ptrdiff_t;
            using pointer = const lead*;
            using reference = const lead;

            const lead* p = nullptr;

            const lead operator*() const {
                return *p;
            }
            iterator& operator++() {
                ++p;
                return *this;
            }
            iterator operator++(int) {
                iterator t = *this;
                ++p;
                return t;
            }
            bool operator==(const iterator&) const = default;
        };

        vector<lead> links;

        iterator begin() const {
            return {links.data()};
        }
        iterator end() const {
            return {links.data() + links.size()};
        }
        size_t size() const {
            return links.size();
        }
        void clear() {
            links.clear();
        }
        void insert(const lead& l) {
            links.push_back(l);
        }
    };

    enum class place : int {};

    struct led {
        int v = 0;
        by_value_set s;
        std::set<place> places;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("s", s);
            f.add("places", places);
        }
    };
}

// Sets whose walk gives no element at a place of its own: an iterator that
// gives values, and std's numbers read through a value form, here as the
// pointers they number. Matched, and put into classes, against the model
TEST(GraphKnots, SetsWithoutPlacesAreMatched) {
    using namespace graph_knots_tests;
    static root_ptr<vector<tracked_ptr<led>>> all;
    const mapper_view<place> form([](const place& p) { return (*all)[size_t(p)]; });
    const mapper_view<led> view({{"v", &led::v}, {"s", &led::s}, {"places", &led::places, form}});
    size_t equal = 0, unequal = 0;
    for (const bool formed : {false, true}) {
        for (unsigned seed = 0; seed < 400; ++seed) {
            const size_t n = 6 + seed % 7;
            const ringeds a = graph(linked::random, n, seed), b = graph(linked::random, n, seed);
            b[n - 1]->v = seed % 3 == 0;
            all = make_tracked<vector<tracked_ptr<led>>>();
            std::map<const ringed*, size_t> at;
            for (const ringeds* g : {&a, &b}) {
                for (const auto& x : *g) {
                    at[x.get()] = all->size();
                    all->push_back(make_tracked<led>());
                }
            }
            for (const ringeds* g : {&a, &b}) {
                for (const auto& x : *g) {
                    const tracked_ptr<led>& to = (*all)[at[x.get()]];
                    to->v = x->v;
                    for (const auto& e : x->s) {
                        if (formed) {
                            to->places.insert(place(at[e.get()]));
                        } else {
                            to->s.insert(lead{(*all)[at[e.get()]]});
                        }
                    }
                }
            }
            for (const bool places : {false, true}) {
                sgcl::encoding::detail::graph_walks_by_places = places;
                const bool same = deep_equal((*all)[0], (*all)[n], view);
                sgcl::encoding::detail::graph_walks_by_places = false;
                ASSERT_EQ(same, equal_by_classes(a, b)) << formed << " " << seed << " " << places;
                (same ? equal : unequal) += 1;
            }
        }
    }
    all = nullptr;
    EXPECT_GT(equal, 400u);
    EXPECT_GT(unequal, 100u);
}

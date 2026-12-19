//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tools over describe (graph.h): deep_equal and deep_hash through
// pointers, shared objects and cycles; debug_string's #n= and #n#;
// diff_fields by path; clone keeping sharing and cycles; validate and the
// constraints of field, also as JSON's typed reads check them; and
// json_schema::of<T>, compiled and asked about the JSON of values.
#include <tests/encoding/common.h>
#include <tests/common/linearity.h>
#include <tests/encoding/held_while_written.h>

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl::encoding;

namespace {
    struct person {
        string name;
        int32_t age = 0;
        tracked_ptr<person> manager;
        sgcl::vector<tracked_ptr<person>> reports;

        void describe(field_list& f) {
            f.add("name", name).length(1, 40);
            f.add("age", age).min(0).max(150);
            f.add("manager", manager);
            f.add("reports", reports);
        }
    };

    struct both {
        tracked_ptr<person> x;
        tracked_ptr<person> y;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("y", y);
        }
    };

    struct holder {
        tracked_ptr<person> p;

        void describe(field_list& f) {
            f.add("p", p).required();
        }
    };

    enum class level { low, mid, high };

    struct code {
        string id;
        string color;
        level lv = level::low;
        sgcl::vector<int32_t> tags;
        sgcl::map<string, double> weights;
        optional<double> ratio;

        void describe(field_list& f) {
            f.add("id", id).pattern("^[A-Z]{3}[0-9]+$");
            f.add("color", color).one_of({"red", "green"});
            f.add("lv", lv).names({"low", "mid", "high"});
            f.add("tags", tags).length(0, 3);
            f.add("weights", weights);
            f.add("ratio", ratio).min(0).max(1);
        }
    };

    tracked_ptr<person> make(const char* name, int32_t age) {
        tracked_ptr<person> p = make_tracked<person>();
        p->name = name;
        p->age = age;
        return p;
    }

    tracked_ptr<person> team() {
        tracked_ptr<person> boss = make("Ala", 50);
        tracked_ptr<person> ola = make("Ola", 30);
        tracked_ptr<person> ela = make("Ela", 31);
        ola->manager = boss;
        ela->manager = boss;
        boss->reports.push_back(ola);
        boss->reports.push_back(ela);
        return boss;
    }

    // An element of a set made of two numbers (a sorted_set: a std::set of
    // a described record is refused)
    struct pt {
        uint64_t a = 0;
        uint64_t b = 0;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }

        friend bool operator<(const pt& x, const pt& y) noexcept {
            return x.a != y.a ? x.a < y.a : x.b < y.b;
        }
    };

    // deep_hash's former hash of a record of two numbers, unkeyed:
    // mix(mix(11, mix(2, a)), mix(2, b)), mix(a, b) splitmix64's finalizer of
    // a·φ + b. Every step can be undone, so for each a there is a b that
    // gives any hash wanted
    namespace unkeyed {
        constexpr uint64_t Phi = 0x9E3779B97F4A7C15ull;
        constexpr uint64_t C1 = 0xBF58476D1CE4E5B9ull;
        constexpr uint64_t C2 = 0x94D049BB133111EBull;

        uint64_t mix(uint64_t a, uint64_t b) {
            uint64_t z = a * Phi + b;
            z = (z ^ (z >> 30)) * C1;
            z = (z ^ (z >> 27)) * C2;
            return z ^ (z >> 31);
        }

        uint64_t odd_inverse(uint64_t c) {   // Newton's iteration modulo 2^64
            uint64_t x = c;
            for (int i = 0; i < 6; ++i) {
                x *= 2 - c * x;
            }
            return x;
        }

        uint64_t unshift(uint64_t y, int s) {   // the z of y = z ^ (z >> s)
            uint64_t z = y;
            for (int i = 0; i * s < 64; ++i) {
                z = y ^ (z >> s);
            }
            return z;
        }

        uint64_t unfinal(uint64_t y) {   // the a·φ + b that mix finalized to y
            uint64_t z = unshift(y, 31) * odd_inverse(C2);
            z = unshift(z, 27) * odd_inverse(C1);
            return unshift(z, 30);
        }

        uint64_t of(const pt& p) {
            return mix(mix(11, mix(2, p.a)), mix(2, p.b));
        }

        // The b that gives a record of a the hash `target`
        uint64_t b_for(uint64_t a, uint64_t target) {
            const uint64_t x = unfinal(target) - mix(11, mix(2, a)) * Phi;   // mix(2, b)
            return unfinal(x) - 2 * Phi;
        }
    }

    std::vector<std::string> paths(const sgcl::vector<error>& errors) {
        std::vector<std::string> out;
        for (const auto& e : errors) {
            out.push_back(std::string(e.message().as_string_view()));   // "/path: words"
        }
        return out;
    }
}

TEST(GraphTools_Tests, DeepEqualAndHash) {
    tracked_ptr<person> a = team();
    tracked_ptr<person> b = team();
    EXPECT_TRUE(deep_equal(a, b));
    EXPECT_TRUE(deep_equal(*a, *b));
    EXPECT_EQ(deep_hash(a), deep_hash(b));
    b->reports[1]->age = 32;
    EXPECT_FALSE(deep_equal(a, b));
    EXPECT_NE(deep_hash(a), deep_hash(b));
    b->reports[1]->age = 31;
    b->reports.pop_back();
    EXPECT_FALSE(deep_equal(a, b));
    // null and not null; both null
    EXPECT_FALSE(deep_equal(a, tracked_ptr<person>()));
    EXPECT_TRUE(deep_equal(tracked_ptr<person>(), tracked_ptr<person>()));
    // a cycle equal to a cycle of the same values, of any length
    tracked_ptr<person> s = make("S", 1);
    s->manager = s;
    tracked_ptr<person> t = make("S", 1);
    tracked_ptr<person> t2 = make("S", 1);
    t->manager = t2;
    t2->manager = t;
    EXPECT_TRUE(deep_equal(s, t));
    tracked_ptr<person> u = make("S", 1);
    u->manager = u;
    EXPECT_EQ(deep_hash(s), deep_hash(u));
    // the same object twice and two equal objects: equal
    both p{a, a};
    both q{a, team()};
    EXPECT_TRUE(deep_equal(p, q));
    // aliasing: a value equal to itself
    EXPECT_TRUE(deep_equal(p, p));
    // a hash set of the same elements put in another order: equal, one hash
    sgcl::set<string> s1, s2;
    for (int i = 0; i < 100; ++i) {
        s1.insert(string(std::to_string(i)));
        s2.insert(string(std::to_string(99 - i)));
    }
    s2.erase(string("5"));
    s2.insert(string("5"));
    EXPECT_TRUE(deep_equal(s1, s2));
    EXPECT_EQ(deep_hash(s1), deep_hash(s2));
    s2.erase(string("7"));
    EXPECT_FALSE(deep_equal(s1, s2));
    EXPECT_NE(deep_hash(s1), deep_hash(s2));
    // a long chain: no recursion past the bound
    tracked_ptr<person> x = make("c", 0), y = make("c", 0);
    for (int i = 0; i < 2000; ++i) {
        tracked_ptr<person> nx = make("c", 0), ny = make("c", 0);
        nx->manager = x;
        ny->manager = y;
        x = nx;
        y = ny;
    }
    (void)deep_equal(x, y);
    (void)deep_hash(x);
}

// The hash deep_equal looks a set's elements up by is keyed (the audit's
// group g): with the former fixed hash, n records {a, b} of one hash, the b
// of each solved for its a, were n^2 comparisons in a set of n (every
// lookup walked all of them). Then the answers: equal sets of such
// records equal, one record changed unequal, one hash for equal values
TEST(GraphTools_Tests, SetOfCraftedHashesIsLinear) {
    const uint64_t target = 0x5eed5eed5eed5eedull;
    auto crafted = [&](size_t n) {
        sgcl::sorted_set<pt> x, y;
        for (size_t i = 0; i < n; ++i) {
            pt p{uint64_t(i) * 0x10001 + 7, 0};
            p.b = unkeyed::b_for(p.a, target);
            x.insert(p);
            y.insert(p);
        }
        return std::make_pair(std::move(x), std::move(y));
    };
    {
        auto [x, y] = crafted(64);   // the construction itself: one former hash for all
        for (const pt& p : x) {
            ASSERT_EQ(unkeyed::of(p), target) << p.a;
        }
    }
    EXPECT_LINEAR(crafted, [](const std::pair<sgcl::sorted_set<pt>, sgcl::sorted_set<pt>>& s) { return deep_equal(s.first, s.second); });
    auto [x, y] = crafted(300);
    EXPECT_TRUE(deep_equal(x, y));
    EXPECT_EQ(deep_hash(x), deep_hash(y));
    pt last = *y.rbegin();
    y.erase(last);
    last.b ^= 1;
    y.insert(last);
    EXPECT_FALSE(deep_equal(x, y));
    EXPECT_NE(deep_hash(x), deep_hash(y));
    // numbers, texts, -0 and NaN as before: deep_equal's equal ones hash alike
    EXPECT_EQ(deep_hash(-0.0), deep_hash(0.0));
    EXPECT_EQ(deep_hash(std::nan("1")), deep_hash(-std::nan("2")));
    EXPECT_NE(deep_hash(1.0), deep_hash(2.0));
    EXPECT_EQ(deep_hash(string("text")), deep_hash(string("text")));
    EXPECT_NE(deep_hash(string("text")), deep_hash(string("texts")));
    sgcl::map<string, int32_t> m1, m2;
    m1[string("a")] = 1;
    m1[string("b")] = 2;
    m2[string("a")] = 2;
    m2[string("b")] = 1;
    EXPECT_NE(deep_hash(m1), deep_hash(m2));   // a value swapped between keys: another hash
    m2[string("a")] = 1;
    m2[string("b")] = 2;
    EXPECT_EQ(deep_hash(m1), deep_hash(m2));
}

TEST(GraphTools_Tests, DebugString) {
    tracked_ptr<person> boss = team();
    const std::string inner = "{name: \"Ala\", age: 50, manager: null, reports: [{name: \"Ola\", age: 30, manager: #1#, reports: []}, "
                              "{name: \"Ela\", age: 31, manager: #1#, reports: []}]}";
    EXPECT_EQ(std::string(debug_string(boss).as_string_view()), "#1=" + inner);
    // the object given as *p: marked as well
    EXPECT_EQ(std::string(debug_string(*boss).as_string_view()), "#1=" + inner);
    // shared, not in a cycle
    tracked_ptr<person> lone = make("L\"\n", 1);
    both p{lone, lone};
    EXPECT_EQ(std::string(debug_string(p).as_string_view()),
              "{x: #1={name: \"L\\\"\\n\", age: 1, manager: null, reports: []}, y: #1#}");
    // the kinds
    code c;
    c.id = "ABC1";
    c.lv = level::high;
    c.tags = {1, 2};
    c.weights.insert_or_assign(string("w"), 0.5);
    EXPECT_EQ(std::string(debug_string(c).as_string_view()), "{id: \"ABC1\", color: \"\", lv: high, tags: [1, 2], weights: {\"w\": 0.5}, ratio: null}");
    EXPECT_EQ(std::string(debug_string(tracked_ptr<person>()).as_string_view()), "null");
    EXPECT_EQ(std::string(debug_string(pair<int32_t, string>(1, "a")).as_string_view()), "(1, \"a\")");
}

namespace {
    // Fields the tools take where they meet them (an enum, an empty
    // container) before and after ones they keep for a frame of their own
    struct mixed {
        level first = level::mid;
        sgcl::vector<tracked_ptr<person>> none;
        tracked_ptr<person> who;
        level after = level::high;
        sgcl::map<string, tracked_ptr<person>> no_map;
        sgcl::vector<sgcl::vector<int32_t>> nested;

        void describe(field_list& f) {
            f.add("first", first).names({"low", "mid", "high"});
            f.add("none", none);
            f.add("who", who);
            f.add("after", after).names({"low", "mid", "high"});
            f.add("no_map", no_map);
            f.add("nested", nested);
        }
    };

    mixed mixed_of(int32_t age, int32_t n) {
        mixed m;
        m.who = make("A", age);
        m.nested = {sgcl::vector<int32_t>{n}, sgcl::vector<int32_t>{}};
        return m;
    }
}

// The walks take a record's first fields that have no parts (numbers,
// texts, enums, sequences of them, empty containers) where they meet them,
// and a frame only for the rest; a record's last field is compared without
// a frame; a pointer's object is hashed in the frame of what it holds. The
// results are the walk's: the text in the fields' order with the enums'
// names on both sides of a field kept for later, the answers of deep_equal
// decided by the last field, the hash of an object taken again where it is
// shared equal to the hash of an equal copy
TEST(GraphTools_Tests, FieldsTakenWhereTheyAreMet) {
    const mixed a = mixed_of(1, 7);
    EXPECT_EQ(std::string(debug_string(a).as_string_view()),
              "{first: mid, none: [], who: {name: \"A\", age: 1, manager: null, reports: []}, after: high, no_map: {}, nested: [[7], []]}");
    EXPECT_TRUE(deep_equal(a, mixed_of(1, 7)));
    EXPECT_EQ(deep_hash(a), deep_hash(mixed_of(1, 7)));
    EXPECT_FALSE(deep_equal(a, mixed_of(1, 8)));   // the last field
    EXPECT_NE(deep_hash(a), deep_hash(mixed_of(1, 8)));
    EXPECT_FALSE(deep_equal(a, mixed_of(2, 7)));   // a field before it
    EXPECT_NE(deep_hash(a), deep_hash(mixed_of(2, 7)));
    mixed b = mixed_of(1, 7);
    b.after = level::low;   // a field between two kept for a frame
    EXPECT_FALSE(deep_equal(a, b));
    EXPECT_NE(deep_hash(a), deep_hash(b));
    b = mixed_of(1, 7);
    b.no_map.insert_or_assign(string("k"), tracked_ptr<person>());
    EXPECT_FALSE(deep_equal(a, b));
    EXPECT_NE(deep_hash(a), deep_hash(b));
    // one object twice, and an equal copy of it in the second place
    tracked_ptr<person> boss = team();
    const both shared{boss, boss};
    const both copies{boss, team()};
    EXPECT_TRUE(deep_equal(shared, copies));
    EXPECT_EQ(deep_hash(shared), deep_hash(copies));
}

// deep_equal's table of pairs (open addressing, an erased slot's run
// shifted back): what a set's failed candidate takes back is gone, every
// other pair is found with its word, through growths and runs that wrap
// around the end of the table (pairs of 64 objects, so that runs are long);
// a pair under two types is two pairs (DESIGN 1653)
template<class Table>
static void erases_only_what_it_is_asked() {
    std::vector<char> objects(64);
    Table t;
    std::vector<std::pair<int, int>> in;
    for (int i = 0; i < 64; ++i) {
        for (int j = 0; j < 64; j += 3) {
            bool fresh = false;
            size_t at = t.emplace(&objects[size_t(i)], &objects[size_t(j)], 0, size_t(i * 64 + j), fresh);
            ASSERT_TRUE(fresh);
            ASSERT_EQ(t.word(at), size_t(i * 64 + j));
            at = t.emplace(&objects[size_t(i)], &objects[size_t(j)], 1, size_t(i * 64 + j + 1), fresh);
            ASSERT_TRUE(fresh);
            in.push_back({i, j});
        }
    }
    bool fresh = true;
    t.emplace(&objects[5], &objects[6], 0, 0, fresh);   // (5, 6) is there
    EXPECT_FALSE(fresh);
    EXPECT_EQ(t.size(), in.size() * 2);
    // every third pair of the first type erased, from the last one back
    for (size_t k = in.size(); k-- > 0;) {
        if (k % 3 == 1) {
            t.erase(t.find(&objects[size_t(in[k].first)], &objects[size_t(in[k].second)], 0));
        }
    }
    for (size_t k = 0; k < in.size(); ++k) {
        const auto [i, j] = in[k];
        const size_t at = t.find(&objects[size_t(i)], &objects[size_t(j)], 0);
        const size_t other = t.find(&objects[size_t(i)], &objects[size_t(j)], 1);
        ASSERT_NE(other, Table::npos) << i << " " << j;
        EXPECT_EQ(t.word(other), size_t(i * 64 + j + 1));
        if (k % 3 == 1) {
            EXPECT_EQ(at, Table::npos) << i << " " << j;
        } else {
            ASSERT_NE(at, Table::npos) << i << " " << j;
            EXPECT_EQ(t.word(at), size_t(i * 64 + j));
        }
    }
    EXPECT_EQ(t.find(&objects[1], &objects[1], 0), Table::npos);   // (1, 1) never put
}

TEST(GraphTools_Tests, PairTableErasesOnlyWhatItIsAsked) {
    []<class Table>(std::type_identity<Table>) {
        if constexpr (requires(const Table& t) { t.size(); }) {   // (the code before DESIGN 1653 kept no types: the file builds over it)
            erases_only_what_it_is_asked<Table>();
        } else {
            FAIL() << "a table of pairs without types";
        }
    }(std::type_identity<sgcl::encoding::detail::GraphPairTable>());
}

namespace {
    // A record a map holds by value: flat when its pointers' vector is
    // empty, kept for a frame when it is not
    struct entry {
        int32_t x = 0;
        sgcl::vector<tracked_ptr<person>> who;

        void describe(field_list& f) {
            f.add("x", x);
            f.add("who", who);
        }
    };

    entry entry_of(int32_t x, bool with_person) {
        entry e;
        e.x = x;
        if (with_person) {
            e.who.push_back(make("P", 3));
        }
        return e;
    }
}

// debug_string of a map: its entries (by their keys' texts) written where
// they are met while their values are flat or records of flat fields, the
// rest from the first other one kept for the map's frame, ", " between all
// of them; a map whose every entry was written so has no frame left. The
// texts derived by hand from the walk (graph.h, GraphText)
TEST(GraphTools_Tests, DebugStringOfAMapWrittenInPlaceThenKept) {
    const std::string a = "{x: 1, who: []}";
    const std::string b = "{x: 2, who: [{name: \"P\", age: 3, manager: null, reports: []}]}";
    const std::string c = "{x: 3, who: []}";
    auto text = [](std::initializer_list<std::pair<const char*, entry>> entries) {
        sgcl::map<string, entry> m;
        for (const auto& [k, v] : entries) {
            m.insert_or_assign(string(k), v);
        }
        return std::string(debug_string(m).as_string_view());
    };
    // "a" in place, "b" kept and "c" after it from the frame
    EXPECT_EQ(text({{"c", entry_of(3, false)}, {"a", entry_of(1, false)}, {"b", entry_of(2, true)}}),
              "{\"a\": " + a + ", \"b\": " + b + ", \"c\": " + c + "}");
    // every entry in place: no frame
    EXPECT_EQ(text({{"c", entry_of(3, false)}, {"a", entry_of(1, false)}}), "{\"a\": " + a + ", \"c\": " + c + "}");
    // the first entry kept: no ", " before it
    EXPECT_EQ(text({{"b", entry_of(2, true)}}), "{\"b\": " + b + "}");
    EXPECT_EQ(text({{"c", entry_of(3, false)}, {"b", entry_of(2, true)}}), "{\"b\": " + b + ", \"c\": " + c + "}");
    // numbers: in place, no frame
    sgcl::map<string, int32_t> n;
    n.insert_or_assign(string("y"), 2);
    n.insert_or_assign(string("x"), 1);
    EXPECT_EQ(std::string(debug_string(n).as_string_view()), "{\"x\": 1, \"y\": 2}");
}

namespace {
    // An alternative whose constructor from a bool throws: a variant
    // emplacing it is left valueless
    struct boom {
        int32_t x = 0;

        boom() = default;

        explicit boom(bool) {
            throw std::runtime_error("boom");
        }

        void describe(field_list& f) {
            f.add("x", x);
        }
    };

    using boom_variant = variant<int32_t, boom>;

    boom_variant valueless() {
        boom_variant v;
        try {
            v.emplace<1>(true);
        } catch (const std::runtime_error&) {
        }
        return v;
    }

    struct holds_variant {
        boom_variant v;
        int32_t after = 0;

        void describe(field_list& f) {
            f.add("v", v);
            f.add("after", after);
        }
    };

    struct ends_in_variant {
        int32_t before = 0;
        boom_variant v;

        void describe(field_list& f) {
            f.add("before", before);
            f.add("v", v);
        }
    };
}

// A variant valueless by an exception on both sides is equal (deep_equal
// followed its null alternative into a null description); on one side
// only, unequal. deep_hash, debug_string and diff_fields agree: one hash,
// one text, no change
TEST(GraphTools_Tests, ValuelessVariants) {
    const boom_variant x = valueless();
    const boom_variant y = valueless();
    ASSERT_TRUE(x.valueless_by_exception());
    ASSERT_TRUE(y.valueless_by_exception());
    const boom_variant zero;   // holds int32_t 0
    EXPECT_TRUE(deep_equal(x, y));
    EXPECT_FALSE(deep_equal(x, zero));
    EXPECT_FALSE(deep_equal(zero, x));
    EXPECT_EQ(deep_hash(x), deep_hash(y));
    EXPECT_NE(deep_hash(x), deep_hash(zero));
    EXPECT_EQ(std::string(debug_string(x).as_string_view()), std::string(debug_string(y).as_string_view()));
    // as a record's field kept for a frame, and as its last field
    holds_variant h1, h2;
    h1.v = valueless();
    h2.v = valueless();
    EXPECT_TRUE(deep_equal(h1, h2));
    EXPECT_TRUE(diff_fields(h1, h2).empty());
    EXPECT_EQ(deep_hash(h1), deep_hash(h2));
    h2.after = 1;   // the field after it still compared
    EXPECT_FALSE(deep_equal(h1, h2));
    EXPECT_EQ(diff_fields(h1, h2).size(), 1u);
    h2.after = 0;
    h2.v = boom_variant();
    EXPECT_FALSE(deep_equal(h1, h2));
    EXPECT_EQ(diff_fields(h1, h2).size(), 1u);
    ends_in_variant e1, e2;
    e1.v = valueless();
    e2.v = valueless();
    EXPECT_TRUE(deep_equal(e1, e2));
    EXPECT_TRUE(diff_fields(e1, e2).empty());
    e2.before = 1;
    EXPECT_FALSE(deep_equal(e1, e2));
}

TEST(GraphTools_Tests, DiffFields) {
    tracked_ptr<person> a = team();
    tracked_ptr<person> b = team();
    EXPECT_TRUE(diff_fields(a, b).empty());
    b->reports[0]->name = "Olga";
    b->reports[1]->age = 32;
    auto d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 2u);
    EXPECT_EQ(d[0].path, "/reports/0/name");
    EXPECT_EQ(d[0].before, "\"Ola\"");
    EXPECT_EQ(d[0].after, "\"Olga\"");
    EXPECT_EQ(d[1].path, "/reports/1/age");
    EXPECT_EQ(d[1].before, "31");
    EXPECT_EQ(d[1].after, "32");
    // an element more, a pointer set
    b->reports.push_back(make("New", 20));
    a->manager = make("Top", 70);
    d = diff_fields(a, b);
    ASSERT_EQ(d.size(), 4u);
    EXPECT_EQ(d[0].path, "/manager");
    EXPECT_EQ(d[0].after, "null");
    EXPECT_EQ(d[3].path, "/reports/2");
    EXPECT_EQ(d[3].before, "(none)");
    // maps by key
    code x, y;
    x.weights.insert_or_assign(string("a"), 1.0);
    x.weights.insert_or_assign(string("b"), 2.0);
    y.weights.insert_or_assign(string("b"), 3.0);
    y.weights.insert_or_assign(string("c"), 4.0);
    d = diff_fields(x, y);
    ASSERT_EQ(d.size(), 3u);
    EXPECT_EQ(d[0].path, "/weights/a");
    EXPECT_EQ(d[0].after, "(none)");
    EXPECT_EQ(d[1].path, "/weights/b");
    EXPECT_EQ(d[2].path, "/weights/c");
    // a value against itself
    EXPECT_TRUE(diff_fields(x, x).empty());
    // a whole scalar
    d = diff_fields(int32_t(1), int32_t(2));
    ASSERT_EQ(d.size(), 1u);
    EXPECT_EQ(d[0].path, "");
}

TEST(GraphTools_Tests, Clone) {
    tracked_ptr<person> boss = team();
    tracked_ptr<person> c = clone(boss);
    ASSERT_TRUE(c);
    EXPECT_NE(c, boss);
    EXPECT_TRUE(deep_equal(c, boss));
    ASSERT_EQ(c->reports.size(), 2u);
    EXPECT_NE(c->reports[0], boss->reports[0]);
    EXPECT_EQ(c->reports[0]->manager, c);
    EXPECT_EQ(c->reports[1]->manager, c);
    // shared stays shared
    tracked_ptr<person> lone = make("L", 1);
    both p{lone, lone};
    both q = clone(p);
    EXPECT_EQ(q.x, q.y);
    EXPECT_NE(q.x, lone);
    // the copy independent of the original
    q.x->name = "changed";
    EXPECT_EQ(lone->name, "L");
    // null stays null; a plain value
    EXPECT_FALSE(clone(tracked_ptr<person>()));
    code k;
    k.id = "ABC1";
    k.ratio = 0.5;
    EXPECT_TRUE(deep_equal(clone(k), k));
}

TEST(GraphTools_Tests, Validate) {
    tracked_ptr<person> boss = team();
    EXPECT_TRUE(validate(boss).empty());
    boss->name = "";
    boss->age = 200;
    boss->reports[0]->age = -1;
    auto e = paths(validate(boss));
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0], "/name: a length of 0 outside 1..40");
    EXPECT_EQ(e[1], "/age: more than the maximum 150");
    EXPECT_EQ(e[2], "/reports/0/age: less than the minimum 0");
    for (const auto& x : validate(boss)) {
        EXPECT_EQ(x.code(), errc::invalid_value);
    }
    // the object given as *p, a pointer inside leading back to it: each
    // object checked once, the value itself too
    tracked_ptr<person> top = team();
    top->name = "";
    top->reports[1]->age = 151;
    e = paths(validate(*top));
    ASSERT_EQ(e.size(), 2u);
    EXPECT_EQ(e[0], "/name: a length of 0 outside 1..40");
    EXPECT_EQ(e[1], "/reports/1/age: more than the maximum 150");
    // a cycle of one
    tracked_ptr<person> self = make("", 1);
    self->manager = self;
    EXPECT_EQ(validate(self).size(), 1u);
    EXPECT_EQ(validate(*self).size(), 1u);
    // a required pointer not set
    holder h;
    auto m = validate(h);
    ASSERT_EQ(m.size(), 1u);
    EXPECT_EQ(m[0].code(), errc::missing_field);
    EXPECT_EQ(m[0].path(), "/p");
    // patterns, one_of, lengths of containers, an optional's bounds
    code c;
    c.id = "AB1";
    c.color = "blue";
    c.tags = {1, 2, 3, 4};
    c.ratio = 2;
    e = paths(validate(c));
    ASSERT_EQ(e.size(), 4u);
    EXPECT_EQ(e[0], "/id: not matching the pattern ^[A-Z]{3}[0-9]+$");
    EXPECT_EQ(e[1], "/color: none of the values allowed");
    EXPECT_EQ(e[2], "/tags: 4 elements, outside 0..3");
    EXPECT_EQ(e[3], "/ratio: more than the maximum 1");
    c.id = "ABC12";
    c.color = "red";
    c.tags.pop_back();
    c.ratio = nullopt;
    EXPECT_TRUE(validate(c).empty());
    // a length in code points, not bytes
    tracked_ptr<person> w = make("ż", 1);
    EXPECT_TRUE(validate(w).empty());
    w->name = string(std::string(41, 'x'));
    EXPECT_EQ(validate(w).size(), 1u);
}

TEST(GraphTools_Tests, ConstraintsAtParse) {
    auto ok = json::parse<code>(R"({"id": "ABC12", "color": "red", "lv": "mid"})");
    ASSERT_TRUE(ok) << ok.error().message();
    EXPECT_EQ(ok->lv, level::mid);
    struct Case {
        const char* text;
        const char* path;
        uint64_t at;
    };
    for (const Case& c : {Case{R"({"id": "x"})", "/id", 7}, Case{R"({"color": "blue"})", "/color", 10}, Case{R"({"tags": [1, 2, 3, 4]})", "/tags", 9},
                          Case{R"({"ratio": -0.5})", "/ratio", 10}}) {
        auto r = json::parse<code>(string(c.text));
        ASSERT_FALSE(r) << c.text;
        EXPECT_EQ(r.error().code(), errc::invalid_value) << c.text << ": " << r.error().message();
        EXPECT_EQ(r.error().path(), c.path) << c.text;
        EXPECT_EQ(r.error().offset(), c.at) << c.text << ": " << r.error().message();
    }
    // deep inside, through a stream as well
    const string text = R"({"name": "A", "age": 1, "reports": [{"name": "B", "age": 151}]})";
    auto deep = json::parse<person>(text);
    ASSERT_FALSE(deep);
    EXPECT_EQ(deep.error().path(), "/reports/0/age");
    auto streamed = json::parse<person>(sgcl::make_tracked<enc_test::dribble>(std::string(text.as_string_view()), 3));
    ASSERT_FALSE(streamed);
    EXPECT_EQ(streamed.error().code(), errc::invalid_value);
    EXPECT_EQ(streamed.error().path(), "/reports/0/age");
}

TEST(GraphTools_Tests, JsonSchemaOf) {
    const json s = json_schema::of<person>();
    EXPECT_EQ(s["$schema"], json(string("https://json-schema.org/draft/2020-12/schema")));
    EXPECT_TRUE(s.contains("$defs"));
    auto schema = json_schema::compile(s);
    ASSERT_TRUE(schema) << schema.error().message() << "\n" << s.to_string();
    tracked_ptr<person> boss = team();
    boss->reports[0]->manager = nullptr;   // JSON writes no cycles
    boss->reports[1]->manager = nullptr;
    EXPECT_TRUE(schema->valid(json::from(*boss).value())) << json::from(*boss)->to_string() << "\n" << s.to_string();
    EXPECT_TRUE(schema->valid(json::parse(R"({"name": "A", "age": 1, "manager": null, "reports": []})").value()));
    EXPECT_FALSE(schema->valid(json::parse(R"({"name": "A", "age": 200, "manager": null, "reports": []})").value()));
    EXPECT_FALSE(schema->valid(json::parse(R"({"name": "", "age": 1, "manager": null, "reports": []})").value()));
    EXPECT_FALSE(schema->valid(json::parse(R"({"name": "A", "age": 1, "manager": {"name": "B", "age": -1, "manager": null, "reports": []}, "reports": []})").value()));
    EXPECT_FALSE(schema->valid(json::parse(R"({"name": "A", "age": "1"})").value()));
    auto cs = json_schema::compile(json_schema::of<code>());
    ASSERT_TRUE(cs) << cs.error().message();
    EXPECT_TRUE(cs->valid(json::parse(R"({"id": "ABC1", "color": "red", "lv": "high", "tags": [1], "weights": {"a": 1.5}, "ratio": null})").value()));
    EXPECT_FALSE(cs->valid(json::parse(R"({"id": "abc", "color": "red"})").value()));
    EXPECT_FALSE(cs->valid(json::parse(R"({"id": "ABC1", "color": "blue"})").value()));
    EXPECT_FALSE(cs->valid(json::parse(R"({"id": "ABC1", "color": "red", "lv": "top"})").value()));
    EXPECT_FALSE(cs->valid(json::parse(R"({"id": "ABC1", "color": "red", "tags": [1, 2, 3, 4]})").value()));
    EXPECT_FALSE(cs->valid(json::parse(R"({"id": "ABC1", "color": "red", "ratio": 1.5})").value()));
    // what a value of the type writes is valid under the type's schema
    code c;
    c.id = "XYZ9";
    c.color = "green";
    c.tags = {7};
    c.weights.insert_or_assign(string("k"), 2.0);
    c.ratio = 0.25;
    EXPECT_TRUE(cs->valid(json::from(c).value())) << json::from(c)->to_string();
    // a plain type
    auto is = json_schema::compile(json_schema::of<sgcl::vector<int32_t>>()).value();
    EXPECT_TRUE(is.valid(json::parse("[1, 2]").value()));
    EXPECT_FALSE(is.valid(json::parse("[1.5]").value()));
    EXPECT_FALSE(is.valid(json::parse("[2147483648]").value()));
}

// ---------------------------------------------------------------- what the walks hold (package 1502)

// clone through a mapper, the readers' form of held_while_written.h on the
// copy it makes: a setter that drops the value it was given and collects,
// and one that lets go of the pointer leading to a link of the copy whose
// fields are still to set, through its parent's place an earlier setter was
// given
TEST(GraphTools_Tests, CloneHoldsWhatTheProgramLetsGoOf) {
    using namespace held_while_written;
    using namespace held_while_written::reading;
    tracked_ptr<held_link> source = plain_chain<held_link>();
    for (setter_does what : {setter_does::drops_given, setter_does::lets_go_of_parent}) {
        const sgcl::mapper<held_link> m = link_mapper<held_link>(what);
        const auto o = run<held_link>(what, [&]() -> std::string {
            const held_link copy = clone(*source, m);
            return shape(copy);
        });
        EXPECT_EQ(o.seen_dead, 0) << int(what) << ": the link died while it was copied";
        EXPECT_EQ(o.shape, cut()) << int(what);
        EXPECT_EQ(o.dead_after, 1) << int(what);
    }
}

// An enumeration of every underlying type taken as it is (DESIGN 1565, round
// 4): clone copies, debug_string prints, deep_equal and deep_hash compare an
// unsigned type's value whole, a 64-bit one's of 2^63 or more too, which is
// no int64. On the code before, clone left such a value 0 and debug_string
// printed it negative
namespace {
    enum class ge_u8 : uint8_t {};
    enum class ge_u16 : uint16_t {};
    enum class ge_u32 : uint32_t {};
    enum class ge_u64 : uint64_t {};
    enum class ge_i8 : int8_t {};
    enum class ge_i16 : int16_t {};
    enum class ge_i32 : int32_t {};
    enum class ge_i64 : int64_t {};

    template<class E>
    struct enum_box {
        int32_t id = 0;
        E e{};

        void describe(field_list& f) {
            f.add("id", id);
            f.add("e", e);
        }
    };

    // the values of an unsigned type: its maximum and the first past the
    // signed range of its width; of a signed one: its minimum and maximum
    template<class E>
    std::vector<E> enum_ends() {
        using I = std::underlying_type_t<E>;
        if constexpr (std::is_signed_v<I>) {
            return {E(std::numeric_limits<I>::min()), E(std::numeric_limits<I>::max())};
        } else {
            return {E(std::numeric_limits<I>::max()), E(I(I(1) << (8 * sizeof(I) - 1)))};
        }
    }

    template<class E>
    void clone_enum_ends(const char* name) {
        for (E v : enum_ends<E>()) {
            enum_box<E> x;
            x.id = 7;
            x.e = v;
            const enum_box<E> c = clone(x);
            EXPECT_EQ(std::underlying_type_t<E>(c.e), std::underlying_type_t<E>(v)) << name;
            EXPECT_TRUE(deep_equal(c, x)) << name;
            EXPECT_EQ(c.id, 7) << name;
        }
    }
}

TEST(GraphTools_Tests, CloneTakesAnEnumOfEveryTypeAsItIs) {
    clone_enum_ends<ge_u8>("uint8");
    clone_enum_ends<ge_u16>("uint16");
    clone_enum_ends<ge_u32>("uint32");
    clone_enum_ends<ge_u64>("uint64");
    clone_enum_ends<ge_i8>("int8");
    clone_enum_ends<ge_i16>("int16");
    clone_enum_ends<ge_i32>("int32");
    clone_enum_ends<ge_i64>("int64");
}

TEST(GraphTools_Tests, DebugStringPrintsAnUnsignedEnumAsItsNumber) {
    auto text = [](auto v) {
        enum_box<decltype(v)> x;
        x.e = v;
        return std::string(debug_string(x).as_string_view());
    };
    EXPECT_EQ(text(ge_u64(uint64_t(1) << 63)), "{id: 0, e: 9223372036854775808}");
    EXPECT_EQ(text(ge_u64(UINT64_MAX)), "{id: 0, e: 18446744073709551615}");
    EXPECT_EQ(text(ge_u64(5)), "{id: 0, e: 5}");
    EXPECT_EQ(text(ge_u32(UINT32_MAX)), "{id: 0, e: 4294967295}");
    EXPECT_EQ(text(ge_u8(200)), "{id: 0, e: 200}");
    EXPECT_EQ(text(ge_i64(INT64_MIN)), "{id: 0, e: -9223372036854775808}");
    EXPECT_EQ(text(ge_i8(-1)), "{id: 0, e: -1}");
}

// deep_equal and deep_hash read an enumeration through its signed value,
// which is one to one for every type, a 64-bit unsigned one's included:
// values at and past 2^63 apart are unequal and hash apart, equal ones equal
TEST(GraphTools_Tests, AnUnsignedEnumPast2To63ComparesAndHashesWhole) {
    const uint64_t values[] = {uint64_t(1) << 63, (uint64_t(1) << 63) + 1, UINT64_MAX, 0, uint64_t(INT64_MAX)};
    for (uint64_t a : values) {
        for (uint64_t b : values) {
            enum_box<ge_u64> x;
            enum_box<ge_u64> y;
            x.e = ge_u64(a);
            y.e = ge_u64(b);
            EXPECT_EQ(deep_equal(x, y), a == b) << a << " " << b;
            if (a == b) {
                EXPECT_EQ(deep_hash(x), deep_hash(y)) << a;
            } else {
                EXPECT_NE(deep_hash(x), deep_hash(y)) << a << " " << b;
            }
        }
    }
}

// The bounds of an enumeration of an unsigned 64-bit type read its value as
// the unsigned number it is (DESIGN 1565, round 4, point 7), in validate and
// in json's reading: 2^63 meets min(0) and fails min(1e19); 2^64 - 1 fails
// max(1e19); a signed 64-bit one's minimum fails min(0), the control. On the
// code before, 2^63 and 2^64 - 1 were "less than the minimum 0"
namespace {
    struct ge_bounded {
        ge_u64 at_least_0{};
        ge_u64 at_most_1e19{};
        ge_u64 at_least_1e19{};

        void describe(field_list& f) {
            f.add("at_least_0", at_least_0).min(0);
            f.add("at_most_1e19", at_most_1e19).max(1e19);
            f.add("at_least_1e19", at_least_1e19).min(1e19);
        }
    };

    struct ge_signed_bounded {
        ge_i64 at_least_0{};

        void describe(field_list& f) {
            f.add("at_least_0", at_least_0).min(0);
        }
    };

    std::vector<std::string> ge_failures(const vector<error>& errors) {
        std::vector<std::string> out;
        for (const error& e : errors) {
            out.emplace_back(e.message().as_string_view());
        }
        return out;
    }
}

TEST(GraphTools_Tests, BoundsOfAnUnsignedEnumReadItWhole) {
    ge_bounded x;
    x.at_least_0 = ge_u64(uint64_t(1) << 63);
    x.at_most_1e19 = ge_u64(uint64_t(1) << 63);
    x.at_least_1e19 = ge_u64(UINT64_MAX);
    EXPECT_TRUE(validate(x).empty()) << ::testing::PrintToString(ge_failures(validate(x)));
    ge_bounded y;
    y.at_least_0 = ge_u64(UINT64_MAX);
    y.at_most_1e19 = ge_u64(UINT64_MAX);
    y.at_least_1e19 = ge_u64(uint64_t(1) << 63);
    const std::vector<std::string> bad = ge_failures(validate(y));
    ASSERT_EQ(bad.size(), 2u) << ::testing::PrintToString(bad);
    EXPECT_NE(bad[0].find("/at_most_1e19"), std::string::npos) << bad[0];
    EXPECT_NE(bad[0].find("more than the maximum"), std::string::npos) << bad[0];
    EXPECT_NE(bad[1].find("/at_least_1e19"), std::string::npos) << bad[1];
    EXPECT_NE(bad[1].find("less than the minimum"), std::string::npos) << bad[1];
    // json's reading checks the same bounds
    auto ok = json::parse<ge_bounded>(R"({"at_least_0": 9223372036854775808, "at_most_1e19": 9223372036854775808, "at_least_1e19": 18446744073709551615})");
    ASSERT_TRUE(ok.has_value()) << ok.error().message();
    EXPECT_EQ(uint64_t(ok->at_least_0), uint64_t(1) << 63);
    auto refused = json::parse<ge_bounded>(R"({"at_least_0": 0, "at_most_1e19": 18446744073709551615, "at_least_1e19": 18446744073709551615})");
    ASSERT_FALSE(refused.has_value());
    EXPECT_NE(std::string(refused.error().message().as_string_view()).find("more than the maximum"), std::string::npos) << refused.error().message();
    // the control: a signed type's minimum below 0
    ge_signed_bounded s;
    s.at_least_0 = ge_i64(INT64_MIN);
    EXPECT_EQ(validate(s).size(), 1u);
}

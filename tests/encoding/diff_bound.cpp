//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bounds of diff_fields, validate and deep_equal of DESIGN 1657, by the
// pages' own words and with the library's own limits: of two values of N
// fields, elements and characters diff_fields reads at most 2N + 65536 and
// gives at most as many changes, their paths and texts bounded too; the paths
// of validate's errors; a set many others are compared with hashed once. On
// 65b8d26a1 each of the shapes grew with the product of its sides. What the
// limits cut is in diff_bound_cut.cpp.
#include <tests/encoding/diff_bound.h>
#include <tests/types.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/json.h>

#include <algorithm>
#include <cstdio>
#include <functional>

namespace {
    using namespace diff_bound;

    constexpr size_t Free = 65536;

    struct shape {
        const char* name;
        std::function<std::pair<graph, graph>(size_t)> of;
        size_t n;
    };

    std::vector<shape> shapes() {
        std::vector<shape> all = {
            {"chain", [](size_t n) { return std::pair(chain(n, 0), chain(n, 1)); }, 4000},
            {"apart", [](size_t n) { return std::pair(apart(n, false), apart(n, true)); }, 400},
            {"rings", [](size_t n) { return std::pair(ring(n, 0), ring(n + 1, 1)); }, 400},
            {"hub", [](size_t n) { return std::pair(star(n, false, n, 0), star(n, true, 0, 0)); }, 400},
            {"startext", [](size_t n) { return std::pair(star(n, false, 0, 100'000), star(n, true, 0, 0)); }, 100},
        };
        static const char* const names[5][3] = {{"nest, ahead of next", "nest, ahead of a list", "nest, ahead of a map"},
                                                {"nest, after next", "nest, after a list", "nest, after a map"},
                                                {"nest, a map after next", "nest, a map after a list", "nest, a map after a map"},
                                                {"nest, a record after next", "nest, a record after a list", "nest, a record after a map"},
                                                {"nest, a set after next", "nest, a set after a list", "nest, a set after a map"}};
        for (const where at : {where::ahead, where::after, where::map, where::record, where::set}) {
            for (unsigned link = 0; link < 3; ++link) {
                all.push_back({names[size_t(at)][link], [at, link](size_t n) { return std::pair(nest(n, at, link), links(2 * n, link)); }, 100});
            }
        }
        return all;
    }
}

// The page's "Complexity", at n and at 4n, in both orders of the two values
TEST(DiffBound, ShapesThatDifferStayWithinThePagesBounds) {
    for (const shape& s : shapes()) {
        for (const size_t n : {s.n, 4 * s.n}) {
            const auto [a, b] = s.of(n);
            const size_t size = a.size() + b.size();
            const size_t most = 2 * size + Free;
            for (const bool turned : {false, true}) {
                counts c;
                ASSERT_NO_THROW(c = turned ? counts_of(b.root, a.root, most) : counts_of(a.root, b.root, most)) << s.name << " " << n;
                std::printf("%-28s n %5zu size %8zu: read %7zu changes %7zu paths %9zu texts %9zu\n", s.name, n, size, c.reads, c.changes, c.paths, c.texts);
                EXPECT_LE(c.reads, most) << s.name << " " << n;
                EXPECT_LE(c.changes, most) << s.name << " " << n;
                // a path of at most 256 characters whole, the longer ones
                // 1 MiB; past it a reference of at most 40 characters and
                // steps no change before wrote, of at most 8 a part read
                EXPECT_LE(c.paths, (size_t(1) << 20) + 256 * c.changes + 8 * most) << s.name << " " << n;
                // each side's texts: the objects once with their fields'
                // names (70 characters of 12 units), 65536 more and a line,
                // and in each change a reference, or the part itself: of a
                // set the numbers, each a unit read and 5 characters
                EXPECT_LE(c.texts, 8 * size + 2 * Free + 200 * c.changes + 5 * most) << s.name << " " << n;
            }
        }
    }
}

// Past every bound the result is empty exactly where the values are equal
TEST(DiffBound, EmptyExactlyWhereEqual) {
    for (const size_t n : {size_t(50), size_t(700)}) {
        EXPECT_TRUE(diff_fields(ring(n, 0).root, ring(n + 1, 0).root).empty()) << n;
        EXPECT_FALSE(diff_fields(ring(n, 0).root, ring(n + 1, 1).root).empty()) << n;
        EXPECT_TRUE(diff_fields(apart(n, true).root, apart(n, true).root).empty()) << n;
        EXPECT_FALSE(diff_fields(apart(n, false).root, apart(n, true).root).empty()) << n;
    }
    // one far object differs, met after the bound is spent
    const graph a = star(300, false, 400, 0), b = star(300, true, 0, 0);
    ASSERT_GT(diff_fields(a.root, b.root).size(), 0u);
    const ptr x = make_tracked<node>(), y = make_tracked<node>();
    x->l = {a.root, make_tracked<node>()};
    y->l = {b.root, make_tracked<node>()};
    y->l[1]->v = 7;
    const auto d = diff_fields(x, y);
    EXPECT_EQ(text(d.back().path), "/l/1/v");
}

// One input, one result: at other addresses, by calls and by kept places
TEST(DiffBound, OneResultWhateverTheAddresses) {
    auto told = [](const ptr& a, const ptr& b) {
        std::string all;
        for (const field_change& c : diff_fields(a, b)) {
            all += text(c.path) + ": " + text(c.before) + " -> " + text(c.after) + "\n";
        }
        return all;
    };
    const std::function<std::pair<graph, graph>()> of[] = {
        [] { return std::pair(apart(700, false), apart(700, true)); },
        [] { return std::pair(ring(300, 0), ring(301, 1)); },
        [] { return std::pair(star(300, false, 300, 0), star(300, true, 0, 0)); },
        [] { return std::pair(nest(300, where::map, 2), links(600, 2)); },
    };
    vector<tracked_ptr<node>> between;   // moves the next ones elsewhere
    for (const auto& f : of) {
        const auto [a, b] = f();
        const std::string first = told(a.root, b.root);
        ASSERT_FALSE(first.empty());
        for (int i = 0; i < 4; ++i) {
            for (int k = 0; k <= 37 * i; ++k) {
                between.push_back(make_tracked<node>());
            }
            const auto [c, d] = f();
            sgcl::encoding::detail::graph_walks_by_places = i % 2 == 1;
            const std::string again = told(c.root, d.root);
            sgcl::encoding::detail::graph_walks_by_places = false;
            EXPECT_TRUE(again == first) << i;
        }
    }
}

// A step is escaped as RFC 6901 has it, so two places never have one path,
// and the value itself is the empty text: json::path_of's, in both tools
TEST(DiffBound, StepsAreJsonPointers) {
    const std::pair<const char*, const char*> keys[] = {
        {"a/b", "/links/a~1b/v"}, {"a~b", "/links/a~0b/v"}, {"", "/links//v"}, {"7", "/links/7/v"}, {"~1/", "/links/~01~1/v"}, {"plain", "/links/plain/v"}};
    for (const auto& [key, expected] : keys) {
        const ptr a = make_tracked<node>(), b = make_tracked<node>();
        a->links.insert_or_assign(string(key), make_tracked<node>());
        b->links.insert_or_assign(string(key), make_tracked<node>());
        b->links.begin()->second->v = -1;
        for (const bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            const auto d = diff_fields(a, b);
            const auto e = validate(b);
            sgcl::encoding::detail::graph_walks_by_places = false;
            ASSERT_EQ(d.size(), 1u) << key;
            ASSERT_EQ(e.size(), 1u) << key;
            EXPECT_EQ(text(d[0].path), expected);
            EXPECT_EQ(d[0].path, json::path_of({"links", string(key), "v"}));
            EXPECT_EQ(e[0].path(), json::path_of({"links", string(key), "v"}));
        }
    }
    // {"a/b": {"c"}} and {"a": {"b/c"}} are two places
    using deep = map<string, map<string, int>>;
    const deep x{{"a/b", {{"c", 1}}}, {"a", {{"b/c", 1}}}}, y{{"a/b", {{"c", 2}}}, {"a", {{"b/c", 2}}}};
    auto two = paths_of(diff_fields(x, y));
    std::sort(two.begin(), two.end());
    EXPECT_EQ(two, (std::vector<std::string>{"/a/b~1c", "/a~1b/c"}));
    // the value itself
    const auto whole = diff_fields(1, 2);
    ASSERT_EQ(whole.size(), 1u);
    EXPECT_EQ(text(whole[0].path), "");
    EXPECT_EQ(whole[0].path, json::path_of({}));
    const auto none = diff_fields(ptr(), ptr(make_tracked<node>()));
    ASSERT_EQ(none.size(), 1u);
    EXPECT_EQ(text(none[0].path), "");
}

// validate's paths: a chain of failing objects, n and 4n
TEST(DiffBound, ErrorsDownAChain) {
    auto characters = [](size_t n) {
        const graph g = chain(n, -1);
        size_t sum = 0;
        std::vector<std::string> given;
        for (const error& e : validate(g.root)) {
            sum += e.path().size();
            given.push_back(text(e.path()));
        }
        EXPECT_EQ(given.size(), n);
        const std::vector<std::string> whole = whole_paths(given, "error");
        std::string path;
        for (size_t i = 0; i < whole.size(); ++i) {
            if (whole[i] != path + "/v") {
                ADD_FAILURE() << i << ": " << given[i];
                break;
            }
            path += "/next";
        }
        return sum;
    };
    for (const size_t n : {size_t(1000), size_t(4000)}) {
        EXPECT_LE(characters(n), (size_t(1) << 20) + 64 * n) << n;
    }
}

namespace {
    struct digit {
        int32_t v = 0;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct grain {
        int32_t id = 0;
        vector<digit> e;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("e", e);
        }

        friend bool operator==(const grain& a, const grain& b) noexcept {
            return a.id == b.id;
        }
    };

    struct grain_hash {
        size_t operator()(const grain& g) const noexcept {
            return size_t(g.id);
        }
    };

    struct bag {
        set<grain, grain_hash> in;

        void describe(field_list& f) {
            f.add("in", in);
        }
    };

    struct bags {
        vector<set<tracked_ptr<bag>>> v;
        vector<set<grain, grain_hash>> sets;   // of given()

        void describe(field_list& f) {
            f.add("v", v);
            f.add("sets", sets);
        }
    };

    tracked_ptr<bag> bag_of(size_t numbers, int32_t last) {
        const tracked_ptr<bag> b = make_tracked<bag>();
        for (int32_t i = 0; i < 9; ++i) {
            grain g;
            g.id = i;
            for (size_t k = 0; k < numbers / 9; ++k) {
                g.e.push_back(digit{int32_t(k)});
            }
            g.e.push_back(digit{last});
            b->in.insert(g);
        }
        return b;
    }

    // n sets of two pointers, one to a small object and one to an object all
    // lead to, whose set of nine records holds n numbers; put in in the
    // order asked for
    tracked_ptr<bags> bags_of(size_t n, bool turned) {
        const tracked_ptr<bags> all = make_tracked<bags>();
        const tracked_ptr<bag> shared = bag_of(n, -1);
        for (size_t i = 0; i < n; ++i) {
            const tracked_ptr<bag> small = bag_of(0, int32_t(i));
            set<tracked_ptr<bag>> s;
            s.insert(turned ? shared : small);
            s.insert(turned ? small : shared);
            all->v.push_back(s);
        }
        return all;
    }
}

// The numbers read of a set that n others are compared with: its elements
// are hashed once more when it is met again, and not n times
TEST(DiffBound, ASetMetManyTimesIsHashedTwice) {
    static size_t numbers = 0;
    const mapper_view<digit> digits({{"v", [](const digit& d) {
                                         ++numbers;
                                         return d.v;
                                     }}});
    const mapper_view<grain> view({{"id", &grain::id}, {"e", &grain::e, digits}});
    auto read = [&view](size_t n, bool differ, bool diff) {
        const tracked_ptr<bags> a = bags_of(n, false), b = bags_of(n, true);
        if (differ) {
            b->v[n - 1] = set<tracked_ptr<bag>>{bag_of(0, -2), bag_of(0, -3)};   // two others than a's
        }
        numbers = 0;
        if (diff) {
            EXPECT_EQ(diff_fields(a, b, view).empty(), !differ);
        } else {
            EXPECT_EQ(deep_equal(a, b, view), !differ);
        }
        return numbers;
    };
    for (const bool diff : {false, true}) {
        for (const bool differ : {false, true}) {
            const size_t x = read(360, differ, diff), y = read(1440, differ, diff);
            std::printf("a set met by n: numbers read at 360: %zu, at 1440: %zu\n", x, y);
            // 18 numbers in each small object, n in the shared one, of two
            // values: 38n; each read by its hash at most twice and compared
            EXPECT_LE(y, 5 * x) << diff << differ;
            EXPECT_LE(y, 4 * 38 * size_t(1440)) << diff << differ;
        }
    }
}

namespace {
    struct level;

    struct level_hash {
        size_t operator()(const level& l) const noexcept;
    };

    struct level {
        int32_t id = 0;
        set<level, level_hash> in;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("in", in);
        }

        friend bool operator==(const level& a, const level& b) noexcept {
            return a.id == b.id;
        }
    };

    size_t level_hash::operator()(const level& l) const noexcept {
        return size_t(l.id);
    }

    level levels_of(size_t n) {
        level at;
        for (size_t i = 0; i < n; ++i) {
            level up;
            up.in.insert(at);
            for (int32_t k = 1; k < 10; ++k) {
                level one;
                one.id = k;
                up.in.insert(one);
            }
            at = up;
        }
        return at;
    }
}

// Sets of ten by value, each in an element of the one above it: matched
// level by level, each was hashed again with every level above, n * n / 2 of
// them; now for its own and for the one it lies in
TEST(DiffBound, SetsWithinSetsAreHashedOnceMore) {
    static size_t reads = 0;
    const mapper_view<level> view({{"id", [](const level& l) {
                                        ++reads;
                                        return l.id;
                                    }},
                                   {"in", &level::in}});
    auto read = [&view](size_t n) {
        const level a = levels_of(n), b = levels_of(n);
        for (const bool places : {false, true}) {
            sgcl::encoding::detail::graph_walks_by_places = places;
            reads = 0;
            EXPECT_TRUE(deep_equal(a, b, view)) << places;
            sgcl::encoding::detail::graph_walks_by_places = false;
            std::printf("sets within sets, %zu levels, places %d: %zu reads\n", n, places, reads);
            EXPECT_LE(reads, 2 * 10 * n * 6) << places;   // of both: hashed at most four times, compared
        }
        return reads;
    };
    const size_t x = read(40), y = read(160);
    EXPECT_LE(y, 5 * x);
}

// One set two fields give under two views, of which the second tells its
// elements apart and the first does not: the hashes kept are each view's own,
// or every element of one set would be compared with all of the other's
TEST(DiffBound, ASetUnderTwoViewsIsHashedUnderEach) {
    static size_t reads = 0;
    const auto id = [](const grain& g) {
        ++reads;
        return g.id;
    };
    const mapper_view<grain> by_id({{"id", id}}), by_all({{"id", id}, {"e", &grain::e}});
    const mapper_view<bag> view({{"x", &bag::in, by_id}, {"y", &bag::in, by_all}});
    const auto of = [](size_t n, int32_t last) {
        const tracked_ptr<bag> b = make_tracked<bag>();
        for (size_t i = 0; i < n; ++i) {
            b->in.insert(grain{int32_t(i), {digit{last}}});
        }
        return b;
    };
    const size_t n = 1000;
    const auto p = of(n, 1), q = of(n, 2);   // equal by x, unequal by y
    const vector<set<tracked_ptr<bag>>> a(6, {p}), b(6, {q});
    reads = 0;
    EXPECT_EQ(diff_fields(a, b, view).size(), 6u);
    std::printf("a set under two views: %zu reads of %zu elements\n", reads, 2 * n);
    EXPECT_LE(reads, 6u * 6 * 2 * n);   // each time: both sets by x and by y, hashed and compared
}

// The same where the set is what a getter gives, each time another at
// perhaps the same place: a hash kept of the one before may not cost the
// product of the two
TEST(DiffBound, SetsGettersGiveAreHashedForThemselves) {
    static size_t reads = 0;
    struct source {
        int32_t from = 0;
    };
    const mapper_view<grain> grains({{"id", [](const grain& g) {
                                         ++reads;
                                         return g.id;
                                     }}});
    const mapper_view<source> view({{"s", [](const source& s) {
                                         set<grain, grain_hash> made;
                                         for (int32_t i = 0; i < 200; ++i) {
                                             grain g;
                                             g.id = s.from + i;
                                             made.insert(g);
                                         }
                                         return made;
                                     }, grains}});
    vector<source> a, b;
    for (int32_t i = 0; i < 100; ++i) {
        a.push_back(source{i * 1000});
        b.push_back(source{i * 1000});
    }
    reads = 0;
    EXPECT_TRUE(deep_equal(a, b, view));
    std::printf("sets getters give: %zu reads of 40 000 elements\n", reads);
    EXPECT_LE(reads, 4u * 40'000);   // hashed and compared, each perhaps twice
}

namespace {
    struct link_to {
        ptr to;

        void describe(field_list& f) {
            f.add("to", to);
        }
    };
}

// What getters make anew at each call: two rings whose links lie in an
// object a getter makes, so every pair brings two that nobody met before
TEST(DiffBound, ObjectsGettersMakeAnewAreBoundedToo) {
    static size_t calls, most;
    const mapper_view<node> outer({{"v", &node::v}, {"to", [](const node& x) {
                                                           if (++calls > most) {
                                                               throw std::runtime_error("more calls than the bound");
                                                           }
                                                           const tracked_ptr<link_to> y = make_tracked<link_to>();
                                                           y->to = x.next;
                                                           return y;
                                                       }}});
    for (const size_t n : {size_t(400), size_t(1600)}) {
        calls = 0;
        most = 4 * (2 * n + 1) + Free;
        const graph a = ring(n, 0), b = ring(n + 1, 1), c = ring(n + 1, 0);
        ASSERT_NO_THROW(EXPECT_FALSE(diff_fields(a.root, b.root, outer).empty())) << n;
        std::printf("links made anew, n %zu: %zu calls\n", n, calls);
        calls = 0;
        ASSERT_NO_THROW(EXPECT_TRUE(diff_fields(a.root, c.root, outer).empty())) << n;
        std::printf("the same, equal: %zu calls\n", calls);
    }
}

// An object n changes write, whose getter makes a large one at each call:
// its characters are written again with it, whatever its address
TEST(DiffBound, TextsOfObjectsMadeAnew) {
    const mapper_view<node> view({{"v", &node::v}, {"big", [](const node&) {
                                                         const tracked_ptr<inner> y = make_tracked<inner>();
                                                         for (int32_t i = 0; i < 1000; ++i) {
                                                             y->e.push_back(1000 + i);
                                                         }
                                                         return y;
                                                     }}});
    auto characters = [&view](size_t n) {
        vector<ptr> a, b;
        const ptr one = make_tracked<node>();
        for (size_t i = 0; i < n; ++i) {
            a.push_back(ptr());
            b.push_back(one);
        }
        size_t sum = 0;
        const auto d = diff_fields(a, b, view);
        EXPECT_EQ(d.size(), n);
        for (const field_change& c : d) {
            sum += c.after.size();
        }
        return sum;
    };
    // 6000 characters of the numbers once, 65536 again and a line of 6100,
    // a reference in each
    for (const size_t n : {size_t(100), size_t(400)}) {
        EXPECT_LE(characters(n), 6100 + 65536 + 6100 + 20 * n) << n;
    }
}

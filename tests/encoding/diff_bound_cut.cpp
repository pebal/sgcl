//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The limits of diff_fields and validate (DESIGN 1657) cut by the tests' hook
// (GraphBounds): what they cut and where, at the limit and one past it; that
// the result is empty exactly where the values are equal, whatever the
// limit, over the graphs of graph_knots.h; that a path that begins at an
// earlier change is that one's path with the steps it says; growth at n and
// 4n past the limits; and the memory of it.
#include <tests/common/memory_meter.h>
#include <tests/encoding/diff_bound.h>
#include <tests/encoding/graph_knots.h>
#include <tests/types.h>
#include <sgcl/encoding/detail/graph.h>

#include <cstdio>
#include <functional>
#include <random>

namespace {
    using namespace diff_bound;
    using sgcl::encoding::detail::graph_bounds;
    using sgcl::encoding::detail::GraphBounds;

    struct cut {
        explicit cut(const GraphBounds& to) {
            graph_bounds = to;
        }
        cut(const cut&) = delete;
        cut& operator=(const cut&) = delete;
        ~cut() {
            graph_bounds = GraphBounds{};
        }
    };
    constexpr GraphBounds Whole{};
    constexpr size_t All = SIZE_MAX / 4;
}

// One object of before against n of after: each pair but the first meets it
// again, so k pairs come to (k - 1) * X while the objects gone through are
// the two lists, X and the k of after. The pair that takes the sum one past
// the bound is one change; at the bound it is gone through
TEST(DiffBoundCut, ObjectsMetAgainAtTheBoundAndOnePast) {
    const size_t n = 12;
    const graph a = star(n, false, 40, 0), b = star(n, true, 0, 0);
    const size_t x = size_of(*a.all[1]), y = size_of(*b.all[1]);
    const size_t roots = size_of(*a.root) + size_of(*b.root);
    const auto changes = [&](size_t met_again) {
        const cut c({.met_again = met_again});
        return diff_fields(a.root, b.root).size();
    };
    // gone through, a pair gives v and the 40 numbers; whole, one change
    for (size_t k = 2; k <= n; ++k) {
        const size_t again = (k - 1) * x, first = roots + x + (k - 1) * y;   // the new one of a pair counts with the pair after it
        ASSERT_GT(again, 0u);
        if (again <= first) {
            continue;
        }
        const size_t at = again - first;
        EXPECT_EQ(changes(at), k * 41 + (n - k)) << k;
        EXPECT_EQ(changes(at - 1), (k - 1) * 41 + (n - k + 1)) << k;
    }
    EXPECT_EQ(changes(All), n * 41);
    // the other way round: before's n objects against after's one
    const cut c({.met_again = 0});
    const auto d = diff_fields(b.root, a.root);
    EXPECT_FALSE(d.empty());
    EXPECT_EQ(d.size(), diff_fields(a.root, b.root).size());
    EXPECT_EQ(text(d.back().path), "/l/11");
}

// A path of 256 characters is whole, and one longer while the longer ones
// come to the limit; the first past it begins at the change before
TEST(DiffBoundCut, PathsAtTheBoundsAndOnePast) {
    // "/next" k times and "/v": 5k + 2 characters
    const graph a = chain(60, 0), b = chain(60, 1);
    const auto paths = [&](size_t whole_path, size_t long_paths) {
        const cut c({.whole_path = whole_path, .long_paths = long_paths});
        return paths_of(diff_fields(a.root, b.root));
    };
    const std::vector<std::string> all = paths(All, All);
    ASSERT_EQ(all.size(), 60u);
    ASSERT_EQ(all[50].size(), 252u);
    ASSERT_EQ(all[51].size(), 257u);
    EXPECT_EQ(paths(Whole.whole_path, Whole.long_paths), all);
    const auto none_long = paths(256, 0);
    for (size_t i = 0; i <= 50; ++i) {
        EXPECT_EQ(none_long[i], all[i]);
    }
    EXPECT_EQ(none_long[51], "#(change 50, 1 up)#/next/v");
    EXPECT_EQ(none_long[59], "#(change 58, 1 up)#/next/v");
    EXPECT_EQ(paths(252, 0)[50], all[50]);
    EXPECT_EQ(paths(251, 0)[50], "#(change 49, 1 up)#/next/v");
    EXPECT_EQ(paths(256, 257)[51], all[51]);
    EXPECT_EQ(paths(256, 257)[52], "#(change 51, 1 up)#/next/v");
    EXPECT_EQ(paths(256, 256)[51], "#(change 50, 1 up)#/next/v");
    EXPECT_EQ(paths(256, 257 + 262)[52], all[52]);
    EXPECT_EQ(paths(256, 257 + 261)[52], "#(change 51, 1 up)#/next/v");
    EXPECT_EQ(whole_paths(none_long), all);
    EXPECT_EQ(whole_paths(paths(0, 0)), all);
    // validate's the same
    const graph bad = chain(60, -1);
    const cut c({.long_paths = 0});
    const auto errors = validate(bad.root);
    ASSERT_EQ(errors.size(), 60u);
    EXPECT_EQ(text(errors[50].path()), all[50]);
    EXPECT_EQ(text(errors[51].path()), "#(error 50, 1 up)#/next/v");
}

// A text names the change that wrote an object by its path, and where that
// path begins at an earlier change by its index: never one in another. The
// object's 70 000 characters are written a first time, again in the second
// text (at most as many more and 65536), and named in the third
TEST(DiffBoundCut, AReferenceNeverHoldsAReference) {
    const cut c({.whole_path = 0, .long_paths = 0});
    const ptr big = make_tracked<node>();
    big->s = string(std::string(70'000, 'x'));
    const graph a = made(1), b = made(1);
    for (const char* key : {"a", "b", "c"}) {
        a.root->links.insert_or_assign(string(key), ptr());
        b.root->links.insert_or_assign(string(key), big);
    }
    const auto d = diff_fields(a.root, b.root);
    ASSERT_EQ(d.size(), 3u);
    const std::string first = text(d[0].path);   // the first path has none before it
    EXPECT_EQ(first.substr(0, 7), "/links/");
    EXPECT_GT(d[1].after.size(), 70'000u);
    EXPECT_EQ(text(d[2].after), "#(" + first + ")#");
    const graph r = chain(30, 0), s = chain(30, 0);
    for (size_t i = 0; i < 30; ++i) {
        s.all[i]->v = 1;
    }
    for (const size_t i : {27, 28, 29}) {
        s.all[i]->l.push_back(big);
    }
    // v 30 times on the way down, then the lists on the way up
    const auto f = diff_fields(r.root, s.root);
    ASSERT_EQ(f.size(), 33u);
    EXPECT_EQ(text(f[30].path), "#(change 29, 1 up)#/l/0");
    EXPECT_GT(f[31].after.size(), 70'000u);
    EXPECT_EQ(text(f[32].after), "#(change 30)#");
}

// The same graphs, what their objects hold by value led through objects that
// getters and a value form make at each call: empty exactly where equal, and
// the texts within the page's bound (the harness graph_knots_fuzz asks it of
// larger ones)
TEST(DiffBoundCut, TextsThroughObjectsMadeAnewOverKnots) {
    std::mt19937 r(7561);
    const tracked_ptr<graph_knots::made_anew> view = make_tracked<graph_knots::made_anew>(graph_knots::noted::Long);
    const tracked_ptr<graph_knots::made_anew> bare = make_tracked<graph_knots::made_anew>(size_t(0));
    size_t changes = 0;
    for (int i = 0; i < 600; ++i) {
        std::vector<uint8_t> data(8 + r() % 300);
        for (uint8_t& b : data) {
            b = uint8_t(r());
        }
        graph_knots::bytes in{data.data(), data.size()};
        const graph_knots::made a = graph_knots::build(in);
        in.changed = r() % data.size();
        in.by = uint8_t(1u << (r() & 7));
        const graph_knots::made other = graph_knots::build(in);
        in.other_ids = true;
        const graph_knots::made apart = graph_knots::build(in);
        for (const graph_knots::drawing* b : {&other.d, &a.other, &apart.d}) {
            EXPECT_EQ(graph_knots::anew_is_wrong(a, *b, *view, *bare, changes), "") << i;
        }
    }
    std::printf("through objects made anew: %zu changes\n", changes);
    EXPECT_GT(changes, 10'000u);
}

// The graphs of graph_knots.h: empty exactly where equal, whatever the
// limits; every path, put together, the one with no limit; by calls and by
// places the same
TEST(DiffBoundCut, EmptyExactlyWhereEqualOverKnots) {
    using graph_knots::build;
    using graph_knots::drawing;
    std::mt19937 r(1657);
    size_t equal = 0, unequal = 0, shortened = 0, other_result = 0;
    for (int i = 0; i < 3000; ++i) {
        std::vector<uint8_t> data(8 + r() % 60);
        for (uint8_t& b : data) {
            b = uint8_t(r());
        }
        graph_knots::bytes in{data.data(), data.size()};
        const graph_knots::made a = build(in, 24);
        in.changed = r() % data.size();
        in.by = uint8_t(1u << (r() & 7));
        const graph_knots::made other = build(in, 24);
        const auto told = [&](const drawing& x, const drawing& y, size_t met_again, size_t whole, size_t long_paths) {
            const cut c({.met_again = met_again, .whole_path = whole, .long_paths = long_paths});
            return diff_fields(x, y);
        };
        for (const drawing* y : {&other.d, &a.other}) {
            const bool same = deep_equal(a.d, *y);
            (same ? equal : unequal) += 1;
            const auto whole = told(a.d, *y, All, All, All);
            EXPECT_EQ(whole.empty(), same) << i;
            for (const size_t met_again : {size_t(0), size_t(1 + r() % 60), size_t(400)}) {
                const auto with = told(a.d, *y, met_again, All, All);
                const auto cut_too = told(a.d, *y, met_again, r() % 12, r() % 40);
                ASSERT_EQ(with.empty(), same) << i << " " << met_again;
                ASSERT_EQ(whole_paths(paths_of(cut_too)), paths_of(with)) << i << " " << met_again;
                other_result += paths_of(with) != paths_of(whole);
                for (size_t k = 0; k < with.size(); ++k) {
                    ASSERT_LE(cut_too[k].path.size(), with[k].path.size());
                    shortened += cut_too[k].path.size() < with[k].path.size();
                }
                sgcl::encoding::detail::graph_walks_by_places = true;
                const auto places = told(a.d, *y, met_again, All, All);
                sgcl::encoding::detail::graph_walks_by_places = false;
                ASSERT_EQ(paths_of(places), paths_of(with)) << i << " " << met_again;
            }
        }
    }
    std::printf("knots: %zu equal, %zu not; %zu paths shortened, %zu results the limit changed\n", equal, unequal, shortened, other_result);
    EXPECT_GT(equal, 100u);
    EXPECT_GT(unequal, 1000u);
    EXPECT_GT(shortened, 1000u);
    EXPECT_GT(other_result, 0u);   // (few: its objects are of about one size, so those met again come to no more than the new ones)
}

// Small graphs of links at random, where nearly every pair meets again what
// was gone through: the same, and what the pages say of the sizes
TEST(DiffBoundCut, EmptyExactlyWhereEqualOverSmallGraphs) {
    std::mt19937 r(16570);
    size_t equal = 0, unequal = 0, other_result = 0;
    for (int i = 0; i < 4000; ++i) {
        const size_t n = 1 + r() % 7;
        const auto linked = [&](uint32_t seed, size_t objects) {
            std::mt19937 q(seed);
            const graph g = made(objects);
            for (size_t k = 0; k < objects; ++k) {
                // a cover of the first n objects: equal to them, but where marked
                std::mt19937 of(seed + uint32_t(k % n) * 7919);
                const auto to = [&] { return g.all[of() % n + n * (q() % (objects / n))]; };
                if (of() % 2) {
                    g.all[k]->next = to();
                }
                for (size_t links = of() % 3; links; --links) {
                    g.all[k]->l.push_back(to());
                }
                numbers(g.all[k], of() % 3 ? of() % 4 : 60, where::after);   // a large one met by small ones
            }
            return g;
        };
        const uint32_t seed = uint32_t(r());
        const size_t differ = r() % 3;
        // a cover of a, equal to it; one object of it another; or a graph of
        // its own, whose objects are small
        const graph a = linked(seed, n), b = linked(differ == 2 ? uint32_t(r()) : seed, n * (1 + r() % 3));
        if (differ) {
            b.all[r() % b.all.size()]->v = 1;
        }
        for (size_t k = 0; differ == 2 && k < b.all.size(); ++k) {
            b.all[k]->e.clear();
        }
        const bool same = deep_equal(a.root, b.root);
        (same ? equal : unequal) += 1;
        const auto told = [&](size_t met_again, size_t long_paths) {
            const cut c({.met_again = met_again, .whole_path = long_paths, .long_paths = long_paths});
            const auto d = diff_fields(a.root, b.root);
            EXPECT_EQ(d.empty(), same) << i << " " << met_again;
            return d;
        };
        const auto whole = told(All, All);
        for (const size_t met_again : {size_t(0), size_t(r() % 60), size_t(200)}) {
            const auto with = told(met_again, All);
            other_result += paths_of(with) != paths_of(whole);
            ASSERT_LE(with.size(), 2 * (a.size() + b.size()) + met_again) << i;
            ASSERT_EQ(whole_paths(paths_of(told(met_again, 0))), paths_of(with)) << i;
        }
    }
    std::printf("small graphs: %zu equal, %zu not; %zu results the limit changed\n", equal, unequal, other_result);
    EXPECT_GT(equal, 1000u);
    EXPECT_GT(unequal, 1000u);
    EXPECT_GT(other_result, 100u);
}

namespace {
    struct item {
        int32_t n = 0;

        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    struct shelf {
        vector<item> v;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };
}

// A getter that throws ends the call wherever it is asked, in the reading of
// a size and in the parting into classes too, and the next call is whole; one
// that grows the vector its own element lies in is found at the same places
TEST(DiffBoundCut, AGetterThatThrowsOrMovesItsElementAtAnyCall) {
    const cut c({.met_again = 0, .whole_path = 8, .long_paths = 64});
    static size_t calls, at;
    static shelf* grows;
    // the text first, so that n is read after it
    const mapper_view<item> view({{"text", [](const item& x) {
                                       if (++calls == at) {
                                           if (!grows) {
                                               throw std::runtime_error("asked");
                                           }
                                           grows->v.push_back(item{});
                                       }
                                       return string(std::string(size_t(x.n) + 20, 'x'));
                                   }},
                                  {"n", &item::n}});
    // one shelf of before against five: its size is asked for at the second
    const auto shelves = [](bool second) {
        vector<tracked_ptr<shelf>> all;
        for (int32_t i = 0; i < 5; ++i) {
            if (second || !i) {
                const tracked_ptr<shelf> x = make_tracked<shelf>();
                for (int32_t k = 0; k < 3; ++k) {
                    x->v.push_back(item{second ? i + 1 : 0});
                }
                all.push_back(x);
            } else {
                all.push_back(all[0]);
            }
        }
        return all;
    };
    const auto a = shelves(false), b = shelves(true);
    calls = at = 0;
    grows = nullptr;
    const auto whole = paths_of(diff_fields(a, b, view));
    const size_t all = calls;
    ASSERT_FALSE(whole.empty());
    for (at = 1; at <= all; ++at) {
        calls = 0;
        EXPECT_THROW((void)diff_fields(a, b, view), std::runtime_error) << at;
    }
    at = calls = 0;
    EXPECT_EQ(paths_of(diff_fields(a, b, view)), whole);
    size_t refused = 0;
    for (size_t k = 1; k <= all; ++k) {
        const auto p = shelves(false), q = shelves(true);
        grows = p[0].get();
        at = k;
        calls = 0;
        try {
            (void)diff_fields(p, q, view);   // (the getter was asked for an element of q: that shelf is as it was)
        } catch (const std::logic_error&) {
            ++refused;
        }
        grows = nullptr;
    }
    at = 0;
    std::printf("a getter that moves its element at each of %zu calls: %zu refused\n", all, refused);
    EXPECT_GE(refused, all / 4);
}

// Past the limits all grows as the values do: n and 4n, at most 5 times
TEST(DiffBoundCut, LinearPastTheLimits) {
    const cut c({.met_again = 1000, .whole_path = 64, .long_paths = 1000});
    struct shape {
        const char* name;
        std::function<std::pair<graph, graph>(size_t)> of;
    };
    const shape shapes[] = {
        {"chain", [](size_t n) { return std::pair(chain(n, 0), chain(n, 1)); }},
        {"apart", [](size_t n) { return std::pair(apart(n, false), apart(n, true)); }},
        {"rings", [](size_t n) { return std::pair(ring(n, 0), ring(n + 1, 1)); }},
        {"hub", [](size_t n) { return std::pair(star(n, false, n, 0), star(n, true, 0, 0)); }},
        {"hub turned", [](size_t n) { return std::pair(star(n, true, 0, 0), star(n, false, n, 0)); }},
        {"nest", [](size_t n) { return std::pair(nest(n, where::after, 0), links(2 * n, 0)); }},
        {"nest of a map", [](size_t n) { return std::pair(nest(n, where::map, 2), links(2 * n, 2)); }},
    };
    for (const shape& s : shapes) {
        counts at[2];
        for (size_t i = 0; i < 2; ++i) {
            const auto [a, b] = s.of(i ? 2000 : 500);
            at[i] = counts_of(a.root, b.root, All);
            std::printf("%-14s n %4d: read %6zu changes %6zu paths %8zu texts %8zu\n", s.name, i ? 2000 : 500, at[i].reads, at[i].changes, at[i].paths, at[i].texts);
            EXPECT_LE(at[i].reads, 2 * (a.size() + b.size()) + 1000) << s.name;
        }
        EXPECT_LE(at[1].reads, 5 * at[0].reads) << s.name;
        EXPECT_LE(at[1].changes, 5 * at[0].changes + 64) << s.name;
        EXPECT_LE(at[1].paths, 5 * at[0].paths + 64 * 64) << s.name;
    }
}

// The memory of a call by the object: a chain each object of which differs,
// and a nest; past the limits cut, where it is the values' alone. An object
// of both takes its pair and its slots (some 70 bytes), the words that hold it,
// its change's three strings, and, most of it, the open level of the chain:
// a frame and ten fields with their names. Measured 2 537 bytes of peak and
// 3 389 allocated an object of the chain (Debug); the bounds lie some 15 %
// above
TEST(DiffBoundCut, MemoryByTheObject) {
    const cut c({.met_again = 1000, .whole_path = 64, .long_paths = 1000});
    const auto f = [](const std::pair<graph, graph>& g) { return diff_fields(g.first.root, g.second.root); };
    EXPECT_MEMORY_LINEAR([](size_t n) { return std::pair(chain(n, 0), chain(n, 1)); }, f,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 2900, .allocated_per_unit = 3900});
    EXPECT_MEMORY_LINEAR([](size_t n) { return std::pair(nest(n, where::after, 0), links(2 * n, 0)); }, f,
                         memory_linearity::Options{.n = 2000, .peak_per_unit = 5000, .allocated_per_unit = 10000});
}

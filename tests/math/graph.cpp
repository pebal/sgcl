//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::graph, topological_sorter, cycle_error: the order (every edge kept,
// the ties by the order the nodes were first named), the cycle reported
// (a real cycle of the graph's edges), the strongly connected components
// against a brute-force closure of reachability on random graphs, their
// order (every edge between components forward), the sorter driven as a
// pool of workers would (every node once, after its predecessors, the
// rounds of a layered graph), its mistakes refused, a chain of 200 000
// nodes (no recursion), Python's graphlib on the same graphs.
#include <tests/types.h>
#include <tests/common/let_go_plain.h>
#include <tests/common/plain_per_object.h>
#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#endif
#include <sgcl/math/math.h>

#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    namespace math = sgcl::math;
    using sgcl::string;

    std::string s(const string& v) {
        return std::string(v.as_string_view());
    }

    std::vector<std::string> plain(const sgcl::vector<string>& v) {
        std::vector<std::string> out;
        for (const auto& x : v) {
            out.push_back(s(x));
        }
        return out;
    }

    // A random graph of n nodes "0" … "n-1": an edge i -> j with probability p
    // (only i < j when acyclic), added in a shuffled order
    math::graph random_graph(int n, double p, bool acyclic, uint32_t seed, std::vector<std::pair<int, int>>& edges) {
        std::mt19937 rng(seed);
        std::uniform_real_distribution<double> u(0, 1);
        edges.clear();
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                if (i != j && (!acyclic || i < j) && u(rng) < p) {
                    edges.push_back({i, j});
                }
            }
        }
        std::shuffle(edges.begin(), edges.end(), rng);
        math::graph g;
        for (int i = 0; i < n; ++i) {
            g.add(string(std::to_string(i)));
        }
        for (auto [a, b] : edges) {
            g.add(string(std::to_string(b)), {string(std::to_string(a))});
        }
        return g;
    }
}

TEST(Math_Graph, OrderAndTies) {
    math::graph g;
    g.add("app", {"db", "cache"});
    g.add("db", {"config"});
    g.add("cache", {"config"});
    auto o = g.order();
    ASSERT_TRUE(o);
    EXPECT_EQ(plain(*o), (std::vector<std::string>{"config", "db", "cache", "app"}));
    EXPECT_EQ(g.size(), 4u);
    EXPECT_TRUE(g.contains("config"));
    EXPECT_FALSE(g.contains("log"));
    EXPECT_EQ(plain(g.nodes()), (std::vector<std::string>{"app", "db", "cache", "config"}));
    EXPECT_EQ(plain(g.predecessors("app")), (std::vector<std::string>{"db", "cache"}));
    EXPECT_EQ(plain(g.successors("config")), (std::vector<std::string>{"db", "cache"}));
    EXPECT_TRUE(g.predecessors("none").empty());
    EXPECT_TRUE(g.successors("none").empty());
    // an edge again: nothing new
    g.add("app", {"db", "db"});
    EXPECT_EQ(g.predecessors("app").size(), 2u);
    // independent nodes: in the order named
    math::graph flat;
    for (auto n : {"c", "a", "b"}) {
        flat.add(n);
    }
    EXPECT_EQ(plain(*flat.order()), (std::vector<std::string>{"c", "a", "b"}));
    // the empty graph
    math::graph none;
    EXPECT_TRUE(none.empty());
    EXPECT_TRUE(none.order()->empty());
    EXPECT_TRUE(none.components().empty());
}

TEST(Math_Graph, Cycles) {
    math::graph self;
    self.add("a", {"a"});
    auto e = self.order();
    ASSERT_FALSE(e);
    EXPECT_EQ(plain(e.error().cycle), (std::vector<std::string>{"a"}));
    EXPECT_EQ(std::string(e.error().message().as_string_view()), "math: the graph has a cycle: a -> a");
    math::graph g;
    g.add("init", {"config"});
    g.add("config", {"log"});
    g.add("log", {"init"});
    g.add("app", {"init"});
    auto c = g.order();
    ASSERT_FALSE(c);
    EXPECT_EQ(plain(c.error().cycle), (std::vector<std::string>{"log", "config", "init"}));
    EXPECT_FALSE(math::topological_sorter::of(g));
    // on random graphs: what is reported is a cycle of the graph's edges
    for (uint32_t seed = 0; seed < 50; ++seed) {
        std::vector<std::pair<int, int>> edges;
        auto r = random_graph(20, 0.08, false, seed, edges);
        auto o = r.order();
        if (o) {
            continue;
        }
        std::set<std::pair<int, int>> es(edges.begin(), edges.end());
        auto cyc = plain(o.error().cycle);
        ASSERT_FALSE(cyc.empty());
        for (size_t i = 0; i < cyc.size(); ++i) {
            const int a = std::stoi(cyc[i]), b = std::stoi(cyc[(i + 1) % cyc.size()]);
            EXPECT_TRUE(es.count({a, b})) << seed << ": " << a << " -> " << b;
        }
    }
}

// Random acyclic graphs: the order keeps every edge
TEST(Math_Graph, OrderKeepsEveryEdge) {
    for (uint32_t seed = 0; seed < 100; ++seed) {
        std::vector<std::pair<int, int>> edges;
        auto g = random_graph(40, 0.1, true, seed, edges);
        auto o = g.order();
        ASSERT_TRUE(o) << seed;
        std::map<std::string, size_t> at;
        auto v = plain(*o);
        ASSERT_EQ(v.size(), 40u);
        for (size_t i = 0; i < v.size(); ++i) {
            at[v[i]] = i;
        }
        for (auto [a, b] : edges) {
            EXPECT_LT(at[std::to_string(a)], at[std::to_string(b)]);
        }
    }
}

// The components against the closure of reachability: two nodes in one
// component exactly when each reaches the other; every edge between two
// components goes forward in the list
TEST(Math_Graph, ComponentsAgainstReachability) {
    for (uint32_t seed = 0; seed < 100; ++seed) {
        const int n = 25;
        std::vector<std::pair<int, int>> edges;
        auto g = random_graph(n, 0.06, false, seed, edges);
        std::vector<std::vector<bool>> reach(n, std::vector<bool>(n, false));
        for (int i = 0; i < n; ++i) {
            reach[i][i] = true;
        }
        for (auto [a, b] : edges) {
            reach[a][b] = true;
        }
        for (int k = 0; k < n; ++k) {
            for (int i = 0; i < n; ++i) {
                for (int j = 0; j < n; ++j) {
                    if (reach[i][k] && reach[k][j]) {
                        reach[i][j] = true;
                    }
                }
            }
        }
        auto comps = g.components();
        std::vector<int> comp(n, -1);
        size_t total = 0;
        for (size_t c = 0; c < comps.size(); ++c) {
            for (auto& name : comps[c]) {
                comp[std::stoi(s(name))] = int(c);
                ++total;
            }
        }
        ASSERT_EQ(total, size_t(n));
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                EXPECT_EQ(comp[i] == comp[j], reach[i][j] && reach[j][i]) << seed << " " << i << " " << j;
            }
        }
        for (auto [a, b] : edges) {
            EXPECT_LE(comp[a], comp[b]) << seed;
        }
    }
    // the example of the page: b a c, then d
    math::graph g;
    g.add("b", {"a"});
    g.add("c", {"b"});
    g.add("a", {"c"});
    g.add("d", {"c"});
    auto comps = g.components();
    ASSERT_EQ(comps.size(), 2u);
    EXPECT_EQ(plain(comps[0]), (std::vector<std::string>{"b", "a", "c"}));
    EXPECT_EQ(plain(comps[1]), (std::vector<std::string>{"d"}));
}

// A chain of 200 000 nodes and a cycle as long: no recursion to overflow
TEST(Math_Graph, DeepGraphs) {
    const int n = 200000;
    math::graph chain;
    for (int i = 1; i < n; ++i) {
        chain.add(string(std::to_string(i)), {string(std::to_string(i - 1))});
    }
    auto o = chain.order();
    ASSERT_TRUE(o);
    EXPECT_EQ(o->size(), size_t(n));
    EXPECT_EQ(s((*o)[0]), "0");
    EXPECT_EQ(chain.components().size(), size_t(n));
    chain.add("0", {string(std::to_string(n - 1))});
    auto comps = chain.components();
    ASSERT_EQ(comps.size(), 1u);
    EXPECT_EQ(comps[0].size(), size_t(n));
    auto e = chain.order();
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().cycle.size(), size_t(n));
}

// The sorter as a pool drives it: every node once, after its predecessors
TEST(Math_Graph, TheSorter) {
    for (uint32_t seed = 0; seed < 50; ++seed) {
        std::vector<std::pair<int, int>> edges;
        auto g = random_graph(30, 0.1, true, seed, edges);
        auto sorter = math::topological_sorter::of(g);
        ASSERT_TRUE(sorter);
        std::mt19937 rng(seed);
        std::set<std::string> done;
        std::vector<std::string> running;
        size_t handed = 0;
        while (sorter->active()) {
            for (auto& n : sorter->ready()) {
                running.push_back(s(n));
                ++handed;
            }
            ASSERT_FALSE(running.empty()) << "nothing ready while active";
            // one of the running finishes, any one
            const size_t pick = rng() % running.size();
            const std::string n = running[pick];
            running.erase(running.begin() + std::ptrdiff_t(pick));
            for (auto& p : g.predecessors(string(n))) {
                EXPECT_TRUE(done.count(s(p))) << n << " before " << s(p);
            }
            sorter->done(string(n));
            done.insert(n);
            EXPECT_EQ(sorter->remaining(), 30 - done.size());
        }
        EXPECT_EQ(handed, 30u);
        EXPECT_TRUE(sorter->ready().empty());
    }
    // the rounds of a layered graph
    math::graph build;
    build.add("link", {"compile_a", "compile_b"});
    build.add("compile_a", {"generate"});
    build.add("compile_b", {"generate"});
    build.add("package", {"link", "docs"});
    auto t = math::topological_sorter::of(build);
    std::vector<std::vector<std::string>> rounds;
    while (t->active()) {
        auto now = plain(t->ready());
        rounds.push_back(now);
        for (auto& n : now) {
            t->done(string(n));
        }
    }
    EXPECT_EQ(rounds, (std::vector<std::vector<std::string>>{{"generate", "docs"}, {"compile_a", "compile_b"}, {"link"}, {"package"}}));
    // the graph copied: added to later, the sorter does not see it
    auto u = math::topological_sorter::of(build);
    build.add("deploy", {"package"});
    EXPECT_EQ(u->remaining(), 6u);
}

TEST(Math_Graph, TheSortersMistakes) {
    math::graph g;
    g.add("b", {"a"});
    auto t = math::topological_sorter::of(g);
    EXPECT_THROW(t->done("b"), std::invalid_argument);   // not ready
    EXPECT_THROW(t->done("x"), std::invalid_argument);   // not a node
    EXPECT_THROW(t->done("a"), std::invalid_argument);   // ready, not handed out
    EXPECT_EQ(plain(t->ready()), (std::vector<std::string>{"a"}));
    t->done("a");
    EXPECT_THROW(t->done("a"), std::invalid_argument);   // done already
    EXPECT_EQ(plain(t->ready()), (std::vector<std::string>{"b"}));
    t->done("b");
    EXPECT_FALSE(t->active());
    EXPECT_EQ(t->remaining(), 0u);
    // the empty graph's sorter: nothing to do
    auto e = math::topological_sorter::of(math::graph());
    ASSERT_TRUE(e);
    EXPECT_FALSE(e->active());
    EXPECT_TRUE(e->ready().empty());
}

// Copies share, clones copy
TEST(Math_Graph, CopiesAndClones) {
    math::graph g;
    g.add("a");
    auto shared = g;
    auto own = g.clone();
    g.add("b", {"a"});
    EXPECT_EQ(shared.size(), 2u);
    EXPECT_EQ(own.size(), 1u);
    own.add("c");
    EXPECT_FALSE(g.contains("c"));
}

// Python's graphlib on the same random acyclic graphs: its order is valid
// for ours and ours for its (both keep every edge), and the two agree on
// which graphs have a cycle. python3 under the tests' time cap
// (tests/common/capped_run.h, POSIX; DESIGN 1604): 30 s for the probe,
// 120 s a query; a run the cap ended fails the test as a dropped query
#if !defined(_WIN32)
TEST(Math_Graph, PythonGraphlib) {
    const sgcl_test::capped_run probe = sgcl_test::run_capped("/bin/sh -c 'command -v python3'", 30);
    ASSERT_FALSE(probe.capped) << "a dropped query: the probe for python3 past its cap of 30 s";
    if (probe.status != 0) {
        GTEST_SKIP() << "no python3";
    }
    for (uint32_t seed = 0; seed < 20; ++seed) {
        std::vector<std::pair<int, int>> edges;
        auto g = random_graph(15, 0.12, seed % 2 == 0, seed, edges);
        std::string py = "python3 -c \"import graphlib\nts = graphlib.TopologicalSorter()\nfor i in range(15): ts.add(i)\n";
        for (auto [a, b] : edges) {
            py += "ts.add(" + std::to_string(b) + ", " + std::to_string(a) + ")\n";
        }
        py += "try:\n  print('ok', ' '.join(map(str, ts.static_order())))\nexcept graphlib.CycleError:\n  print('cycle')\"";
        const sgcl_test::capped_run r = sgcl_test::run_capped(py, 120);
        ASSERT_FALSE(r.capped) << "a dropped query: python3's graphlib past its cap of 120 s, seed " << seed;
        const std::string& out = r.out;
        auto o = g.order();
        EXPECT_EQ(out.rfind("ok", 0) == 0, bool(o)) << seed << ": " << out;
    }
}
#endif

// A graph and a sorter keep their edges and their counts in managed memory
// (DESIGN 886): the plain memory each keeps, held, for 200 nodes in a chain
TEST(GraphMemory, AGraphAndASorterKeepTheirTablesInManagedMemory) {
    auto chain = [](size_t i) {
        math::graph g;
        for (size_t k = 1; k < 200; ++k) {
            g.add(sgcl::string(std::string_view("n" + std::to_string(k + i))), {sgcl::string(std::string_view("n" + std::to_string(k + i - 1)))});
        }
        return g;
    };
    EXPECT_LT(plain_bytes_per_object("graph of 200 nodes", 50, chain), 512.0);
    const math::graph g = chain(0);
    // a sorter holds a copy of the graph (graph::clone): what plain memory it
    // keeps is the copy's, and its own counts add none
    const double copy = plain_bytes_per_object("graph::clone of 200 nodes", 50, [&](size_t) { return g.clone(); });
    EXPECT_LT(plain_bytes_per_object("topological_sorter of 200 nodes", 50, [&](size_t) { return math::topological_sorter::of(g).value(); }), copy + 256.0);
}

// A sorter let go of mid-work, 4000 nodes of no predecessor ready and none
// handed out: its list of ready nodes (4 bytes a node) waits for the
// sorter's sweep in counted plain memory (DESIGN 1419), so that a loop of
// such sorters brings the collector's cycle by its own growth; the graph's
// copy and the counts a node, made once at of(), stay managed. Counted: to
// the byte what the list asked for (its twin: a std::vector of 4-byte ids
// given the same 4000 push_backs, 16 384 bytes); held: at most what that
// block takes of the heap (let_go_plain.h: counted_block, 16 384 B without
// assertions, 20 480 B with the counted allocator's head of 16 bytes in a
// library with them) and the engine's slack for the sorter's managed pages, which
// its input sets too, so no control loop takes them out
// (tests/common/let_go_plain.h). Before DESIGN 1419 the list was managed: 0
// counted bytes a sorter
TEST(Math_Graph, ASorterLetGoOfMidWorkIsCounted) {
    constexpr size_t Nodes = 4000;
    math::graph g;
    for (size_t k = 0; k < Nodes; ++k) {
        g.add(sgcl::string(std::string_view("n" + std::to_string(k))));
    }
    std::vector<uint32_t> twin;
    for (size_t k = 0; k < Nodes; ++k) {
        twin.push_back(uint32_t(k));
    }
    const size_t list = twin.capacity() * sizeof(uint32_t);
    auto one = [&](size_t) {
        auto s = math::topological_sorter::of(g);
        ASSERT_TRUE(s);
        EXPECT_EQ(s->remaining(), Nodes);
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("topological_sorter_4000_ready", n, one);
        EXPECT_NEAR(r.counted, double(list), 1.0) << "n=" << n;
        EXPECT_LE(r.held, allocated({list}) + engine_slack(r)) << "n=" << n << " slack " << engine_slack(r);
    }
}

// The list gives its room back as the work goes and whole at its end: a
// sorter driven to its end holds no counted bytes for its sweep
TEST(Math_Graph, ASorterDrivenToItsEndHoldsNoList) {
    constexpr size_t Nodes = 4000;
    math::graph g;
    for (size_t k = 0; k < Nodes; ++k) {
        g.add(sgcl::string(std::string_view("n" + std::to_string(k))));
    }
    auto one = [&](size_t) {
        auto s = math::topological_sorter::of(g);
        ASSERT_TRUE(s);
        for (auto& v : s->ready()) {
            s->done(v.as_string_view());
        }
        EXPECT_FALSE(s->active());
    };
    for (size_t n : {size_t(100), size_t(400)}) {
        LetGoPlain r = let_go_plain("topological_sorter_done", n, one);
        EXPECT_LT(r.counted, 64.0) << "n=" << n;
    }
}

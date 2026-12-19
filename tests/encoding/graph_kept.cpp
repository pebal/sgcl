//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools past the thread's stack (package 1504): a list's, a set's
// and a map's elements walked inside the container's own iteration by calls
// while the stack lasts, and by places kept on the walk's own stack past it
// (RULES 5: no depth limit of the tools' own), a pointer element by its
// object, held when it is kept; the tests' hook walks by kept places from
// the first level, and the two ways give the same answers. The open values'
// cost (DESIGN 1514): read again at most 16 after each call into the
// program's code.
#include <tests/encoding/common.h>
#include <tests/common/small_stack.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/encoding/detail/graph.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <string>

using namespace sgcl::encoding;

namespace graph_kept {
    struct gdeep {
        tracked_ptr<gdeep> next;
        int64_t x = 0;

        void describe(field_list& f) {
            f.add("next", next);
            f.add("x", x);
        }
    };
}

// ---------------------------------------------------------------- past the thread's stack: kept places

namespace graph_kept {
    // a tree by value through a list, a set and a map of itself
    struct vnode {
        int32_t id = 0;
        sgcl::list<vnode> l;
        sgcl::sorted_set<vnode> s;
        sgcl::sorted_map<int32_t, vnode> m;

        bool operator<(const vnode& o) const noexcept {
            return id < o.id;
        }

        void describe(field_list& f) {
            f.add("id", id).min(0);
            f.add("l", l);
            f.add("s", s);
            f.add("m", m);
        }
    };

    // n levels, each in the list, the set or the map of the one above in
    // turn; the deepest's id given
    vnode vchain(int32_t n, int32_t last) {
        vnode t;
        t.id = last;
        for (int32_t i = n - 1; i-- > 0;) {
            vnode up;
            up.id = i;
            switch (i % 3) {
                case 0:
                    up.l.push_back(std::move(t));
                    break;
                case 1:
                    up.s.insert(std::move(t));
                    break;
                default:
                    up.m.try_emplace(i, std::move(t));
                    break;
            }
            t = std::move(up);
        }
        return t;
    }

    // the five tools' answers over a and b, as one text
    template<class T>
    std::string answers(const T& a, const T& b) {
        std::string s = std::string(debug_string(a).as_string_view()) + "\n" + std::to_string(deep_hash(a)) + "\n" + std::to_string(deep_equal(a, b)) + "\n";
        for (const field_change& c : diff_fields(a, b)) {
            s += std::string(c.path.as_string_view()) + " " + std::string(c.before.as_string_view()) + " " + std::string(c.after.as_string_view()) + "\n";
        }
        for (const error& e : validate(a)) {
            s += std::string(e.path().as_string_view()) + "\n";
        }
        return s;
    }

    struct by_places {
        by_places() noexcept {
            sgcl::encoding::detail::graph_walks_by_places = true;
        }
        ~by_places() {
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
        by_places(const by_places&) = delete;
        by_places& operator=(const by_places&) = delete;
    };
}

// A tree by value through lists, sets and maps of itself, 10 000 deep, on a
// thread of 128 KB: the tools walk the first levels by calls inside each
// container's own iteration, and past what the stack holds by kept places
// on a stack of their own (RULES 5: no depth limit of the tools' own; the
// form of DepthRepairs.CloneOfTreesThroughSetsByValueOnA128KBStack, here
// through all three kinds)
TEST(GraphHeld_Tests, ListsSetsAndMapsByValuePastTheStackOnA128KBThread) {
    using namespace graph_kept;
    constexpr int32_t Deep = 10000;
    const vnode a = vchain(Deep, Deep - 1);
    const vnode b = vchain(Deep, Deep - 1);
    const vnode c = vchain(Deep, -1);
    small_stack::on_stack([&] {
        EXPECT_TRUE(deep_equal(a, b));
        EXPECT_FALSE(deep_equal(a, c));
        EXPECT_EQ(deep_hash(a), deep_hash(b));
        EXPECT_NE(deep_hash(a), deep_hash(c));
        EXPECT_TRUE(diff_fields(a, b).empty());
        const auto changes = diff_fields(a, c);
        ASSERT_EQ(changes.size(), 1u);
        EXPECT_EQ(std::string(changes[0].path.as_string_view()), "/l/0/s");   // a set compared whole: its text before and after
        EXPECT_NE(std::string(changes[0].after.as_string_view()).find("{id: -1, l: [], s: [], m: {}}"), std::string::npos);
        EXPECT_TRUE(validate(a).empty());
        const auto failures = validate(c);
        ASSERT_EQ(failures.size(), 1u);
        EXPECT_TRUE(failures[0].path().as_string_view().ends_with("/id"));
        EXPECT_GT(failures[0].path().size(), size_t(Deep));   // the deepest record's path, a step a level
        const std::string text(debug_string(c).as_string_view());
        EXPECT_NE(text.find("{id: -1, l: [], s: [], m: {}}"), std::string::npos) << text.substr(text.size() > 200 ? text.size() - 200 : 0);
    }, 128 * 1024);
}

namespace graph_kept {
    std::atomic<int> held_dead{0};
    int held_run = 0;   // the run whose objects are counted (an earlier run's die in later collections)

    struct gheld {
        tracked_ptr<gdeep> sub;
        int64_t id = 0;
        int watched = 0;   // the run that watches it (0: none)

        gheld() = default;
        gheld(const gheld&) = delete;
        gheld& operator=(const gheld&) = delete;
        ~gheld() {
            if (watched && watched == held_run) {
                held_dead.fetch_add(1, std::memory_order_relaxed);
            }
        }

        void describe(field_list& f) {
            f.add("sub", sub);
            f.add("id", id);
        }
    };

    struct pholder {
        sgcl::list<tracked_ptr<gheld>> l;
        sgcl::sorted_map<int32_t, tracked_ptr<gheld>> m;

        void describe(field_list& f) {
            f.add("l", l);
            f.add("m", m);
        }
    };

    struct pstate {
        pholder* from = nullptr;
        bool map = false;
        int dead_when_fired = -1;
        int skip = 0;   // the getter's calls before it fires (debug_string's count pass)
    };
    pstate ps;

    void pfire(const gheld& g) {
        if (g.id != 1000 || !ps.from) {
            return;
        }
        if (ps.skip > 0) {
            --ps.skip;
            return;
        }
        pholder* h = ps.from;
        ps.from = nullptr;
        const int before = held_dead.load();
        if (ps.map) {
            for (int32_t k = 1001; k < 1064; ++k) {
                h->m.erase(k);
            }
        } else {
            h->l.remove_if([](const tracked_ptr<gheld>& e) noexcept { return e->id != 1000; });
        }
        collector::force_collect(true);
        collector::force_collect(true);
        ps.dead_when_fired = held_dead.load() - before;
    }

    // the call's view: the objects the pointers lead to are under it alone
    sgcl::mapper_view<gheld> gheld_view() {
        return sgcl::mapper_view<gheld>({
            {"sub", &gheld::sub},
            {"id", [](const gheld& g) {
                 const auto read_first = g.id;   // read first: the code below may destroy it (DESIGN 1667)
                 pfire(g);
                 return read_first;
             }},
        });
    }

    SGCL_NOINLINE tracked_ptr<pholder> pholder_of(bool map) {
        tracked_ptr<pholder> h = make_tracked<pholder>();
        ++held_run;
        for (int32_t i = 0; i < 64; ++i) {
            tracked_ptr<gheld> g = make_tracked<gheld>();
            g->sub = make_tracked<gdeep>();
            g->id = 1000 + i;
            g->watched = i != 0 ? held_run : 0;
            if (map) {
                h->m.try_emplace(1000 + i, g);
            } else {
                h->l.push_back(g);
            }
        }
        return h;
    }
}

// Past the thread's stack (here from the first level, the tests' hook) a
// list's and a map's pointer elements are kept by their objects, held from
// the moment they are kept, never by their places: the program's getter
// erases the other elements and collects, and no element's object dies
// while the walk still owes it, whichever tool walks
TEST(GraphHeld_Tests, PointerElementsPastTheStackAreHeldNotPlaced) {
    using namespace graph_kept;
    using W = std::string (*)(const pholder&, const sgcl::mapper_view<gheld>&);
    const W tools[] = {
        [](const pholder& h, const sgcl::mapper_view<gheld>& v) { return std::string(debug_string(h, v).as_string_view()); },
        [](const pholder& h, const sgcl::mapper_view<gheld>& v) { return std::to_string(deep_hash(h, v)); },
        [](const pholder& h, const sgcl::mapper_view<gheld>& v) { return std::to_string(validate(h, v).size()); },
        [](const pholder& h, const sgcl::mapper_view<gheld>& v) { return std::to_string(deep_equal(h, h, v)); },
        [](const pholder& h, const sgcl::mapper_view<gheld>& v) { return std::to_string(diff_fields(h, h, v).size()); },
    };
    by_places hook;
    for (size_t t = 0; t < std::size(tools); ++t) {
        for (bool map : {false, true}) {
            std::string out;
            off_frame([&] {
                tracked_ptr<pholder> h = pholder_of(map);
                collector::clear_stack();
                ps = pstate{h.get(), map, -1, t == 0 ? 1 : 0};   // debug_string: armed for its write, after the count
                out = tools[t](*h, gheld_view());
                ps.from = nullptr;
            });
            if (t == 3 || t == 4) {
                continue;   // one value on both sides: the pairs are the same objects, never walked into
            }
            EXPECT_EQ(ps.dead_when_fired, 0) << t << " " << map << ": an element's object died while the walk owed it";
            if (t == 0) {
                EXPECT_NE(out.find("id: 1063"), std::string::npos) << map;
            }
        }
    }
}

namespace graph_kept {
    // shared objects, cycles, sets of pointers and records by value in
    // lists, sets and maps: what the two ways must agree on
    struct knode {
        int32_t v = 0;
        sgcl::sorted_set<knode> kids;
        sgcl::list<tracked_ptr<knode>> links;
        sgcl::map<sgcl::string, tracked_ptr<knode>> named;

        bool operator<(const knode& o) const noexcept {
            return v < o.v;
        }

        void describe(field_list& f) {
            f.add("v", v).min(0);
            f.add("kids", kids);
            f.add("links", links);
            f.add("named", named);
        }
    };

    // a graph of n objects from a seed: each with a few kids by value,
    // links to earlier objects and to itself, names of others
    SGCL_NOINLINE tracked_ptr<knode> kgraph(uint32_t seed, int n, int bad) {
        sgcl::vector<tracked_ptr<knode>> all;
        uint32_t r = seed;
        auto next = [&r] {
            r = r * 1103515245u + 12345u;
            return (r >> 16) & 0x7fff;
        };
        for (int i = 0; i < n; ++i) {
            tracked_ptr<knode> k = make_tracked<knode>();
            k->v = i == bad ? -i : i;
            for (uint32_t j = 0, kids = next() % 3; j < kids; ++j) {
                knode kid;
                kid.v = int32_t(next() % 100);
                k->kids.insert(std::move(kid));
            }
            for (uint32_t j = 0, links = next() % 3; j < links && !all.empty(); ++j) {
                k->links.push_back(all[next() % all.size()]);
            }
            if (next() % 4 == 0) {
                k->links.push_back(k);   // a cycle of one
            }
            all.push_back(k);
        }
        for (int i = 0; i < n; ++i) {
            for (uint32_t j = 0, names = next() % 3; j < names; ++j) {
                all[size_t(i)]->named.try_emplace(sgcl::string("n" + std::to_string(next() % 7)), all[next() % all.size()]);
            }
        }
        return all.back();
    }
}

// The kept places (the tests' hook: from the first level) give what the
// calls give, for every tool, over graphs with sharing, cycles, sets of
// records by value and maps of pointers
TEST(GraphHeld_Tests, KeptPlacesGiveWhatTheCallsGive) {
    using namespace graph_kept;
    int differing = 0;
    for (uint32_t seed = 1; seed <= 40; ++seed) {
        tracked_ptr<knode> a = kgraph(seed, 30, -1);
        tracked_ptr<knode> b = kgraph(seed, 30, int(seed % 30));
        const std::string calls = answers(*a, *b) + answers(*a, *a);
        std::string places;
        {
            by_places hook;
            places = answers(*a, *b) + answers(*a, *a);
        }
        EXPECT_EQ(calls, places) << seed;
        differing += answers(*a, *b) != answers(*a, *a);
    }
    EXPECT_GT(differing, 10);   // pairs that differ where the walks reach (the comparisons' deep paths)
}

// ---------------------------------------------------------------- the open values' cost (DESIGN 1514)

namespace graph_open_cost {
    using namespace sgcl;

    // A chain of records nested by value, each the one element of its
    // parent's vector, with a getter at every level
    struct cnode {
        int64_t v = 0;
        sgcl::vector<cnode> kids;
    };

    inline int64_t chain_getters = 0;

    inline sgcl::mapper_view<cnode> chain_view(bool getter) {
        if (!getter) {
            return sgcl::mapper_view<cnode>({
                {"v", &cnode::v},
                {"kids", &cnode::kids},
            });
        }
        return sgcl::mapper_view<cnode>({
            {"v", [](const cnode& n) {
                 ++chain_getters;
                 return n.v;
             }},
            {"kids", &cnode::kids},
        });
    }

    // depth levels below the root
    inline void build_chain(cnode& root, size_t depth) {
        cnode* at = &root;   // the root keeps every level reachable
        for (size_t d = 1; d <= depth; ++d) {
            at->kids.emplace_back();
            at = &at->kids.back();
            at->v = int64_t(d);
        }
    }

    using ChainWalk = void (*)(const cnode&, const cnode&, const sgcl::mapper_view<cnode>&);

    struct chain_tool {
        const char* name;
        ChainWalk walk;
    };

    inline const chain_tool chain_tools[] = {
        {"debug_string", [](const cnode& a, const cnode&, const sgcl::mapper_view<cnode>& v) { (void)debug_string(a, v); }},
        {"deep_hash", [](const cnode& a, const cnode&, const sgcl::mapper_view<cnode>& v) { (void)deep_hash(a, v); }},
        {"validate", [](const cnode& a, const cnode&, const sgcl::mapper_view<cnode>& v) { (void)validate(a, v); }},
        {"deep_equal", [](const cnode& a, const cnode& b, const sgcl::mapper_view<cnode>& v) { (void)deep_equal(a, b, v); }},
        {"diff_fields", [](const cnode& a, const cnode& b, const sgcl::mapper_view<cnode>& v) { (void)diff_fields(a, b, v); }},
        {"cbor::encode", [](const cnode& a, const cnode&, const sgcl::mapper_view<cnode>& v) { (void)cbor::encode(a, v); }},
    };

    struct chain_cost {
        uint64_t reads;     // the open values read again (GraphOpen::reads)
        int64_t getters;    // the getter's calls
    };

    inline chain_cost chain_walk(const chain_tool& t, size_t depth, bool getter) {
        cnode a;
        cnode b;
        build_chain(a, depth);
        build_chain(b, depth);
        const sgcl::mapper_view<cnode> view = chain_view(getter);
        using sgcl::encoding::detail::GraphOpen;
        GraphOpen::counting.store(true);
        const uint64_t r0 = GraphOpen::reads.load();
        const int64_t g0 = chain_getters;
        t.walk(a, b, view);
        const chain_cost c{GraphOpen::reads.load() - r0, chain_getters - g0};
        GraphOpen::counting.store(false);
        return c;
    }
}

// The open values are read again only after the program's code ran, or
// when the walk closes back to one the last test left unread: the 16
// nearest the root (GraphOpen::Guarded), the 4 newest (GraphOpen::Newest)
// and, where those 4 hold fewer than two elements, the values down to the
// second element (GraphOpen::Extension, at most 16 more): at most 36 a test.
// In a chain of records nested by value with a getter at every level each
// test follows a getter's call or the close of one open value (close reads
// again before each value it pops), so the reads are at most 36 x (getters
// + open values closed); a level opens one value, an element (so the 4
// newest hold four elements and a test reads at most 20), two in a walk of
// two values, and debug_string walks twice (its count, then its text), so
// at most 2 x depth are closed and the total stays O(n): past the depth
// where the open values outgrow the two ranges (20 open values: 20 levels
// for one value, 10 for two), every level costs the same (the same per call
// from depth 32 to 64 as from 64 to 128); a chain of plain members runs none
// of the program's code and reads nothing again
TEST(GraphHeld_Tests, OpenValuesReadAgainAtMostThirtySixATest) {
    using namespace graph_open_cost;
    using sgcl::encoding::detail::GraphOpen;
    constexpr uint64_t PerTest = GraphOpen::Guarded + GraphOpen::Newest + GraphOpen::Extension;
    for (const chain_tool& t : chain_tools) {
        chain_cost c[4];
        const size_t depths[4] = {8, 32, 64, 128};
        for (int k = 0; k < 4; ++k) {
            c[k] = chain_walk(t, depths[k], true);
            ASSERT_GT(c[k].getters, 0) << t.name;
            EXPECT_LE(c[k].reads, PerTest * (uint64_t(c[k].getters) + 2 * depths[k])) << t.name << " depth " << depths[k];
        }
        // reads per getter call between two depths, as a fraction: (dr, dg)
        auto dr = [&](int x, int y) { return c[y].reads - c[x].reads; };
        auto dg = [&](int x, int y) { return uint64_t(c[y].getters - c[x].getters); };
        std::printf("%s: reads %llu %llu %llu %llu getters %lld %lld %lld %lld\n", t.name, (unsigned long long)c[0].reads, (unsigned long long)c[1].reads,
                    (unsigned long long)c[2].reads, (unsigned long long)c[3].reads, (long long)c[0].getters, (long long)c[1].getters, (long long)c[2].getters,
                    (long long)c[3].getters);
        // past both ranges the rate stays: (64 - 32) and (128 - 64) the same per call
        EXPECT_EQ(dr(1, 2) * dg(2, 3), dr(2, 3) * dg(1, 2)) << t.name;
        // below them it grows
        EXPECT_LE(dr(0, 1) * dg(1, 2), dr(1, 2) * dg(0, 1)) << t.name;
        EXPECT_GT(dr(2, 3), 0u) << t.name;
        // plain members: nothing read again at any depth
        EXPECT_EQ(chain_walk(t, 128, false).reads, 0u) << t.name;
    }
}

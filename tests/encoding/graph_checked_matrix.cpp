//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools' walks of a container's elements across the program's code
// (package 1560), tool by container by what the code does. A record's getter
// of the fourth element (the victim), at its first call, erases the element
// after it or the one before it, erases every other element, makes the
// container grow by 300, re-keys the next entry of a map through its node
// handle, destroys the container's holder (the vector holding it emptied),
// or, as its last read, erases the victim itself. Every cell's destructor
// writes a canary the getters read: nothing destroyed may be given to the
// program's code (dead 0), an element added is not given by the walk it was
// added under in a library's node container (added 0), and a holder
// destroyed, or an open element of a vector moved, throws std::logic_error
// (DESIGN 1514). Each case runs in a child process of its own: on 361f9c5fc
// the walks of the lists, sets and maps went on core's own iteration, which
// stepped from the erased victim's node (a signal) and gave the elements a
// growth added. A program's own map or sequence is walked on its own
// iteration: an element of it that erases itself breaks that iteration (the
// tools' stated limit), and no case here makes one. The victim erasing
// itself while its second getter is still to be read is the gap of
// .agent/api/core-open-element.md: those cases stand apart, disabled.
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/graph.h>

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <list>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;

namespace graph_checked_matrix {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr int64_t First = 1000;
    constexpr int64_t Entries = 8;
    constexpr int64_t Victim = First + 3;
    constexpr int64_t Added = 300;

    enum class tool : uint8_t { clone, debug_string, deep_equal, deep_hash, diff_fields, validate, cbor };
    enum class kind : uint8_t { list, sorted_set, hashed_set, sorted_map, hashed_map, vector, own_map, own_seq };
    enum class act : uint8_t { erase_next, erase_prev, erase_all, grow, rekey, holder, erase_open, erase_open_last };

    // plain data of the test's own
    struct state_t {
        std::function<void()> act;
        int calls = 0;
        int fire_at = 1;
        bool armed = false;
        bool fired = false;
        int seen_dead = 0;
        int added_seen = 0;
    };
    state_t st;

    // side 1 marks the second value of deep_equal and diff_fields, which
    // the code never acts on
    struct cell {
        int64_t id = 0;
        int64_t tail = 0;
        int side = 0;
        uint64_t magic = Alive;

        cell() = default;
        cell(int64_t i, int s) : id(i), tail(i + 4000), side(s) {}
        cell(const cell&) = default;
        cell& operator=(const cell&) = default;
        ~cell() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }

        friend bool operator==(const cell& a, const cell& b) noexcept {
            return a.id == b.id;
        }
        friend bool operator<(const cell& a, const cell& b) noexcept {
            return a.id < b.id;
        }
    };

    struct cell_hash {
        size_t operator()(const cell& c) const noexcept {
            return std::hash<int64_t>()(c.id);
        }
    };

    // A program's own sequence: its begin(), end(), size() its code
    struct own_seq {
        using value_type = cell;
        std::list<cell> l;

        own_seq() = default;
        template<class It>
        own_seq(It b, It e) : l(b, e) {}

        auto begin() const {
            return l.begin();
        }
        auto end() const {
            return l.end();
        }
        size_t size() const {
            return l.size();
        }
        void push_back(const cell& c) {
            l.push_back(c);
        }
        void clear() {
            l.clear();
        }
    };

    // A program's own map (std's under its own name: its iteration, size(),
    // find and insertion its code; std's containers hold only plain values)
    struct own_map : std::map<std::string, cell> {
        using std::map<std::string, cell>::map;
    };

    void look(const cell& c) {
        if (*static_cast<const volatile uint64_t*>(&c.magic) != Alive) {
            ++st.seen_dead;
        }
    }

    int64_t id_of(const cell& c) {
        look(c);
        const int64_t id = c.id;
        const int side = c.side;
        if (id < First) {
            ++st.added_seen;
        }
        if (st.armed && side == 0 && id == Victim && ++st.calls == st.fire_at) {
            st.armed = false;
            st.fired = true;
            st.act();
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return id;
    }

    int64_t tail_of(const cell& c) {
        look(c);
        return c.tail;
    }

    // the getter of id alone (last: the victim's last read is the getter that
    // erases it), or id and tail
    mapper_view<cell> view(bool last) {
        if (last) {
            return mapper_view<cell>({{"id", [](const cell& c) { return id_of(c); }}});
        }
        return mapper_view<cell>({
            {"id", [](const cell& c) { return id_of(c); }},
            {"tail", [](const cell& c) { return tail_of(c); }},
        });
    }

    mapper<cell> cell_mapper(bool last) {
        if (last) {
            return mapper<cell>({{"id", [](cell& c, int64_t v) { c.id = v; }, [](const cell& c) { return id_of(c); }}});
        }
        return mapper<cell>({
            {"id", [](cell& c, int64_t v) { c.id = v; }, [](const cell& c) { return id_of(c); }},
            {"tail", [](cell& c, int64_t v) { c.tail = v; }, [](const cell& c) { return tail_of(c); }},
        });
    }

    template<class C>
    struct holder {
        C c;

        void describe(field_list& f) {
            f.add("c", c);
        }
    };

    template<class C>
    struct root {
        vector<holder<C>> hs;

        void describe(field_list& f) {
            f.add("hs", hs);
        }
    };

    std::string key_of(int64_t id) {
        return (id >= First ? "k" : "n") + std::to_string(id);
    }

    // Each container kind: filled, an element added, an element erased by id
    template<class C>
    struct ops;

    template<>
    struct ops<list<cell>> {
        static void add(list<cell>& c, int64_t id, int s) {
            c.push_back(cell(id, s));
        }
        static void erase(list<cell>& c, int64_t id) {
            c.remove_if([id](const cell& x) { return x.id == id; });
        }
    };

    template<class S>
    struct set_ops {
        static void add(S& c, int64_t id, int s) {
            c.insert(cell(id, s));
        }
        static void erase(S& c, int64_t id) {
            c.erase(cell(id, 0));
        }
    };

    template<>
    struct ops<sorted_set<cell>> : set_ops<sorted_set<cell>> {};
    template<>
    struct ops<set<cell, cell_hash>> : set_ops<set<cell, cell_hash>> {};

    template<class M>
    struct map_ops {
        static void add(M& c, int64_t id, int s) {
            c.insert_or_assign(typename M::key_type(key_of(id)), cell(id, s));
        }
        static void erase(M& c, int64_t id) {
            c.erase(typename M::key_type(key_of(id)));
        }
    };

    template<>
    struct ops<sorted_map<string, cell>> : map_ops<sorted_map<string, cell>> {};
    template<>
    struct ops<map<string, cell>> : map_ops<map<string, cell>> {};
    template<>
    struct ops<own_map> : map_ops<own_map> {};

    template<>
    struct ops<vector<cell>> {
        static void add(vector<cell>& c, int64_t id, int s) {
            c.push_back(cell(id, s));
        }
        static void erase(vector<cell>& c, int64_t id) {
            for (size_t i = 0; i < c.size(); ++i) {
                if (c[i].id == id) {
                    c.erase(c.begin() + std::ptrdiff_t(i));
                    return;
                }
            }
        }
    };

    template<>
    struct ops<own_seq> {
        static void add(own_seq& c, int64_t id, int s) {
            c.l.push_back(cell(id, s));
        }
        static void erase(own_seq& c, int64_t id) {
            c.l.remove_if([id](const cell& x) { return x.id == id; });
        }
    };

    template<class C>
    constexpr bool Keyed = requires { typename C::key_type; typename C::mapped_type; };

    template<class C>
    void fill(root<C>& r, int s) {
        r.hs.resize(1);
        for (int64_t i = 0; i < Entries; ++i) {
            ops<C>::add(r.hs[0].c, First + i, s);
        }
    }

    // What the victim's code does to a's container
    template<class C>
    void do_act(act a, root<C>& r) {
        C& c = r.hs[0].c;
        switch (a) {
            case act::erase_next:
                ops<C>::erase(c, Victim + 1);
                break;
            case act::erase_prev:
                ops<C>::erase(c, Victim - 1);   // given already in the own order; in a set's or map's key order too
                break;
            case act::erase_all:
                for (int64_t i = 0; i < Entries; ++i) {
                    if (First + i != Victim) {
                        ops<C>::erase(c, First + i);
                    }
                }
                break;
            case act::grow:
                for (int64_t i = 0; i < Added; ++i) {
                    ops<C>::add(c, i, 0);
                }
                break;
            case act::rekey:
                if constexpr (Keyed<C>) {
                    auto nh = c.extract(typename C::key_type(key_of(Victim + 1)));
                    nh.key() = typename C::key_type(key_of(Victim + 1) + "x");
                    c.insert(std::move(nh));
                }
                break;
            case act::holder:
                r.hs.clear();
                break;
            case act::erase_open:
            case act::erase_open_last:
                ops<C>::erase(c, Victim);
                break;
        }
    }

    struct outcome {
        bool threw = false;
        bool fired = false;
        int seen_dead = 0;
        int added_seen = 0;
        std::string what;
    };

    template<class C>
    outcome run(tool t, act a, int fire_at) {
        outcome o;
        const mapper_view<cell> v = view(a == act::erase_open_last);
        const mapper<cell> m = cell_mapper(a == act::erase_open_last);
        off_frame([&] {
            root<C> ra;
            root<C> rb;
            fill(ra, 0);
            fill(rb, 1);
            st = state_t{};
            st.act = [a, &ra] { do_act(a, ra); };
            st.fire_at = fire_at;
            st.armed = true;
            try {
                switch (t) {
                    case tool::clone:
                        (void)clone(ra, m);
                        break;
                    case tool::debug_string:
                        (void)debug_string(ra, v);
                        break;
                    case tool::deep_equal:
                        (void)deep_equal(ra, rb, v);
                        break;
                    case tool::deep_hash:
                        (void)deep_hash(ra, v);
                        break;
                    case tool::diff_fields:
                        (void)diff_fields(ra, rb, v);
                        break;
                    case tool::validate:
                        (void)validate(ra, v);
                        break;
                    case tool::cbor:
                        (void)cbor::encode(ra, v);
                        break;
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            st.armed = false;
            st.act = nullptr;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            o.added_seen = st.added_seen;
        });
        return o;
    }

    const char* tool_name(tool t) {
        switch (t) {
            case tool::clone: return "clone";
            case tool::debug_string: return "debug_string";
            case tool::deep_equal: return "deep_equal";
            case tool::deep_hash: return "deep_hash";
            case tool::diff_fields: return "diff_fields";
            case tool::validate: return "validate";
            case tool::cbor: return "cbor";
        }
        return "?";
    }

    const char* kind_name(kind k) {
        switch (k) {
            case kind::list: return "list";
            case kind::sorted_set: return "sorted_set";
            case kind::hashed_set: return "hashed_set";
            case kind::sorted_map: return "sorted_map";
            case kind::hashed_map: return "hashed_map";
            case kind::vector: return "vector";
            case kind::own_map: return "own_map";
            case kind::own_seq: return "own_seq";
        }
        return "?";
    }

    const char* act_name(act a) {
        switch (a) {
            case act::erase_next: return "erase_next";
            case act::erase_prev: return "erase_prev";
            case act::erase_all: return "erase_all";
            case act::grow: return "grow";
            case act::rekey: return "rekey";
            case act::holder: return "holder";
            case act::erase_open: return "erase_open";
            case act::erase_open_last: return "erase_open_last";
        }
        return "?";
    }

    struct one {
        tool t;
        kind k;
        act a;
        int fire_at;
    };

    std::string name_of(const one& c) {
        return std::string(tool_name(c.t)) + "_" + kind_name(c.k) + "_" + act_name(c.a) + "_at" + std::to_string(c.fire_at);
    }

    bool node_kind(kind k) {
        return k == kind::list || k == kind::sorted_set || k == kind::hashed_set || k == kind::sorted_map || k == kind::hashed_map;
    }

    // What the pages promise
    void check(const one& c, const outcome& o) {
        const std::string how = name_of(c);
        std::printf("MATRIX %s: fired %d threw %d dead %d added %d%s%s\n", how.c_str(), int(o.fired), int(o.threw), o.seen_dead, o.added_seen,
                    o.what.empty() ? "" : " what: ", o.what.substr(0, 100).c_str());
        EXPECT_TRUE(o.fired) << how;
        EXPECT_EQ(o.seen_dead, 0) << how << ": the program's code was given a destroyed value";
        if (c.a == act::holder || c.a == act::erase_open || (c.a == act::erase_open_last && node_kind(c.k))) {
            EXPECT_TRUE(o.threw) << how << ": the holder destroyed, or the open element erased, under the walk";
            return;
        }
        if (c.k == kind::vector) {
            EXPECT_TRUE(o.threw) << how << ": a vector changed while one of its elements is open";
            return;
        }
        if (!node_kind(c.k)) {
            return;   // a program's own map or sequence: on its own iteration, nothing destroyed given
        }
        // a tool that counts first (cbor, debug_string) walks the container
        // again after its count pass: the elements added at the count pass
        // are given by that second walk alone, once each
        const bool second_walk = (c.t == tool::cbor || c.t == tool::debug_string) && c.fire_at == 1 && c.a == act::grow;
        EXPECT_EQ(o.added_seen, second_walk ? int(Added) : 0) << how << ": an element the code added was given by the walk it was added under";
        if (c.t == tool::clone) {
            // a list's copy, made in place with the source's count, short of
            // it after an erase. A library's hashed container grown under the
            // walk no longer throws (DESIGN 1508's rule narrowed by DESIGN
            // 1568): core's walk holds its nodes, gives none added, and the
            // copy is what the walk gave
            const bool short_copy = c.k == kind::list && (c.a == act::erase_next || c.a == act::erase_all);
            EXPECT_EQ(o.threw, short_copy) << how << ": " << o.what;
            return;
        }
        EXPECT_FALSE(o.threw) << how << ": " << o.what;
    }

    template<class C>
    void dispatch_kind(const one& c) {
        check(c, run<C>(c.t, c.a, c.fire_at));
    }

    void dispatch(const one& c) {
        switch (c.k) {
            case kind::list: return dispatch_kind<list<cell>>(c);
            case kind::sorted_set: return dispatch_kind<sorted_set<cell>>(c);
            case kind::hashed_set: return dispatch_kind<set<cell, cell_hash>>(c);
            case kind::sorted_map: return dispatch_kind<sorted_map<string, cell>>(c);
            case kind::hashed_map: return dispatch_kind<map<string, cell>>(c);
            case kind::vector: return dispatch_kind<vector<cell>>(c);
            case kind::own_map: return dispatch_kind<own_map>(c);
            case kind::own_seq: return dispatch_kind<own_seq>(c);
        }
    }

    // The tools that walk a value twice (a count pass first: cbor's and
    // debug_string's) also at the getter's second call, the tool's own walk;
    // cbor's second walk is its writer's (package 1558), left out
    constexpr std::initializer_list<kind> AllKinds = {kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map, kind::vector, kind::own_map, kind::own_seq};
    constexpr std::initializer_list<kind> NodeKinds = {kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map};
    constexpr std::initializer_list<kind> LibraryKinds = {kind::list, kind::sorted_set, kind::hashed_set, kind::sorted_map, kind::hashed_map, kind::vector};

    std::vector<one> cases(std::initializer_list<act> acts, std::initializer_list<kind> kinds = AllKinds) {
        std::vector<one> out;
        for (tool t : {tool::clone, tool::debug_string, tool::deep_equal, tool::deep_hash, tool::diff_fields, tool::validate, tool::cbor}) {
            for (kind k : kinds) {
                for (act a : acts) {
                    const bool map = k == kind::sorted_map || k == kind::hashed_map || k == kind::own_map;
                    if (a == act::rekey && !map) {
                        continue;
                    }
                    out.push_back(one{t, k, a, 1});
                    if (t == tool::debug_string) {
                        out.push_back(one{t, k, a, 2});
                    }
                }
            }
        }
        return out;
    }
}

using namespace graph_checked_matrix;

class GraphCheckedMatrix : public ::testing::TestWithParam<one> {};

TEST_P(GraphCheckedMatrix, ProgramsCodeChangesTheContainer) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    const one c = GetParam();
    EXPECT_EXIT(([c] {
                    dispatch(c);
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

INSTANTIATE_TEST_SUITE_P(Walks, GraphCheckedMatrix, ::testing::ValuesIn(cases({act::erase_next, act::erase_prev, act::erase_all, act::grow, act::rekey, act::holder})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// The victim's getter of id, its only getter, erasing its own element: the
// open element erased under the walk, a logic_error at the test after the
// getter (DESIGN 1514), a node container's as a vector's since core's
// checked walks give the node (DESIGN 1568; on b233a9cd7 a node container's
// walk went on from the held nodes, the element passed over). On 361f9c5fc
// core's own iteration stepped from the erased node: a signal in 22 of
// these cases
INSTANTIATE_TEST_SUITE_P(OpenElementLast, GraphCheckedMatrix, ::testing::ValuesIn(cases({act::erase_open_last}, LibraryKinds)),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// A vector's victim erasing itself while its getter of tail is still to be
// read: the open element moved, a logic_error (DESIGN 1514)
INSTANTIATE_TEST_SUITE_P(OpenElementVector, GraphCheckedMatrix, ::testing::ValuesIn(cases({act::erase_open}, {kind::vector})),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

// A node container's victim erasing itself while its getter of tail is
// still to be read: entry 1514's logic_error, given now that core's checked
// walks hand out each element with the node they hold it by (DESIGN 1568),
// opened while the tool reads it. On b233a9cd7 tail's getter was given the
// destroyed cell
INSTANTIATE_TEST_SUITE_P(OpenElement, GraphCheckedMatrix, ::testing::ValuesIn(cases({act::erase_open}, NodeKinds)),
                         [](const ::testing::TestParamInfo<one>& i) { return name_of(i.param); });

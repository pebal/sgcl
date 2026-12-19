//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The graph tools' walks of a list's, a set's and a map's elements hold what
// they walk across the program's code (package 1560): cbor's count pass and
// the tools' walks in a container's own order went on core's own iteration,
// which keeps its place in the container across the callback, so a getter
// that erased the element the iteration stood on (or made the container
// grow) left it stepping from a node that was gone. They now go on core's
// checked walks (ValueOps::for_each_checked, for_each_entry_checked), a node
// container's nodes held for the call, an element erased meanwhile passed
// over, one added not given, the open values' test after each element.
// Each case whose old code dies runs in a child process of its own.
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/encoding/moving_range.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/cbor.h>
#include <sgcl/encoding/detail/graph.h>
#include <sgcl/encoding/graph.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <ranges>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>

using namespace sgcl;
using namespace sgcl::encoding;

namespace graph_checked_f1 {
    constexpr uint64_t Alive = 0xA11CEA11CEull;
    constexpr int64_t First = 1000;
    constexpr int64_t Entries = 8;
    constexpr int64_t Victim = First + 3;

    // plain data of the test's own
    struct state_t {
        void* map = nullptr;
        int calls = 0;
        int fire_at = 1;
        bool armed = false;
        bool fired = false;
        int seen_dead = 0;
    };
    state_t st;

    // A value whose destructor marks it (a volatile store, kept in Release)
    struct cell {
        int64_t id = 0;
        int64_t tail = 0;
        uint64_t magic = Alive;

        cell() = default;
        cell(int64_t i, int64_t t) : id(i), tail(t) {}
        cell(const cell&) = default;
        cell& operator=(const cell&) = default;
        ~cell() {
            *static_cast<volatile uint64_t*>(&magic) = 0xDEADull;
        }

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }
    };

    using map_t = sorted_map<string, cell>;

    struct holder {
        map_t m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    std::string key_of(int64_t id) {
        return "k" + std::to_string(id);
    }

    void look(const cell& c) {
        if (*static_cast<const volatile uint64_t*>(&c.magic) != Alive) {
            ++st.seen_dead;
        }
    }

    // the getter of id: at the victim's fire_at-th call it erases the
    // victim's own entry and collects
    int64_t id_of(const cell& c) {
        look(c);
        const int64_t id = c.id;   // read first: the code after destroys c
        if (st.armed && id == Victim && ++st.calls == st.fire_at) {
            st.armed = false;
            st.fired = true;
            static_cast<map_t*>(st.map)->erase(string(key_of(Victim)));
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return id;
    }

    int64_t tail_of(const cell& c) {
        look(c);
        return c.tail;
    }

    mapper_view<holder> view(int fields) {
        if (fields == 1) {
            const mapper_view<cell> cv({{"id", [](const cell& c) { return id_of(c); }}});
            return mapper_view<holder>({{"m", &holder::m, cv}});
        }
        const mapper_view<cell> cv({
            {"id", [](const cell& c) { return id_of(c); }},
            {"tail", [](const cell& c) { return tail_of(c); }},
        });
        return mapper_view<holder>({{"m", &holder::m, cv}});
    }

    struct outcome {
        bool threw = false;
        bool encoded = false;
        bool fired = false;
        int seen_dead = 0;
        size_t entries = 0;   // read back
        std::string what;
    };

    struct back_cell {
        int64_t id = 0;
        int64_t tail = 0;

        void describe(field_list& f) {
            f.add("id", id);
            f.add("tail", tail);
        }
    };

    struct back_holder {
        sorted_map<string, back_cell> m;

        void describe(field_list& f) {
            f.add("m", m);
        }
    };

    // cbor::encode with the getter's first call armed: the count pass's
    outcome encode_case(int fields) {
        outcome o;
        const mapper_view<holder> v = view(fields);
        vector<byte> bytes;
        off_frame([&] {
            holder h;
            for (int64_t i = 0; i < Entries; ++i) {
                h.m.insert_or_assign(string(key_of(First + i)), cell(First + i, First + i + 4000));
            }
            st = state_t{};
            st.map = &h.m;
            st.fire_at = 1;
            st.armed = true;
            try {
                auto r = cbor::encode(h, v);
                if (r) {
                    bytes = *r;
                    o.encoded = true;
                } else {
                    o.what = std::string(r.error().message().as_string_view());
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            st.armed = false;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.map = nullptr;
        });
        if (o.encoded) {
            auto r = cbor::decode<back_holder>(bytes.as_span());
            if (r) {
                o.entries = r->m.size();
            }
        }
        std::printf("F1 fields %d: fired %d threw %d encoded %d dead %d entries %zu%s%s\n", fields, int(o.fired), int(o.threw), int(o.encoded), o.seen_dead,
                    o.entries, o.what.empty() ? "" : " what: ", o.what.substr(0, 120).c_str());
        return o;
    }
}

namespace graph_checked_f1 {
    // debug_string counts the objects first (cbor's count pass, by the map's
    // own order) and then writes the map in its keys' order (core's held key
    // order, the open values' test after each entry): the getter armed at its
    // second call is the key-ordered walk's
    outcome text_case(int fields, int fire_at) {
        outcome o;
        const mapper_view<holder> v = view(fields);
        off_frame([&] {
            holder h;
            for (int64_t i = 0; i < Entries; ++i) {
                h.m.insert_or_assign(string(key_of(First + i)), cell(First + i, First + i + 4000));
            }
            st = state_t{};
            st.map = &h.m;
            st.fire_at = fire_at;
            st.armed = true;
            try {
                const string t = debug_string(h, v);
                o.encoded = true;
                o.entries = size_t(std::count(t.as_string_view().begin(), t.as_string_view().end(), 'k'));
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            st.armed = false;
            o.fired = st.fired;
            o.seen_dead = st.seen_dead;
            st.map = nullptr;
        });
        std::printf("debug_string fields %d fire_at %d: fired %d threw %d written %d dead %d keys %zu%s%s\n", fields, fire_at, int(o.fired), int(o.threw), int(o.encoded),
                    o.seen_dead, o.entries, o.what.empty() ? "" : " what: ", o.what.substr(0, 120).c_str());
        return o;
    }
}

using namespace graph_checked_f1;

// The gap of the element being walked (.agent/api/core-open-element.md) in
// a tool's key-ordered walk: debug_string's getter of id, at its second call
// (the key-ordered walk's), erases its own entry while tail is still to be
// read. Entry 1514 asks a logic_error, tail's getter never given the
// destroyed cell: core's held key order gives each entry with its node
// (DESIGN 1568), opened as a value of the walk while its fields are read,
// and the test after id's getter finds it unlinked. On 361f9c5fc and on
// b233a9cd7 alike: tail's getter given the destroyed cell (dead 1)
TEST(GraphCheckedWalks, DebugStringKeyOrderGetterErasesItsOwnEntryTwoFields) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    const outcome o = text_case(2, 2);
                    EXPECT_TRUE(o.fired);
                    EXPECT_EQ(o.seen_dead, 0);
                    EXPECT_TRUE(o.threw) << o.what;
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

// One field: at the count pass (fire_at 1) and at the key-ordered walk
// (fire_at 2) the open entry erased by its only getter, a logic_error at the
// test after the getter (DESIGN 1514), as a vector's element erased by its
// own getter: core's checked walks give the entry's node (DESIGN 1568).
// Nothing destroyed read. On b233a9cd7 the entry was passed over (fire_at
// 1, seven written) or written with the getter's value (fire_at 2); on
// 361f9c5fc the count pass stepped from the unlinked node (a signal): one
// case a process
TEST(GraphCheckedWalks, DebugStringGetterErasesItsOwnEntryOneField) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    for (int fire_at : {1, 2}) {
                        const outcome o = text_case(1, fire_at);
                        EXPECT_TRUE(o.fired) << fire_at;
                        EXPECT_EQ(o.seen_dead, 0) << fire_at;
                        EXPECT_TRUE(o.threw) << fire_at;
                    }
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

// F1 of the review of package 1558: one field, the getter erasing its own
// entry at its first call (cbor's count pass). The pass holds the map's
// nodes and opens the entry's node while it reads it (DESIGN 1568): the
// open entry erased by its getter, a logic_error at the test after it
// (DESIGN 1514), nothing destroyed read. On b233a9cd7 the entry was passed
// over by the writer's held walk, the other seven written; on 361f9c5fc the
// count pass stepped from the unlinked node: a signal
TEST(GraphCheckedWalks, CborCountPassGetterErasesItsOwnEntryOneField) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    const outcome o = encode_case(1);
                    EXPECT_TRUE(o.fired);
                    EXPECT_EQ(o.seen_dead, 0);
                    EXPECT_TRUE(o.threw) << o.what;
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

// F1 with two fields: the entry erased by its first getter while its second
// is still to be read. What entry 1514 asks: a logic_error, the second
// getter never given the destroyed value: the checked walks give each element
// with the node they hold it by (DESIGN 1568), opened while the count pass
// reads it, so the test after the first getter finds its entry unlinked. On
// 361f9c5fc a signal; on b233a9cd7 the second getter is given the destroyed
// cell (dead 1)
TEST(GraphCheckedWalks, CborCountPassGetterErasesItsOwnEntryTwoFields) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    const outcome o = encode_case(2);
                    EXPECT_TRUE(o.fired);
                    EXPECT_EQ(o.seen_dead, 0);
                    EXPECT_TRUE(o.threw) << o.what;
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

// What the walks of a list now hold (package 1560): core's checked walk of a
// node container past the 16 elements of its frame (_each_held_big) keeps
// each element's place in the call's plain memory, made at the list's count
// and freed before it returns, 8 bytes an element, and each node's word in
// a library vector (managed, not counted here), where reading an element
// may run the program's code: here a record described object by object (a
// virtual function), whose describe runs at each element. A list of plain
// records (a table made once, no getter) is walked by core's walk, which
// keeps nothing an element; the tools keep nothing an element of their own
namespace graph_checked_memory {
    struct rec {
        int64_t a = 0;

        rec() = default;
        explicit rec(int64_t x) : a(x) {}
        rec(const rec&) = default;
        rec& operator=(const rec&) = default;
        virtual ~rec() = default;

        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    struct list_top {
        sgcl::list<rec> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    inline list_top list_of(size_t n) {
        list_top t;
        for (size_t i = 0; i < n; ++i) {
            t.l.push_back(rec(int64_t(i)));
        }
        return t;
    }

    struct plain_rec {
        int64_t a = 0;

        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    struct plain_top {
        sgcl::list<plain_rec> l;

        void describe(field_list& f) {
            f.add("l", l);
        }
    };

    inline plain_top plain_of(size_t n) {
        plain_top t;
        for (size_t i = 0; i < n; ++i) {
            t.l.push_back(plain_rec{int64_t(i)});
        }
        return t;
    }
}

// Measured 8.2 B of peak and 8.2 B allocated an element under deep_hash and
// under validate (Release, n = 4000 and 16000: one block each, of 32 768 and
// 131 072 bytes, for 32 000 and 128 000 asked); debug_string's own text
// grows with the list and hides it, so it is not measured here
TEST(GraphCheckedWalks, ListPlacesUnderDeepHashAndValidate) {
    using namespace graph_checked_memory;
    auto hash = [](const list_top& t) { return deep_hash(t); };
    auto check = [](const list_top& t) { return validate(t).size(); };
    for (int which = 0; which < 2; ++which) {
        const memory_linearity::Options o{.n = 4000, .peak_per_unit = 9, .allocated_per_unit = 9, .which = memory_linearity::memory::unmanaged};
        const memory_linearity::Result r = which == 0 ? memory_linearity::measure(list_of, hash, o) : memory_linearity::measure(list_of, check, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("a list's places under %s: %s\n", which == 0 ? "deep_hash" : "validate", r.describe().c_str());
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

// A list of plain records: core's walk, nothing kept an element (the bound
// 1 B an element, which the held form's 8 B passes)
TEST(GraphCheckedWalks, PlainListKeepsNothingAnElement) {
    using namespace graph_checked_memory;
    auto hash = [](const plain_top& t) { return deep_hash(t); };
    auto check = [](const plain_top& t) { return validate(t).size(); };
    for (int which = 0; which < 2; ++which) {
        const memory_linearity::Options o{.n = 4000, .peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged};
        const memory_linearity::Result r = which == 0 ? memory_linearity::measure(plain_of, hash, o) : memory_linearity::measure(plain_of, check, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        std::printf("a plain list under %s: %s\n", which == 0 ? "deep_hash" : "validate", r.describe().c_str());
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

// Which walk a container's elements take, from core's marks alone
// (graph_walk_code, package 1560): core's walk where no read of an element
// runs the program's code, the checked walk otherwise
namespace graph_checked_decision {
    struct plain {
        int64_t a = 0;
        string s;
        double w = 0;

        void describe(field_list& f) {
            f.add("a", a);
            f.add("s", s);
            f.add("w", w);
        }
    };

    struct nested {
        plain p;
        sgcl::vector<int64_t> v;

        void describe(field_list& f) {
            f.add("p", p);
            f.add("v", v);
        }
    };

    struct per_object {
        int64_t a = 0;

        per_object() = default;
        per_object(const per_object&) = default;
        per_object& operator=(const per_object&) = default;
        virtual ~per_object() = default;

        void describe(field_list& f) {
            f.add("a", a);
        }
    };

    struct pointing {
        tracked_ptr<plain> p;

        void describe(field_list& f) {
            f.add("p", p);
        }
    };

    struct own_text {
        int32_t v = 0;

        sgcl::string to_text() const {
            return sgcl::string(std::to_string(v));
        }

        static sgcl::optional<own_text> from_text(const sgcl::string& s) {
            return own_text{std::stoi(std::string(s.as_string_view()))};
        }

        bool operator<(const own_text& o) const noexcept {
            return v < o.v;
        }
    };

    template<class C>
    bool code(bool flat = false) {
        sgcl::encoding::detail::GraphViews gv;
        return sgcl::encoding::detail::graph_walk_code(gv, nullptr, sgcl::detail::value_ops<C>(), nullptr, flat) != sgcl::encoding::detail::GraphWalk::core;
    }
}

TEST(GraphCheckedWalks, TheTableDecidesWhichWalk) {
    using namespace graph_checked_decision;
    // plain: core's walk
    EXPECT_FALSE((code<sgcl::list<plain>>()));
    EXPECT_FALSE((code<sgcl::list<int64_t>>()));
    EXPECT_FALSE((code<sgcl::list<string>>()));
    EXPECT_FALSE((code<sorted_map<int64_t, plain>>()));
    EXPECT_FALSE((code<sorted_map<string, plain>>()));
    EXPECT_FALSE((code<sgcl::list<nested>>()));
    EXPECT_FALSE((code<sgcl::list<plain>>(true)));   // clone: a record of leaves
    // the program's code may run: the checked walk
    EXPECT_TRUE((code<sgcl::list<nested>>(true)));   // clone: a record inside the element, its constructors
    EXPECT_TRUE((code<sgcl::list<per_object>>()));   // its describe, object by object
    EXPECT_TRUE((code<sgcl::list<pointing>>()));     // a pointer's object, walked at once
    EXPECT_TRUE((code<sgcl::list<own_text>>()));     // its own to_text
    EXPECT_TRUE((code<sorted_map<own_text, int64_t>>()));   // a key's to_text
    EXPECT_TRUE((code<sorted_set<own_text>>()));
}


// A program's own range whose begin() or end() (the program's code) moves the
// range itself: its holder, the second record of a vector, moved by that
// vector's growth and the old buffer swept (tests/encoding/moving_range.h).
// Core's checked iteration of a program's own range tests after its begin()
// and after its end() (DESIGN 1624): the tools find the holder's vector
// changed before core calls end() on the destroyed range and before an
// element is read through it, and throw, no call made on the destroyed range
// (dead 0): a range of numbers with a forward iterator, walked by core's
// iteration, by deep_hash and debug_string. A random-access range of records
// is walked by its index, its count and begin() + i as a vector's (the pages'
// stated form): a begin() that moves it is found by the next test, and its
// end() is never called
TEST(GraphCheckedWalks, AProgramsOwnRangeMovedByItsBeginOrEnd) {
    using namespace moving_range;
    for (const int tool : {0, 1}) {
        for (const bool on_numbers : {true, false}) {
            for (const at which : {at::begin, at::end}) {
                int fired = 0;
                int dead = 0;
                bool threw = false;
                std::string what;
                off_frame([&] {
                    root r;
                    fill(r, on_numbers, !on_numbers);
                    grown = &r;
                    grow = &grow_root;
                    dead_seen = 0;
                    fires = 0;
                    armed = which;
                    try {
                        if (tool == 0) {
                            (void)deep_hash(r);
                        } else {
                            (void)debug_string(r);
                        }
                    } catch (const std::logic_error& e) {
                        threw = true;
                        what = e.what();
                    }
                    armed = at::none;
                    grown = nullptr;
                    fired = fires;
                    dead = dead_seen;
                });
                const std::string name = std::string(tool ? "debug_string" : "deep_hash") + (on_numbers ? " numbers " : " items ") + (which == at::begin ? "begin" : "end");
                if (!on_numbers && which == at::end) {
                    // a random-access range is walked by its index (its count
                    // and begin() + i, as a vector's): its end() never runs
                    EXPECT_EQ(fired, 0) << name;
                    EXPECT_FALSE(threw) << name << ": " << what;
                    EXPECT_EQ(dead, 0) << name;
                    continue;
                }
                EXPECT_EQ(fired, 1) << name;
                EXPECT_EQ(dead, 0) << name << ": a call on the destroyed range";
                EXPECT_TRUE(threw) << name;
                EXPECT_NE(what.find("changed by the program's code"), std::string::npos) << name << ": " << what;
            }
        }
    }
    // unarmed, the same value walks whole
    off_frame([] {
        root r;
        fill(r, false, false);
        dead_seen = 0;
        const string text = debug_string(r);
        EXPECT_NE(text.as_string_view().find("31"), std::string_view::npos) << text.as_string_view();
        EXPECT_EQ(dead_seen, 0);
    });
}

namespace graph_moving_map {
    using namespace sgcl;
    using namespace moving_range;

    struct outcome {
        int fired = 0;
        int dead = 0;
        bool threw = false;
        std::string what;
    };

    // One tool over four maps of n entries, the second's operation armed:
    // deep_hash, debug_string, deep_equal, clone, diff_fields, validate
    constexpr const char* Tools[] = {"deep_hash", "debug_string", "deep_equal", "clone", "diff_fields", "validate"};

    template<class M>
    outcome run(int tool, int n, at which) {
        outcome o;
        off_frame([&] {
            map_root<M> r;
            map_root<M> same;
            fill_maps(r, n, which != at::none);
            fill_maps(same, n, false);
            grown_map<M> = &r;
            grow = &grow_map_root<M>;
            dead_seen = 0;
            fires = 0;
            armed = which;
            try {
                switch (tool) {
                    case 0: (void)deep_hash(r); break;
                    case 1: (void)debug_string(r); break;
                    case 2: (void)deep_equal(r, same); break;
                    case 3: (void)clone(r); break;
                    case 4: (void)diff_fields(r, same); break;
                    default: (void)validate(r); break;
                }
            } catch (const std::logic_error& e) {
                o.threw = true;
                o.what = e.what();
            }
            armed = at::none;
            grown_map<M> = nullptr;
            o.fired = fires;
            o.dead = dead_seen;
        });
        return o;
    }

    // How many (tool, operation) pairs the operation ran in
    template<class M>
    int every(const std::string& name) {
        int fired = 0;
        for (int tool = 0; tool < int(std::size(Tools)); ++tool) {
            for (const int n : {2, 12, 24}) {
                const outcome calm = run<M>(tool, n, at::none);
                EXPECT_FALSE(calm.threw) << name << " " << Tools[tool] << ": " << calm.what;
                EXPECT_EQ(calm.dead, 0) << name << " " << Tools[tool];
                for (const at which : {at::begin, at::end, at::find, at::found_end}) {
                    const outcome o = run<M>(tool, n, which);
                    const std::string what = name + " " + Tools[tool] + " n " + std::to_string(n) + " at " + std::to_string(int(which));
                    EXPECT_EQ(o.dead, 0) << what << ": the destroyed map or an entry of it touched";
                    EXPECT_EQ(o.threw, o.fired == 1) << what << ": " << o.what;
                    if (o.fired) {
                        EXPECT_NE(o.what.find("changed by the program's code"), std::string::npos) << what << ": " << o.what;
                        ++fired;
                    }
                }
            }
        }
        return fired;
    }
}

// A program's own map whose begin(), end() or find (the program's code)
// moves the map itself: its holder, the second record of a
// vector, moved by that vector's growth and the old buffer swept
// (tests/encoding/moving_range.h). Core's checked walks test after each
// (DESIGN 1650), in the map's own order and in both key orders of such a map
// (found, with find; copied, without): every tool finds the holder's vector
// changed before the destroyed map or an entry of it is touched again, and
// throws (dead 0). Which operation a tool's walk runs depends on the tool and
// the map; those that run none of one walk whole
TEST(GraphCheckedWalks, AProgramsOwnMapMovedByItsIteration) {
    using namespace graph_moving_map;
    // begin() and end() in each of the six tools, at three sizes: at least 36
    EXPECT_GE((every<entries<true, false>>("with find, pointers")), 36);
    EXPECT_GE((every<entries<true, true>>("with find, an iterator of its own")), 36);
    EXPECT_GE((every<entries<false, false>>("without find, pointers")), 36);
    EXPECT_GE((every<entries<false, true>>("without find, an iterator of its own")), 36);
}

namespace graph_checked_by_value {
    using namespace sgcl;

    // A range of the program's own whose iterator gives each element as a
    // const object by value (a forward range by the standard's concepts).
    // Core's checked iteration binds the element as a range-for does, the
    // temporary living for its step (fix round 1: review D2); a walk that
    // keeps an element's place past its step (deep_equal's, diff_fields',
    // clone's flat read, every tool's walk past the thread's stack) keeps
    // the copies core makes of such a range instead (ValueOps::copy_elements,
    // DESIGN 1624, round 2)
    template<class T>
    struct by_value_of {
        sgcl::vector<T> v;

        using value_type = T;

        struct iterator {
            using value_type = T;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const T* p = nullptr;

            const T operator*() const {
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
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };

        by_value_of() = default;
        template<class It>
        by_value_of(It b, It e) {
            for (; b != e; ++b) {
                v.push_back(*b);
            }
        }

        iterator begin() const {
            return iterator{v.data()};
        }
        iterator end() const {
            return iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
        void push_back(const T& x) {
            v.push_back(x);
        }
        void clear() {
            v.clear();
        }
    };
    using by_value = by_value_of<moving_range::item>;
    static_assert(std::ranges::forward_range<const by_value>);
    static_assert(!std::is_reference_v<std::ranges::range_reference_t<const by_value>>);

    struct by_value_holder {
        by_value xs;
        void describe(field_list& f) {
            f.add("xs", xs);
        }
    };

    // nested once: a range by value of records, each holding a range by
    // value of records of one number. A range of numbers by value does not
    // compile (before DESIGN 1624 as since): a number made at each step is
    // a prvalue without const, which core's iteration (auto&, as its
    // range-for) cannot bind
    struct inner {
        int64_t id = 0;
        by_value ns;
        void describe(field_list& f) {
            f.add("id", id);
            f.add("ns", ns);
        }
    };

    struct outer {
        by_value ns;
        by_value rs;
        by_value_of<inner> in;
        void describe(field_list& f) {
            f.add("ns", ns);
            f.add("rs", rs);
            f.add("in", in);
        }
    };

    // Three numbers, three records and two inner records of two numbers,
    // every number in a record of its own;
    // change k (0 none) alters one value: 1 the last number, 2 the first
    // record, 3 the last number of the last inner record
    inline outer make(int change) {
        outer o;
        for (int64_t k = 1; k <= 3; ++k) {
            o.ns.push_back(moving_range::item{change == 1 && k == 3 ? 99 : k});
            o.rs.push_back(moving_range::item{change == 2 && k == 1 ? 77 : 10 * k});
        }
        for (int64_t k = 1; k <= 2; ++k) {
            inner r;
            r.id = k;
            r.ns.push_back(moving_range::item{100 * k});
            r.ns.push_back(moving_range::item{change == 3 && k == 2 ? 55 : 100 * k + 1});
            o.in.push_back(r);
        }
        return o;
    }

    // The tests' hook that forces the walks past the thread's stack, set
    // for a scope and reset on every way out of it (a failed ASSERT's
    // return included)
    struct walks_by_places {
        explicit walks_by_places(bool on) noexcept {
            sgcl::encoding::detail::graph_walks_by_places = on;
        }
        ~walks_by_places() {
            sgcl::encoding::detail::graph_walks_by_places = false;
        }
        walks_by_places(const walks_by_places&) = delete;
        walks_by_places& operator=(const walks_by_places&) = delete;
    };

    // An element that cannot be copied, given by value by its range's
    // iterator (made from a number at each step)
    struct uncopyable {
        int64_t n = 0;
        uncopyable() = default;
        explicit uncopyable(int64_t v) noexcept : n(v) {}
        uncopyable(const uncopyable&) = delete;
        uncopyable& operator=(const uncopyable&) = delete;
        uncopyable(uncopyable&&) = default;
        uncopyable& operator=(uncopyable&&) = default;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };

    struct uncopyable_range {
        sgcl::vector<int64_t> v;

        using value_type = uncopyable;

        struct iterator {
            using value_type = uncopyable;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::forward_iterator_tag;

            const int64_t* p = nullptr;

            const uncopyable operator*() const {
                return uncopyable{*p};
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
            friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a.p == b.p;
            }
        };

        uncopyable_range() = default;
        template<class It>
        uncopyable_range(It b, It e) {   // core's reading forms build the range so
            for (; b != e; ++b) {
                v.push_back((*b).n);
            }
        }

        iterator begin() const {
            return iterator{v.data()};
        }
        iterator end() const {
            return iterator{v.data() + v.size()};
        }
        size_t size() const {
            return v.size();
        }
    };
    static_assert(std::ranges::forward_range<const uncopyable_range>);
    static_assert(!std::is_copy_constructible_v<std::ranges::range_value_t<uncopyable_range>>);

    struct uncopyable_holder {
        uncopyable_range xs;
        void describe(field_list& f) {
            f.add("xs", xs);
        }
    };
}

TEST(GraphCheckedWalks, AProgramsOwnRangeGivingItsElementsByValue) {
    using namespace graph_checked_by_value;
    by_value_holder h;
    h.xs.push_back(moving_range::item{7});
    h.xs.push_back(moving_range::item{41});
    const string text = debug_string(h);
    EXPECT_NE(text.as_string_view().find("7"), std::string_view::npos) << text.as_string_view();
    EXPECT_NE(text.as_string_view().find("41"), std::string_view::npos) << text.as_string_view();
    by_value_holder same;
    same.xs.push_back(moving_range::item{7});
    same.xs.push_back(moving_range::item{41});
    EXPECT_EQ(deep_hash(h), deep_hash(same));
    EXPECT_TRUE(deep_equal(h, same));
    same.xs.clear();
    same.xs.push_back(moving_range::item{8});
    EXPECT_NE(deep_hash(h), deep_hash(same));
    EXPECT_FALSE(deep_equal(h, same));
}

// Ranges whose iterator gives values, of records of a number, nested
// once, through every tool and cbor::encode, by calls and by places (the
// tools' walk past the thread's stack, forced by the tests' hook): two equal
// values compare equal, hash equal, differ in nothing and encode to the same
// bytes, by calls as by places; each changed value (a number, a record, a
// number of a nested range) compares unequal, encodes otherwise and differs
// at its path; a clone compares equal to its source; debug_string prints
// every element, never a temporary's last value twice. Before DESIGN 1624's
// round 2 the walks that keep places read the temporaries' slot after their
// steps, and clone filled temporaries of the copy
TEST(GraphCheckedWalks, RangesGivingTheirElementsByValueThroughEveryTool) {
    using namespace graph_checked_by_value;
    std::remove_cvref_t<decltype(cbor::encode(std::declval<const outer&>()).value())> by_calls_bytes;
    for (const bool places : {false, true}) {
        SCOPED_TRACE(places ? "by places" : "by calls");
        const walks_by_places hook(places);
        const outer a = make(0);
        const outer b = make(0);
        EXPECT_TRUE(deep_equal(a, b));
        EXPECT_EQ(deep_hash(a), deep_hash(b));
        EXPECT_TRUE(diff_fields(a, b).empty());
        const string text = debug_string(a);
        for (const char* want : {"1", "2", "3", "10", "20", "30", "100", "101", "200", "201"}) {
            EXPECT_NE(text.as_string_view().find(want), std::string_view::npos) << want << " in " << text.as_string_view();
        }
        EXPECT_EQ(text.as_string_view(), debug_string(b).as_string_view());
        EXPECT_TRUE(validate(a).empty());
        // cbor::encode: its count of the shared objects walks the ranges too
        const auto ea = cbor::encode(a);
        const auto eb = cbor::encode(b);
        ASSERT_TRUE(ea);
        ASSERT_TRUE(eb);
        EXPECT_TRUE(*ea == *eb);
        if (!places) {
            by_calls_bytes = *ea;
        } else {
            EXPECT_TRUE(*ea == by_calls_bytes);   // the same bytes past the thread's stack
        }
        const outer c = clone(a);
        EXPECT_TRUE(deep_equal(a, c));
        EXPECT_EQ(debug_string(c).as_string_view(), text.as_string_view());
        for (const int change : {1, 2, 3}) {
            SCOPED_TRACE(change);
            const outer d = make(change);
            EXPECT_FALSE(deep_equal(a, d));
            EXPECT_NE(deep_hash(a), deep_hash(d));
            const auto ed = cbor::encode(d);
            ASSERT_TRUE(ed);
            EXPECT_FALSE(*ed == *ea);
            const auto changes = diff_fields(a, d);
            std::string all;   // every change, for a failure's message
            for (const auto& ch : changes) {
                all += std::string(ch.path.as_string_view()) + ": " + std::string(ch.before.as_string_view()) + " -> " + std::string(ch.after.as_string_view()) + "; ";
            }
            ASSERT_EQ(changes.size(), 1u) << all;
            const char* path = change == 1 ? "/ns/2/n" : change == 2 ? "/rs/0/n" : "/in/1/ns/1/n";   // JSON pointers, as the page's
            EXPECT_EQ(changes[0].path.as_string_view(), std::string_view(path));
        }
    }
}

// A range whose iterator gives by value elements that cannot be copied: a
// walk that keeps no place of them reads it (deep_hash and debug_string by
// calls, cbor::encode by calls); one that keeps their places has nothing
// it could keep and ends with std::logic_error, as the pages say
// (deep_equal keeps b's list's places even by calls; every tool and
// cbor::encode's count past the thread's stack)
TEST(GraphCheckedWalks, ARangeGivingByValueElementsThatCannotBeCopied) {
    using namespace graph_checked_by_value;
    uncopyable_holder a;
    a.xs.v.push_back(5);
    a.xs.v.push_back(6);
    uncopyable_holder b;
    b.xs.v.push_back(5);
    b.xs.v.push_back(6);
    EXPECT_EQ(deep_hash(a), deep_hash(b));
    const string text = debug_string(a);
    EXPECT_NE(text.as_string_view().find("5"), std::string_view::npos) << text.as_string_view();
    EXPECT_NE(text.as_string_view().find("6"), std::string_view::npos) << text.as_string_view();
    EXPECT_TRUE(cbor::encode(a));
    EXPECT_THROW((void)deep_equal(a, b), std::logic_error);
    EXPECT_THROW((void)diff_fields(a, b), std::logic_error);
    const walks_by_places hook(true);
    EXPECT_THROW((void)deep_hash(a), std::logic_error);
    EXPECT_THROW((void)debug_string(a), std::logic_error);
    EXPECT_THROW((void)validate(a), std::logic_error);
    EXPECT_THROW((void)cbor::encode(a), std::logic_error);
}


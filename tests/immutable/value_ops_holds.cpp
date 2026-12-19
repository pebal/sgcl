//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The immutable containers as detail::ValueOps holds them for a walk that
// keeps an element across the program's code (DESIGN 1511, 1514 Q6): the
// version whole, by the words hold_version gives; a place read under them
// stays valid whatever the program assigns to the container meanwhile, and
// without them the version is freed.
#include <tests/types.h>
#include <sgcl/immutable/list.h>
#include <sgcl/immutable/map.h>
#include <sgcl/immutable/set.h>
#include <sgcl/immutable/vector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstdint>

using detail::ElementHold;
using detail::VersionWords;

TEST(ImmutableValueOpsHolds, TableKinds) {
    EXPECT_EQ(detail::value_ops<immutable::vector<int64_t>>()->element_hold, ElementHold::version);
    EXPECT_EQ(detail::value_ops<immutable::list<int64_t>>()->element_hold, ElementHold::version);
    EXPECT_EQ(detail::value_ops<immutable::set<int64_t>>()->element_hold, ElementHold::version);
    EXPECT_EQ((detail::value_ops<immutable::map<string, int64_t>>()->element_hold), ElementHold::version);
    EXPECT_EQ(detail::value_ops<immutable::vector<int64_t>>()->held_in, nullptr);
    EXPECT_FALSE((detail::calls_program_of<immutable::map<string, int64_t>>()));
}

namespace immutable_value_ops_holds_test {
    // An element whose type's name the live count finds in the version's
    // nodes (tests/types.h: live_objects_named)
    struct vh_mark {
        int64_t v = 0;

        friend bool operator==(const vh_mark&, const vh_mark&) = default;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct vh_hash {
        size_t operator()(const vh_mark& m) const noexcept {
            return size_t(m.v) * 0x9e3779b97f4a7c15ull;
        }
    };

    using Vector = immutable::vector<vh_mark>;
    using List = immutable::list<vh_mark>;
    using Set = immutable::set<vh_mark, vh_hash>;
    using Map = immutable::map<int64_t, vh_mark>;

    // 60 elements: a vector past one leaf (a root and a tail), a set and a
    // map past one level of their tries
    SGCL_NOINLINE Vector make_vector() {
        Vector c;
        for (int64_t i = 0; i < 60; ++i) {
            c = c.push_back(vh_mark{i * 3});
        }
        return c;
    }

    SGCL_NOINLINE List make_list() {
        List c;
        for (int64_t i = 0; i < 60; ++i) {
            c = c.push_front(vh_mark{i * 3});
        }
        return c;
    }

    SGCL_NOINLINE Set make_set() {
        Set c;
        for (int64_t i = 0; i < 60; ++i) {
            c = c.insert(vh_mark{i * 3});
        }
        return c;
    }

    SGCL_NOINLINE Map make_map() {
        Map c;
        for (int64_t i = 0; i < 60; ++i) {
            c = c.set(i, vh_mark{i * 3});
        }
        return c;
    }

    // The elements' places, hidden, and their values, in a frame of its own
    // (an iterator's raw words left in the counting frame would keep the
    // version through the conservative scan)
    template<class C>
    SGCL_NOINLINE size_t note_places(const C& c, uintptr_t* places, int64_t* values) {
        size_t n = 0;
        for (const auto& e : c) {
            const vh_mark* m = nullptr;
            if constexpr (requires { e.second; }) {
                m = &e.second;
            } else {
                m = &e;
            }
            places[n] = hide(m);
            values[n] = m->v;
            ++n;
        }
        return n;
    }

    // c is the version's only holder (made by the call, moved into the
    // parameter): its words taken when hold is set, its places noted; the
    // parameter dies with the call
    template<class C>
    SGCL_NOINLINE void hold_and_note(C c, bool hold, size_t words, tracked_ptr<const void>* held, uintptr_t* places, int64_t* values,
                                     size_t* n) {
        if (hold) {
            ASSERT_EQ(detail::value_ops<C>()->hold_version(&c, held), words);
        }
        *n = note_places(c, places, values);
    }

    // Each noted place read again against its value, in a frame of its own:
    // the pointer unhide gives lies in a slot of the reading frame (at -O0,
    // and under the address sanitizer beside its check of the read), which
    // the conservative scan would take for a word of the version
    SGCL_NOINLINE void expect_places(const uintptr_t* places, const int64_t* values, size_t n) {
        for (size_t i = 0; i < n; ++i) {
            EXPECT_EQ(reinterpret_cast<const vh_mark*>(unhide(places[i]))->v, values[i]) << i;
        }
    }

    // Containers of the same types made and dropped: a freed slot of the
    // version's types taken again, its element written another value
    template<class C>
    SGCL_NOINLINE void churn(C (*make)()) {
        for (int r = 0; r < 8; ++r) {
            C other = make();
            (void)other;
        }
    }
}

using namespace immutable_value_ops_holds_test;

// The words keep the version whole after its only holder let it go and full
// cycles ran: every place read before reads the same after slots of its
// types were taken again; the control, the same without the words, shows
// that the collection frees the version (no node of it alive), so the words
// alone kept it (the review's D6)
template<class C>
void keeps_version(C (*make)(), size_t words) {
    for (bool hold : {false, true}) {
        uintptr_t places[64];
        int64_t values[64];
        size_t n = 0;
        tracked_ptr<const void> held[VersionWords];
        off_frame([&] {
            hold_and_note<C>(make(), hold, words, held, places, values, &n);
        });
        ASSERT_EQ(n, 60u);
        settle_heap();
        const size_t live = live_objects_named("vh_mark");
        if (!hold) {
            EXPECT_EQ(live, 0u) << "without the words the version is freed";
            continue;
        }
        EXPECT_GT(live, 0u) << "the words keep the version";
        churn<C>(make);
        settle_heap();
        expect_places(places, values, n);
        for (auto& w : held) {
            w = nullptr;
        }
        settle_heap();
        EXPECT_EQ(live_objects_named("vh_mark"), 0u) << "the version freed once the words let go";
    }
}

TEST(ImmutableValueOpsHolds, VectorVersionHeld) {
    keeps_version<Vector>(&make_vector, 2);
    immutable::vector<int64_t> empty;
    tracked_ptr<const void> held[VersionWords];
    EXPECT_EQ(detail::value_ops<immutable::vector<int64_t>>()->hold_version(&empty, held), 2u);
    EXPECT_EQ(held[0].get(), nullptr);
    EXPECT_EQ(held[1].get(), nullptr);
}

TEST(ImmutableValueOpsHolds, ListVersionHeld) {
    keeps_version<List>(&make_list, 1);
}

TEST(ImmutableValueOpsHolds, SetVersionHeld) {
    keeps_version<Set>(&make_set, 1);
}

TEST(ImmutableValueOpsHolds, MapVersionHeld) {
    keeps_version<Map>(&make_map, 1);
}

TEST(ImmutableValueOpsHolds, OtherKindsHoldOneWord) {
    tracked_ptr<const void> held[VersionWords];
    immutable::list<int64_t> l{1, 2, 3};
    EXPECT_EQ(detail::value_ops<immutable::list<int64_t>>()->hold_version(&l, held), 1u);
    EXPECT_NE(held[0].get(), nullptr);
    immutable::set<int64_t> s{1, 2, 3};
    EXPECT_EQ(detail::value_ops<immutable::set<int64_t>>()->hold_version(&s, held), 1u);
    EXPECT_NE(held[0].get(), nullptr);
    immutable::map<string, int64_t> m{{string("a"), 1}};
    EXPECT_EQ((detail::value_ops<immutable::map<string, int64_t>>()->hold_version(&m, held)), 1u);
    EXPECT_NE(held[0].get(), nullptr);
    immutable::map<string, int64_t> none;
    EXPECT_EQ((detail::value_ops<immutable::map<string, int64_t>>()->hold_version(&none, held)), 1u);
    EXPECT_EQ(held[0].get(), nullptr);
}

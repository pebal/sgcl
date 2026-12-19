//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The kinds core asks of a container (detail::IsMap, IsSet, IsSequence;
// DESIGN 1617), beside tests/core/value_ops_node.cpp's: every library set is
// a set and no map, every library map a map, wherever the question is first
// asked in a unit — from outside, from inside a class derived from the
// container (which may name the container's protected members), and through
// mapper.h's InnerOf, the place that asked first in
// tests/encoding/writers_held_matrix.cpp. The hash table declares a
// protected mapped_type, void for a set; under Apple clang 21 a kind asked
// through the requires-expression itself saw it when the first question
// came from one of those two places, and kept that answer for the unit:
// set, multiset and ordered_set were taken for maps. Each container is asked
// here under key types of its own for each order, so that no question's
// answer is cached by another's; the questions are static_asserts, decided
// when this file compiles. The agents' presets build with Homebrew's clang,
// which answered right before the fix too: the old code fails this unit
// under Apple clang only (the package's apple_check.sh, run by the
// coordinator).
#include <tests/types.h>
#include <sgcl/concurrent/map.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/sorted_map.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/concurrent/weak_map.h>
#include <sgcl/concurrent/weak_set.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/multimap.h>
#include <sgcl/core/multiset.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/set.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_multimap.h>
#include <sgcl/core/sorted_multiset.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_set.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/immutable/map.h>
#include <sgcl/immutable/set.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <ranges>
#include <set>
#include <type_traits>
#include <utility>

using namespace sgcl;

namespace value_ops_kinds_test {
    // A key of its own for each order of the questions (N)
    template<int N>
    struct key {
        int64_t v = 0;

        friend bool operator==(const key& a, const key& b) noexcept {
            return a.v == b.v;
        }
        friend bool operator<(const key& a, const key& b) noexcept {
            return a.v < b.v;
        }
    };

    template<int N>
    struct key_hash {
        size_t operator()(const key<N>& k) const noexcept {
            return size_t(k.v);
        }
    };

    struct payload {
        int64_t v = 0;
    };

    // Every library set and map over key<N>
    template<int N>
    struct sets {
        using hashed = set<key<N>, key_hash<N>>;
        using hashed_multi = multiset<key<N>, key_hash<N>>;
        using ordered = ordered_set<key<N>, key_hash<N>>;
        using sorted = sorted_set<key<N>>;
        using sorted_multi = sorted_multiset<key<N>>;
        using flat = flat_set<key<N>>;
        using flat_multi = flat_multiset<key<N>>;
        using weak = weak_set<key<N>>;
        using concurrent_hashed = concurrent::set<key<N>, key_hash<N>>;
        using concurrent_sorted = concurrent::sorted_set<key<N>>;
        using concurrent_weak = concurrent::weak_set<key<N>>;
        using immutable_hashed = immutable::set<key<N>, key_hash<N>>;
    };

    template<int N>
    struct maps {
        using hashed = map<key<N>, payload, key_hash<N>>;
        using hashed_multi = multimap<key<N>, payload, key_hash<N>>;
        using ordered = ordered_map<key<N>, payload, key_hash<N>>;
        using sorted = sorted_map<key<N>, payload>;
        using sorted_multi = sorted_multimap<key<N>, payload>;
        using flat = flat_map<key<N>, payload>;
        using flat_multi = flat_multimap<key<N>, payload>;
        using weak = weak_map<key<N>, payload>;
        using weak_multi = weak_multimap<key<N>, payload>;
        using concurrent_hashed = concurrent::map<key<N>, payload, key_hash<N>>;
        using concurrent_sorted = concurrent::sorted_map<key<N>, payload>;
        using concurrent_weak = concurrent::weak_map<key<N>, payload>;
        using immutable_hashed = immutable::map<key<N>, payload, key_hash<N>>;
    };

    // The kinds asked from inside a class derived from the container, which
    // may name its protected members (the hash table's mapped_type)
    template<class C>
    struct inside : C {
        static constexpr bool is_map = detail::IsMap<C>;
        static constexpr bool is_set = detail::IsSet<C>;
        static constexpr bool is_sequence = detail::IsSequence<C>;
    };

    template<class C>
    constexpr bool outside_set = !detail::IsMap<C> && detail::IsSet<C> && !detail::IsSequence<C>;

    template<class C>
    constexpr bool outside_map = detail::IsMap<C> && !detail::IsSet<C> && !detail::IsSequence<C>;

// one container's questions, in the order the macro's name says
#define SGCL_KINDS_SET_INSIDE_FIRST(C)                                                       \
    static_assert(!inside<C>::is_map && inside<C>::is_set && !inside<C>::is_sequence,                \
                  #C ": a set, asked first from inside a class derived from it");           \
    static_assert(outside_set<C>, #C ": a set, asked from outside after the inside")
#define SGCL_KINDS_SET_OUTSIDE_FIRST(C)                                                      \
    static_assert(outside_set<C>, #C ": a set, asked first from outside");                  \
    static_assert(!inside<C>::is_map && inside<C>::is_set && !inside<C>::is_sequence,                \
                  #C ": a set, asked from inside a class derived from it after the outside")
#define SGCL_KINDS_SET_INNER_FIRST(C)                                                        \
    static_assert(std::is_same_v<detail::Inner<C>, detail::Inner<std::remove_cv_t<std::ranges::range_value_t<C>>>>, \
                  #C ": what a view of a set's elements is a view of, asked first: its element's"); \
    static_assert(outside_set<C>, #C ": a set, asked after mapper.h's InnerOf")
#define SGCL_KINDS_MAP_INSIDE_FIRST(C)                                                       \
    static_assert(inside<C>::is_map && !inside<C>::is_set && !inside<C>::is_sequence,                \
                  #C ": a map, asked first from inside a class derived from it");           \
    static_assert(outside_map<C>, #C ": a map, asked from outside after the inside")
#define SGCL_KINDS_MAP_OUTSIDE_FIRST(C)                                                      \
    static_assert(outside_map<C>, #C ": a map, asked first from outside");                  \
    static_assert(inside<C>::is_map && !inside<C>::is_set && !inside<C>::is_sequence,                \
                  #C ": a map, asked from inside a class derived from it after the outside")
#define SGCL_KINDS_MAP_INNER_FIRST(C)                                                        \
    static_assert(std::is_same_v<detail::Inner<C>, payload>,                                  \
                  #C ": what a view of a map's values is a view of, asked first: its value"); \
    static_assert(outside_map<C>, #C ": a map, asked after mapper.h's InnerOf")

    // the sets: inside first (key<1>), outside first (key<2>), through
    // InnerOf first (key<3>)
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::hashed);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::hashed_multi);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::ordered);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::sorted);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::sorted_multi);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::flat);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::flat_multi);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::weak);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::concurrent_hashed);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::concurrent_sorted);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::concurrent_weak);
    SGCL_KINDS_SET_INSIDE_FIRST(sets<1>::immutable_hashed);

    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::hashed);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::hashed_multi);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::ordered);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::sorted);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::sorted_multi);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::flat);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::flat_multi);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::weak);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::concurrent_hashed);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::concurrent_sorted);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::concurrent_weak);
    SGCL_KINDS_SET_OUTSIDE_FIRST(sets<2>::immutable_hashed);

    SGCL_KINDS_SET_INNER_FIRST(sets<3>::hashed);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::hashed_multi);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::ordered);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::sorted);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::sorted_multi);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::flat);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::flat_multi);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::weak);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::concurrent_hashed);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::concurrent_sorted);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::concurrent_weak);
    SGCL_KINDS_SET_INNER_FIRST(sets<3>::immutable_hashed);

    // the maps, in the same three orders
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::hashed);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::hashed_multi);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::ordered);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::sorted);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::sorted_multi);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::flat);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::flat_multi);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::weak);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::weak_multi);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::concurrent_hashed);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::concurrent_sorted);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::concurrent_weak);
    SGCL_KINDS_MAP_INSIDE_FIRST(maps<1>::immutable_hashed);

    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::hashed);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::hashed_multi);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::ordered);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::sorted);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::sorted_multi);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::flat);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::flat_multi);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::weak);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::weak_multi);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::concurrent_hashed);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::concurrent_sorted);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::concurrent_weak);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(maps<2>::immutable_hashed);

    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::hashed);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::hashed_multi);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::ordered);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::sorted);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::sorted_multi);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::flat);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::flat_multi);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::weak);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::weak_multi);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::concurrent_hashed);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::concurrent_sorted);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::concurrent_weak);
    SGCL_KINDS_MAP_INNER_FIRST(maps<3>::immutable_hashed);

    // std's and the program's: of the kind they were before the fix. A
    // program's map names key_type and mapped_type publicly; a program's
    // set whose base declares a protected mapped_type is a set from inside
    // and outside alike
    template<int N>
    struct programs_map {
        using key_type = int64_t;
        using mapped_type = payload;
        using value_type = std::pair<const int64_t, payload>;
        const value_type* begin() const;
        const value_type* end() const;
    };

    template<int N>
    struct programs_set_base {
    protected:
        using mapped_type = void;
    };

    template<int N>
    struct programs_set : programs_set_base<N> {
        using key_type = int64_t;
        using value_type = int64_t;
        const int64_t* begin() const;
        const int64_t* end() const;
    };

    template<int N>
    using std_map = std::map<key<N>, payload>;

    SGCL_KINDS_SET_INSIDE_FIRST(std::set<key<1>>);
    SGCL_KINDS_SET_OUTSIDE_FIRST(std::set<key<2>>);
    SGCL_KINDS_MAP_INSIDE_FIRST(std_map<1>);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(std_map<2>);
    SGCL_KINDS_MAP_INSIDE_FIRST(programs_map<1>);
    SGCL_KINDS_MAP_OUTSIDE_FIRST(programs_map<2>);
    SGCL_KINDS_SET_INSIDE_FIRST(programs_set<1>);
    SGCL_KINDS_SET_OUTSIDE_FIRST(programs_set<2>);
    SGCL_KINDS_SET_INNER_FIRST(programs_set<3>);

    // a sequence stays one
    static_assert(!inside<vector<key<1>>>::is_map && !inside<vector<key<1>>>::is_set && inside<vector<key<1>>>::is_sequence);
    static_assert(!detail::IsMap<vector<key<1>>> && !detail::IsSet<vector<key<1>>> && detail::IsSequence<vector<key<1>>>);

#undef SGCL_KINDS_SET_INSIDE_FIRST
#undef SGCL_KINDS_SET_OUTSIDE_FIRST
#undef SGCL_KINDS_SET_INNER_FIRST
#undef SGCL_KINDS_MAP_INSIDE_FIRST
#undef SGCL_KINDS_MAP_OUTSIDE_FIRST
#undef SGCL_KINDS_MAP_INNER_FIRST

    // writers_held_matrix.cpp's path: a view's entry with a nested view
    // over a member that is a hashed set of a record, made in a function
    // template, the set's kind asked first by the entry's check (InnerOf)
    struct cell {
        int64_t id = 0;

        friend bool operator==(const cell& a, const cell& b) noexcept {
            return a.id == b.id;
        }
    };

    struct cell_hash {
        size_t operator()(const cell& c) const noexcept {
            return size_t(c.id);
        }
    };

    template<class C>
    struct holder {
        C c;
    };

    template<class C>
    mapper_view<holder<C>> view_of() {
        const mapper_view<cell> cv({{"id", &cell::id}});
        return mapper_view<holder<C>>({{"c", &holder<C>::c, cv}});
    }
}

using namespace value_ops_kinds_test;

TEST(ValueOpsKinds, HashedSetsOfRecordsAreSetsThroughAView) {
    // the properties above are static_asserts; here the view over each
    // hashed set of a record is made and the set's table is a set's
    using hashed = set<cell, cell_hash>;
    using hashed_multi = multiset<cell, cell_hash>;
    using ordered = ordered_set<cell, cell_hash>;
    const mapper_view<holder<hashed>> a = view_of<hashed>();
    const mapper_view<holder<hashed_multi>> b = view_of<hashed_multi>();
    const mapper_view<holder<ordered>> c = view_of<ordered>();
    EXPECT_EQ(a.size(), 1u);
    EXPECT_EQ(b.size(), 1u);
    EXPECT_EQ(c.size(), 1u);
    EXPECT_EQ(detail::value_ops<hashed>()->kind, detail::ValueKind::set);
    EXPECT_EQ(detail::value_ops<hashed_multi>()->kind, detail::ValueKind::set);
    EXPECT_EQ(detail::value_ops<ordered>()->kind, detail::ValueKind::set);
}

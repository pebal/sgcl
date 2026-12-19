//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An immutable map's entries in key order through detail::ValueOps::
// for_each_entry (sorted = true) while the program's code between two
// entries assigns the map another version and a full cycle runs (DESIGN
// 1511): the walk gives the version it started on, whole, its places kept by
// the version's words. Through the table's bool form alone, which the base
// has too. VersionWalkedWhole passes on the base as well (its walk kept the
// old trie reachable in that shape): a regression test of the behaviour, not
// the test of the hold, which tests/immutable/value_ops_holds.cpp is.
// AProgramsKeyKeepsTheVersion: a key type of the program's takes the found
// form (each entry found again by its key), whose place the version's words
// keep too (the review's D4).
#include <tests/types.h>
#include <sgcl/immutable/map.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace immutable_sorted_reassign_test {
    using Map = immutable::map<string, int64_t>;

    string key_of(int i) {
        char b[8];
        std::snprintf(b, sizeof b, "k%02d", i);
        return string(std::string(b));
    }

    struct walk {
        Map* map = nullptr;
        std::vector<std::string> keys;
        std::vector<int64_t> values;
    };

    // The first entry replaces the map, collects, and fills the freed slots
    // of the trie's types with other maps, were they taken
    SGCL_NOINLINE void replace(Map& m) {
        m = Map();
        collector::force_collect(true);
        for (int r = 0; r < 8; ++r) {
            Map other;
            for (int i = 0; i < 60; ++i) {
                other = other.set(key_of(i), int64_t(-1));
            }
        }
    }

    bool entry(void* ctx, std::string_view k, const void* value) {
        auto& w = *static_cast<walk*>(ctx);
        if (w.keys.empty()) {
            replace(*w.map);
        }
        w.keys.emplace_back(k);
        w.values.push_back(*static_cast<const int64_t*>(value));
        return true;
    }
}

using namespace immutable_sorted_reassign_test;

TEST(ImmutableValueOpsSortedReassign, VersionWalkedWhole) {
    Map m;
    for (int i = 0; i < 60; ++i) {
        m = m.set(key_of(i), int64_t(i));
    }
    walk w;
    w.map = &m;
    off_frame([&] {
        detail::value_ops<Map>()->for_each_entry(&m, &w, &entry, true);
    });
    ASSERT_EQ(w.keys.size(), 60u);
    for (int i = 0; i < 60; ++i) {
        EXPECT_EQ(w.keys[size_t(i)], std::string(key_of(i).as_string_view()));
        EXPECT_EQ(w.values[size_t(i)], i);
    }
    EXPECT_TRUE(m.empty());
}

namespace immutable_sorted_reassign_test {
    // A key of the program's: its text is its code
    struct pkey {
        int v = 0;

        string to_text() const {
            char b[8];
            std::snprintf(b, sizeof b, "p%02d", v);
            return string(std::string(b));
        }

        static optional<pkey> from_text(const string& s) {
            const std::string_view t = s.as_string_view();
            if (t.size() < 2 || t[0] != 'p') {
                return nullopt;
            }
            return pkey{std::stoi(std::string(t.substr(1)))};
        }

        friend bool operator==(const pkey&, const pkey&) = default;
    };

    struct pkey_hash {
        size_t operator()(const pkey& k) const noexcept {
            return size_t(k.v) * 0x9e3779b97f4a7c15ull;
        }
    };

    using KeyMap = immutable::map<pkey, int64_t, pkey_hash>;

    struct key_walk {
        KeyMap* map = nullptr;
        std::vector<std::string> keys;
        std::vector<int64_t> values;
    };

    SGCL_NOINLINE void replace_keyed(KeyMap& m) {
        m = KeyMap();
        collector::clear_stack();
        collector::force_collect(true);
        for (int r = 0; r < 8; ++r) {
            KeyMap other;
            for (int i = 0; i < 60; ++i) {
                other = other.set(pkey{i}, int64_t(-1));
            }
        }
        collector::force_collect(true);
    }

    // The first entry's place hidden before the map is replaced, read after
    SGCL_NOINLINE bool keyed_entry_hidden(key_walk& w, std::string_view k, uintptr_t place) {
        if (w.keys.empty()) {
            replace_keyed(*w.map);
        }
        w.keys.emplace_back(k);
        w.values.push_back(*reinterpret_cast<const int64_t*>(unhide(place)));
        return true;
    }

    bool keyed_entry(void* ctx, std::string_view k, const void* value) {
        return keyed_entry_hidden(*static_cast<key_walk*>(ctx), k, hide(value));
    }
}

// The first entry replaces the map: the found form finds no later entry in
// the new, empty version, and the first entry's value, read after the
// replacement and the cycles, is the version's it was given from
TEST(ImmutableValueOpsSortedReassign, AProgramsKeyKeepsTheVersion) {
    KeyMap m;
    for (int i = 0; i < 60; ++i) {
        m = m.set(pkey{i}, int64_t(i) * 7 + 5);
    }
    key_walk w;
    w.map = &m;
    off_frame([&] {
        detail::value_ops<KeyMap>()->for_each_entry(&m, &w, &keyed_entry, true);
    });
    ASSERT_EQ(w.keys.size(), 1u);
    EXPECT_EQ(w.keys[0], "p00");
    EXPECT_EQ(w.values[0], 5);
    EXPECT_TRUE(m.empty());
}

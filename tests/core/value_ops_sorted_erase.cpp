//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A map's entries in key order through detail::ValueOps::for_each_entry
// (sorted = true) while the program's code between two entries erases later
// ones and adds new ones (DESIGN 1510, 1511): an erased entry is passed
// over, its key and value never read (the base gave the places it gathered
// before the first entry, a destroyed element's among them); an added one
// is not given. Through the table's bool form alone, which the base has too,
// so that the old code builds these tests and fails them.
#include <tests/types.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstdio>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace value_ops_sorted_erase_test {
    // An element that counts its destructions; a moved-from one counts none
    struct counted {
        int v = 0;
        int* dtors = nullptr;

        counted() = default;
        counted(int value, int* d) : v(value), dtors(d) {}
        counted(const counted& o) : v(o.v) {}
        counted(counted&& o) noexcept : v(o.v), dtors(std::exchange(o.dtors, nullptr)) {}

        counted& operator=(const counted& o) {
            v = o.v;
            return *this;
        }

        counted& operator=(counted&& o) noexcept {
            v = o.v;
            dtors = std::exchange(o.dtors, nullptr);
            return *this;
        }

        ~counted() {
            if (dtors) {
                ++*dtors;
            }
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // The keys and values the walk gave, and what the program's code does
    // after the key `at` is given: the keys `erase` erased, `add` added
    struct walk {
        std::vector<std::string> keys;
        std::vector<int> values;
        std::string at;
        std::vector<int> erase;
        std::vector<int> add;
        void* map = nullptr;
        void (*act)(walk& w) = nullptr;
    };

    template<class M>
    typename M::key_type key_of(int i) {
        char b[8];
        std::snprintf(b, sizeof b, "k%02d", i);
        if constexpr (std::is_integral_v<typename M::key_type>) {
            return typename M::key_type(100 + i);   // the texts "100" ... sort as the numbers do
        } else {
            return typename M::key_type(std::string(b));
        }
    }

    template<class M>
    std::string text_of(int i) {
        if constexpr (std::is_integral_v<typename M::key_type>) {
            return std::to_string(100 + i);
        } else {
            char b[8];
            std::snprintf(b, sizeof b, "k%02d", i);
            return b;
        }
    }

    template<class M>
    bool entry(void* ctx, std::string_view k, const void* value) {
        auto& w = *static_cast<walk*>(ctx);
        w.keys.emplace_back(k);
        if constexpr (std::is_same_v<typename M::mapped_type, int>) {
            w.values.push_back(*static_cast<const int*>(value));
        } else {
            w.values.push_back(static_cast<const counted*>(value)->v);
        }
        if (k == w.at) {
            w.act(w);
        }
        return true;
    }

    template<class M>
    walk walk_of(M& m, int at, std::vector<int> erase, std::vector<int> add) {
        walk w;
        w.at = text_of<M>(at);
        w.erase = std::move(erase);
        w.add = std::move(add);
        w.map = &m;
        w.act = [](walk& x) {
            M& mm = *static_cast<M*>(x.map);
            for (int e : x.erase) {
                mm.erase(key_of<M>(e));
            }
            for (int a : x.add) {
                mm.emplace(key_of<M>(a), typename M::mapped_type{});
            }
        };
        detail::value_ops<M>()->for_each_entry(&m, &w, &entry<M>, true);
        return w;
    }

    // n entries k00 .. (or 100 ..), value i; at entry 1 the program erases
    // entry 2, the last one and entry 1 itself, and adds two keys that sort
    // after the rest: the walk gives 0, 1, 3 .. n - 2
    template<class M>
    void erase_ahead(size_t n) {
        M m;
        for (size_t i = 0; i < n; ++i) {
            m.emplace(key_of<M>(int(i)), int(i));
        }
        walk w = walk_of(m, 1, {2, int(n) - 1, 1}, {int(n) + 5, int(n) + 7});
        std::vector<std::string> keys;
        std::vector<int> values;
        for (size_t i = 0; i + 1 < n; ++i) {
            if (i != 2) {
                keys.push_back(text_of<M>(int(i)));
                values.push_back(int(i));
            }
        }
        EXPECT_EQ(w.keys, keys) << n;
        EXPECT_EQ(w.values, values) << n;
        EXPECT_EQ(size_t(m.size()), n - 3 + 2);
    }
}

using namespace value_ops_sorted_erase_test;

// Below and past the 16 entries the walk keeps in its frame, in the
// library's node maps of every kind (their nodes held), in std's map (each
// entry found again by its key), with keys of text and of integers
TEST(ValueOpsSortedErase, ErasedAheadPassedOver) {
    for (size_t n : {size_t(5), size_t(16), size_t(17), size_t(60)}) {
        erase_ahead<map<string, int>>(n);
        erase_ahead<ordered_map<string, int>>(n);
        erase_ahead<sorted_map<string, int>>(n);
        erase_ahead<std::map<std::string, int>>(n);
        erase_ahead<map<int64_t, int>>(n);
        erase_ahead<ordered_map<int64_t, int>>(n);
        erase_ahead<sorted_map<int64_t, int>>(n);
    }
}

// The values an erase between two entries destroyed are never read: the
// walk sees each value alive or not at all
TEST(ValueOpsSortedErase, ErasedValueNotRead) {
    int dtors = 0;
    off_frame([&] {
        map<string, counted> m;
        for (int i = 0; i < 20; ++i) {
            m.emplace(key_of<map<string, counted>>(i), counted(i, &dtors));
        }
        std::vector<int> odd;
        for (int i = 1; i < 20; i += 2) {
            odd.push_back(i);
        }
        walk w = walk_of(m, 0, odd, {});
        EXPECT_EQ(dtors, 10);
        EXPECT_EQ(w.values, (std::vector<int>{0, 2, 4, 6, 8, 10, 12, 14, 16, 18}));
    });
}

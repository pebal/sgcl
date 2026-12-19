//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A program's own map type with no find and a value that cannot be copied,
// walked in key order through detail::ValueOps::for_each_entry (sorted =
// true) while the program's code between two entries erases a later one
// (DESIGN 1550, cure B). Before the cure core gathered every value's place
// and gave them across the program's code, so the erased values were read
// after their destruction; now no form can keep such a map's entries alive,
// and the key-ordered walk is refused with a logic_error before any entry is
// given. The same map walked in its own order, and in key order by places
// for a caller whose fn runs no code of the program (sorted_plain), is still
// served. Each value carries a canary its destructor overwrites, at an
// offset past what the system allocator writes into a freed block, so a
// value read through a place an erase freed shows the destroyed mark.
#include <tests/types.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/detail/value_ops.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace value_ops_program_map_test {
    constexpr uint64_t Alive = 0xA11CEA11CEA11CEull;
    constexpr uint64_t Destroyed = 0xDEADDEADDEADDEADull;

    // A value that moves and cannot be copied; its destructor overwrites
    // the canary
    struct canary {
        int v = 0;
        uint64_t pad[4] = {};
        uint64_t mark = Alive;

        canary() = default;
        explicit canary(int value) : v(value) {}
        canary(const canary&) = delete;
        canary& operator=(const canary&) = delete;
        canary(canary&& o) noexcept : v(o.v) {}
        canary& operator=(canary&& o) noexcept {
            v = o.v;
            return *this;
        }
        ~canary() {
            *static_cast<volatile uint64_t*>(&mark) = Destroyed;
        }

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    // A map of the program's: iteration, size, insertion and erase, no find
    struct program_map {
        using key_type = int64_t;
        using mapped_type = canary;
        using value_type = std::pair<const int64_t, canary>;
        using iterator = std::map<int64_t, canary>::iterator;
        using const_iterator = std::map<int64_t, canary>::const_iterator;

        std::map<int64_t, canary> m;

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return m.size();
        }
        canary& operator[](int64_t k) {
            return m[k];
        }
        void erase(int64_t k) {
            m.erase(k);
        }
    };

    static_assert(!std::is_copy_constructible_v<canary>);
    template<class M>
    concept finds = requires(const M& m) { m.find(typename M::key_type{}); };
    static_assert(!finds<program_map>);

    struct seen {
        std::string key;
        int v;
        uint64_t mark;
    };

    struct walk {
        program_map* map = nullptr;
        std::vector<seen> given;
    };

    // At the first entry (key 101) the program's code erases the entries
    // 103 and 105
    bool entry(void* ctx, std::string_view k, const void* value) {
        auto& w = *static_cast<walk*>(ctx);
        const auto& c = *static_cast<const canary*>(value);
        w.given.push_back(seen{std::string(k), c.v, *static_cast<const volatile uint64_t*>(&c.mark)});
        if (k == "101") {
            w.map->erase(103);
            w.map->erase(105);
        }
        return true;
    }
}

using namespace value_ops_program_map_test;

namespace {
    program_map six() {
        program_map pm;
        for (int i = 1; i <= 6; ++i) {
            pm[100 + i] = canary(i);
        }
        return pm;
    }

    std::string keys_of(const walk& w) {
        std::string k;
        for (const seen& s : w.given) {
            k += s.key;
            k += ' ';
        }
        return k;
    }
}

// The key-ordered walk is refused before any entry is given: fn never runs,
// nothing is erased, and the message names the map's type and the missing
// find. On the code before the cure the walk ran and gave the values of 103
// and 105 after the erase at 101 destroyed them
TEST(ValueOpsProgramMap, ErasedValueNotReadInKeyOrder) {
    program_map pm = six();
    walk w{&pm, {}};
    std::string what;
    try {
        detail::value_ops<program_map>()->for_each_entry(&pm, &w, &entry, true);
    } catch (const std::logic_error& e) {
        what = e.what();
    }
    for (const seen& s : w.given) {
        EXPECT_EQ(s.mark, Alive) << "the value of " << s.key << " read through a freed place";
    }
    EXPECT_TRUE(w.given.empty()) << keys_of(w);
    EXPECT_EQ(pm.size(), 6u);
    EXPECT_NE(what.find("program_map"), std::string::npos) << what;
    EXPECT_NE(what.find("find"), std::string::npos) << what;
    // for_each_entry_in with EntryOrder::sorted, the form the bool forwards to
    EXPECT_THROW(detail::value_ops<program_map>()->for_each_entry_in(&pm, &w, &entry, detail::EntryOrder::sorted), std::logic_error);
    EXPECT_TRUE(w.given.empty()) << keys_of(w);
}

// The same map in its own order: every entry given alive, the two erased at
// 101 passed over as the map's own iteration passes them
TEST(ValueOpsProgramMap, OwnOrderStillServed) {
    program_map pm = six();
    walk w{&pm, {}};
    EXPECT_TRUE(detail::value_ops<program_map>()->for_each_entry(&pm, &w, &entry, false));
    EXPECT_EQ(keys_of(w), "101 102 104 106 ");
    for (const seen& s : w.given) {
        EXPECT_EQ(s.mark, Alive) << s.key;
        EXPECT_EQ(s.v, std::stoi(s.key) - 100) << s.key;
    }
    EXPECT_EQ(pm.size(), 4u);
}

// sorted_plain over the library's keys (int64): the places gathered and
// given in the keys' text order to a fn that runs no code of the program
TEST(ValueOpsProgramMap, SortedPlainStillServed) {
    program_map pm;
    for (int k : {7, 100, 25, 3}) {
        pm[k] = canary(k);
    }
    walk w{nullptr, {}};
    EXPECT_TRUE(detail::value_ops<program_map>()->for_each_entry_in(&pm, &w, [](void* ctx, std::string_view k, const void* value) {
        auto& x = *static_cast<walk*>(ctx);
        const auto& c = *static_cast<const canary*>(value);
        x.given.push_back(seen{std::string(k), c.v, c.mark});
        return true;
    }, detail::EntryOrder::sorted_plain));
    EXPECT_EQ(keys_of(w), "100 25 3 7 ");   // the texts' order, not the numbers'
    for (const seen& s : w.given) {
        EXPECT_EQ(s.v, std::stoi(s.key)) << s.key;
    }
}

// A program's map whose size() says one entry while its iteration gives
// forty (its size() and iterator are the program's code, RULES pitfall 35),
// walked by places for a caller whose fn runs no code of the program
// (sorted_plain, the form slog's plain branches and office's arrow writer
// ask): every entry given once, in the keys' text order. The text keys'
// gathering sized its room from size() (16 slots on the stack, a vector of
// size() past them) and wrote every entry the iterator gave into it, past
// the 16 slots: a write out of the frame (review of DESIGN 1550, D1). The
// underlying map iterates in reverse, so the sort is the walk's own
namespace value_ops_program_map_test {
    template<class Key, class Compare = std::greater<>>
    struct lying_map {
        using key_type = Key;
        using mapped_type = int;
        using value_type = std::pair<const Key, int>;
        using iterator = typename std::map<Key, int, Compare>::iterator;
        using const_iterator = typename std::map<Key, int, Compare>::const_iterator;

        std::map<Key, int, Compare> m;
        size_t says = 1;   // what size() says

        iterator begin() {
            return m.begin();
        }
        iterator end() {
            return m.end();
        }
        const_iterator begin() const {
            return m.begin();
        }
        const_iterator end() const {
            return m.end();
        }
        size_t size() const {
            return says;   // not what the iteration gives
        }
        int& operator[](const Key& k) {
            return m[k];
        }
    };

    struct plain_seen {
        std::vector<std::pair<std::string, int>> given;
    };

    bool plain_entry(void* ctx, std::string_view k, const void* value) {
        static_cast<plain_seen*>(ctx)->given.emplace_back(std::string(k), *static_cast<const int*>(value));
        return true;
    }

    // The keys' texts sorted as bytes (the order sorted_plain promises), each
    // with its value
    std::vector<std::pair<std::string, int>> in_text_order(std::vector<std::pair<std::string, int>> e) {
        std::sort(e.begin(), e.end());
        return e;
    }
}

// Text keys (std::string): the gathering by views, 16 slots on the stack
TEST(ValueOpsProgramMap, LyingSizeTextKeysSortedPlain) {
    lying_map<std::string> pm;
    std::vector<std::pair<std::string, int>> made;
    for (int i = 0; i < 40; ++i) {
        char k[8];
        std::snprintf(k, sizeof k, "k%02d", i);
        pm[k] = i;
        made.emplace_back(k, i);
    }
    ASSERT_EQ(pm.size(), 1u);
    ASSERT_EQ(pm.m.begin()->first, "k39");   // the program's iteration: reverse
    plain_seen s;
    EXPECT_TRUE(detail::value_ops<lying_map<std::string>>()->for_each_entry_in(&pm, &s, &plain_entry, detail::EntryOrder::sorted_plain));
    EXPECT_EQ(s.given, in_text_order(made));
}

// Integer keys: the gathering of the keys' texts, a vector the walk grows
TEST(ValueOpsProgramMap, LyingSizeIntegerKeysSortedPlain) {
    lying_map<int64_t> pm;
    std::vector<std::pair<std::string, int>> made;
    for (int i = 0; i < 40; ++i) {
        pm[i] = i;
        made.emplace_back(std::to_string(i), i);
    }
    ASSERT_EQ(pm.size(), 1u);
    plain_seen s;
    EXPECT_TRUE(detail::value_ops<lying_map<int64_t>>()->for_each_entry_in(&pm, &s, &plain_entry, detail::EntryOrder::sorted_plain));
    EXPECT_EQ(s.given, in_text_order(made));   // 0 1 10 11 … 19 2 20 …
}

// size() says 20 of 40 entries (review of DESIGN 1550 round 1, R3): the
// text keys' gathering took a vector of size() past its 16 slots and wrote
// the 21st entry the iterator gave past its end
TEST(ValueOpsProgramMap, LyingSizeBetweenSlotsAndCountTextKeys) {
    lying_map<std::string> pm;
    std::vector<std::pair<std::string, int>> made;
    for (int i = 0; i < 40; ++i) {
        char k[8];
        std::snprintf(k, sizeof k, "k%02d", i);
        pm[k] = i;
        made.emplace_back(k, i);
    }
    pm.says = 20;
    plain_seen s;
    EXPECT_TRUE(detail::value_ops<lying_map<std::string>>()->for_each_entry_in(&pm, &s, &plain_entry, detail::EntryOrder::sorted_plain));
    EXPECT_EQ(s.given, in_text_order(made));
}

// size() says more than the iteration gives (80 of 40, and of 5 within the
// frame's slots): every entry given once, nothing past what the iteration
// gave, for text and integer keys
TEST(ValueOpsProgramMap, LyingSizeAboveTheCount) {
    for (int count : {5, 40}) {
        lying_map<std::string> tm;
        lying_map<int64_t> im;
        std::vector<std::pair<std::string, int>> tmade;
        std::vector<std::pair<std::string, int>> imade;
        for (int i = 0; i < count; ++i) {
            char k[8];
            std::snprintf(k, sizeof k, "k%02d", i);
            tm[k] = i;
            tmade.emplace_back(k, i);
            im[i] = i;
            imade.emplace_back(std::to_string(i), i);
        }
        tm.says = 80;
        im.says = 80;
        plain_seen ts;
        plain_seen is;
        EXPECT_TRUE(detail::value_ops<lying_map<std::string>>()->for_each_entry_in(&tm, &ts, &plain_entry, detail::EntryOrder::sorted_plain));
        EXPECT_TRUE(detail::value_ops<lying_map<int64_t>>()->for_each_entry_in(&im, &is, &plain_entry, detail::EntryOrder::sorted_plain));
        EXPECT_EQ(ts.given, in_text_order(tmade)) << count;
        EXPECT_EQ(is.given, in_text_order(imade)) << count;
    }
}

// An empty map of that type is refused all the same: the type decides, not
// what the map holds
TEST(ValueOpsProgramMap, EmptyMapRefusedInKeyOrder) {
    program_map pm;
    walk w{&pm, {}};
    EXPECT_THROW(detail::value_ops<program_map>()->for_each_entry(&pm, &w, &entry, true), std::logic_error);
    EXPECT_TRUE(detail::value_ops<program_map>()->for_each_entry(&pm, &w, &entry, false));
    EXPECT_TRUE(w.given.empty());
}

// A program's map whose size() says far more than its iteration gives
// (2^40 and 2^62 of 40), walked in key order: the found form (the map has
// find) and the copied form (it has none, its entries copy) gather what the
// iteration gives, never a room sized from that size() (DESIGN 1562, the
// gatherings of DESIGN 1550 point 11 that it had left: a program's size()
// is its code, RULES pitfall 35). On 4445ffdc4 the found form's list of keys
// (plain memory) reserved what size() said: 2^40 integers are 8 TB of
// address space the system lent without a word, 2^62 pass the list's
// max_size() and the walk threw length_error; the copied form's managed
// block reserved 2^40 entries, and refused managed memory ends the process,
// so each case runs in a child of its own
namespace value_ops_program_map_test {
    template<class Key>
    struct finding_lying_map : lying_map<Key> {
        typename lying_map<Key>::const_iterator find(const Key& k) const {
            return this->m.find(k);
        }
    };

    template<class M>
    void lying_size_in_key_order() {
        M pm;
        std::vector<std::pair<std::string, int>> made;
        for (int i = 0; i < 40; ++i) {
            pm[i] = i;
            made.emplace_back(std::to_string(i), i);
        }
        for (size_t says : {size_t(1), size_t(20), size_t(1) << 40, size_t(1) << 62}) {
            pm.says = says;
            plain_seen s;
            EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_in(&pm, &s, &plain_entry, detail::EntryOrder::sorted)) << says;
            EXPECT_EQ(s.given, in_text_order(made)) << says;
        }
    }
}

TEST(ValueOpsProgramMap, LyingSizeInKeyOrderFound) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    lying_size_in_key_order<finding_lying_map<int64_t>>();
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}

TEST(ValueOpsProgramMap, LyingSizeInKeyOrderCopied) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    lying_size_in_key_order<lying_map<int64_t>>();
                    std::fflush(stdout);
                    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                }()),
                ::testing::ExitedWithCode(0), "");
}
